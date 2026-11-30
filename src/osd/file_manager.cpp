/*
 * file_manager.cpp -- two-panel FAT file manager.
 *
 * The first implementation covers the two host file sources.  ATR virtual
 * directories are represented in the UI but are not opened yet; the ATR
 * backends are a separate next step, as recorded in docs/file-manager-design.md.
 */
#include "file_manager.h"
#include "version.h"

#include <circle/timer.h>
#include <ff.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_MANAGER_MARGIN	20
#define FILE_MANAGER_MAX_ENTRIES	4096
#define FILE_MANAGER_COPY_CHUNK	16384
#define FILE_MANAGER_REPEAT_DELAY_MS	220
#define FILE_MANAGER_REPEAT_INTERVAL_MS	60

static char ToLower (char c)
{
	return (c >= 'A' && c <= 'Z') ? (char) (c - 'A' + 'a') : c;
}

static int CompareText (const char *pA, const char *pB)
{
	while (*pA != '\0' && *pB != '\0')
	{
		char a = ToLower (*pA);
		char b = ToLower (*pB);

		if (a != b)
		{
			return (unsigned char) a - (unsigned char) b;
		}

		pA++;
		pB++;
	}

	return (unsigned char) *pA - (unsigned char) *pB;
}

static const char *Extension (const char *pName)
{
	const char *pDot = 0;

	for (const char *p = pName; *p != '\0'; p++)
	{
		if (*p == '.')
		{
			pDot = p;
		}
	}

	return pDot != 0 ? pDot + 1 : "";
}

static void CopyString (char *pDest, unsigned nSize, const char *pSource)
{
	if (nSize == 0)
	{
		return;
	}

	unsigned i = 0;
	for (; pSource[i] != '\0' && i + 1 < nSize; i++)
	{
		pDest[i] = pSource[i];
	}

	pDest[i] = '\0';
}

CFileManager::CFileManager (void)
:	m_pVideo (0),
	m_pStorage (0),
	m_bOpen (FALSE),
	m_ThemeLight (ATARI_COLOR_WHITE),
	m_ThemeDark (ATARI_COLOR_DARK),
	m_nX (0),
	m_nY (0),
	m_nWidth (0),
	m_nHeight (0),
	m_bConfirm (FALSE),
	m_bConfirmMove (FALSE),
	m_bOperation (FALSE),
	m_bOperationMove (FALSE),
	m_bOperationCancel (FALSE),
	m_nOperationSize (0),
	m_nOperationDone (0),
	m_pOperationBuffer (0),
	m_bBusy (FALSE),
	m_nBusyDone (0),
	m_nRepeatKey (ATARI_KEY_NONE),
	m_nRepeatAtTicks (0),
	m_nActive (0),
	m_nMessageFrames (0),
	m_nLineHeight (16),
	m_nRowPitch (20),
	m_nHeaderHeight (32),
	m_nFooterHeight (28),
	m_nTop (0)
{
	m_Message[0] = '\0';
	m_ConfirmSource[0] = '\0';
	m_ConfirmDestination[0] = '\0';
	m_ConfirmName[0] = '\0';
	m_OperationName[0] = '\0';
	m_OperationSourcePath[0] = '\0';
	m_OperationDestinationPath[0] = '\0';
	m_BusyName[0] = '\0';
	memset (m_Panels, 0, sizeof m_Panels);

	for (unsigned i = 0; i < 2; i++)
	{
		m_Panels[i].nSource = i == 0 ? 0 : 1;
	}
}

CFileManager::~CFileManager (void)
{
	Close ();
}

void CFileManager::Initialize (CAtariVideoOut *pVideo,
				CAtariStorage *pStorage)
{
	m_pVideo = pVideo;
	m_pStorage = pStorage;

	if (m_nWidth == 0 && m_pVideo != 0)
	{
		m_nX = 0;
		m_nY = 0;
		m_nWidth = m_pVideo->GetWidth ();
		m_nHeight = m_pVideo->GetHeight ();
	}

	if (m_pVideo != 0)
	{
		m_nLineHeight = m_pVideo->GetTextHeight ();
		m_nRowPitch = m_nLineHeight + 4;
		m_nHeaderHeight = m_nLineHeight + 12;
		m_nFooterHeight = m_nLineHeight * 2 + 10;
	}
}

void CFileManager::SetBounds (unsigned nX, unsigned nY, unsigned nWidth,
			      unsigned nHeight)
{
	m_nX = nX;
	m_nY = nY;
	m_nWidth = nWidth;
	m_nHeight = nHeight;
}

void CFileManager::SetTheme (TAtariColor Light, TAtariColor Dark)
{
	m_ThemeLight = Light;
	m_ThemeDark = Dark;
}

void CFileManager::Open (void)
{
	if (m_bOpen)
	{
		return;
	}

	m_bOpen = TRUE;
	m_nActive = 0;
	m_nMessageFrames = 0;
	m_nRepeatKey = ATARI_KEY_NONE;

	for (unsigned i = 0; i < 2; i++)
	{
		TPanel &Panel = m_Panels[i];
		CopyString (Panel.Root, sizeof Panel.Root,
			    i == 0 ? STORAGE_SD_USER_DIR : STORAGE_VOLUME_USER);
		CopyString (Panel.Directory, sizeof Panel.Directory, Panel.Root);
		Panel.nCursor = 0;
		Panel.nTop = 0;
		Panel.bActive = i == 0;
		LoadPanel (Panel);
		Panel.nCursor = Panel.nCount > 1 ? 1 : 0;
	}
}

void CFileManager::Close (void)
{
	if (m_bOperation)
	{
		FinishFileOperation (FALSE);
	}
	m_bConfirm = FALSE;
	m_nRepeatKey = ATARI_KEY_NONE;

	for (unsigned i = 0; i < 2; i++)
	{
		delete m_Panels[i].pAtr;
		m_Panels[i].pAtr = 0;
		FreePanel (m_Panels[i]);
	}

	m_bOpen = FALSE;
}

void CFileManager::FreePanel (TPanel &Panel)
{
	if (Panel.pEntries != 0)
	{
		for (unsigned i = 0; i < Panel.nCount; i++)
		{
			delete[] Panel.pEntries[i].pName;
		}

		delete[] Panel.pEntries;
	}

	Panel.pEntries = 0;
	Panel.nCount = 0;
	Panel.nCapacity = 0;
	Panel.nCursor = 0;
	Panel.nTop = 0;
}

