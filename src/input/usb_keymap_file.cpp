/*
 * usb_keymap_file.cpp -- one bounded text buffer for usbkeys.cfg.
 */

#include "usb_keymap_file.h"

#include "storage/storage.h"
#include "port/vfs.h"

#include <circle/logger.h>

#include <stdio.h>
#include <string.h>

static const char FromKeymapFile[] = "usbkeys";

static char s_Text[USB_KEYMAP_MAX_FILE + 1];

char *CUSBKeyMapFile::Text (void)
{
	return s_Text;
}

unsigned CUSBKeyMapFile::Load (const char *pPath,
			       TUsbKeyMapFileInfo *pInfo)
{
	if (pInfo != 0)
	{
		pInfo->bExists = FALSE;
		pInfo->bTooLarge = FALSE;
		pInfo->bHasNul = FALSE;
		pInfo->bReadError = FALSE;
	}

	s_Text[0] = '\0';

	if (pPath == 0)
	{
		return 0;
	}

	FILE *pFile = ATARI_VFS_Open (pPath, "rb");
	if (pFile == 0)
	{
		return 0;
	}

	if (pInfo != 0)
	{
		pInfo->bExists = TRUE;
	}

	long nSize = ATARI_VFS_Size (pFile);
	if (nSize > (long) USB_KEYMAP_MAX_FILE && pInfo != 0)
	{
		pInfo->bTooLarge = TRUE;
	}

	size_t nRead = ATARI_VFS_Read (s_Text, 1, USB_KEYMAP_MAX_FILE, pFile);
	int nError = ATARI_VFS_Error (pFile);
	ATARI_VFS_Close (pFile);

	s_Text[nRead] = '\0';

	if (pInfo != 0)
	{
		pInfo->bHasNul = memchr (s_Text, '\0', nRead) != 0;
		pInfo->bReadError = nError != 0;
	}

	return (unsigned) nRead;
}

boolean CUSBKeyMapFile::Save (const char *pPath, unsigned nLength)
{
	if (pPath == 0 || nLength > USB_KEYMAP_MAX_FILE)
	{
		return FALSE;
	}

	char Staged[ATARI_VFS_PATH_MAX];
	char Backup[ATARI_VFS_PATH_MAX];

	int nStaged = snprintf (Staged, sizeof Staged, "%s.new", pPath);
	int nBackup = snprintf (Backup, sizeof Backup, "%s.bak", pPath);
	if (nStaged < 0 || nBackup < 0
	    || nStaged >= (int) sizeof Staged
	    || nBackup >= (int) sizeof Backup)
	{
		return FALSE;
	}

	FILE *pFile = ATARI_VFS_Open (Staged, "wb");
	if (pFile == 0)
	{
		return FALSE;
	}

	boolean bWritten = nLength == 0
			   || ATARI_VFS_Write (s_Text, 1, nLength, pFile) == nLength;
	int nClose = ATARI_VFS_Close (pFile);
	if (!bWritten || nClose != 0)
	{
		CAtariStorage::Remove (Staged);
		return FALSE;
	}

	boolean bHadOld = CAtariStorage::FileExists (pPath);
	if (bHadOld)
	{
		/* FatFs cannot rename over an existing destination. */
		CAtariStorage::Remove (Backup);
		if (!CAtariStorage::Rename (pPath, Backup))
		{
			CAtariStorage::Remove (Staged);
			return FALSE;
		}
	}

	if (!CAtariStorage::Rename (Staged, pPath))
	{
		if (bHadOld)
		{
			CAtariStorage::Rename (Backup, pPath);
		}
		CAtariStorage::Remove (Staged);
		return FALSE;
	}

	if (bHadOld)
	{
		CAtariStorage::Remove (Backup);
	}

	CLogger::Get ()->Write (FromKeymapFile, LogWarning,
				"%s: saved %u bytes", pPath, nLength);
	return TRUE;
}
