/*
 * Hatari - NCR 5380 SCSI controller emulation
 *
 * This file is distributed under the GNU General Public License, version 2
 * or at your option any later version. Read the file gpl.txt for details.
 */

#ifndef NCR5380_H
#define NCR5380_H

extern int nScsiPartitions;
extern bool bScsiEmuOn;

bool Ncr5380_Init(void);
void Ncr5380_UnInit(void);
void Ncr5380_Reset(void);
void Ncr5380_WriteByte(int addr, uint8_t byte);
uint8_t Ncr5380_ReadByte(int addr);
void Ncr5380_DmaTransfer_Falcon(void);
void Ncr5380_IoMemTT_WriteByte(void);
void Ncr5380_IoMemTT_ReadByte(void);
uint8_t Ncr5380_Get_Line_IRQ_MFP ( void );

void	SCSI_DMA_ByteCount_WriteByte(void);
void	SCSI_DMA_Status_ReadWord(void);
void	SCSI_DMA_Ctrl_WriteWord(void);
uint8_t	SCSI_DMA_Get_Line_IRQ_MFP ( void );

#endif
