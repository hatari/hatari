
#include <ctype.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <libretro.h>

#include "main.h"
#include "main_retro.h"
#include "hatari-glue.h"
#include "dialog.h"
#include "disk_control.h"
#include "file.h"
#include "filename.h"
#include "floppy.h"
#include "harddisk.h"
#include "log.h"
#include "memorySnapShot.h"
#include "m68000.h"
#include "options.h"
#include "reset.h"
#include "screen.h"
#include "sound.h"
#include "tos.h"
#include "vdi.h"
#include "version.h"
#include "vfs.h"
#include "video.h"

bool has_cpu_config_changed = true;
const char *retro_save_directory;
const char *retro_system_directory;

retro_environment_t environment_cb;
retro_video_refresh_t video_refresh_cb;
retro_input_poll_t input_poll_cb;
retro_input_state_t input_state_cb;
static retro_log_printf_t log_cb = NULL;

#define SAVESTATE_TMP_NAME "hatari_savestate.tmp"
static char scratch_path[FILENAME_MAX];

static void Retro_SetInputDescriptors(void)
{
	static struct retro_input_descriptor desc[] =
	{
		/* Port 0 -> ST Joystick 1 (default) */
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,    "Up" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,  "Down" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,  "Left" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,     "Fire" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,     "Fire 2 / Jump" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,     "Fire 3" },

		/* Port 1 -> ST Joystick 0 */
		{ 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,    "Up" },
		{ 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,  "Down" },
		{ 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,  "Left" },
		{ 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
		{ 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,     "Fire" },
		{ 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,     "Fire 2 / Jump" },
		{ 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,     "Fire 3" },

		{ 0 },
	};

	environment_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, desc);
}

static void Retro_LogFrontend(const char *msg, int level)
{
	unsigned msg_interface_version = 0;
	environment_cb(RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION,
				   &msg_interface_version);

	if (msg_interface_version >= 1)
	{
		struct retro_message_ext message = {
			msg,
			10000,
			3,
			level,
			RETRO_MESSAGE_TARGET_ALL,
			RETRO_MESSAGE_TYPE_NOTIFICATION,
			-1
		};

		environment_cb(RETRO_ENVIRONMENT_SET_MESSAGE_EXT, &message);
	}
	else
	{
		struct retro_message message = {
			msg,
			180
		};

		environment_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
	}
}

static void Retro_Log(LOGTYPE nType, const char *psFormat, va_list args)
{
	char logbuf[512];
	unsigned int len;
	int rlevel;

	if (!log_cb)
		return;

	switch (nType)
	{
		case LOG_DEBUG: rlevel = RETRO_LOG_DEBUG; break;
		case LOG_WARN: rlevel = RETRO_LOG_WARN; break;
		case LOG_ERROR: rlevel = RETRO_LOG_ERROR; break;
		default: rlevel = RETRO_LOG_INFO;
	}

	len = vsnprintf(logbuf, sizeof(logbuf), psFormat, args);
	if (len > 0 && len < sizeof(logbuf) - 1 && logbuf[len - 1] != '\n')
	{
		/* Log message might not end with \n, so add one here */
		logbuf[len] = '\n';
		logbuf[len + 1] = 0;
	}
	log_cb(rlevel, "%s", logbuf);
}


RETRO_API void retro_set_environment(retro_environment_t cb)
{
	static enum retro_pixel_format pixelformat = RETRO_PIXEL_FORMAT_XRGB8888;
	static bool no_game = true;
	bool categories_supported = false;

	environment_cb = cb;

	/* Hatari only supports 32-bit bits per pixel */
	cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &pixelformat);

	/* Hatari can start without game disks */
	cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &no_game);

	/* Register core options */
	libretro_set_core_options(cb, &categories_supported);

	/* Retrieve VFS interface v4 or fall back if not available */
	VFS_Init();
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb)
{
	video_refresh_cb = cb;
}

RETRO_API void retro_set_input_poll(retro_input_poll_t cb)
{
	input_poll_cb = cb;
}

RETRO_API void retro_set_input_state(retro_input_state_t cb)
{
	input_state_cb = cb;
}

RETRO_API unsigned retro_api_version(void)
{
	return RETRO_API_VERSION;
}

