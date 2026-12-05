#include "atr_create.h"

#include <string.h>
#include <ff.h>

/* ATR container: 16-byte header, then data.  On a 256-byte-sector image the
 * first three sectors are 128 bytes, as on the original disks. */
#define ATR_HEADER_SIZE		16
#define ATR_BOOT_SECTORS	3
#define ATR_BOOT_SECTOR_SIZE	128

#define ATR_VTOC_SECTOR		360
#define ATR_DIR_FIRST		361
#define ATR_DIR_COUNT		8

#define ATR_SPARTA_ROOT_MAP	4
#define ATR_SPARTA_BITMAP	5
#define ATR_SPARTA_ROOT_DATA	6
#define ATR_SPARTA_USED_SECTORS	7

static void Set16 (u8 *p, unsigned nValue)
{
	p[0] = (u8) (nValue & 0xff);
	p[1] = (u8) ((nValue >> 8) & 0xff);
}

static void SetFreeBit (u8 *pBitmap, unsigned nSector, boolean bFree)
{
	unsigned nByte = nSector / 8;
	u8 nMask = (u8) (0x80 >> (nSector % 8));

	if (bFree)
	{
		pBitmap[nByte] |= nMask;
	}
	else
	{
		pBitmap[nByte] &= (u8) ~nMask;
	}
}

static boolean WriteAt (FIL &File, FSIZE_t nOffset, const void *pData,
			UINT nLength)
{
	if (f_lseek (&File, nOffset) != FR_OK)
	{
		return FALSE;
	}

	UINT nWritten = 0;
	return f_write (&File, pData, nLength, &nWritten) == FR_OK
	       && nWritten == nLength;
}

static FSIZE_t SectorOffset (unsigned nSector)
{
	if (nSector <= ATR_BOOT_SECTORS)
	{
		return ATR_HEADER_SIZE + (nSector - 1) * ATR_BOOT_SECTOR_SIZE;
	}

	return ATR_HEADER_SIZE
	       + ATR_BOOT_SECTORS * ATR_BOOT_SECTOR_SIZE
	       + (nSector - ATR_BOOT_SECTORS - 1) * 256;
}

static boolean WriteSector (FIL &File, unsigned nSector, const u8 *pSector)
{
	unsigned nLength = nSector <= ATR_BOOT_SECTORS
			 ? ATR_BOOT_SECTOR_SIZE : 256;
	return WriteAt (File, SectorOffset (nSector), pSector, nLength);
}

static boolean WriteEmptyData (FIL &File, unsigned nSectors)
{
	u8 Zero[256];
	memset (Zero, 0, sizeof Zero);

	for (unsigned nSector = 1; nSector <= nSectors; nSector++)
	{
		if (!WriteSector (File, nSector, Zero))
		{
			return FALSE;
		}
	}

	return TRUE;
}