void CFileManager::SetSource (unsigned nPanel)
{
	if (nPanel >= 2)
	{
		return;
	}

	TPanel &Panel = m_Panels[nPanel];
	Panel.nSource = Panel.nSource == 0 ? 1 : 0;
	delete Panel.pAtr;
	Panel.pAtr = 0;
	Panel.AtrPath[0] = '\0';
	Panel.AtrDirectory[0] = '\0';
	CopyString (Panel.Root, sizeof Panel.Root,
		    Panel.nSource == 0 ? STORAGE_SD_USER_DIR : STORAGE_VOLUME_USER);
	CopyString (Panel.Directory, sizeof Panel.Directory, Panel.Root);
	FreePanel (Panel);
	LoadPanel (Panel);
	Panel.nCursor = 0;
	Panel.nTop = 0;
}

int CFileManager::CompareEntries (const void *pA, const void *pB)
{
	const TEntry *pLeft = (const TEntry *) pA;
	const TEntry *pRight = (const TEntry *) pB;

	if (strcmp (pLeft->pName, "..") == 0) return -1;
	if (strcmp (pRight->pName, "..") == 0) return 1;

	boolean bLeftDir = pLeft->Kind == FileKindDirectory;
	boolean bRightDir = pRight->Kind == FileKindDirectory;
	if (bLeftDir != bRightDir)
	{
		return bLeftDir ? -1 : 1;
	}

	const char *pLeftExt = Extension (pLeft->pName);
	const char *pRightExt = Extension (pRight->pName);

	/* Files without an extension come before files with one. */
	if (*pLeftExt == '\0' && *pRightExt != '\0') return -1;
	if (*pLeftExt != '\0' && *pRightExt == '\0') return 1;

	int nExt = CompareText (pLeftExt, pRightExt);
	if (nExt != 0)
	{
		return nExt;
	}

	return CompareText (pLeft->pName, pRight->pName);
}

void CFileManager::SortPanel (TPanel &Panel)
{
	if (Panel.nCount > 1)
	{
		qsort (Panel.pEntries, Panel.nCount, sizeof (TEntry),
		       CompareEntries);
	}
}

void CFileManager::LoadPanel (TPanel &Panel)
{
	FreePanel (Panel);

	if (Panel.pAtr != 0)
	{
		/* ATR listing. */
		unsigned Indices[ATR_MAX_ENTRIES];
		unsigned nCount = 0;
		Panel.pAtr->List (Panel.AtrDirectory, Indices,
				  ATR_MAX_ENTRIES, &nCount);
		Panel.nCapacity = nCount + 1;
		Panel.pEntries = new TEntry[Panel.nCapacity];
		if (Panel.pEntries == 0)
		{
			Panel.nCapacity = 0;
			return;
		}
		memset (Panel.pEntries, 0, sizeof (TEntry) * Panel.nCapacity);

		Panel.pEntries[0].pName = new char[3];
		CopyString (Panel.pEntries[0].pName, 3, "..");
		Panel.pEntries[0].Kind = FileKindDirectory;
		if (Panel.AtrDirectory[0] == '\0')
		{
			CopyString (Panel.pEntries[0].Path,
				    sizeof Panel.pEntries[0].Path,
				    Panel.Directory);
		}
		else
		{
			char Parent[ATR_PATH_MAX];
			CopyString (Parent, sizeof Parent, Panel.AtrDirectory);
			char *pSlash = strrchr (Parent, '/');
			if (pSlash != 0)
			{
				*pSlash = '\0';
			}
			else
			{
				Parent[0] = '\0';
			}
			CopyString (Panel.pEntries[0].Path,
				    sizeof Panel.pEntries[0].Path, Parent);
		}
		Panel.nCount = 1;

		for (unsigned i = 0; i < nCount && i < ATR_MAX_ENTRIES; i++)
		{
			const TAtrFileEntry *pEntry = Panel.pAtr->GetEntry (Indices[i]);
			if (pEntry == 0 || Panel.nCount >= Panel.nCapacity)
			{
				continue;
			}

			TEntry &Entry = Panel.pEntries[Panel.nCount];
			unsigned nName = strlen (pEntry->Name);
			Entry.pName = new char[nName + 1];
			if (Entry.pName == 0)
			{
				continue;
			}
			CopyString (Entry.pName, nName + 1, pEntry->Name);
			Entry.Kind = pEntry->bDirectory ? FileKindDirectory
							: FileKindFile;
			Entry.Size = pEntry->Size;
			CopyString (Entry.Path, sizeof Entry.Path, pEntry->Path);
			Panel.nCount++;
		}

		SortPanel (Panel);
		if (Panel.nCursor >= Panel.nCount)
		{
			Panel.nCursor = Panel.nCount > 0 ? Panel.nCount - 1 : 0;
		}
		return;
	}

	if (m_pStorage == 0)
	{
		return;
	}

	char Volume[STORAGE_VOLUME_MAX];
	char Directory[STORAGE_PATH_MAX];
	CAtariStorage::SplitPath (Panel.Directory, Volume, sizeof Volume,
				  Directory, sizeof Directory);

	unsigned nNames = m_pStorage->ListWithDirectories (Volume, Directory, "");

	Panel.nCapacity = nNames + 1;
	Panel.pEntries = new TEntry[Panel.nCapacity];
	if (Panel.pEntries == 0)
	{
		Panel.nCapacity = 0;
		return;
	}

	memset (Panel.pEntries, 0, sizeof (TEntry) * Panel.nCapacity);

	/* Synthetic parent item. */
	Panel.pEntries[0].pName = new char[3];
	if (Panel.pEntries[0].pName != 0)
	{
		CopyString (Panel.pEntries[0].pName, 3, "..");
	}
	Panel.pEntries[0].Kind = FileKindDirectory;
	CopyString (Panel.pEntries[0].Path,
		    sizeof Panel.pEntries[0].Path, Panel.Directory);
	if (strcmp (Panel.Directory, Panel.Root) != 0)
	{
		char Parent[STORAGE_PATH_MAX];
		CopyString (Parent, sizeof Parent, Panel.Directory);
		if (CAtariStorage::TruncateToParent (Parent) != FALSE)
		{
			CopyString (Panel.pEntries[0].Path,
				    sizeof Panel.pEntries[0].Path, Parent);
		}
	}
	Panel.nCount = 1;

	for (unsigned i = 0; i < nNames; i++)
	{
		const char *pEntry = m_pStorage->GetEntry (i);
		if (pEntry == 0 || pEntry[0] == '\0')
		{
			continue;
		}

		boolean bDir = pEntry[0] == '/';
		const char *pName = bDir ? pEntry + 1 : pEntry;

		if (strcmp (pName, ".") == 0 || strcmp (pName, "..") == 0)
		{
			continue;
		}

		if (Panel.nCount >= Panel.nCapacity)
		{
			break;
		}

		TEntry &Entry = Panel.pEntries[Panel.nCount];
		unsigned nName = strlen (pName);
		Entry.pName = new char[nName + 1];
		if (Entry.pName == 0)
		{
			continue;
		}
		CopyString (Entry.pName, nName + 1, pName);
		Entry.Kind = bDir ? FileKindDirectory : FileKindFile;

		char Child[STORAGE_PATH_MAX];
		CAtariStorage::MakePath (Child, sizeof Child, Panel.Directory, pName);
		CopyString (Entry.Path, sizeof Entry.Path, Child);

		if (bDir)
		{
			Entry.Size = 0;
		}
		else
		{
			Entry.Size = m_pStorage->GetEntrySize (i);

			const char *pExt = Extension (pName);
			if (CompareText (pExt, "ATR") == 0)
			{
				Entry.Kind = FileKindAtr;
			}
		}

		Panel.nCount++;
	}

	SortPanel (Panel);

	if (Panel.nCursor >= Panel.nCount)
	{
		Panel.nCursor = Panel.nCount > 0 ? Panel.nCount - 1 : 0;
	}
}