RETRO_API void retro_init(void)
{
	char name[] = "hatari";
	char tos_arg[] = "--tos";
	char tos_path[FILENAME_MAX];
	char *argv[4];
	const char *save_dir = NULL;
	const char *system_dir = NULL;
	struct retro_log_callback logging;

	has_gz_support = false;

	/* Register log call back */
	if (environment_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logging))
	{
		log_cb = logging.log;
		Log_SetPrintFunction(Retro_Log);
	}

	/* Register disk control  */
	DiskControl_Init();

	if (environment_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &save_dir) && save_dir)
		retro_save_directory = save_dir;

	argv[0] = name;

	if (environment_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system_dir) && system_dir)
	{
		retro_system_directory = system_dir;

		snprintf(tos_path, sizeof(tos_path), "%s%c%s",
		         system_dir, PATHSEP, "tos.img");

		if (File_Exists(tos_path))
		{
			argv[1] = tos_arg;
			argv[2] = tos_path;
			argv[3] = NULL;
			Main_Init(3, argv);
		}
		else
		{
			Retro_LogFrontend("System BIOS (tos.img) is missing from your system folder.",
			                  RETRO_LOG_ERROR);
			bUseTos = false;
			argv[1] = NULL;
			Main_Init(1, (char **)argv);
		}
	}
	else
	{
		argv[1] = NULL;
		Main_Init(1, (char **)argv);
	}

	/* Apply run time options on top of defaults/loaded config */
	Core_ApplyRuntimeOptions();
}

RETRO_API void retro_deinit(void)
{
	scratch_path[0] = '\0';
	Main_UnInit();
}

RETRO_API void retro_get_system_info(struct retro_system_info *info)
{
	memset(info, 0, sizeof(*info));
	info->library_name = "hatari";
	info->library_version = HATARI_VERSION;
	info->need_fullpath = true;
	info->valid_extensions = "st|msa|dim|stx|ipf|m3u|ide|vhd|gem";
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info)
{
	uint32_t *pixels;
	int width, height, pitch;

	memset(info, 0, sizeof(*info));

	Screen_GetDimension(&pixels, &width, &height, &pitch);
	info->geometry.base_width = width;
	info->geometry.base_height = height;
	info->geometry.max_width = MAX_VDI_WIDTH;
	info->geometry.max_height = MAX_VDI_HEIGHT;
	info->geometry.aspect_ratio = (float)width / (float)height;
	info->timing.fps = (float)nScreenRefreshRate;   /* 50 / 60 / 71 */

	info->timing.sample_rate = nAudioFrequency;
}

RETRO_API void retro_reset(void)
{
	/* The devices are reset here, the CPU only by m68k_go() in retro_run(),
	 * which always clears the memory as well: so a cold reset, said so */
	Reset_Cold();
}

static void Core_RefreshRateChanged(void)
{
	struct retro_system_av_info av_info;

	if (!environment_cb)
		return;

	retro_get_system_av_info(&av_info);
	environment_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av_info);

	Log_Printf(LOG_INFO, "Screen refresh updated to: %dHz\n", nScreenRefreshRate);
}

RETRO_API void retro_run(void)
{
	static int prev_refreshrate;
	bool options_updated = false;

	if (environment_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &options_updated) &&
	    options_updated)
	{
		/* re-apply updatable options */
		Core_ApplyRuntimeOptions();
	}

	if (prev_refreshrate != nScreenRefreshRate)
	{
		Core_RefreshRateChanged();
		prev_refreshrate = nScreenRefreshRate;
	}

	M68000_UnsetSpecial(SPCFLAG_BRK);

	if (has_cpu_config_changed)
	{
		has_cpu_config_changed = false;
		UAE_Set_Quit_Reset(false);
		m68k_go(true);
	}
	else if (quit_program == UAE_RESET || quit_program == UAE_RESET_KEYBOARD ||
	         quit_program == UAE_RESET_HARD)
	{
		/* A reset asked for since the last frame (retro_reset): only
		 * m68k_go() carries one out. m68k_run() alone would go on with
		 * the code from before on devices that were reset under it - the
		 * mouse no longer moved and the machine did not restart. */
		m68k_go(true);
	}
	else
	{
		quit_program = 0;
		m68k_run();
	}

	/* Note: video_refresh_cb is called in Screen_Draw() already! */
}

RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device)
{
}

static const char *Serialize_ScratchPath(void)
{
	if (!scratch_path[0])
	{
		if (retro_system_directory && retro_system_directory[0])
			snprintf(scratch_path, sizeof(scratch_path), "%s%c%s",
			         retro_system_directory, PATHSEP, SAVESTATE_TMP_NAME);
		else
			snprintf(scratch_path, sizeof(scratch_path), "%s", SAVESTATE_TMP_NAME);
	}
	return scratch_path;
}

RETRO_API size_t retro_serialize_size(void)
{
	const char *path = Serialize_ScratchPath();
	off_t size;

	MemorySnapShot_Capture_Immediate(path, false);

	size = File_Length(path);
	return (size > 0) ? (size_t)size : 0;
}


RETRO_API bool retro_serialize(void *data, size_t size)
{
	const char *path = Serialize_ScratchPath();
	uint8_t *buffer;
	long file_size = 0;

	MemorySnapShot_Capture_Immediate(path, false);

	buffer = File_ReadAsIs(path, &file_size);
	if (!buffer)
	{
		Log_Printf(LOG_WARN, "libretro: failed to capture save state.\n");
		return false;
	}

	if ((size_t)file_size > size)
	{
		/* Frontend's buffer is smaller than the current state - it
		 * needs to call retro_serialize_size() again and resize. */
		free(buffer);
		return false;
	}

	memcpy(data, buffer, file_size);
	free(buffer);
	return true;
}