static boolean CreateAtr (const char *pPath, unsigned nSectors,
			  TAtrCreateFormat Format)
{
	FIL File;
	if (f_open (&File, pPath, FA_WRITE | FA_CREATE_NEW) != FR_OK)
	{
		return FALSE;
	}

	unsigned nDataSize = ATR_BOOT_SECTORS * ATR_BOOT_SECTOR_SIZE
			   + (nSectors - ATR_BOOT_SECTORS) * 256;

	u8 Header[ATR_HEADER_SIZE];
	memset (Header, 0, sizeof Header);
	Header[0] = 0x96;
	Header[1] = 0x02;
	Set16 (Header + 2, nDataSize / 16);
	Header[4] = 0x00;
	Header[5] = 0x01;	/* 256-byte sectors */

	boolean bOK = WriteAt (File, 0, Header, sizeof Header)
		   && WriteEmptyData (File, nSectors);

	if (bOK && Format == AtrCreateMyDos)
	{
		u8 Vtoc[256];
		memset (Vtoc, 0, sizeof Vtoc);

		unsigned nFree = nSectors - 13;
		Vtoc[0] = 3;		/* MyDOS VTOC type */
		Set16 (Vtoc + 1, nFree);
		Set16 (Vtoc + 3, nFree);

		u8 Bitmap[180];
		memset (Bitmap, 0, sizeof Bitmap);
		for (unsigned nSector = 0; nSector < nSectors; nSector++)
		{
			boolean bUsed = nSector == 0
				     || nSector <= 3
				     || (nSector >= ATR_VTOC_SECTOR
					 && nSector < ATR_DIR_FIRST + ATR_DIR_COUNT);
			SetFreeBit (Bitmap, nSector, !bUsed);
		}
		memcpy (Vtoc + 10, Bitmap, (nSectors + 7) / 8);

		bOK = WriteSector (File, ATR_VTOC_SECTOR, Vtoc);
	}
	else if (bOK && Format == AtrCreateSparta)
	{
		u8 Boot[256];
		memset (Boot, 0, sizeof Boot);

		unsigned nFree = nSectors - ATR_SPARTA_USED_SECTORS;
		Boot[7] = 0x80;
		Set16 (Boot + 9, ATR_SPARTA_ROOT_MAP);
		Set16 (Boot + 11, nSectors);
		Set16 (Boot + 13, nFree);
		Boot[15] = 1;
		Set16 (Boot + 16, ATR_SPARTA_BITMAP);
		Set16 (Boot + 18, ATR_SPARTA_ROOT_DATA + 1);
		Set16 (Boot + 20, ATR_SPARTA_ROOT_DATA);
		memcpy (Boot + 22, "BLANK   ", 8);
		Boot[30] = (u8) (nSectors == 720 ? 40 : (40 | 0x80));
		Boot[31] = 0;		/* 256-byte sectors */
		Boot[32] = 0x11;	/* SpartaDOS 1.x format */

		u8 RootMap[256];
		memset (RootMap, 0, sizeof RootMap);
		Set16 (RootMap + 4, ATR_SPARTA_ROOT_DATA);

		u8 Bitmap[256];
		memset (Bitmap, 0, sizeof Bitmap);
		for (unsigned nSector = 0; nSector < nSectors; nSector++)
		{
			SetFreeBit (Bitmap, nSector,
				    nSector > ATR_SPARTA_ROOT_DATA);
		}

		u8 RootData[256];
		memset (RootData, 0, sizeof RootData);
		/* First block of a SpartaDOS directory describes the directory. */
		Set16 (RootData + 1, 0);	/* parent map: root */
		RootData[3] = 23;		/* directory length in bytes */
		memcpy (RootData + 6, "MAIN    ", 8);

		bOK = WriteSector (File, 1, Boot)
		   && WriteSector (File, ATR_SPARTA_ROOT_MAP, RootMap)
		   && WriteSector (File, ATR_SPARTA_BITMAP, Bitmap)
		   && WriteSector (File, ATR_SPARTA_ROOT_DATA, RootData);
	}

	if (f_close (&File) != FR_OK)
	{
		bOK = FALSE;
	}

	if (!bOK)
	{
		f_unlink (pPath);
	}

	return bOK;
}

boolean AtrCreateCassette (const char *pPath)
{
	FIL File;
	if (f_open (&File, pPath, FA_WRITE | FA_CREATE_NEW) != FR_OK)
	{
		return FALSE;
	}

	u8 Header[16];
	memset (Header, 0, sizeof Header);
	memcpy (Header, "FUJI", 4);
	memcpy (Header + 8, "baud", 4);
	Set16 (Header + 14, 600);

	UINT nWritten = 0;
	boolean bOK = f_write (&File, Header, sizeof Header, &nWritten) == FR_OK
		   && nWritten == sizeof Header;

	if (f_close (&File) != FR_OK)
	{
		bOK = FALSE;
	}

	if (!bOK)
	{
		f_unlink (pPath);
	}

	return bOK;
}

boolean AtrCreateDisk (const char *pPath, unsigned nSizeKB,
		       TAtrCreateFormat Format)
{
	if (nSizeKB != 180 && nSizeKB != 360)
	{
		return FALSE;
	}

	unsigned nSectors = nSizeKB == 180 ? 720 : 1440;
	return CreateAtr (pPath, nSectors, Format);
}