unsigned CFileManager::VisibleRows (void) const
{
	if (m_pVideo == 0)
	{
		return 0;
	}

	unsigned nTop = m_nHeaderHeight + 8 + m_nHeaderHeight;
	unsigned nBottom = m_nHeight - m_nFooterHeight - 8;

	return nBottom > nTop ? (nBottom - nTop) / m_nRowPitch : 0;
}

unsigned CFileManager::PanelWidth (void) const
{
	return (m_nWidth - FILE_MANAGER_MARGIN * 3) / 2;
}

unsigned CFileManager::PanelX (unsigned nPanel) const
{
	return m_nX + FILE_MANAGER_MARGIN
	       + nPanel * (PanelWidth () + FILE_MANAGER_MARGIN);
}

void CFileManager::MoveCursor (int nDelta)
{
	TPanel &Panel = m_Panels[m_nActive];
	if (Panel.nCount == 0)
	{
		return;
	}

	int nNext = (int) Panel.nCursor + nDelta;
	if (nNext < 0) nNext = 0;
	if (nNext >= (int) Panel.nCount) nNext = (int) Panel.nCount - 1;
	Panel.nCursor = (unsigned) nNext;

	unsigned nRows = VisibleRows ();
	if (Panel.nCursor < Panel.nTop)
	{
		Panel.nTop = Panel.nCursor;
	}
	else if (nRows > 0 && Panel.nCursor >= Panel.nTop + nRows)
	{
		Panel.nTop = Panel.nCursor - nRows + 1;
	}
}

void CFileManager::Page (int nDelta)
{
	TPanel &Panel = m_Panels[m_nActive];
	unsigned nRows = VisibleRows ();
	if (nRows == 0)
	{
		return;
	}

	int nNext = (int) Panel.nCursor + nDelta * (int) nRows;
	if (nNext < 0) nNext = 0;
	if (nNext >= (int) Panel.nCount) nNext = (int) Panel.nCount - 1;
	Panel.nCursor = (unsigned) nNext;
	Panel.nTop = Panel.nCursor >= nRows ? Panel.nCursor - nRows + 1 : 0;
}

void CFileManager::ToggleSelection (void)
{
	TPanel &Panel = m_Panels[m_nActive];
	if (Panel.nCursor >= Panel.nCount)
	{
		return;
	}

	TEntry &Entry = Panel.pEntries[Panel.nCursor];
	if (strcmp (Entry.pName, "..") == 0)
	{
		return;
	}

	Entry.bSelected = Entry.bSelected ? FALSE : TRUE;

	if (Panel.nCursor + 1 < Panel.nCount)
	{
		MoveCursor (1);
	}
}

void CFileManager::InvertSelection (void)
{
	TPanel &Panel = m_Panels[m_nActive];
	for (unsigned i = 1; i < Panel.nCount; i++)
	{
		if (strcmp (Panel.pEntries[i].pName, "..") == 0)
		{
			continue;
		}
		Panel.pEntries[i].bSelected =
			Panel.pEntries[i].bSelected ? FALSE : TRUE;
	}
}

void CFileManager::FormatTitle (const TPanel &Panel, char *pText,
				unsigned nSize) const
{
	const char *pVolume = Panel.nSource == 0 ? "SD:" : "USB:";
	unsigned nPanel = (unsigned) (&Panel - m_Panels) + 1;

	if (Panel.pAtr != 0)
	{
		if (Panel.AtrDirectory[0] == '\0')
		{
			snprintf (pText, nSize, "%u: %s/.../%s", nPanel, pVolume,
				  BaseName (Panel.AtrPath));
		}
		else
		{
			snprintf (pText, nSize, "%u: %s/.../%s/%s", nPanel, pVolume,
				  BaseName (Panel.AtrPath),
				  BaseName (Panel.AtrDirectory));
		}
		return;
	}

	if (strcmp (Panel.Directory, Panel.Root) == 0)
	{
		snprintf (pText, nSize, "%u: %s", nPanel, Panel.Root);
	}
	else
	{
		snprintf (pText, nSize, "%u: %s/.../%s", nPanel, pVolume,
			  BaseName (Panel.Directory));
	}
}