RETRO_API bool retro_unserialize(const void *data, size_t size)
{
	const char *path = Serialize_ScratchPath();

	if (!File_Save(path, (const uint8_t *)data, size, false))
	{
		Log_Printf(LOG_WARN, "libretro: failed to write scratch save state file.\n");
		return false;
	}

	MemorySnapShot_Restore(path, false);
	has_cpu_config_changed = true;

	return true;
}

RETRO_API void retro_cheat_reset(void)
{
}

RETRO_API void retro_cheat_set(unsigned index, bool enabled, const char *code)
{
}

RETRO_API bool retro_load_game(const struct retro_game_info *game)
{
	if (game && game->path)
	{
		const char *path = game->path;

		if (FileName_DoesExtensionMatch(path, ".m3u"))
		{
			DiskControl_NewGameM3U(path);
		}
		else if (FileName_DoesExtensionMatch(path, ".ide"))
		{
			Floppy_SetDiskFileNameNone(0);
			DiskControl_NewGame(NULL);
			HardDisk_InsertIde(path);
		}
		else if (FileName_DoesExtensionMatch(path, ".vhd"))
		{
			Floppy_SetDiskFileNameNone(0);
			DiskControl_NewGame(NULL);
			HardDisk_InsertAcsi(path);
		}
		else if (FileName_DoesExtensionMatch(path, ".gem"))
		{
			DiskControl_NewGame(NULL);
			HardDisk_SetGemdosDrive(path);
		}
		else
		{
#ifndef HAVE_CAPSIMAGE
			if (FileName_DoesExtensionMatch(path, ".ipf"))
			{
				Log_Printf(LOG_WARN, "IPF image '%s' requested, but this build "
				           "was compiled without CAPSImage support.\n",
				           path);
			}
#endif
			Floppy_SetDiskFileName(0, path, NULL);
			Floppy_InsertDiskIntoDrive(0);

			/* insert disk B also */
			if (ConfigureParams.DiskImage.szDiskFileName[1][0])
				Floppy_InsertDiskIntoDrive(1);

			DiskControl_NewGame(path);
		}
	}
	else
	{
		Floppy_SetDiskFileNameNone(0);
		DiskControl_NewGame(NULL);
	}

	Retro_SetInputDescriptors();

	return true;
}

RETRO_API bool retro_load_game_special(unsigned game_type, const struct retro_game_info *info, size_t num_info)
{
	return false;
}

RETRO_API void retro_unload_game(void)
{
	Floppy_EjectDiskFromDrive(0);

	DiskControl_UnInit();
}

RETRO_API unsigned retro_get_region(void)
{
	return RETRO_REGION_PAL;
}

RETRO_API void* retro_get_memory_data(unsigned id)
{
	// This interface seems to be for automatically creating save files,
	// but this core should save to specially named floppy files image instead.
	return NULL;
}

RETRO_API size_t retro_get_memory_size(unsigned id)
{
	return 0;
}


void Main_ApplyStartupOptions(void)
{
	Core_ApplyBootOptions();
}

void Main_RequestQuit(int exitval)
{
}

/**
 * Set exit value and enable quit flag
 */
void Main_SetQuitValue(int exitval)
{
	bQuitProgram = true;
	M68000_SetSpecial(SPCFLAG_BRK);
}


/**
 * Error exit wrapper
 */
void Main_ErrorExit(const char *msg1, const char *msg2, int errval)
{
	if (msg1)
	{
		if (msg2)
			Log_Printf(LOG_ERROR, "%s - %s\n", msg1, msg2);
		else
			Log_Printf(LOG_ERROR, "%s\n", msg1);
	}

	bQuitProgram = true;
	M68000_SetSpecial(SPCFLAG_BRK);
}


bool DlgAlert_Query(const char *text)
{
	Log_Printf(LOG_DEBUG, "DlgAlert_Query: %s\n", text);
	return false;
}

bool DlgAlert_Notice(const char *text)
{
	Retro_LogFrontend(text, RETRO_LOG_INFO);
	return false;
}

void Dialog_HaltDlg(void)
{
	Retro_LogFrontend("Detected double bus/address error => CPU halted!",
	                  RETRO_LOG_INFO);
}

int Dialog_MainDlg(bool *bReset, bool *bLoadedSnapshot)
{
	*bReset = false;
	*bLoadedSnapshot = false;
	return 0;
}

char* DlgFloppy_ShortCutSel(const char *path_and_name, char **zip_path)
{
	return NULL;
}