void CFileManager::EnterSelected (void)
{
	TPanel &Panel = m_Panels[m_nActive];
	if (Panel.nCursor >= Panel.nCount)
	{
		return;
	}

	TEntry &Entry = Panel.pEntries[Panel.nCursor];

	if (Panel.pAtr != 0)
	{
		if (strcmp (Entry.pName, "..") == 0)
		{
			if (Panel.AtrDirectory[0] == '\0')
			{
				delete Panel.pAtr;
				Panel.pAtr = 0;
				Panel.AtrPath[0] = '\0';
				LoadPanel (Panel);
				Panel.nCursor = 1 < Panel.nCount ? 1 : 0;
				Panel.nTop = 0;
				return;
			}

			char Parent[ATR_PATH_MAX];
			CopyString (Parent, sizeof Parent, Panel.AtrDirectory);
			char *pSlash = strrchr (Parent, '/');
			if (pSlash != 0)
			{
				*pSlash = '\0';
			}
			else
			{
				Parent[0] = '\0';
			}
			CopyString (Panel.AtrDirectory,
				    sizeof Panel.AtrDirectory, Parent);
			LoadPanel (Panel);
			Panel.nCursor = 1 < Panel.nCount ? 1 : 0;
			Panel.nTop = 0;
			return;
		}

		if (Entry.Kind == FileKindDirectory)
		{
			CopyString (Panel.AtrDirectory,
				    sizeof Panel.AtrDirectory, Entry.Path);
			LoadPanel (Panel);
			Panel.nCursor = 1 < Panel.nCount ? 1 : 0;
			Panel.nTop = 0;
		}
		return;
	}

	if (Entry.Kind == FileKindDirectory)
	{
		if (strcmp (Entry.pName, "..") == 0)
		{
			if (strcmp (Panel.Directory, Panel.Root) == 0)
			{
				return;
			}
		}

		CopyString (Panel.Directory, sizeof Panel.Directory, Entry.Path);
		LoadPanel (Panel);
		Panel.nCursor = 1 < Panel.nCount ? 1 : 0;
		Panel.nTop = 0;
		return;
	}

	if (Entry.Kind == FileKindAtr)
	{
		CAtrDisk *pAtr = new CAtrDisk;
		if (pAtr == 0)
		{
			return;
		}

		if (!pAtr->Open (Entry.Path))
		{
			delete pAtr;
			snprintf (m_Message, sizeof m_Message,
				  "Cannot open %s", Entry.pName);
			m_nMessageFrames = 100;
			return;
		}

		Panel.pAtr = pAtr;
		CopyString (Panel.AtrPath, sizeof Panel.AtrPath, Entry.Path);
		Panel.AtrDirectory[0] = '\0';
		LoadPanel (Panel);
		Panel.nCursor = 1 < Panel.nCount ? 1 : 0;
		Panel.nTop = 0;
	}
}

void CFileManager::MakeChildPath (char *pPath, unsigned nSize,
				  const char *pDir, const char *pName)
{
	CAtariStorage::MakePath (pPath, nSize, pDir, pName);
}

const char *CFileManager::BaseName (const char *pPath)
{
	const char *pBase = pPath;
	for (const char *p = pPath; *p != '\0'; p++)
	{
		if (*p == '/' || *p == ':') pBase = p + 1;
	}
	return pBase;
}

boolean CFileManager::CopyFile (const char *pSource, const char *pDestination)
{
	FIL Source;
	if (f_open (&Source, pSource, FA_READ) != FR_OK)
	{
		return FALSE;
	}

	FIL Destination;
	if (f_open (&Destination, pDestination,
		    FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
	{
		f_close (&Source);
		return FALSE;
	}

	boolean bOK = TRUE;
	u8 *pBuffer = new u8[FILE_MANAGER_COPY_CHUNK];
	if (pBuffer == 0)
	{
		bOK = FALSE;
	}

	while (bOK)
	{
		UINT nRead = 0;
		if (f_read (&Source, pBuffer, FILE_MANAGER_COPY_CHUNK, &nRead) != FR_OK
		    || nRead == 0)
		{
			break;
		}

		UINT nWritten = 0;
		if (f_write (&Destination, pBuffer, nRead, &nWritten) != FR_OK
		    || nWritten != nRead)
		{
			bOK = FALSE;
			break;
		}
	}

	delete[] pBuffer;

	if (f_close (&Destination) != FR_OK)
	{
		bOK = FALSE;
	}

	f_close (&Source);

	if (!bOK)
	{
		f_unlink (pDestination);
	}

	return bOK;
}

boolean CFileManager::CopyDirectory (const char *pSource,
				     const char *pDestination)
{
	FILINFO Existing;
	if (f_mkdir (pDestination) != FR_OK
	    && f_stat (pDestination, &Existing) != FR_OK)
	{
		return FALSE;
	}

	DIR Directory;
	if (f_opendir (&Directory, pSource) != FR_OK)
	{
		return FALSE;
	}

	boolean bOK = TRUE;
	FILINFO Info;

	while (bOK && f_readdir (&Directory, &Info) == FR_OK
	       && Info.fname[0] != '\0')
	{
		if (strcmp (Info.fname, ".") == 0 || strcmp (Info.fname, "..") == 0)
		{
			continue;
		}

		char Source[STORAGE_PATH_MAX];
		char Destination[STORAGE_PATH_MAX];
		MakeChildPath (Source, sizeof Source, pSource, Info.fname);
		MakeChildPath (Destination, sizeof Destination, pDestination,
			       Info.fname);

		if (Info.fattrib & AM_DIR)
		{
			bOK = CopyDirectory (Source, Destination);
		}
		else
		{
			bOK = CopyFile (Source, Destination);
			BusyStep ();
		}
	}

	f_closedir (&Directory);
	return bOK;
}

boolean CFileManager::DeletePath (const char *pPath)
{
	FILINFO Info;
	if (f_stat (pPath, &Info) != FR_OK)
	{
		return FALSE;
	}

	if ((Info.fattrib & AM_DIR) != 0)
	{
		DIR Directory;
		if (f_opendir (&Directory, pPath) != FR_OK)
		{
			return FALSE;
		}

		FILINFO Child;
		boolean bOK = TRUE;
		while (bOK && f_readdir (&Directory, &Child) == FR_OK
		       && Child.fname[0] != '\0')
		{
			if (strcmp (Child.fname, ".") == 0
			    || strcmp (Child.fname, "..") == 0)
			{
				continue;
			}

			char ChildPath[STORAGE_PATH_MAX];
			MakeChildPath (ChildPath, sizeof ChildPath, pPath,
				       Child.fname);
			bOK = DeletePath (ChildPath);
		}

		f_closedir (&Directory);
		if (!bOK)
		{
			return FALSE;
		}
	}

	boolean bRemoved = f_unlink (pPath) == FR_OK;
	if (bRemoved)
	{
		BusyStep ();
	}
	return bRemoved;
}

void CFileManager::BeginBusy (const char *pText)
{
	m_bBusy = TRUE;
	m_nBusyDone = 0;
	CopyString (m_BusyName, sizeof m_BusyName, pText);
	Draw ();
	if (m_pVideo != 0)
	{
		m_pVideo->Present ();
	}
}

void CFileManager::BusyStep (void)
{
	if (!m_bBusy)
	{
		return;
	}

	m_nBusyDone++;
	if ((m_nBusyDone % 3) == 0)
	{
		Draw ();
		if (m_pVideo != 0)
		{
			m_pVideo->Present ();
		}
	}
}

void CFileManager::EndBusy (void)
{
	m_bBusy = FALSE;
	Draw ();
}

boolean CFileManager::StartFileOperation (const char *pSource,
					   const char *pDestination,
					   boolean bMove)
{
	if (m_bOperation || pSource == 0 || pDestination == 0)
	{
		return FALSE;
	}

	if (f_open (&m_OperationSource, pSource, FA_READ) != FR_OK)
	{
		return FALSE;
	}

	m_nOperationSize = f_size (&m_OperationSource);

	if (f_open (&m_OperationDestination, pDestination,
		    FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
	{
		f_close (&m_OperationSource);
		return FALSE;
	}

	m_pOperationBuffer = new u8[FILE_MANAGER_COPY_CHUNK];
	if (m_pOperationBuffer == 0)
	{
		f_close (&m_OperationSource);
		f_close (&m_OperationDestination);
		f_unlink (pDestination);
		return FALSE;
	}

	CopyString (m_OperationName, sizeof m_OperationName, BaseName (pSource));
	CopyString (m_OperationSourcePath, sizeof m_OperationSourcePath, pSource);
	CopyString (m_OperationDestinationPath,
		    sizeof m_OperationDestinationPath, pDestination);
	m_bOperation = TRUE;
	m_bOperationMove = bMove;
	m_bOperationCancel = FALSE;
	m_nOperationDone = 0;
	snprintf (m_Message, sizeof m_Message, "%s %s...",
		  bMove ? "Moving" : "Copying", m_OperationName);
	m_nMessageFrames = 100;
	return TRUE;
}

void CFileManager::FinishFileOperation (boolean bCancelled)
{
	if (!m_bOperation)
	{
		return;
	}

	f_close (&m_OperationDestination);
	f_close (&m_OperationSource);
	delete[] m_pOperationBuffer;
	m_pOperationBuffer = 0;

	if (bCancelled)
	{
		f_unlink (m_OperationDestinationPath);
	}
	else if (m_bOperationMove)
	{
		DeletePath (m_OperationSourcePath);
	}

	m_bOperation = FALSE;
	m_bOperationCancel = FALSE;

	snprintf (m_Message, sizeof m_Message, "%s %s: %s",
		  m_bOperationMove ? "Move" : "Copy",
		  m_OperationName, bCancelled ? "cancelled" : "done");
	m_nMessageFrames = 100;

	LoadPanel (m_Panels[0]);
	LoadPanel (m_Panels[1]);
}

boolean CFileManager::SelectedOrCursor (TPanel &Panel, unsigned &nFirst)
{
	boolean bAny = FALSE;
	for (unsigned i = 1; i < Panel.nCount; i++)
	{
		if (Panel.pEntries[i].bSelected)
		{
			bAny = TRUE;
			break;
		}
	}

	if (!bAny)
	{
		if (Panel.nCursor == 0 || Panel.nCursor >= Panel.nCount)
		{
			return FALSE;
		}

		nFirst = Panel.nCursor;
		return TRUE;
	}

	nFirst = 1;
	return TRUE;
}

boolean CFileManager::HandleConfirmation (int nKey)
{
	if (!m_bConfirm)
	{
		return FALSE;
	}

	if (nKey == ATARI_KEY_RETURN)
	{
		m_bConfirm = FALSE;
		if (!StartFileOperation (m_ConfirmSource, m_ConfirmDestination,
					 m_bConfirmMove))
		{
			snprintf (m_Message, sizeof m_Message, "Could not start");
			m_nMessageFrames = 100;
		}
		return TRUE;
	}

	if (nKey == ATARI_KEY_SPACE)
	{
		m_bConfirm = FALSE;
		snprintf (m_Message, sizeof m_Message, "Skipped %s",
			  m_ConfirmName);
		m_nMessageFrames = 100;
		return TRUE;
	}

	if (nKey == ATARI_KEY_ESCAPE)
	{
		m_bConfirm = FALSE;
		snprintf (m_Message, sizeof m_Message, "Cancelled");
		m_nMessageFrames = 100;
		return TRUE;
	}

	return TRUE;
}

boolean CFileManager::CopyFromAtr (void)
{
	TPanel &SourcePanel = m_Panels[m_nActive];
	TPanel &DestinationPanel = m_Panels[m_nActive == 0 ? 1 : 0];

	if (SourcePanel.pAtr == 0 || DestinationPanel.pAtr != 0)
	{
		snprintf (m_Message, sizeof m_Message,
			  "Choose a FAT destination panel");
		m_nMessageFrames = 100;
		return FALSE;
	}

	unsigned nFirst;
	if (!SelectedOrCursor (SourcePanel, nFirst))
	{
		return FALSE;
	}

	boolean bAnySelected = FALSE;
	for (unsigned i = 1; i < SourcePanel.nCount; i++)
	{
		if (SourcePanel.pEntries[i].bSelected) bAnySelected = TRUE;
	}
	unsigned nLast = bAnySelected ? SourcePanel.nCount : nFirst + 1;
	unsigned nDone = 0;

	BeginBusy ("Copying from ATR");

	for (unsigned i = bAnySelected ? 1 : nFirst; i < nLast; i++)
	{
		TEntry &Entry = SourcePanel.pEntries[i];
		if (bAnySelected && !Entry.bSelected)
		{
			continue;
		}
		if (strcmp (Entry.pName, "..") == 0)
		{
			continue;
		}
		if (Entry.Kind == FileKindDirectory)
		{
			EndBusy ();
			snprintf (m_Message, sizeof m_Message,
				  "Copy the directory contents instead");
			m_nMessageFrames = 100;
			return FALSE;
		}

		char Destination[STORAGE_PATH_MAX];
		MakeChildPath (Destination, sizeof Destination,
			       DestinationPanel.Directory, Entry.pName);

		FILINFO Existing;
		if (f_stat (Destination, &Existing) == FR_OK)
		{
			EndBusy ();
			snprintf (m_Message, sizeof m_Message, "%s exists", Entry.pName);
			m_nMessageFrames = 100;
			return FALSE;
		}

		if (!SourcePanel.pAtr->ExtractToHost (Entry.Path, Destination))
		{
			EndBusy ();
			snprintf (m_Message, sizeof m_Message,
				  "Could not extract %s", Entry.pName);
			m_nMessageFrames = 100;
			return FALSE;
		}
		nDone++;
		BusyStep ();
	}

	EndBusy ();
	snprintf (m_Message, sizeof m_Message, "Copied %u file(s) from ATR",
		  nDone);
	m_nMessageFrames = 100;
	LoadPanel (DestinationPanel);
	return TRUE;
}

boolean CFileManager::CopyOrMove (boolean bMove)
{
	if (m_bOperation || m_bConfirm)
	{
		return TRUE;
	}

	TPanel &SourcePanel = m_Panels[m_nActive];
	TPanel &DestinationPanel = m_Panels[m_nActive == 0 ? 1 : 0];

	if (SourcePanel.pAtr != 0)
	{
		if (bMove)
		{
			snprintf (m_Message, sizeof m_Message,
				  "Move from ATR is read-only for now");
			m_nMessageFrames = 100;
			return FALSE;
		}
		return CopyFromAtr ();
	}

	if (DestinationPanel.pAtr != 0)
	{
		snprintf (m_Message, sizeof m_Message,
			  "Writing into ATR is not implemented yet");
		m_nMessageFrames = 100;
		return FALSE;
	}

	unsigned nFirst;
	if (!SelectedOrCursor (SourcePanel, nFirst))
	{
		snprintf (m_Message, sizeof m_Message, "Nothing selected");
		m_nMessageFrames = 100;
		return FALSE;
	}

	boolean bAnySelected = FALSE;
	unsigned nSelected = 0;
	for (unsigned i = 1; i < SourcePanel.nCount; i++)
	{
		if (SourcePanel.pEntries[i].bSelected)
		{
			bAnySelected = TRUE;
			nSelected++;
		}
	}

	/* With no selection only the item under the cursor is affected. */
	unsigned nLast = bAnySelected ? SourcePanel.nCount : nFirst + 1;

	boolean bAll = TRUE;
	unsigned nDone = 0;

	if (nSelected > 1)
	{
		BeginBusy (bMove ? "Moving files" : "Copying files");
	}

	for (unsigned i = bAnySelected ? 1 : nFirst; i < nLast; i++)
	{
		TEntry &Entry = SourcePanel.pEntries[i];
		if (bAnySelected && !Entry.bSelected)
		{
			continue;
		}

		if (strcmp (Entry.pName, "..") == 0)
		{
			continue;
		}

		if (Entry.Kind == FileKindDirectory && !m_bBusy)
		{
			BeginBusy (bMove ? "Moving directory" : "Copying directory");
		}

		char Destination[STORAGE_PATH_MAX];
		MakeChildPath (Destination, sizeof Destination,
			       DestinationPanel.Directory, Entry.pName);

		if (strcmp (Entry.Path, Destination) == 0)
		{
			EndBusy ();
			snprintf (m_Message, sizeof m_Message,
				  "Source and destination are the same");
			m_nMessageFrames = 100;
			bAll = FALSE;
			break;
		}

		FILINFO Existing;
		if (f_stat (Destination, &Existing) == FR_OK)
		{
			EndBusy ();
			if (Entry.Kind == FileKindDirectory
			    || (Existing.fattrib & AM_DIR) != 0)
			{
				snprintf (m_Message, sizeof m_Message,
					  "%s exists", Entry.pName);
				m_nMessageFrames = 100;
				bAll = FALSE;
				break;
			}

			CopyString (m_ConfirmSource, sizeof m_ConfirmSource,
				    Entry.Path);
			CopyString (m_ConfirmDestination,
				    sizeof m_ConfirmDestination, Destination);
			CopyString (m_ConfirmName, sizeof m_ConfirmName,
				    Entry.pName);
			m_bConfirm = TRUE;
			m_bConfirmMove = bMove;
			snprintf (m_Message, sizeof m_Message,
				  "%s exists  Enter=overwrite Space=skip Esc=cancel",
				  Entry.pName);
			m_nMessageFrames = 0;
			return FALSE;
		}

		boolean bOK;
		if (Entry.Kind == FileKindDirectory)
		{
			bOK = CopyDirectory (Entry.Path, Destination);
		}
		else if (nSelected <= 1)
		{
			if (StartFileOperation (Entry.Path, Destination, bMove))
			{
				return TRUE;
			}
			bOK = FALSE;
		}
		else
		{
			bOK = CopyFile (Entry.Path, Destination);
			if (bOK && bMove)
			{
				bOK = DeletePath (Entry.Path);
			}
		}

		if (!bOK)
		{
			bAll = FALSE;
			break;
		}

		if (m_bBusy)
		{
			BusyStep ();
		}
		nDone++;
	}

	if (m_bBusy)
	{
		EndBusy ();
	}

	snprintf (m_Message, sizeof m_Message, "%s: %u item(s) %s",
		  bMove ? "Move" : "Copy", nDone,
		  bAll ? "done" : "failed");
	m_nMessageFrames = 100;

	LoadPanel (SourcePanel);
	LoadPanel (DestinationPanel);
	return bAll;
}

boolean CFileManager::DeleteSelected (void)
{
	if (m_bOperation || m_bConfirm)
	{
		return TRUE;
	}

	TPanel &Panel = m_Panels[m_nActive];
	if (Panel.pAtr != 0)
	{
		snprintf (m_Message, sizeof m_Message,
			  "Deleting files inside ATR is not implemented yet");
		m_nMessageFrames = 100;
		return FALSE;
	}

	unsigned nFirst;
	if (!SelectedOrCursor (Panel, nFirst))
	{
		return FALSE;
	}

	boolean bAnySelected = FALSE;
	for (unsigned i = 1; i < Panel.nCount; i++)
	{
		if (Panel.pEntries[i].bSelected) bAnySelected = TRUE;
	}

	unsigned nLast = bAnySelected ? Panel.nCount : nFirst + 1;
	boolean bOK = TRUE;
	unsigned nDone = 0;

	BeginBusy ("Deleting files");

	for (unsigned i = bAnySelected ? 1 : nFirst; i < nLast; i++)
	{
		TEntry &Entry = Panel.pEntries[i];
		if (bAnySelected && !Entry.bSelected)
		{
			continue;
		}
		if (strcmp (Entry.pName, "..") == 0)
		{
			continue;
		}

		if (!DeletePath (Entry.Path))
		{
			bOK = FALSE;
			break;
		}
		nDone++;
	}

	EndBusy ();
	snprintf (m_Message, sizeof m_Message, "Delete: %u item(s) %s", nDone,
		  bOK ? "done" : "failed");
	m_nMessageFrames = 100;
	LoadPanel (Panel);
	return bOK;
}

boolean CFileManager::HandleKeyEvent (int nKey, boolean bPressed,
				      boolean bShift, boolean bControl, char c)
{
	(void) bShift;
	(void) c;

	if (!m_bOpen)
	{
		return FALSE;
	}

	if (m_bOperation)
	{
		if (bPressed && nKey == ATARI_KEY_ESCAPE)
		{
			m_bOperationCancel = TRUE;
		}
		return TRUE;
	}

	if (m_bConfirm)
	{
		if (bPressed)
		{
			return HandleConfirmation (nKey);
		}
		return TRUE;
	}

	if (!bPressed)
	{
		if (nKey == m_nRepeatKey)
		{
			m_nRepeatKey = ATARI_KEY_NONE;
		}
		return TRUE;
	}

	if (bControl && nKey == ATARI_KEY_1)
	{
		SetSource (0);
		return TRUE;
	}
	if (bControl && nKey == ATARI_KEY_2)
	{
		SetSource (1);
		return TRUE;
	}

	if (bShift && nKey == ATARI_KEY_8)
	{
		InvertSelection ();
		return TRUE;
	}

	switch (nKey)
	{
	case ATARI_KEY_ASTERISK:
		InvertSelection ();
		return TRUE;

	case ATARI_KEY_TAB:
		m_Panels[0].bActive = !m_Panels[0].bActive;
		m_Panels[1].bActive = !m_Panels[1].bActive;
		m_nActive = m_nActive == 0 ? 1 : 0;
		return TRUE;

	case ATARI_KEY_UP:
		MoveCursor (-1);
		m_nRepeatKey = nKey;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;
	case ATARI_KEY_DOWN:
		MoveCursor (1);
		m_nRepeatKey = nKey;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;
	case ATARI_KEY_LEFT:
		Page (-1);
		m_nRepeatKey = nKey;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;
	case ATARI_KEY_RIGHT:
		Page (1);
		m_nRepeatKey = nKey;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;

	case ATARI_KEY_RETURN:	EnterSelected (); return TRUE;
	case ATARI_KEY_SPACE:
		ToggleSelection ();
		m_nRepeatKey = nKey;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;

	case ATARI_KEY_HELP:	CopyOrMove (FALSE); return TRUE;
	case ATARI_KEY_START:	CopyOrMove (TRUE); return TRUE;
	case ATARI_KEY_OPTION:	DeleteSelected (); return TRUE;

	case ATARI_KEY_ESCAPE:
		if (m_nMessageFrames > 0)
		{
			m_nMessageFrames = 0;
			return TRUE;
		}
		Close ();
		return TRUE;

	default:
		return TRUE;
	}
}

boolean CFileManager::Tick (void)
{
	if (m_bOperation)
	{
		if (m_bOperationCancel || m_nOperationDone >= m_nOperationSize)
		{
			FinishFileOperation (m_bOperationCancel);
			return TRUE;
		}

		unsigned nWanted = FILE_MANAGER_COPY_CHUNK;
		if (m_nOperationSize - m_nOperationDone < nWanted)
		{
			nWanted = m_nOperationSize - m_nOperationDone;
		}

		UINT nRead = 0;
		if (f_read (&m_OperationSource, m_pOperationBuffer, nWanted,
			    &nRead) != FR_OK
		    || nRead == 0)
		{
			FinishFileOperation (m_nOperationDone == 0);
			return TRUE;
		}

		UINT nWritten = 0;
		if (f_write (&m_OperationDestination, m_pOperationBuffer, nRead,
			     &nWritten) != FR_OK
		    || nWritten != nRead)
		{
			FinishFileOperation (TRUE);
			return TRUE;
		}

		m_nOperationDone += nRead;

		unsigned nPercent = m_nOperationSize == 0 ? 100
				  : (unsigned) ((uint64_t) m_nOperationDone * 100
						/ m_nOperationSize);
		snprintf (m_Message, sizeof m_Message, "%s %s: %u%%",
			  m_bOperationMove ? "Move" : "Copy",
			  m_OperationName, nPercent);
		m_nMessageFrames = 100;
		return TRUE;
	}

	if (m_nRepeatKey != ATARI_KEY_NONE)
	{
		unsigned nNow = CTimer::Get ()->GetTicks ();
		if ((int) (nNow - m_nRepeatAtTicks) >= 0)
		{
			switch (m_nRepeatKey)
			{
			case ATARI_KEY_UP:	MoveCursor (-1); break;
			case ATARI_KEY_DOWN:	MoveCursor (1); break;
			case ATARI_KEY_LEFT:	Page (-1); break;
			case ATARI_KEY_RIGHT:	Page (1); break;
			case ATARI_KEY_SPACE:	ToggleSelection (); break;
			default:		m_nRepeatKey = ATARI_KEY_NONE; break;
			}
			m_nRepeatAtTicks = nNow
					 + MSEC2HZ (FILE_MANAGER_REPEAT_INTERVAL_MS);
			return TRUE;
		}
	}

	if (m_nMessageFrames > 0)
	{
		m_nMessageFrames--;
		return TRUE;
	}

	return FALSE;
}

void CFileManager::DrawPanel (TPanel &Panel, unsigned x)
{
	if (m_pVideo == 0)
	{
		return;
	}

	unsigned nWidth = PanelWidth ();
	unsigned nY = m_nY + m_nHeaderHeight + 8;
	unsigned nHeight = m_nHeight - m_nHeaderHeight - m_nFooterHeight - 16;

	TAtariColor Frame = Panel.bActive ? m_ThemeLight : ATARI_COLOR_GREY;
	TAtariColor PanelColor = m_ThemeDark;

	m_pVideo->DrawRect (x, nY, nWidth, nHeight, PanelColor);
	m_pVideo->DrawRectOutline (x, nY, nWidth, nHeight, Frame);
	if (Panel.bActive)
	{
		m_pVideo->DrawRectOutline (x + 2, nY + 2, nWidth - 4,
					   nHeight - 4, Frame);
	}

	char Title[STORAGE_PATH_MAX + 32];
	FormatTitle (Panel, Title, sizeof Title);
	unsigned nTitleMax = (nWidth - 16) / (m_pVideo->GetTextWidth () != 0
					   ? m_pVideo->GetTextWidth () : 8);
	if (strlen (Title) > nTitleMax)
	{
		Title[nTitleMax] = '\0';
	}
	m_pVideo->DrawText (x + 8, nY + 4, Frame, Title);

	unsigned nRows = VisibleRows ();
	for (unsigned i = 0; i < nRows && Panel.nTop + i < Panel.nCount; i++)
	{
		unsigned nIndex = Panel.nTop + i;
		TEntry &Entry = Panel.pEntries[nIndex];
		unsigned nRowY = nY + m_nHeaderHeight + i * m_nRowPitch;
		if (nRowY + m_nRowPitch > nY + nHeight)
		{
			break;
		}

		if (nIndex == Panel.nCursor && Panel.bActive)
		{
			m_pVideo->DrawRect (x + 4, nRowY - 2, nWidth - 8,
					    m_nRowPitch - 2, ATARI_COLOR_GREY);
		}

		TAtariColor Color = Entry.bSelected ? ATARI_COLOR_TITLE
				  : (nIndex == Panel.nCursor && Panel.bActive
				     ? ATARI_COLOR_WHITE : ATARI_COLOR_GREY);
		if (nIndex == Panel.nCursor && Panel.bActive && !Entry.bSelected)
		{
			Color = ATARI_COLOR_WHITE;
		}

		char Line[STORAGE_NAME_MAX + 24];
		const char *pKind = Entry.Kind == FileKindDirectory ? "[DIR] "
				  : Entry.Kind == FileKindAtr ? "[ATR] " : "      ";
		snprintf (Line, sizeof Line, "%s%s", pKind, Entry.pName);
		unsigned nMax = (nWidth - 16) / (m_pVideo->GetTextWidth () != 0
					       ? m_pVideo->GetTextWidth () : 8);
		if (strlen (Line) > nMax)
		{
			Line[nMax] = '\0';
		}
		m_pVideo->DrawText (x + 8, nRowY, Color, Line);
	}
}

void CFileManager::DrawHeader (void)
{
	if (m_pVideo == 0)
	{
		return;
	}

	m_pVideo->DrawRect (m_nX, m_nY, m_nWidth, m_nHeaderHeight,
			    m_ThemeLight);
	m_pVideo->DrawText (m_nX + FILE_MANAGER_MARGIN,
			    m_nY + (m_nHeaderHeight - m_nLineHeight) / 2,
			    ATARI_COLOR_WHITE, ATARI_OSD_TITLE);
}

void CFileManager::DrawFooter (void)
{
	if (m_pVideo == 0)
	{
		return;
	}

	unsigned nY = m_nY + m_nHeight - m_nFooterHeight;
	m_pVideo->DrawRect (m_nX, nY, m_nWidth, m_nFooterHeight, m_ThemeLight);
	m_pVideo->DrawText (m_nX + FILE_MANAGER_MARGIN, nY + 4,
			    ATARI_COLOR_WHITE,
			    "Tab panel  Enter open  Space select  Ctrl-1/2 source");
	m_pVideo->DrawText (m_nX + FILE_MANAGER_MARGIN,
			    nY + 4 + m_nLineHeight, ATARI_COLOR_WHITE,
			    "F5 copy  F6 move  F8 delete  Esc close");
}

void CFileManager::DrawMessage (void)
{
	if ((!m_bConfirm && m_nMessageFrames == 0) || m_pVideo == 0)
	{
		return;
	}

	char Text[sizeof m_Message];
	CopyString (Text, sizeof Text, m_Message);
	unsigned nCharWidth = m_pVideo->GetTextWidth () != 0
			    ? m_pVideo->GetTextWidth () : 8;
	unsigned nMax = (m_nWidth - 8) / nCharWidth;
	if (strlen (Text) > nMax)
	{
		Text[nMax] = '\0';
	}

	m_pVideo->DrawText (m_nX + FILE_MANAGER_MARGIN,
			    m_nY + m_nHeight - m_nFooterHeight
			    - m_nLineHeight - 4,
			    ATARI_COLOR_TITLE, Text);
}

void CFileManager::DrawProgress (void)
{
	if ((!m_bOperation && !m_bBusy) || m_pVideo == 0)
	{
		return;
	}

	unsigned nWidth = m_nWidth > 280 ? m_nWidth - 80 : m_nWidth;
	unsigned nHeight = 120;
	unsigned nX = m_nX + (m_nWidth - nWidth) / 2;
	unsigned nY = m_nY + (m_nHeight - nHeight) / 2;

	m_pVideo->DrawRect (nX, nY, nWidth, nHeight, m_ThemeDark);
	m_pVideo->DrawRectOutline (nX, nY, nWidth, nHeight, m_ThemeLight);

	char Line[STORAGE_NAME_MAX + 48];
	if (m_bBusy)
	{
		snprintf (Line, sizeof Line, "%s  %u file(s)",
			  m_BusyName, m_nBusyDone);
	}
	else
	{
		snprintf (Line, sizeof Line, "%s %s",
			  m_bOperationMove ? "Moving" : "Copying", m_OperationName);
	}
	m_pVideo->DrawText (nX + 10, nY + 10, m_ThemeLight, Line);

	if (m_bBusy)
	{
		return;
	}

	unsigned nPercent = m_nOperationSize == 0 ? 100
			  : (unsigned) ((uint64_t) m_nOperationDone * 100
					/ m_nOperationSize);
	char Status[64];
	snprintf (Status, sizeof Status, "%u%%  Esc cancel", nPercent);
	m_pVideo->DrawText (nX + 10, nY + 10 + m_nLineHeight,
			    m_ThemeLight, Status);

	unsigned nBarY = nY + 14 + m_nLineHeight * 2;
	unsigned nBarWidth = nWidth - 20;
	m_pVideo->DrawRect (nX + 10, nBarY, nBarWidth, 10, ATARI_COLOR_GREY);
	if (nPercent > 0)
	{
		m_pVideo->DrawRect (nX + 10, nBarY,
				    nBarWidth * nPercent / 100, 10,
				    ATARI_COLOR_TITLE);
	}
}

void CFileManager::Draw (void)
{
	if (!m_bOpen || m_pVideo == 0)
	{
		return;
	}

	m_pVideo->DrawRect (m_nX, m_nY, m_nWidth, m_nHeight, m_ThemeDark);
	DrawHeader ();
	DrawPanel (m_Panels[0], PanelX (0));
	DrawPanel (m_Panels[1], PanelX (1));
	DrawFooter ();
	DrawMessage ();
	DrawProgress ();
}
