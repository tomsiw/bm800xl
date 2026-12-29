/*
 * file_manager.cpp -- two-panel FAT file manager.
 *
 * The first implementation covers the two host file sources.  ATR virtual
 * directories are represented in the UI but are not opened yet; the ATR
 * backends are a separate next step, as recorded in docs/file-manager-design.md.
 */
#include "file_manager.h"
#include "atr_create.h"
#include "version.h"

/*
 * The per-call filesystem tracing is a diagnostic switch, not a permanent
 * feature.  It adds a flushed SD-card write to every f_* call, which changes
 * the timing of the operation being observed.  Leave it off for normal builds
 * and testing; set to 1 only when a filesystem trace is needed.
 */
#define FILE_MANAGER_TRACE	0

#if FILE_MANAGER_TRACE
#include "bootlog.h"
#define FM_LOG(...)		CBootLog::Get ()->RecordRuntimef (__VA_ARGS__)
#else
#define FM_LOG(...)		((void) 0)
#endif

#include <circle/timer.h>
#include <ff.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_MANAGER_MAX_ENTRIES	4096
#define FILE_MANAGER_COPY_CHUNK	16384
#define FILE_MANAGER_REPEAT_DELAY_MS	220
#define FILE_MANAGER_REPEAT_INTERVAL_MS	60
#define FILE_MANAGER_VIEW_BUFFER	65536
#define FILE_MANAGER_VIEW_TAB	8

static char ToLower (char c)
{
	return (c >= 'A' && c <= 'Z') ? (char) (c - 'A' + 'a') : c;
}

static boolean ContainsIgnoreCase (const char *pText, const char *pNeedle)
{
	if (pNeedle == 0 || pNeedle[0] == '\0')
	{
		return TRUE;
	}

	for (const char *p = pText; *p != '\0'; p++)
	{
		const char *a = p;
		const char *b = pNeedle;
		while (*a != '\0' && *b != '\0' && ToLower (*a) == ToLower (*b))
		{
			a++;
			b++;
		}
		if (*b == '\0')
		{
			return TRUE;
		}
	}
	return FALSE;
}

static boolean IsUSBPath (const char *pPath)
{
	return pPath != 0
	       && ToLower (pPath[0]) == 'u'
	       && ToLower (pPath[1]) == 's'
	       && ToLower (pPath[2]) == 'b'
	       && pPath[3] == ':';
}

static boolean IsStorageFailure (FRESULT nResult)
{
	return nResult == FR_DISK_ERR || nResult == FR_NOT_READY
	       || nResult == FR_TIMEOUT;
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
	m_pHost (0),
	m_pOsdTitle (0),
	m_bOpen (FALSE),
	m_Theme ({ ATARI_COLOR_WHITE, ATARI_COLOR_DARK }),
	m_Layout ({ { 0, 0, 0, 0 }, 16, 20, 34, 28, 20, 16 }),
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
	m_nBusyTotal (0),
	m_bStorageError (FALSE),
	m_bUSBRecoveryAttempted (FALSE),
	m_bSuppressDeleteProgress (FALSE),
	m_bBusyCancel (FALSE),
	m_bPendingActive (FALSE),
	m_bPendingMove (FALSE),
	m_nPendingCount (0),
	m_CreateStage (CreateNone),
	m_CreateIsDisk (FALSE),
	m_bCreateFresh (FALSE),
	m_nCreateSizeKB (180),
	m_nCreateFormat (0),
	m_nRepeatKey (ATARI_KEY_NONE),
	m_nRepeatAtTicks (0),
	m_bInputActivity (FALSE),
	m_nActive (0),
	m_nMessageFrames (0),
	m_nPanelHeaderHeight (28),
	m_nTop (0),
	m_bRename (FALSE),
	m_nRenameLength (0),
	m_nRenameCursor (0),
	m_bFilterEdit (FALSE),
	m_bHelp (FALSE),
	m_nHelpTop (0),
	m_bViewer (FALSE),
	m_nViewMode (ViewBinary),
	m_pViewFile (0),
	m_pViewData (0),
	m_nViewSize (0),
	m_nViewTop (0),
	m_nViewLine (0),
	m_pViewBuffer (0),
	m_nViewBufferOffset (0),
	m_nViewBufferLength (0)
{
	m_Message[0] = '\0';
	m_ConfirmSource[0] = '\0';
	m_ConfirmDestination[0] = '\0';
	m_ConfirmName[0] = '\0';
	m_OperationName[0] = '\0';
	m_OperationSourcePath[0] = '\0';
	m_OperationDestinationPath[0] = '\0';
	m_BusyName[0] = '\0';
	m_CreateName[0] = '\0';
	m_CreateError[0] = '\0';
	m_RenameSource[0] = '\0';
	m_RenameError[0] = '\0';
	m_ViewName[0] = '\0';
	memset (m_Pending, 0, sizeof m_Pending);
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
				CAtariStorage *pStorage,
				CFileManagerHost *pHost)
{
	m_pVideo = pVideo;
	m_pStorage = pStorage;
	m_pHost = pHost;

	if (m_Layout.Viewport.Width == 0 && m_pVideo != 0)
	{
		m_Layout.Viewport.X = 0;
		m_Layout.Viewport.Y = 0;
		m_Layout.Viewport.Width = m_pVideo->GetWidth ();
		m_Layout.Viewport.Height = m_pVideo->GetHeight ();
	}

	if (m_pVideo != 0)
	{
		m_Layout.nLineHeight = m_pVideo->GetTextHeight ();
		unsigned nLine = m_Layout.nLineHeight;
		m_Layout.nRowPitch = OsdScalePixels (20, nLine);
		m_Layout.nHeaderHeight = OsdScalePixels (34, nLine);
		m_Layout.nFooterHeight = OsdScalePixels (24, nLine);
		m_Layout.nInset = OsdScalePixels (20, nLine);
		m_Layout.nHeaderInset = OsdScalePixels (16, nLine);
		m_nPanelHeaderHeight = OsdScalePixels (28, nLine);
	}
}

void CFileManager::SetViewport (const TOsdRect &Viewport)
{
	m_Layout.Viewport = Viewport;
}

void CFileManager::SetTheme (const TOsdTheme &Theme)
{
	m_Theme = Theme;
}

void CFileManager::SetOsdTitle (const char *pTitle)
{
	m_pOsdTitle = pTitle;
}

void CFileManager::Open (void)
{
	if (m_bOpen)
	{
		return;
	}

	m_bOpen = TRUE;
	/*
	 * On the Pi 5/500 USB devices can finish enumeration after the boot-time
	 * mount attempt.  File Manager is entered through its own OSD screen, so
	 * on those boards it must ask for the USB volume to be mounted before it
	 * loads the panels.  Keep this workaround Pi 5-only: the other boards'
	 * existing enumeration path must not be disturbed.
	 */
#if RASPPI == 5
	if (m_pStorage != 0)
	{
		m_pStorage->RefreshUserVolume ();
	}
#endif
	m_nActive = 0;
	m_nMessageFrames = 0;
	m_nRepeatKey = ATARI_KEY_NONE;
	m_bInputActivity = FALSE;
	m_bPendingActive = FALSE;
	m_nPendingCount = 0;
	m_bStorageError = FALSE;
	m_bUSBRecoveryAttempted = FALSE;
	m_bRename = FALSE;
	m_bFilterEdit = FALSE;
	m_bHelp = FALSE;
	m_nHelpTop = 0;
	m_bViewer = FALSE;
	m_nViewMode = ViewBinary;

	for (unsigned i = 0; i < 2; i++)
	{
		TPanel &Panel = m_Panels[i];
		Panel.Filter[0] = '\0';
		Panel.nFilterLength = 0;
		CopyString (Panel.Root, sizeof Panel.Root,
			    i == 0 ? STORAGE_SD_USER_DIR : STORAGE_VOLUME_USER);
		CopyString (Panel.Directory, sizeof Panel.Directory, Panel.Root);
		Panel.nCursor = 0;
		Panel.nTop = 0;
		Panel.bActive = i == 0;
		LoadPanel (Panel);
		Panel.nCursor = Panel.nViewCount > 1 ? 1 : 0;
	}
}

void CFileManager::Close (void)
{
	CloseViewer ();
	m_bRename = FALSE;
	m_bFilterEdit = FALSE;
	m_bHelp = FALSE;
	if (m_bOperation)
	{
		FinishFileOperation (FALSE);
	}
	m_bConfirm = FALSE;
	m_bPendingActive = FALSE;
	m_nPendingCount = 0;
	m_CreateStage = CreateNone;
	m_CreateError[0] = '\0';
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
	delete[] Panel.pView;
	Panel.pView = 0;
	Panel.nViewCount = 0;
}

const CFileManager::TEntry &CFileManager::EntryAt (const TPanel &Panel,
						   unsigned nViewIndex) const
{
	return Panel.pEntries[Panel.pView[nViewIndex]];
}

CFileManager::TEntry &CFileManager::EntryAt (TPanel &Panel,
					     unsigned nViewIndex)
{
	return Panel.pEntries[Panel.pView[nViewIndex]];
}

void CFileManager::ResetFilter (TPanel &Panel)
{
	Panel.Filter[0] = '\0';
	Panel.nFilterLength = 0;
}

void CFileManager::RebuildView (TPanel &Panel)
{
	delete[] Panel.pView;
	Panel.pView = 0;
	Panel.nViewCount = 0;

	if (Panel.nCount == 0)
	{
		Panel.nCursor = 0;
		Panel.nTop = 0;
		return;
	}

	Panel.pView = new unsigned[Panel.nCount];
	if (Panel.pView == 0)
	{
		Panel.nCursor = 0;
		Panel.nTop = 0;
		return;
	}

	for (unsigned i = 0; i < Panel.nCount; i++)
	{
		const TEntry &Entry = Panel.pEntries[i];
		if (   strcmp (Entry.pName, "..") == 0
		    || Panel.nFilterLength == 0
		    || ContainsIgnoreCase (Entry.pName, Panel.Filter))
		{
			Panel.pView[Panel.nViewCount++] = i;
		}
	}

	if (Panel.nCursor >= Panel.nViewCount)
	{
		Panel.nCursor = Panel.nViewCount > 0 ? Panel.nViewCount - 1 : 0;
	}
	if (Panel.nTop >= Panel.nViewCount)
	{
		Panel.nTop = 0;
	}
}

void CFileManager::ApplyFilterChange (TPanel &Panel)
{
	for (unsigned i = 0; i < Panel.nCount; i++)
	{
		Panel.pEntries[i].bSelected = FALSE;
	}
	Panel.nCursor = 0;
	Panel.nTop = 0;
	RebuildView (Panel);
	if (Panel.nViewCount > 1)
	{
		Panel.nCursor = 1;
	}
}

void CFileManager::ClearFilter (TPanel &Panel)
{
	if (Panel.nFilterLength == 0)
	{
		return;
	}
	ResetFilter (Panel);
	ApplyFilterChange (Panel);
}

void CFileManager::StartFilter (void)
{
	m_bFilterEdit = TRUE;
	m_nMessageFrames = 0;
	m_nRepeatKey = ATARI_KEY_NONE;
}

boolean CFileManager::HandleFilterKey (int nKey, char c)
{
	TPanel &Panel = m_Panels[m_nActive];

	if (nKey == ATARI_KEY_RETURN)
	{
		m_bFilterEdit = FALSE;
		m_nRepeatKey = ATARI_KEY_NONE;
		return TRUE;
	}
	if (nKey == ATARI_KEY_ESCAPE)
	{
		if (Panel.nFilterLength > 0)
		{
			ClearFilter (Panel);
		}
		m_bFilterEdit = FALSE;
		m_nRepeatKey = ATARI_KEY_NONE;
		return TRUE;
	}

	if (   nKey == ATARI_KEY_UP || nKey == ATARI_KEY_DOWN
	    || nKey == ATARI_KEY_LEFT || nKey == ATARI_KEY_RIGHT)
	{
		switch (nKey)
		{
		case ATARI_KEY_UP:	MoveCursor (-1); break;
		case ATARI_KEY_DOWN:	MoveCursor (1); break;
		case ATARI_KEY_LEFT:	Page (-1); break;
		case ATARI_KEY_RIGHT:	Page (1); break;
		}
		m_nRepeatKey = nKey;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;
	}

	if (c == 8)
	{
		if (Panel.nFilterLength > 0)
		{
			Panel.Filter[--Panel.nFilterLength] = '\0';
			ApplyFilterChange (Panel);
		}
		return TRUE;
	}

	if (c >= 32 && c < 127 && Panel.nFilterLength + 1 < sizeof Panel.Filter)
	{
		Panel.Filter[Panel.nFilterLength++] = c;
		Panel.Filter[Panel.nFilterLength] = '\0';
		ApplyFilterChange (Panel);
	}
	return TRUE;
}

void CFileManager::SetSource (unsigned nPanel)
{
	if (nPanel >= 2)
	{
		return;
	}

	TPanel &Panel = m_Panels[nPanel];
	Panel.nSource = Panel.nSource == 0 ? 1 : 0;
	ResetFilter (Panel);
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
			if (pEntry == 0 || Panel.nCount >= Panel.nCapacity
			    || pEntry->Name[0] == '\0'
			    || pEntry->Path[0] == '\0')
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
		RebuildView (Panel);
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
		Child[0] = '\0';
		if (!MakeChildPath (Child, sizeof Child, Panel.Directory, pName)
		    || Child[0] == '\0')
		{
			FM_LOG (
				"fm: listing path too long for %s", pName);
			delete[] Entry.pName;
			Entry.pName = 0;
			continue;
		}
		CopyString (Entry.Path, sizeof Entry.Path, Child);

		if (bDir)
		{
			Entry.Size = 0;
		}
		else
		{
			Entry.Size = m_pStorage->GetEntrySize (i);

			const char *pExt = Extension (pName);
			if (   CompareText (pExt, "ATR") == 0
			    || CompareText (pExt, "XFD") == 0)
			{
				Entry.Kind = FileKindAtr;
			}
		}

		Panel.nCount++;
	}

	SortPanel (Panel);
	RebuildView (Panel);
}

unsigned CFileManager::VisibleRows (void) const
{
	if (m_pVideo == 0)
	{
		return 0;
	}

	unsigned nPad = OsdScalePixels (8, m_Layout.nLineHeight);
	unsigned nTop = m_Layout.nHeaderHeight + nPad + m_nPanelHeaderHeight;
	unsigned nBottom = m_Layout.Viewport.Height - m_Layout.nFooterHeight
			 - m_Layout.nLineHeight - nPad;

	return nBottom > nTop ? (nBottom - nTop) / m_Layout.nRowPitch : 0;
}

unsigned CFileManager::PanelWidth (void) const
{
	return (m_Layout.Viewport.Width - m_Layout.nInset * 3) / 2;
}

unsigned CFileManager::PanelX (unsigned nPanel) const
{
	return m_Layout.Viewport.X + m_Layout.nInset
	       + nPanel * (PanelWidth () + m_Layout.nInset);
}

void CFileManager::MoveCursor (int nDelta)
{
	TPanel &Panel = m_Panels[m_nActive];
	if (Panel.nViewCount == 0)
	{
		return;
	}

	int nNext = (int) Panel.nCursor + nDelta;
	if (nNext < 0) nNext = 0;
	if (nNext >= (int) Panel.nViewCount) nNext = (int) Panel.nViewCount - 1;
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
	if (nNext >= (int) Panel.nViewCount) nNext = (int) Panel.nViewCount - 1;
	Panel.nCursor = (unsigned) nNext;
	Panel.nTop = Panel.nCursor >= nRows ? Panel.nCursor - nRows + 1 : 0;
}

void CFileManager::ToggleSelection (void)
{
	TPanel &Panel = m_Panels[m_nActive];
	if (Panel.nCursor >= Panel.nViewCount)
	{
		return;
	}

	TEntry &Entry = EntryAt (Panel, Panel.nCursor);
	if (strcmp (Entry.pName, "..") == 0)
	{
		if (Panel.nCursor + 1 < Panel.nViewCount)
		{
			MoveCursor (1);
		}
		return;
	}

	Entry.bSelected = Entry.bSelected ? FALSE : TRUE;

	if (Panel.nCursor + 1 < Panel.nViewCount)
	{
		MoveCursor (1);
	}
}

void CFileManager::InvertSelection (void)
{
	TPanel &Panel = m_Panels[m_nActive];
	for (unsigned i = 1; i < Panel.nViewCount; i++)
	{
		TEntry &Entry = EntryAt (Panel, i);
		if (strcmp (Entry.pName, "..") == 0)
		{
			continue;
		}
		Entry.bSelected = Entry.bSelected ? FALSE : TRUE;
	}
}

void CFileManager::SetCursorToPath (TPanel &Panel, const char *pPath)
{
	Panel.nCursor = Panel.nViewCount > 1 ? 1 : 0;

	if (pPath != 0 && pPath[0] != '\0')
	{
		for (unsigned i = 0; i < Panel.nViewCount; i++)
		{
			if (SamePath (EntryAt (Panel, i).Path, pPath))
			{
				Panel.nCursor = i;
				break;
			}
		}
	}

	unsigned nRows = VisibleRows ();
	if (nRows == 0 || Panel.nCursor < nRows)
	{
		Panel.nTop = 0;
	}
	else
	{
		Panel.nTop = Panel.nCursor - nRows + 1;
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
	if (Panel.nCursor >= Panel.nViewCount)
	{
		return;
	}

	TEntry &Entry = EntryAt (Panel, Panel.nCursor);

	if (Panel.pAtr != 0)
	{
		if (strcmp (Entry.pName, "..") == 0)
		{
			if (Panel.AtrDirectory[0] == '\0')
			{
				char ExitedAtr[STORAGE_PATH_MAX];
				CopyString (ExitedAtr, sizeof ExitedAtr, Panel.AtrPath);
				delete Panel.pAtr;
				Panel.pAtr = 0;
				Panel.AtrPath[0] = '\0';
				ResetFilter (Panel);
				LoadPanel (Panel);
				SetCursorToPath (Panel, ExitedAtr);
				return;
			}

			char ExitedDirectory[ATR_PATH_MAX];
			CopyString (ExitedDirectory, sizeof ExitedDirectory,
				    Panel.AtrDirectory);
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
			ResetFilter (Panel);
			LoadPanel (Panel);
			SetCursorToPath (Panel, ExitedDirectory);
			return;
		}

		if (Entry.Kind == FileKindDirectory)
		{
			CopyString (Panel.AtrDirectory,
				    sizeof Panel.AtrDirectory, Entry.Path);
			ResetFilter (Panel);
			LoadPanel (Panel);
			Panel.nCursor = 0;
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

			char ExitedDirectory[STORAGE_PATH_MAX];
			CopyString (ExitedDirectory, sizeof ExitedDirectory,
				    Panel.Directory);
			CopyString (Panel.Directory, sizeof Panel.Directory, Entry.Path);
			ResetFilter (Panel);
			LoadPanel (Panel);
			SetCursorToPath (Panel, ExitedDirectory);
			return;
		}

		CopyString (Panel.Directory, sizeof Panel.Directory, Entry.Path);
		ResetFilter (Panel);
		LoadPanel (Panel);
		Panel.nCursor = 0;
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
		ResetFilter (Panel);
		LoadPanel (Panel);
		Panel.nCursor = 0;
		Panel.nTop = 0;
	}
}

boolean CFileManager::GoUp (void)
{
	TPanel &Panel = m_Panels[m_nActive];

	if (Panel.pAtr != 0)
	{
		if (Panel.AtrDirectory[0] == '\0')
		{
			/* Leave the ATR and return to the directory that contains it. */
			char ExitedAtr[STORAGE_PATH_MAX];
			CopyString (ExitedAtr, sizeof ExitedAtr, Panel.AtrPath);
			delete Panel.pAtr;
			Panel.pAtr = 0;
			Panel.AtrPath[0] = '\0';
			ResetFilter (Panel);
			LoadPanel (Panel);
			SetCursorToPath (Panel, ExitedAtr);
			return TRUE;
		}

		char ExitedDirectory[ATR_PATH_MAX];
		CopyString (ExitedDirectory, sizeof ExitedDirectory,
			    Panel.AtrDirectory);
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
		ResetFilter (Panel);
		LoadPanel (Panel);
		SetCursorToPath (Panel, ExitedDirectory);
		return TRUE;
	}

	if (strcmp (Panel.Directory, Panel.Root) == 0)
	{
		return FALSE;
	}

	char ExitedDirectory[STORAGE_PATH_MAX];
	CopyString (ExitedDirectory, sizeof ExitedDirectory, Panel.Directory);
	char Parent[STORAGE_PATH_MAX];
	CopyString (Parent, sizeof Parent, Panel.Directory);
	if (!CAtariStorage::TruncateToParent (Parent))
	{
		return FALSE;
	}

	CopyString (Panel.Directory, sizeof Panel.Directory, Parent);
	ResetFilter (Panel);
	LoadPanel (Panel);
	SetCursorToPath (Panel, ExitedDirectory);
	return TRUE;
}

boolean CFileManager::MakeChildPath (char *pPath, unsigned nSize,
				     const char *pDir, const char *pName)
{
	pPath[0] = '\0';
	CAtariStorage::MakePath (pPath, nSize, pDir, pName);
	return pPath[0] != '\0';
}

boolean CFileManager::SamePath (const char *pA, const char *pB)
{
	if (pA == 0 || pB == 0)
	{
		return FALSE;
	}

	while (*pA != '\0' && *pB != '\0')
	{
		char a = *pA++;
		char b = *pB++;
		if (a >= 'A' && a <= 'Z') a = (char) (a - 'A' + 'a');
		if (b >= 'A' && b <= 'Z') b = (char) (b - 'A' + 'a');
		if (a != b)
		{
			return FALSE;
		}
	}

	return *pA == '\0' && *pB == '\0';
}

boolean CFileManager::PathWithin (const char *pParent, const char *pChild)
{
	if (pParent == 0 || pChild == 0 || pParent[0] == '\0')
	{
		return FALSE;
	}

	const char *pA = pParent;
	const char *pB = pChild;
	while (*pA != '\0' && *pB != '\0')
	{
		char a = *pA++;
		char b = *pB++;
		if (a >= 'A' && a <= 'Z') a = (char) (a - 'A' + 'a');
		if (b >= 'A' && b <= 'Z') b = (char) (b - 'A' + 'a');
		if (a != b)
		{
			return FALSE;
		}
	}

	if (*pA != '\0')
	{
		return FALSE;
	}
	if (*pB == '\0')
	{
		return TRUE;
	}

	return *pB == '/' || *pB == '\\';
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
	FM_LOG ("fm: CopyFile src=%s dst=%s",
					  pSource, pDestination);
	if (pSource == 0 || pDestination == 0
	    || pSource[0] == '\0' || pDestination[0] == '\0')
	{
		FM_LOG ("fm: CopyFile empty path");
		return FALSE;
	}

	FIL Source;
	FM_LOG ("fm: f_open read %s", pSource);
	FRESULT nResult = f_open (&Source, pSource, FA_READ);
	FM_LOG ("fm: f_open read -> %d", nResult);
	if (nResult != FR_OK)
	{
		if (IsStorageFailure (nResult) && IsUSBPath (pSource))
		{
			m_bStorageError = TRUE;
			RecoverUSB ();
		}
		return FALSE;
	}

	FIL Destination;
	FM_LOG ("fm: f_open write %s", pDestination);
	nResult = f_open (&Destination, pDestination,
			  FA_WRITE | FA_CREATE_ALWAYS);
	FM_LOG ("fm: f_open write -> %d", nResult);
	if (nResult != FR_OK)
	{
		if (IsStorageFailure (nResult) && IsUSBPath (pDestination))
		{
			m_bStorageError = TRUE;
			RecoverUSB ();
		}
		if (!IsUSBPath (pSource))
		{
			f_close (&Source);
		}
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
		if (CheckCancel ())
		{
			bOK = FALSE;
			break;
		}

		UINT nRead = 0;
		FM_LOG ("fm: f_read chunk");
		nResult = f_read (&Source, pBuffer, FILE_MANAGER_COPY_CHUNK, &nRead);
		FM_LOG ("fm: f_read -> %d bytes=%u",
						  nResult, nRead);
		if (nResult != FR_OK || nRead == 0)
		{
			if (IsStorageFailure (nResult)
			    && (IsUSBPath (pSource) || IsUSBPath (pDestination)))
			{
				m_bStorageError = TRUE;
			}
			break;
		}

		UINT nWritten = 0;
		FM_LOG ("fm: f_write %u", nRead);
		nResult = f_write (&Destination, pBuffer, nRead, &nWritten);
		FM_LOG ("fm: f_write -> %d written=%u",
						  nResult, nWritten);
		if (nResult != FR_OK || nWritten != nRead)
		{
			if (IsStorageFailure (nResult)
			    && (IsUSBPath (pDestination) || IsUSBPath (pSource)))
			{
				m_bStorageError = TRUE;
			}
			bOK = FALSE;
			break;
		}
	}

	delete[] pBuffer;

	boolean bUsbFailure = m_bStorageError
			    && (IsUSBPath (pDestination) || IsUSBPath (pSource));
	if (bUsbFailure)
	{
		/*
		 * Do not close or unlink on a failed USB volume.  Each of those is
		 * another mass-storage transfer and can be the call that wedges the
		 * controller for good.  Drop the volume instead.
		 */
		if (!IsUSBPath (pSource))
		{
			f_close (&Source);
		}
		RecoverUSB ();
		return FALSE;
	}

	nResult = f_close (&Destination);
	if (nResult != FR_OK)
	{
		if (IsStorageFailure (nResult)
		    && (IsUSBPath (pDestination) || IsUSBPath (pSource)))
		{
			m_bStorageError = TRUE;
		}
		bOK = FALSE;
	}

	if (m_bStorageError && (IsUSBPath (pDestination) || IsUSBPath (pSource)))
	{
		if (!IsUSBPath (pSource))
		{
			f_close (&Source);
		}
		RecoverUSB ();
		return FALSE;
	}

	nResult = f_close (&Source);
	if (nResult != FR_OK && IsStorageFailure (nResult)
	    && IsUSBPath (pSource))
	{
		m_bStorageError = TRUE;
		RecoverUSB ();
		return FALSE;
	}

	if (!bOK)
	{
		FM_LOG ("fm: f_unlink %s", pDestination);
		nResult = f_unlink (pDestination);
		FM_LOG ("fm: f_unlink -> %d", nResult);
	}

	return bOK;
}

boolean CFileManager::CopyDirectory (const char *pSource,
				     const char *pDestination)
{
	FM_LOG ("fm: CopyDirectory src=%s dst=%s",
					  pSource, pDestination);
	if (pSource == 0 || pDestination == 0
	    || pSource[0] == '\0' || pDestination[0] == '\0')
	{
		FM_LOG ("fm: CopyDirectory empty path");
		return FALSE;
	}
	if (SamePath (pSource, pDestination))
	{
		FM_LOG ("fm: CopyDirectory source == destination");
		return FALSE;
	}
	if (PathWithin (pSource, pDestination))
	{
		FM_LOG ("fm: CopyDirectory destination inside source");
		return FALSE;
	}

	FILINFO Existing;
	Existing.fattrib = 0;
	FM_LOG ("fm: f_mkdir %s", pDestination);
	FRESULT nResult = f_mkdir (pDestination);
	FM_LOG ("fm: f_mkdir -> %d", nResult);
	if (nResult != FR_OK)
	{
		if (IsStorageFailure (nResult) && IsUSBPath (pDestination))
		{
			m_bStorageError = TRUE;
			RecoverUSB ();
			return FALSE;
		}

		nResult = f_stat (pDestination, &Existing);
		if (nResult != FR_OK || (Existing.fattrib & AM_DIR) == 0)
		{
			if (IsStorageFailure (nResult) && IsUSBPath (pDestination))
			{
				m_bStorageError = TRUE;
				RecoverUSB ();
			}
			return FALSE;
		}
	}

	DIR Directory;
	nResult = f_opendir (&Directory, pSource);
	if (nResult != FR_OK)
	{
		if (IsStorageFailure (nResult)
		    && (IsUSBPath (pSource) || IsUSBPath (pDestination)))
		{
			m_bStorageError = TRUE;
			RecoverUSB ();
		}
		return FALSE;
	}

	boolean bOK = TRUE;
	FILINFO Info;

	for (;;)
	{
		if (CheckCancel ())
		{
			bOK = FALSE;
			break;
		}

		FM_LOG ("fm: f_readdir");
		nResult = f_readdir (&Directory, &Info);
		FM_LOG ("fm: f_readdir -> %d name=%s",
						  nResult, Info.fname);
		if (nResult != FR_OK || Info.fname[0] == '\0')
		{
			if (nResult != FR_OK && IsStorageFailure (nResult)
			    && (IsUSBPath (pSource) || IsUSBPath (pDestination)))
			{
				m_bStorageError = TRUE;
				RecoverUSB ();
				bOK = FALSE;
			}
			break;
		}

		if (strcmp (Info.fname, ".") == 0 || strcmp (Info.fname, "..") == 0)
		{
			continue;
		}

		char Source[STORAGE_PATH_MAX];
		char Destination[STORAGE_PATH_MAX];
		if (!MakeChildPath (Source, sizeof Source, pSource, Info.fname)
		    || !MakeChildPath (Destination, sizeof Destination,
				       pDestination, Info.fname))
		{
			FM_LOG (
				"fm: path too long for %s", Info.fname);
			bOK = FALSE;
			break;
		}

		FM_LOG ("fm: child %s -> %s",
						  Source, Destination);
		if (Info.fattrib & AM_DIR)
		{
			bOK = CopyDirectory (Source, Destination);
		}
		else
		{
			bOK = CopyFile (Source, Destination);
			BusyStep ();
		}
		if (!bOK)
		{
			FM_LOG (
				"fm: child failed %s", Info.fname);
			break;
		}
	}

	FM_LOG ("fm: f_closedir");
	nResult = f_closedir (&Directory);
	FM_LOG ("fm: f_closedir -> %d", nResult);
	FM_LOG ("fm: CopyDirectory done ok=%d", bOK);
	return bOK;
}

boolean CFileManager::DeletePath (const char *pPath)
{
	if (CheckCancel ())
	{
		return FALSE;
	}

	FM_LOG ("fm: DeletePath %s", pPath);
	if (pPath == 0 || pPath[0] == '\0')
	{
		FM_LOG ("fm: DeletePath empty path");
		return FALSE;
	}

	FILINFO Info;
	Info.fattrib = 0;
	FM_LOG ("fm: f_stat %s", pPath);
	FRESULT nResult = f_stat (pPath, &Info);
	FM_LOG ("fm: f_stat -> %d attr=0x%02x",
					  nResult, Info.fattrib);
	if (IsStorageFailure (nResult) && IsUSBPath (pPath))
	{
		m_bStorageError = TRUE;
		RecoverUSB ();
		return FALSE;
	}
	if (nResult != FR_OK)
	{
		return FALSE;
	}

	if ((Info.fattrib & AM_DIR) != 0)
	{
		DIR Directory;
		FM_LOG ("fm: f_opendir %s", pPath);
		nResult = f_opendir (&Directory, pPath);
		FM_LOG ("fm: f_opendir -> %d", nResult);
		if (nResult != FR_OK)
		{
			if (IsStorageFailure (nResult) && IsUSBPath (pPath))
			{
				m_bStorageError = TRUE;
				RecoverUSB ();
			}
			return FALSE;
		}

		FILINFO Child;
		boolean bOK = TRUE;
		for (;;)
		{
			if (CheckCancel ())
			{
				bOK = FALSE;
				break;
			}

			FM_LOG ("fm: f_readdir");
			nResult = f_readdir (&Directory, &Child);
			FM_LOG (
				"fm: f_readdir -> %d name=%s", nResult, Child.fname);
			if (nResult != FR_OK)
			{
				bOK = FALSE;
				if (IsStorageFailure (nResult) && IsUSBPath (pPath))
				{
					m_bStorageError = TRUE;
					RecoverUSB ();
				}
				break;
			}
			if (Child.fname[0] == '\0')
			{
				break;
			}
			if (strcmp (Child.fname, ".") == 0
			    || strcmp (Child.fname, "..") == 0)
			{
				continue;
			}

			char ChildPath[STORAGE_PATH_MAX];
			if (!MakeChildPath (ChildPath, sizeof ChildPath, pPath,
					    Child.fname))
			{
				FM_LOG (
					"fm: path too long for %s", Child.fname);
				bOK = FALSE;
				break;
			}
			bOK = DeletePath (ChildPath);
			if (!bOK)
			{
				break;
			}
		}

		FM_LOG ("fm: f_closedir");
		nResult = f_closedir (&Directory);
		FM_LOG ("fm: f_closedir -> %d", nResult);
		if (!bOK)
		{
			return FALSE;
		}
	}

	FM_LOG ("fm: f_unlink %s", pPath);
	nResult = f_unlink (pPath);
	FM_LOG ("fm: f_unlink -> %d", nResult);
	if (IsStorageFailure (nResult) && IsUSBPath (pPath))
	{
		m_bStorageError = TRUE;
		RecoverUSB ();
	}
	boolean bRemoved = nResult == FR_OK;
	if (bRemoved)
	{
		if (!m_bSuppressDeleteProgress
		    && (Info.fattrib & AM_DIR) == 0)
		{
			BusyStep ();
		}
	}
	return bRemoved;
}

void CFileManager::RecoverUSB (void)
{
	m_pStorage->InvalidateUSBVolume ();

	if (!m_bUSBRecoveryAttempted && m_pHost != 0)
	{
		m_bUSBRecoveryAttempted = TRUE;
		m_pHost->RecoverUSBStorage ();
	}
}

boolean CFileManager::CheckCancel (void)
{
	if (m_bBusyCancel)
	{
		return TRUE;
	}

	if (m_pHost != 0 && m_pHost->ConsumeCancelRequest ())
	{
		m_bBusyCancel = TRUE;
		return TRUE;
	}

	return FALSE;
}

void CFileManager::BeginBusy (const char *pText, unsigned nTotal)
{
	FM_LOG ("fm: BeginBusy %s", pText);
	m_bBusy = TRUE;
	m_nBusyDone = 0;
	m_nBusyTotal = nTotal;
	m_bBusyCancel = FALSE;
	CopyString (m_BusyName, sizeof m_BusyName, pText);
	Draw ();
	if (m_pVideo != 0)
	{
		FM_LOG ("fm: BeginBusy Present");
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
		FM_LOG ("fm: BusyStep Draw %u",
						  m_nBusyDone);
		Draw ();
		if (m_pVideo != 0)
		{
			FM_LOG ("fm: BusyStep Present");
			m_pVideo->Present ();
		}
	}
}

unsigned CFileManager::CountTreeFiles (const char *pPath, unsigned nDepth) const
{
	if (pPath == 0 || pPath[0] == '\0' || nDepth > 16)
	{
		return 0;
	}

	FILINFO Info;
	if (f_stat (pPath, &Info) != FR_OK)
	{
		return 0;
	}
	if ((Info.fattrib & AM_DIR) == 0)
	{
		return 1;
	}

	DIR Directory;
	if (f_opendir (&Directory, pPath) != FR_OK)
	{
		return 0;
	}

	unsigned nCount = 0;
	for (;;)
	{
		if (f_readdir (&Directory, &Info) != FR_OK || Info.fname[0] == '\0')
		{
			break;
		}
		if (strcmp (Info.fname, ".") == 0 || strcmp (Info.fname, "..") == 0)
		{
			continue;
		}

		char Child[STORAGE_PATH_MAX];
		if (!MakeChildPath (Child, sizeof Child, pPath, Info.fname))
		{
			continue;
		}

		if (Info.fattrib & AM_DIR)
		{
			nCount += CountTreeFiles (Child, nDepth + 1);
		}
		else
		{
			nCount++;
		}
	}

	f_closedir (&Directory);
	return nCount;
}

void CFileManager::EndBusy (void)
{
	FM_LOG ("fm: EndBusy %u", m_nBusyDone);
	m_bBusy = FALSE;
	Draw ();
}

boolean CFileManager::StartFileOperation (const char *pSource,
					   const char *pDestination,
					   boolean bMove)
{
	if (m_bOperation || pSource == 0 || pDestination == 0
	    || pSource[0] == '\0' || pDestination[0] == '\0')
	{
		return FALSE;
	}

	m_bStorageError = FALSE;
	m_bUSBRecoveryAttempted = FALSE;

	FM_LOG ("fm: StartFileOperation src=%s dst=%s",
					  pSource, pDestination);
	FM_LOG ("fm: f_open read %s", pSource);
	FRESULT nResult = f_open (&m_OperationSource, pSource, FA_READ);
	FM_LOG ("fm: f_open read -> %d", nResult);
	if (nResult != FR_OK)
	{
		if (IsStorageFailure (nResult) && IsUSBPath (pSource))
		{
			m_bStorageError = TRUE;
			RecoverUSB ();
		}
		return FALSE;
	}

	FM_LOG ("fm: f_size");
	m_nOperationSize = f_size (&m_OperationSource);
	FM_LOG ("fm: f_size -> %u", m_nOperationSize);

	FM_LOG ("fm: f_open write %s", pDestination);
	nResult = f_open (&m_OperationDestination, pDestination,
			  FA_WRITE | FA_CREATE_ALWAYS);
	FM_LOG ("fm: f_open write -> %d", nResult);
	if (nResult != FR_OK)
	{
		if (IsStorageFailure (nResult) && IsUSBPath (pDestination))
		{
			m_bStorageError = TRUE;
			RecoverUSB ();
		}
		if (!IsUSBPath (pSource))
		{
			f_close (&m_OperationSource);
		}
		return FALSE;
	}

	m_pOperationBuffer = new u8[FILE_MANAGER_COPY_CHUNK];
	if (m_pOperationBuffer == 0)
	{
		FM_LOG ("fm: f_close both after alloc failure");
		f_close (&m_OperationSource);
		f_close (&m_OperationDestination);
		FM_LOG ("fm: f_unlink %s", pDestination);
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

	FM_LOG ("fm: FinishFileOperation cancel=%d",
					  bCancelled);

	if (m_bStorageError)
	{
		/*
		 * A failed USB transfer must not be followed by close, unlink or
		 * relist traffic on that volume.  Invalidate it and leave the partial
		 * destination alone.
		 */
		if (!IsUSBPath (m_OperationDestinationPath))
		{
			f_close (&m_OperationDestination);
		}
		if (!IsUSBPath (m_OperationSourcePath))
		{
			f_close (&m_OperationSource);
		}
		delete[] m_pOperationBuffer;
		m_pOperationBuffer = 0;
		RecoverUSB ();

		m_bOperation = FALSE;
		m_bOperationCancel = FALSE;
		snprintf (m_Message, sizeof m_Message,
			  "USB storage error - operation stopped");
		m_nMessageFrames = 100;
		LoadPanel (m_Panels[0]);
		LoadPanel (m_Panels[1]);
		return;
	}

	FRESULT nResult = f_close (&m_OperationDestination);
	FM_LOG ("fm: f_close destination -> %d", nResult);
	FM_LOG ("fm: f_close source");
	nResult = f_close (&m_OperationSource);
	FM_LOG ("fm: f_close source -> %d", nResult);
	delete[] m_pOperationBuffer;
	m_pOperationBuffer = 0;

	if (bCancelled)
	{
		FM_LOG ("fm: f_unlink %s",
						  m_OperationDestinationPath);
		nResult = f_unlink (m_OperationDestinationPath);
		FM_LOG ("fm: f_unlink -> %d", nResult);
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
		if (Panel.nCursor == 0 || Panel.nCursor >= Panel.nViewCount)
		{
			return FALSE;
		}

		nFirst = Panel.pView[Panel.nCursor];
		return TRUE;
	}

	nFirst = 1;
	return TRUE;
}

void CFileManager::ResumePending (void)
{
	if (!m_bPendingActive || m_nPendingCount == 0)
	{
		m_bPendingActive = FALSE;
		return;
	}

	FM_LOG ("fm: ResumePending count=%u move=%d",
					  m_nPendingCount, m_bPendingMove);
	m_bStorageError = FALSE;
	m_bUSBRecoveryAttempted = FALSE;

	unsigned nTotalFiles = 0;
	for (unsigned i = 0; i < m_nPendingCount; i++)
	{
		nTotalFiles += m_Pending[i].bDirectory
			     ? CountTreeFiles (m_Pending[i].Source)
			     : 1;
	}

	BeginBusy (m_bPendingMove ? "Moving files" : "Copying files",
		   nTotalFiles);

	unsigned nDone = 0;
	boolean bOK = TRUE;
	for (unsigned i = 0; i < m_nPendingCount; i++)
	{
		if (CheckCancel ())
		{
			bOK = FALSE;
			break;
		}

		TPendingCopy &Item = m_Pending[i];
		FM_LOG ("fm: pending %u %s -> %s",
						  i, Item.Source, Item.Destination);
		if (Item.bDirectory)
		{
			bOK = CopyDirectory (Item.Source, Item.Destination);
		}
		else
		{
			bOK = CopyFile (Item.Source, Item.Destination);
			if (bOK && m_bPendingMove)
			{
				m_bSuppressDeleteProgress = TRUE;
				bOK = DeletePath (Item.Source);
				m_bSuppressDeleteProgress = FALSE;
			}
		}

		if (!bOK)
		{
			FM_LOG ("fm: pending failed at %u", i);
			break;
		}
		nDone++;
		if (!Item.bDirectory)
		{
			BusyStep ();
		}
	}

	m_bPendingActive = FALSE;
	EndBusy ();
	if (m_bBusyCancel)
	{
		snprintf (m_Message, sizeof m_Message, "%s cancelled",
			  m_bPendingMove ? "Move" : "Copy");
	}
	else
	{
		snprintf (m_Message, sizeof m_Message, "%s: %u item(s) %s",
			  m_bPendingMove ? "Move" : "Copy", nDone,
			  bOK ? "done" : "failed");
	}
	m_nMessageFrames = 100;
	LoadPanel (m_Panels[0]);
	LoadPanel (m_Panels[1]);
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
		if (m_bPendingActive)
		{
			ResumePending ();
			return TRUE;
		}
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
		m_bPendingActive = FALSE;
		snprintf (m_Message, sizeof m_Message, "Skipped %s",
			  m_ConfirmName);
		m_nMessageFrames = 100;
		return TRUE;
	}

	if (nKey == ATARI_KEY_ESCAPE)
	{
		m_bConfirm = FALSE;
		m_bPendingActive = FALSE;
		snprintf (m_Message, sizeof m_Message, "Cancelled");
		m_nMessageFrames = 100;
		return TRUE;
	}

	return TRUE;
}

boolean CFileManager::CopyFromAtr (void)
{
	m_bStorageError = FALSE;
	m_bUSBRecoveryAttempted = FALSE;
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

	unsigned nTotalFiles = 0;
	for (unsigned i = bAnySelected ? 1 : nFirst; i < nLast; i++)
	{
		if (bAnySelected && !SourcePanel.pEntries[i].bSelected)
		{
			continue;
		}
		if (strcmp (SourcePanel.pEntries[i].pName, "..") != 0
		    && SourcePanel.pEntries[i].Kind != FileKindDirectory)
		{
			nTotalFiles++;
		}
	}

	BeginBusy ("Copying from ATR", nTotalFiles);

	for (unsigned i = bAnySelected ? 1 : nFirst; i < nLast; i++)
	{
		if (CheckCancel ())
		{
			EndBusy ();
			snprintf (m_Message, sizeof m_Message, "Copy cancelled");
			m_nMessageFrames = 100;
			return FALSE;
		}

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
		if (!MakeChildPath (Destination, sizeof Destination,
				    DestinationPanel.Directory, Entry.pName)
		    || Destination[0] == '\0')
		{
			EndBusy ();
			snprintf (m_Message, sizeof m_Message,
				  "Destination path is too long");
			m_nMessageFrames = 100;
			return FALSE;
		}

		FILINFO Existing;
		Existing.fattrib = 0;
		FM_LOG ("fm: f_stat %s", Destination);
		FRESULT nResult = f_stat (Destination, &Existing);
		FM_LOG ("fm: f_stat -> %d attr=0x%02x",
						  nResult, Existing.fattrib);
		if (IsStorageFailure (nResult) && IsUSBPath (Destination))
		{
			m_bStorageError = TRUE;
			RecoverUSB ();
			EndBusy ();
			snprintf (m_Message, sizeof m_Message,
				  "USB storage error - operation stopped");
			m_nMessageFrames = 100;
			return FALSE;
		}
		if (nResult == FR_OK)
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

	m_bStorageError = FALSE;
	m_bUSBRecoveryAttempted = FALSE;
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

	unsigned nTotalFiles = 0;
	boolean bNeedBusy = nSelected > 1;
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
			bNeedBusy = TRUE;
			nTotalFiles += CountTreeFiles (Entry.Path);
		}
		else
		{
			nTotalFiles++;
		}
	}

	if (bNeedBusy)
	{
		BeginBusy (bMove ? "Moving files" : "Copying files", nTotalFiles);
	}

	for (unsigned i = bAnySelected ? 1 : nFirst; i < nLast; i++)
	{
		if (CheckCancel ())
		{
			bAll = FALSE;
			break;
		}

		TEntry &Entry = SourcePanel.pEntries[i];
		if (bAnySelected && !Entry.bSelected)
		{
			continue;
		}

		if (strcmp (Entry.pName, "..") == 0)
		{
			continue;
		}

		char Destination[STORAGE_PATH_MAX];
		if (!MakeChildPath (Destination, sizeof Destination,
				    DestinationPanel.Directory, Entry.pName)
		    || Destination[0] == '\0')
		{
			EndBusy ();
			snprintf (m_Message, sizeof m_Message,
				  "Destination path is too long");
			m_nMessageFrames = 100;
			bAll = FALSE;
			break;
		}

		if (SamePath (Entry.Path, Destination))
		{
			EndBusy ();
			snprintf (m_Message, sizeof m_Message,
				  "Source and destination are the same");
			m_nMessageFrames = 100;
			bAll = FALSE;
			break;
		}
		if (Entry.Kind == FileKindDirectory
		    && PathWithin (Entry.Path, Destination))
		{
			EndBusy ();
			snprintf (m_Message, sizeof m_Message,
				  "Destination is inside the source directory");
			m_nMessageFrames = 100;
			bAll = FALSE;
			break;
		}

		FILINFO Existing;
		Existing.fattrib = 0;
		FM_LOG ("fm: f_stat %s", Destination);
		FRESULT nResult = f_stat (Destination, &Existing);
		FM_LOG ("fm: f_stat -> %d attr=0x%02x",
						  nResult, Existing.fattrib);
		if (IsStorageFailure (nResult)
		    && (IsUSBPath (Destination)
			|| IsUSBPath (SourcePanel.Directory)))
		{
			m_bStorageError = TRUE;
			RecoverUSB ();
			EndBusy ();
			snprintf (m_Message, sizeof m_Message,
				  "USB storage error - operation stopped");
			m_nMessageFrames = 100;
			bAll = FALSE;
			break;
		}
		boolean bDestinationExists = nResult == FR_OK;
		if (bDestinationExists)
		{
			if (Entry.Kind == FileKindDirectory)
			{
				if ((Existing.fattrib & AM_DIR) == 0)
				{
					EndBusy ();
					snprintf (m_Message, sizeof m_Message,
						  "%s is not a directory",
						  Entry.pName);
					m_nMessageFrames = 100;
					bAll = FALSE;
					break;
				}
				/* Directory merge is allowed. */
			}
			else
			{
				if ((Existing.fattrib & AM_DIR) != 0)
				{
					EndBusy ();
					snprintf (m_Message, sizeof m_Message,
						  "%s is a directory", Entry.pName);
					m_nMessageFrames = 100;
					bAll = FALSE;
					break;
				}

				m_nPendingCount = 0;
				if (nSelected > 1)
				{
					for (unsigned j = i;
					     j < SourcePanel.nCount
					     && m_nPendingCount < FILE_MANAGER_MAX_PENDING;
					     j++)
					{
						if (!SourcePanel.pEntries[j].bSelected)
						{
							continue;
						}
						TPendingCopy &Pending =
							m_Pending[m_nPendingCount];
						if (!MakeChildPath (Pending.Source,
								    sizeof Pending.Source,
								    SourcePanel.Directory,
								    SourcePanel.pEntries[j].pName)
						    || !MakeChildPath (Pending.Destination,
								       sizeof Pending.Destination,
								       DestinationPanel.Directory,
								       SourcePanel.pEntries[j].pName))
						{
							m_nPendingCount = 0;
							break;
						}
						CopyString (Pending.Name, sizeof Pending.Name,
							    SourcePanel.pEntries[j].pName);
						Pending.bDirectory =
							SourcePanel.pEntries[j].Kind
							== FileKindDirectory;
						m_nPendingCount++;
					}
				}
				m_bPendingActive = m_nPendingCount > 0;
				m_bPendingMove = bMove;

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
				m_bSuppressDeleteProgress = TRUE;
				bOK = DeletePath (Entry.Path);
				m_bSuppressDeleteProgress = FALSE;
			}
		}

		if (!bOK)
		{
			bAll = FALSE;
			break;
		}

		if (m_bBusy && Entry.Kind != FileKindDirectory)
		{
			BusyStep ();
		}
		nDone++;
	}

	if (m_bBusy)
	{
		EndBusy ();
	}

	if (m_bBusyCancel)
	{
		snprintf (m_Message, sizeof m_Message, "%s cancelled",
			  bMove ? "Move" : "Copy");
	}
	else
	{
		snprintf (m_Message, sizeof m_Message, "%s: %u item(s) %s",
			  bMove ? "Move" : "Copy", nDone,
			  bAll ? "done" : "failed");
	}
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

	m_bStorageError = FALSE;
	m_bUSBRecoveryAttempted = FALSE;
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

	unsigned nTotalFiles = 0;
	for (unsigned i = bAnySelected ? 1 : nFirst; i < nLast; i++)
	{
		if (bAnySelected && !Panel.pEntries[i].bSelected)
		{
			continue;
		}
		if (strcmp (Panel.pEntries[i].pName, "..") == 0)
		{
			continue;
		}
		if (Panel.pEntries[i].Kind == FileKindDirectory)
		{
			nTotalFiles += CountTreeFiles (Panel.pEntries[i].Path);
		}
		else
		{
			nTotalFiles++;
		}
	}

	BeginBusy ("Deleting files", nTotalFiles);

	for (unsigned i = bAnySelected ? 1 : nFirst; i < nLast; i++)
	{
		if (CheckCancel ())
		{
			bOK = FALSE;
			break;
		}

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
	if (m_bBusyCancel)
	{
		snprintf (m_Message, sizeof m_Message, "Delete cancelled");
	}
	else
	{
		snprintf (m_Message, sizeof m_Message,
			  "Delete: %u item(s) %s", nDone,
			  bOK ? "done" : "failed");
	}
	m_nMessageFrames = 100;
	LoadPanel (Panel);
	return bOK;
}

void CFileManager::StartCreate (void)
{
	TPanel &Panel = m_Panels[m_nActive];

	if (Panel.pAtr != 0)
	{
		snprintf (m_Message, sizeof m_Message,
			  "Cannot create inside an ATR");
		m_nMessageFrames = 100;
		return;
	}

	m_CreateStage = CreateType;
	m_CreateIsDisk = FALSE;
	m_bCreateFresh = TRUE;
	CopyString (m_CreateName, sizeof m_CreateName, "blank");
	m_CreateError[0] = '\0';
	m_nCreateSizeKB = 180;
	m_nCreateFormat = AtrCreateUnformatted;
	m_nMessageFrames = 0;
}

void CFileManager::StartCreateDirectory (void)
{
	TPanel &Panel = m_Panels[m_nActive];

	if (Panel.pAtr != 0)
	{
		snprintf (m_Message, sizeof m_Message,
			  "Cannot create a directory inside an ATR");
		m_nMessageFrames = 100;
		return;
	}

	m_CreateStage = CreateDirectory;
	m_CreateIsDisk = FALSE;
	m_bCreateFresh = FALSE;
	m_CreateName[0] = '\0';
	m_CreateError[0] = '\0';
	m_nMessageFrames = 0;
}

void CFileManager::CancelCreate (void)
{
	m_CreateStage = CreateNone;
	m_CreateError[0] = '\0';
	m_bCreateFresh = FALSE;
}

boolean CFileManager::MakeCreatePath (char *pPath, unsigned nSize)
{
	char Base[STORAGE_NAME_MAX];
	CopyString (Base, sizeof Base, m_CreateName);

	size_t nLength = strlen (Base);
	while (nLength > 0 && Base[nLength - 1] == ' ')
	{
		Base[--nLength] = '\0';
	}

	const char *pExtension = m_CreateIsDisk ? ".atr" : ".cas";
	size_t nExtension = strlen (pExtension);
	if (nLength > nExtension)
	{
		boolean bSame = TRUE;
		for (size_t i = 0; i < nExtension; i++)
		{
			if (ToLower (Base[nLength - nExtension + i])
			    != ToLower (pExtension[i]))
			{
				bSame = FALSE;
				break;
			}
		}
		if (bSame)
		{
			Base[nLength - nExtension] = '\0';
			nLength -= nExtension;
		}
	}

	if (nLength == 0 || strcmp (Base, ".") == 0 || strcmp (Base, "..") == 0)
	{
		return FALSE;
	}

	for (const char *p = Base; *p != '\0'; p++)
	{
		if (*p == '/' || *p == '\\' || *p == ':' || *p == '*'
		    || *p == '?' || *p == '"' || *p == '<' || *p == '>'
		    || *p == '|' || (unsigned char) *p < 32)
		{
			return FALSE;
		}
	}

	char Name[STORAGE_NAME_MAX];
	snprintf (Name, sizeof Name, "%s%s", Base, pExtension);

	TPanel &Panel = m_Panels[m_nActive];
	if (!MakeChildPath (pPath, nSize, Panel.Directory, Name))
	{
		return FALSE;
	}

	FILINFO Info;
	return f_stat (pPath, &Info) == FR_NO_FILE;
}

boolean CFileManager::MakeDirectoryPath (char *pPath, unsigned nSize)
{
	char Name[STORAGE_NAME_MAX];
	CopyString (Name, sizeof Name, m_CreateName);

	size_t nLength = strlen (Name);
	while (nLength > 0 && Name[nLength - 1] == ' ')
	{
		Name[--nLength] = '\0';
	}

	if (nLength == 0 || strcmp (Name, ".") == 0 || strcmp (Name, "..") == 0)
	{
		return FALSE;
	}

	for (const char *p = Name; *p != '\0'; p++)
	{
		if (*p == '/' || *p == '\\' || *p == ':' || *p == '*'
		    || *p == '?' || *p == '"' || *p == '<' || *p == '>'
		    || *p == '|' || (unsigned char) *p < 32)
		{
			return FALSE;
		}
	}

	TPanel &Panel = m_Panels[m_nActive];
	if (!MakeChildPath (pPath, nSize, Panel.Directory, Name))
	{
		return FALSE;
	}

	FILINFO Info;
	return f_stat (pPath, &Info) == FR_NO_FILE;
}

boolean CFileManager::HandleCreateKey (int nKey, char c)
{
	if (nKey == ATARI_KEY_ESCAPE)
	{
		CancelCreate ();
		return TRUE;
	}

	switch (m_CreateStage)
	{
	case CreateType:
		if (c == 'C' || c == 'c')
		{
			m_CreateIsDisk = FALSE;
			m_CreateStage = CreateName;
			m_bCreateFresh = TRUE;
			m_CreateError[0] = '\0';
		}
		else if (c == 'D' || c == 'd')
		{
			m_CreateIsDisk = TRUE;
			m_CreateStage = CreateName;
			m_bCreateFresh = TRUE;
			m_CreateError[0] = '\0';
		}
		return TRUE;

	case CreateName:
		if (c == 8 || nKey == ATARI_KEY_BACKSPACE
		    || nKey == ATARI_KEY_DELETE_CHAR)
		{
			size_t nLength = strlen (m_CreateName);
			if (nLength > 0)
			{
				m_CreateName[nLength - 1] = '\0';
			}
			m_bCreateFresh = FALSE;
			m_CreateError[0] = '\0';
			return TRUE;
		}

		if (c != 0)
		{
			if (m_bCreateFresh)
			{
				m_CreateName[0] = '\0';
				m_bCreateFresh = FALSE;
			}

			size_t nLength = strlen (m_CreateName);
			if (nLength < sizeof m_CreateName - 1)
			{
				m_CreateName[nLength] = c;
				m_CreateName[nLength + 1] = '\0';
			}
			m_CreateError[0] = '\0';
			return TRUE;
		}

		if (nKey == ATARI_KEY_RETURN)
		{
			char Path[STORAGE_PATH_MAX];
			if (!MakeCreatePath (Path, sizeof Path))
			{
				CopyString (m_CreateError, sizeof m_CreateError,
					    "Invalid or existing name");
				return TRUE;
			}

			if (m_CreateIsDisk)
			{
				m_CreateStage = CreateSize;
				m_nCreateSizeKB = 180;
			}
			else
			{
				FinishCreate ();
			}
		}
		return TRUE;

	case CreateSize:
		if (c == '1')
		{
			m_nCreateSizeKB = 180;
			m_CreateError[0] = '\0';
		}
		else if (c == '2')
		{
			m_nCreateSizeKB = 360;
			m_CreateError[0] = '\0';
		}
		else if (nKey == ATARI_KEY_RETURN)
		{
			m_CreateStage = CreateFormat;
			m_nCreateFormat = AtrCreateUnformatted;
			m_CreateError[0] = '\0';
		}
		return TRUE;

	case CreateFormat:
		if (c == 'U' || c == 'u')
		{
			m_nCreateFormat = AtrCreateUnformatted;
			m_CreateError[0] = '\0';
		}
		else if (c == 'S' || c == 's')
		{
			m_nCreateFormat = AtrCreateSparta;
			m_CreateError[0] = '\0';
		}
		else if (c == 'M' || c == 'm')
		{
			m_nCreateFormat = AtrCreateMyDos;
			m_CreateError[0] = '\0';
		}
		else if (nKey == ATARI_KEY_RETURN)
		{
			FinishCreate ();
		}
		return TRUE;

	case CreateDirectory:
		if (c == 8 || nKey == ATARI_KEY_BACKSPACE
		    || nKey == ATARI_KEY_DELETE_CHAR)
		{
			size_t nLength = strlen (m_CreateName);
			if (nLength > 0)
			{
				m_CreateName[nLength - 1] = '\0';
			}
			m_CreateError[0] = '\0';
			return TRUE;
		}

		if (c != 0)
		{
			size_t nLength = strlen (m_CreateName);
			if (nLength < sizeof m_CreateName - 1)
			{
				m_CreateName[nLength] = c;
				m_CreateName[nLength + 1] = '\0';
			}
			m_CreateError[0] = '\0';
			return TRUE;
		}

		if (nKey == ATARI_KEY_RETURN)
		{
			FinishCreateDirectory ();
		}
		return TRUE;

	default:
		return TRUE;
	}
}

void CFileManager::FinishCreate (void)
{
	char Path[STORAGE_PATH_MAX];
	if (!MakeCreatePath (Path, sizeof Path))
	{
		CopyString (m_CreateError, sizeof m_CreateError,
			    "Invalid or existing name");
		return;
	}

	boolean bOK;
	if (m_CreateIsDisk)
	{
		bOK = AtrCreateDisk (Path, m_nCreateSizeKB,
				     (TAtrCreateFormat) m_nCreateFormat);
	}
	else
	{
		bOK = AtrCreateCassette (Path);
	}

	if (!bOK)
	{
		CopyString (m_CreateError, sizeof m_CreateError,
			    "Could not create the image");
		return;
	}

	char Name[STORAGE_NAME_MAX];
	CopyString (Name, sizeof Name, BaseName (Path));
	CancelCreate ();
	snprintf (m_Message, sizeof m_Message, "Created %s", Name);
	m_nMessageFrames = 100;

	TPanel &Panel = m_Panels[m_nActive];
	LoadPanel (Panel);
	SetCursorToPath (Panel, Path);
}

void CFileManager::FinishCreateDirectory (void)
{
	char Path[STORAGE_PATH_MAX];
	if (!MakeDirectoryPath (Path, sizeof Path))
	{
		CopyString (m_CreateError, sizeof m_CreateError,
			    "Invalid or existing name");
		return;
	}

	if (f_mkdir (Path) != FR_OK)
	{
		CopyString (m_CreateError, sizeof m_CreateError,
			    "Could not create directory");
		return;
	}

	char Name[STORAGE_NAME_MAX];
	CopyString (Name, sizeof Name, BaseName (Path));
	CancelCreate ();
	snprintf (m_Message, sizeof m_Message, "Created directory: %s", Name);
	m_nMessageFrames = 100;

	TPanel &Panel = m_Panels[m_nActive];
	LoadPanel (Panel);
	SetCursorToPath (Panel, Path);
}

void CFileManager::CancelRename (void)
{
	m_bRename = FALSE;
	m_nRenameLength = 0;
	m_nRenameCursor = 0;
	m_RenameError[0] = '\0';
	m_RenameSource[0] = '\0';
	m_nRepeatKey = ATARI_KEY_NONE;
}

void CFileManager::StartRename (void)
{
	TPanel &Panel = m_Panels[m_nActive];
	m_nMessageFrames = 0;

	if (Panel.pAtr != 0)
	{
		snprintf (m_Message, sizeof m_Message,
			  "Cannot rename items inside a disk image");
		m_nMessageFrames = 100;
		return;
	}

	if (Panel.nCursor == 0 || Panel.nCursor >= Panel.nViewCount)
	{
		snprintf (m_Message, sizeof m_Message,
			  "Select a file or directory to rename");
		m_nMessageFrames = 100;
		return;
	}

	TEntry &Entry = EntryAt (Panel, Panel.nCursor);
	TPanel &Other = m_Panels[m_nActive == 0 ? 1 : 0];
	boolean bInUse = Other.pAtr != 0 && SamePath (Other.AtrPath, Entry.Path);
	if (!bInUse && Entry.Kind == FileKindDirectory)
	{
		bInUse = PathWithin (Entry.Path, Other.Directory)
			 || (Other.pAtr != 0
			     && PathWithin (Entry.Path, Other.AtrPath));
	}
	if (bInUse)
	{
		snprintf (m_Message, sizeof m_Message,
			  "Item is in use in the other panel");
		m_nMessageFrames = 100;
		return;
	}

	CopyString (m_RenameName, sizeof m_RenameName, Entry.pName);
	m_nRenameLength = (unsigned) strlen (m_RenameName);
	m_nRenameCursor = m_nRenameLength;
	CopyString (m_RenameSource, sizeof m_RenameSource, Entry.Path);
	m_RenameError[0] = '\0';
	m_bRename = TRUE;
	m_nRepeatKey = ATARI_KEY_NONE;
}

void CFileManager::SubmitRename (void)
{
	TPanel &Panel = m_Panels[m_nActive];
	m_RenameError[0] = '\0';

	if (m_nRenameLength == 0)
	{
		CopyString (m_RenameError, sizeof m_RenameError,
			    "Name cannot be empty");
		return;
	}
	if (   strcmp (m_RenameName, ".") == 0
	    || strcmp (m_RenameName, "..") == 0)
	{
		CopyString (m_RenameError, sizeof m_RenameError,
			    "That name is reserved");
		return;
	}

	for (unsigned i = 0; i < m_nRenameLength; i++)
	{
		unsigned char c = (unsigned char) m_RenameName[i];
		if (c < 32 || c == '<' || c == '>' || c == ':' || c == '"'
		    || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*')
		{
			CopyString (m_RenameError, sizeof m_RenameError,
				    "Invalid character in name");
			return;
		}
	}
	if (   m_RenameName[m_nRenameLength - 1] == ' '
	    || m_RenameName[m_nRenameLength - 1] == '.')
	{
		CopyString (m_RenameError, sizeof m_RenameError,
			    "Name cannot end with a space or dot");
		return;
	}

	char OldPath[STORAGE_PATH_MAX];
	CopyString (OldPath, sizeof OldPath, m_RenameSource);
	char NewPath[STORAGE_PATH_MAX];
	if (!MakeChildPath (NewPath, sizeof NewPath, Panel.Directory,
			    m_RenameName))
	{
		CopyString (m_RenameError, sizeof m_RenameError,
			    "Name or path is too long");
		return;
	}
	if (strcmp (OldPath, NewPath) == 0)
	{
		CancelRename ();
		return;
	}
	if (!SamePath (OldPath, NewPath) && CAtariStorage::FileExists (NewPath))
	{
		CopyString (m_RenameError, sizeof m_RenameError,
			    "A file or directory with that name exists");
		return;
	}

	char OtherDirectory[STORAGE_PATH_MAX];
	CopyString (OtherDirectory, sizeof OtherDirectory,
		    m_Panels[m_nActive == 0 ? 1 : 0].Directory);
	boolean bOtherInSameDirectory =
		SamePath (OtherDirectory, Panel.Directory);
	char OtherCursor[STORAGE_PATH_MAX];
	OtherCursor[0] = '\0';
	TPanel &Other = m_Panels[m_nActive == 0 ? 1 : 0];
	if (Other.nCursor < Other.nViewCount)
	{
		CopyString (OtherCursor, sizeof OtherCursor,
			    EntryAt (Other, Other.nCursor).Path);
	}

	if (!CAtariStorage::Rename (OldPath, NewPath))
	{
		CopyString (m_RenameError, sizeof m_RenameError,
			    "Rename failed");
		return;
	}

	for (unsigned i = 0; i < Panel.nCount; i++)
	{
		Panel.pEntries[i].bSelected = FALSE;
	}

	m_bRename = FALSE;
	m_RenameError[0] = '\0';
	m_nRenameLength = 0;
	m_nRenameCursor = 0;
	m_RenameSource[0] = '\0';
	m_nRepeatKey = ATARI_KEY_NONE;
	m_nMessageFrames = 0;

	unsigned nActive = m_nActive;
	LoadPanel (m_Panels[0]);
	LoadPanel (m_Panels[1]);
	SetCursorToPath (m_Panels[nActive], NewPath);
	if (OtherCursor[0] != '\0')
	{
		TPanel &OtherPanel = m_Panels[nActive == 0 ? 1 : 0];
		SetCursorToPath (OtherPanel,
				 bOtherInSameDirectory
				 && SamePath (OtherCursor, OldPath)
				 ? NewPath : OtherCursor);
	}
	snprintf (m_Message, sizeof m_Message, "Renamed to %s",
		  BaseName (NewPath));
	m_nMessageFrames = 100;
}

boolean CFileManager::HandleRenameKey (int nKey, char c)
{
	if (nKey == ATARI_KEY_ESCAPE)
	{
		CancelRename ();
		return TRUE;
	}
	if (nKey == ATARI_KEY_RETURN)
	{
		m_nRepeatKey = ATARI_KEY_NONE;
		SubmitRename ();
		return TRUE;
	}
	if (nKey == ATARI_KEY_LEFT)
	{
		if (m_nRenameCursor > 0)
		{
			m_nRenameCursor--;
		}
		m_RenameError[0] = '\0';
		m_nRepeatKey = ATARI_KEY_LEFT;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;
	}
	if (nKey == ATARI_KEY_RIGHT)
	{
		if (m_nRenameCursor < m_nRenameLength)
		{
			m_nRenameCursor++;
		}
		m_RenameError[0] = '\0';
		m_nRepeatKey = ATARI_KEY_RIGHT;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;
	}
	if (nKey == ATARI_KEY_BACKSPACE || c == 8)
	{
		if (m_nRenameCursor > 0)
		{
			memmove (m_RenameName + m_nRenameCursor - 1,
				 m_RenameName + m_nRenameCursor,
				 m_nRenameLength - m_nRenameCursor + 1);
			m_nRenameCursor--;
			m_nRenameLength--;
		}
		m_RenameError[0] = '\0';
		m_nRepeatKey = ATARI_KEY_BACKSPACE;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;
	}
	if (nKey == ATARI_KEY_DELETE_CHAR)
	{
		if (m_nRenameCursor < m_nRenameLength)
		{
			memmove (m_RenameName + m_nRenameCursor,
				 m_RenameName + m_nRenameCursor + 1,
				 m_nRenameLength - m_nRenameCursor);
			m_nRenameLength--;
		}
		m_RenameError[0] = '\0';
		m_nRepeatKey = ATARI_KEY_DELETE_CHAR;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;
	}

	m_nRepeatKey = ATARI_KEY_NONE;
	unsigned char u = (unsigned char) c;
	if (u >= 32 && u != 127 && m_nRenameLength + 1 < sizeof m_RenameName)
	{
		memmove (m_RenameName + m_nRenameCursor + 1,
			 m_RenameName + m_nRenameCursor,
			 m_nRenameLength - m_nRenameCursor + 1);
		m_RenameName[m_nRenameCursor++] = c;
		m_nRenameLength++;
		m_RenameError[0] = '\0';
	}
	return TRUE;
}

void CFileManager::DrawRenamePrompt (void)
{
	if (!m_bRename || m_pVideo == 0)
	{
		return;
	}

	unsigned nCharWidth = m_pVideo->GetTextWidth ();
	if (nCharWidth == 0)
	{
		return;
	}
	const char *pPrefix = "Rename: ";
	unsigned nPrefix = (unsigned) strlen (pPrefix);
	unsigned nAvailable = (m_Layout.Viewport.Width
			       - 2 * m_Layout.nInset) / nCharWidth;
	unsigned nSlots = nAvailable > nPrefix + 1
			? nAvailable - nPrefix - 1 : 1;
	unsigned nStart = m_nRenameCursor >= nSlots
			? m_nRenameCursor - nSlots + 1 : 0;
	unsigned nX = m_Layout.Viewport.X + m_Layout.nInset;
	unsigned nY = m_Layout.Viewport.Y + m_Layout.Viewport.Height
		      - m_Layout.nFooterHeight - m_Layout.nLineHeight
		      - OsdScalePixels (4, m_Layout.nLineHeight);

	m_pVideo->DrawText (nX, nY, ATARI_COLOR_TITLE, pPrefix);
	nX += nPrefix * nCharWidth;

	for (unsigned i = nStart; i <= m_nRenameLength && i < nStart + nSlots; i++)
	{
		char c = i < m_nRenameLength ? m_RenameName[i] : ' ';
		if (i == m_nRenameCursor)
		{
			m_pVideo->DrawInverseChar (nX, nY, m_Theme.Light,
						   m_Theme.Dark, c);
		}
		else if (i < m_nRenameLength)
		{
			char Text[2] = { c, '\0' };
			m_pVideo->DrawText (nX, nY, ATARI_COLOR_TITLE, Text);
		}
		nX += nCharWidth;
	}
}

void CFileManager::DrawCreatePrompt (void)
{
	if (m_CreateStage == CreateNone || m_pVideo == 0)
	{
		return;
	}

	char Text[180];
	switch (m_CreateStage)
	{
	case CreateType:
		CopyString (Text, sizeof Text,
			    "Create: C=cassette  D=disk  Esc=cancel");
		break;

	case CreateName:
		snprintf (Text, sizeof Text, "Name: %s%s  Enter=%s  Esc=cancel",
			  m_CreateName[0] != '\0' ? m_CreateName : "_",
			  m_CreateIsDisk ? ".atr" : ".cas",
			  m_CreateIsDisk ? "next" : "create");
		break;

	case CreateSize:
		snprintf (Text, sizeof Text,
			  "Disk size:  1=180 kB  2=360 kB  [%u]  "
			  "Enter=accept  Esc=cancel", m_nCreateSizeKB);
		break;

	case CreateFormat:
		snprintf (Text, sizeof Text,
			  "Format:  U=unformatted  S=SpartaDOS  M=MyDOS  [%c]  "
			  "Enter=create  Esc=cancel",
			  m_nCreateFormat == AtrCreateSparta ? 'S'
			  : m_nCreateFormat == AtrCreateMyDos ? 'M' : 'U');
		break;

	case CreateDirectory:
		snprintf (Text, sizeof Text,
			  "Directory: %s  Enter=create  Esc=cancel",
			  m_CreateName[0] != '\0' ? m_CreateName : "_");
		break;

	default:
		return;
	}

	if (m_CreateError[0] != '\0')
	{
		snprintf (Text + strlen (Text),
			  sizeof Text - strlen (Text), "  %s", m_CreateError);
	}

	OsdTruncateToWidth (m_pVideo, Text,
			    m_Layout.Viewport.Width
			    - OsdScalePixels (8, m_Layout.nLineHeight));

	m_pVideo->DrawText (m_Layout.Viewport.X + m_Layout.nInset,
			    m_Layout.Viewport.Y + m_Layout.Viewport.Height - m_Layout.nFooterHeight
			    - m_Layout.nLineHeight
			    - OsdScalePixels (4, m_Layout.nLineHeight),
			    ATARI_COLOR_TITLE, Text);
}

boolean CFileManager::HandleKeyEvent (int nKey, boolean bPressed,
				      boolean bShift, boolean bControl, char c)
{
	(void) bShift;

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

	if (m_CreateStage != CreateNone)
	{
		if (bPressed)
		{
			HandleCreateKey (nKey, c);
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

	if (m_bHelp)
	{
		if (nKey == ATARI_KEY_RETURN || nKey == ATARI_KEY_ESCAPE)
		{
			m_bHelp = FALSE;
			m_nRepeatKey = ATARI_KEY_NONE;
		}
		else if (nKey == ATARI_KEY_UP)
		{
			ScrollHelp (-1);
			m_nRepeatKey = nKey;
			m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
					 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		}
		else if (nKey == ATARI_KEY_DOWN)
		{
			ScrollHelp (1);
			m_nRepeatKey = nKey;
			m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
					 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		}
		else if (nKey == ATARI_KEY_LEFT)
		{
			ScrollHelp (-(int) HelpVisibleRows ());
			m_nRepeatKey = ATARI_KEY_NONE;
		}
		else if (nKey == ATARI_KEY_RIGHT)
		{
			ScrollHelp ((int) HelpVisibleRows ());
			m_nRepeatKey = ATARI_KEY_NONE;
		}
		else
		{
			m_nRepeatKey = ATARI_KEY_NONE;
		}
		return TRUE;
	}

	if (m_bRename)
	{
		HandleRenameKey (nKey, c);
		return TRUE;
	}

	if (m_bViewer)
	{
		HandleViewerKey (nKey, c);
		return TRUE;
	}

	if (m_bFilterEdit)
	{
		HandleFilterKey (nKey, c);
		return TRUE;
	}

	if (!bControl && (c == 'C' || c == 'c'))
	{
		StartCreate ();
		return TRUE;
	}

	if (!bControl && (c == 'H' || c == 'h'))
	{
		m_bHelp = TRUE;
		m_nHelpTop = 0;
		m_nMessageFrames = 0;
		m_nRepeatKey = ATARI_KEY_NONE;
		return TRUE;
	}

	if (!bControl && (c == 'R' || c == 'r'))
	{
		StartRename ();
		return TRUE;
	}

	if (!bControl && (c == 'V' || c == 'v'))
	{
		StartViewer ();
		return TRUE;
	}

	if (!bControl && (c == 'F' || c == 'f'))
	{
		StartFilter ();
		return TRUE;
	}

	if (nKey == ATARI_KEY_SELECT)
	{
		StartCreateDirectory ();
		return TRUE;
	}

	/*
	 * Printable-key input is enabled for the create prompts.  Space and '*'
	 * therefore arrive as characters rather than as ATARI_KEY_* codes, so the
	 * normal selection keys have to be recognised here as well.
	 */
	if (!bControl && c == ' ')
	{
		ToggleSelection ();
		/*
		 * With text input enabled Space arrives as a printable character
		 * (nKey is NONE), not as the ATARI_KEY_SPACE case below.  Its
		 * release still arrives as ATARI_KEY_SPACE, so remember that code
		 * to let the release stop the auto-repeat.
		 */
		m_nRepeatKey = ATARI_KEY_SPACE;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;
	}

	if (c == '*')
	{
		InvertSelection ();
		return TRUE;
	}

	/*
	 * Some keyboard paths deliver the Control line folded into bit 7 of the
	 * key code (AKEY_CTRL), while the menu event also carries bControl.  Accept
	 * either form so Ctrl-1 and Ctrl-2 reach the same handler.
	 */
	int nBaseKey = nKey & 0x7f;
	boolean bCtrlHeld = bControl || (nKey & 0x80) != 0;

	if (bCtrlHeld && nBaseKey == ATARI_KEY_1)
	{
		SetSource (0);
		return TRUE;
	}
	if (bCtrlHeld && nBaseKey == ATARI_KEY_2)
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
		if (m_Panels[m_nActive].nFilterLength > 0)
		{
			ClearFilter (m_Panels[m_nActive]);
			return TRUE;
		}
		if (GoUp ())
		{
			return TRUE;
		}
		Close ();
		return TRUE;

	default:
		return TRUE;
	}
}

boolean CFileManager::ConsumeInputActivity (void)
{
	boolean bActivity = m_bInputActivity;
	m_bInputActivity = FALSE;
	return bActivity;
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
		FM_LOG ("fm: f_read %u", nWanted);
		FRESULT nResult = f_read (&m_OperationSource, m_pOperationBuffer,
					  nWanted, &nRead);
		FM_LOG ("fm: f_read -> %d bytes=%u",
						  nResult, nRead);
		if (nResult != FR_OK || nRead == 0)
		{
			if (nResult != FR_OK && IsStorageFailure (nResult)
			    && IsUSBPath (m_OperationSourcePath))
			{
				m_bStorageError = TRUE;
			}
			FinishFileOperation (m_nOperationDone == 0);
			return TRUE;
		}

		UINT nWritten = 0;
		FM_LOG ("fm: f_write %u", nRead);
		nResult = f_write (&m_OperationDestination, m_pOperationBuffer,
				   nRead, &nWritten);
		FM_LOG ("fm: f_write -> %d written=%u",
						  nResult, nWritten);
		if (nResult != FR_OK || nWritten != nRead)
		{
			if (IsStorageFailure (nResult)
			    && (IsUSBPath (m_OperationDestinationPath)
				|| IsUSBPath (m_OperationSourcePath)))
			{
				m_bStorageError = TRUE;
			}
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
			m_bInputActivity = TRUE;
			if (m_bHelp)
			{
				ScrollHelp (m_nRepeatKey == ATARI_KEY_UP ? -1 : 1);
				m_nRepeatAtTicks = nNow
						 + MSEC2HZ (FILE_MANAGER_REPEAT_INTERVAL_MS);
				return TRUE;
			}
			if (m_bViewer)
			{
				switch (m_nRepeatKey)
				{
				case ATARI_KEY_UP:	ViewerMove (-1); break;
				case ATARI_KEY_DOWN:	ViewerMove (1); break;
				case ATARI_KEY_LEFT:	ViewerPage (-1); break;
				case ATARI_KEY_RIGHT:	ViewerPage (1); break;
				default:		m_nRepeatKey = ATARI_KEY_NONE; break;
				}
				m_nRepeatAtTicks = nNow
						 + MSEC2HZ (FILE_MANAGER_REPEAT_INTERVAL_MS);
				return TRUE;
			}
			if (m_bRename)
			{
				switch (m_nRepeatKey)
				{
				case ATARI_KEY_LEFT:
					HandleRenameKey (ATARI_KEY_LEFT, 0);
					break;
				case ATARI_KEY_RIGHT:
					HandleRenameKey (ATARI_KEY_RIGHT, 0);
					break;
				case ATARI_KEY_BACKSPACE:
					HandleRenameKey (ATARI_KEY_BACKSPACE, 0);
					break;
				case ATARI_KEY_DELETE_CHAR:
					HandleRenameKey (ATARI_KEY_DELETE_CHAR, 0);
					break;
				default:
					m_nRepeatKey = ATARI_KEY_NONE;
					break;
				}
				m_nRepeatAtTicks = nNow
						 + MSEC2HZ (FILE_MANAGER_REPEAT_INTERVAL_MS);
				return TRUE;
			}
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
	unsigned nLine = m_Layout.nLineHeight;
	unsigned nPad2 = OsdScalePixels (2, nLine);
	unsigned nPad4 = OsdScalePixels (4, nLine);
	unsigned nPad8 = OsdScalePixels (8, nLine);
	unsigned nPad16 = OsdScalePixels (16, nLine);
	unsigned nY = m_Layout.Viewport.Y + m_Layout.nHeaderHeight + nPad8;
	unsigned nHeight = m_Layout.Viewport.Height - m_Layout.nHeaderHeight - m_Layout.nFooterHeight
			 - m_Layout.nLineHeight - nPad16;

	TAtariColor Frame = Panel.bActive ? m_Theme.Light : ATARI_COLOR_GREY;
	TAtariColor PanelColor = m_Theme.Dark;

	m_pVideo->DrawRect (x, nY, nWidth, nHeight, PanelColor);
	m_pVideo->DrawRectOutline (x, nY, nWidth, nHeight, Frame);
	if (Panel.bActive)
	{
		m_pVideo->DrawRectOutline (x + nPad2, nY + nPad2,
					   nWidth - nPad2 * 2,
					   nHeight - nPad2 * 2, Frame);
	}

	char Title[STORAGE_PATH_MAX + 96];
	char BaseTitle[STORAGE_PATH_MAX + 32];
	FormatTitle (Panel, BaseTitle, sizeof BaseTitle);
	if (Panel.nFilterLength > 0)
	{
		snprintf (Title, sizeof Title, "[%s] %s",
			  Panel.Filter, BaseTitle);
	}
	else
	{
		CopyString (Title, sizeof Title, BaseTitle);
	}
	OsdTruncateToWidth (m_pVideo, Title, nWidth - nPad16);
	m_pVideo->DrawText (x + nPad8, nY + nPad4, Frame, Title);

	unsigned nRows = VisibleRows ();
	for (unsigned i = 0; i < nRows && Panel.nTop + i < Panel.nViewCount; i++)
	{
		unsigned nIndex = Panel.nTop + i;
		TEntry &Entry = EntryAt (Panel, nIndex);
		unsigned nRowY = nY + m_nPanelHeaderHeight + i * m_Layout.nRowPitch;
		if (nRowY + m_Layout.nRowPitch > nY + nHeight)
		{
			break;
		}

		boolean bActiveCursor = nIndex == Panel.nCursor && Panel.bActive;
		TAtariColor Color = Entry.bSelected ? ATARI_COLOR_TITLE
				  : (bActiveCursor ? ATARI_COLOR_WHITE
						   : ATARI_COLOR_GREY);

		char Line[STORAGE_NAME_MAX + 24];
		const char *pKind = Entry.Kind == FileKindDirectory ? "[DIR] "
				  : Entry.Kind == FileKindAtr ? "[DSK] " : "      ";
		snprintf (Line, sizeof Line, "%s%s", pKind, Entry.pName);
		OsdTruncateToWidth (m_pVideo, Line, nWidth - nPad16);

		TOsdRow Row = {
			{ x, nRowY, nWidth, m_Layout.nRowPitch },
			nPad8,
			nPad4,
			Line,
			0,
			0,
			0,
			Color,
			ATARI_COLOR_GREY,
			m_Theme.Dark,
			ATARI_COLOR_GREY,
			FALSE,
			bActiveCursor
		};
		OsdDrawRow (m_pVideo, Row);
	}
}

void CFileManager::DrawHeader (void)
{
	if (m_pVideo == 0)
	{
		return;
	}

	TOsdBand Band = {
		{ m_Layout.Viewport.X, m_Layout.Viewport.Y,
		  m_Layout.Viewport.Width, m_Layout.nHeaderHeight },
		m_Layout.nHeaderInset, m_Theme.Light, ATARI_COLOR_WHITE
	};
	const char *pTitle = m_pOsdTitle != 0
			   ? m_pOsdTitle : ATARI_OSD_TITLE_XL;
	OsdDrawBand (m_pVideo, Band, &pTitle, 1);
}

static const char *const s_HelpLines[] =
{
	"Up/Down       Move cursor or scroll",
	"Left/Right    Previous/next page",
	"Enter         Open directory or disk image",
	"Tab           Switch panel",
	"Space         Select or deselect",
	"*             Invert selection",
	"Ctrl+1/2      Select SD / USB source",
	"F5            Copy",
	"F6            Move",
	"F7            Create directory",
	"F8            Delete selected or cursor item",
	"C             Create cassette or disk image",
	"R             Rename cursor item",
	"V             View cursor file",
	"F             Filter active panel",
	"H             Show this help",
	"Esc           Clear filter, go up or close",
	"F12           Close the whole OSD",
	"",
	"Rename editor:",
	"Left/Right    Move caret",
	"Backspace     Delete before caret",
	"Delete        Delete at caret",
	"Enter         Accept new name",
	"Esc           Cancel",
	"",
	"Filter:",
	"Type          Add to filter",
	"Backspace     Remove last character",
	"Enter         Accept and leave filter input",
	"Esc           Clear filter and leave input",
	"",
	"Viewer:",
	"1             ATASCII text",
	"2             ASCII text",
	"3             Binary",
	"Up/Down       One content row",
	"Left/Right    Previous/next page",
	"H             Show this help",
	"Esc           Return to File manager"
};

static const unsigned s_nHelpLines =
	sizeof s_HelpLines / sizeof s_HelpLines[0];

const char *CFileManager::FooterText (void) const
{
	if (m_bHelp)
	{
		return "Up/Down scroll  Left/Right page  Enter/Esc close";
	}
	if (m_bRename)
	{
		return m_RenameError[0] != '\0'
			? m_RenameError
			: "Enter rename  Esc cancel  Backspace/Delete edit";
	}
	if (m_bViewer)
	{
		return "1 ATASCII  2 ASCII  3 Binary  H help  Esc quit";
	}
	if (m_bFilterEdit)
	{
		return "Type to filter  Backspace erase  Enter done  Esc clear";
	}
	return "Tab panel  F5 copy  Space select  H help  Esc up";
}

void CFileManager::DrawFooter (void)
{
	if (m_pVideo == 0)
	{
		return;
	}

	const char *pText = FooterText ();
	TOsdBand Band = {
		{ m_Layout.Viewport.X,
		  m_Layout.Viewport.Y + m_Layout.Viewport.Height
			- m_Layout.nFooterHeight,
		  m_Layout.Viewport.Width, m_Layout.nFooterHeight },
		m_Layout.nInset, m_Theme.Light, ATARI_COLOR_WHITE
	};
	char Text[96];
	CopyString (Text, sizeof Text, pText);
	OsdTruncateToWidth (m_pVideo, Text,
			    m_Layout.Viewport.Width - 2 * m_Layout.nInset);
	const char *pLine = Text;
	OsdDrawBand (m_pVideo, Band, &pLine, 1);
}

unsigned CFileManager::HelpVisibleRows (void) const
{
	if (m_pVideo == 0)
	{
		return 0;
	}
	unsigned nLine = m_Layout.nLineHeight;
	unsigned nPad = OsdScalePixels (8, nLine);
	unsigned nTop = m_Layout.nHeaderHeight + OsdScalePixels (16, nLine);
	unsigned nBottom = m_Layout.Viewport.Height - m_Layout.nFooterHeight
			   - nPad;
	unsigned nRows = nBottom > nTop ? (nBottom - nTop) / nLine : 1;
	return nRows > 1 ? nRows - 1 : 1;
}

void CFileManager::ScrollHelp (int nDelta)
{
	unsigned nRows = HelpVisibleRows ();
	int nMax = (int) s_nHelpLines - (int) nRows;
	if (nMax < 0)
	{
		nMax = 0;
	}
	int nTop = (int) m_nHelpTop + nDelta;
	if (nTop < 0) nTop = 0;
	if (nTop > nMax) nTop = nMax;
	m_nHelpTop = (unsigned) nTop;
}

void CFileManager::DrawHelp (void)
{
	if (m_pVideo == 0)
	{
		return;
	}

	unsigned nLine = m_Layout.nLineHeight;
	unsigned nPad = OsdScalePixels (8, nLine);
	unsigned nX = m_Layout.Viewport.X + m_Layout.nInset;
	unsigned nY = m_Layout.Viewport.Y + m_Layout.nHeaderHeight + nPad;
	unsigned nWidth = m_Layout.Viewport.Width - 2 * m_Layout.nInset;
	unsigned nHeight = m_Layout.Viewport.Height - m_Layout.nHeaderHeight
			   - m_Layout.nFooterHeight - 2 * nPad;

	m_pVideo->DrawRect (nX, nY, nWidth, nHeight, m_Theme.Dark);
	m_pVideo->DrawRectOutline (nX, nY, nWidth, nHeight, m_Theme.Light);

	unsigned nRows = HelpVisibleRows ();
	if (m_nHelpTop + nRows > s_nHelpLines)
	{
		m_nHelpTop = s_nHelpLines > nRows ? s_nHelpLines - nRows : 0;
	}

	char Title[96];
	snprintf (Title, sizeof Title,
		  "File Manager shortcuts  %u-%u of %u",
		  m_nHelpTop + 1,
		  m_nHelpTop + nRows < s_nHelpLines
			? m_nHelpTop + nRows : s_nHelpLines,
		  s_nHelpLines);
	unsigned nTextX = nX + nPad;
	unsigned nTextY = nY + OsdScalePixels (6, nLine);
	OsdTruncateToWidth (m_pVideo, Title, nWidth - 2 * nPad);
	m_pVideo->DrawText (nTextX, nTextY, ATARI_COLOR_TITLE, Title);
	nTextY += nLine;

	for (unsigned i = 0; i < nRows; i++)
	{
		unsigned nIndex = m_nHelpTop + i;
		if (nIndex >= s_nHelpLines)
		{
			break;
		}
		char Line[80];
		CopyString (Line, sizeof Line, s_HelpLines[nIndex]);
		OsdTruncateToWidth (m_pVideo, Line, nWidth - 2 * nPad);
		m_pVideo->DrawText (nTextX, nTextY, m_Theme.Light, Line);
		nTextY += nLine;
	}
}

void CFileManager::DrawMessage (void)
{
	if (m_CreateStage != CreateNone)
	{
		DrawCreatePrompt ();
		return;
	}
	if (m_bRename)
	{
		DrawRenamePrompt ();
		return;
	}
	if (m_bViewer || m_bHelp)
	{
		return;
	}
	if (m_bFilterEdit)
	{
		char Text[96];
		snprintf (Text, sizeof Text, "Filter: %s_",
			  m_Panels[m_nActive].Filter);
		OsdTruncateToWidth (m_pVideo, Text,
				    m_Layout.Viewport.Width
				    - OsdScalePixels (8, m_Layout.nLineHeight));
		m_pVideo->DrawText (m_Layout.Viewport.X + m_Layout.nInset,
				    m_Layout.Viewport.Y + m_Layout.Viewport.Height
				    - m_Layout.nFooterHeight - m_Layout.nLineHeight
				    - OsdScalePixels (4, m_Layout.nLineHeight),
				    ATARI_COLOR_TITLE, Text);
		return;
	}

	if ((!m_bConfirm && m_nMessageFrames == 0) || m_pVideo == 0)
	{
		return;
	}

	char Text[sizeof m_Message];
	CopyString (Text, sizeof Text, m_Message);
	OsdTruncateToWidth (m_pVideo, Text,
			    m_Layout.Viewport.Width
			    - OsdScalePixels (8, m_Layout.nLineHeight));

	m_pVideo->DrawText (m_Layout.Viewport.X + m_Layout.nInset,
			    m_Layout.Viewport.Y + m_Layout.Viewport.Height - m_Layout.nFooterHeight
			    - m_Layout.nLineHeight
			    - OsdScalePixels (4, m_Layout.nLineHeight),
			    ATARI_COLOR_TITLE, Text);
}

void CFileManager::DrawProgress (void)
{
	if ((!m_bOperation && !m_bBusy) || m_pVideo == 0)
	{
		return;
	}

	unsigned nLine = m_Layout.nLineHeight;
	unsigned nPad10 = OsdScalePixels (10, nLine);
	unsigned nPad14 = OsdScalePixels (14, nLine);
	unsigned nPad20 = OsdScalePixels (20, nLine);
	unsigned nWidth = m_Layout.Viewport.Width > OsdScalePixels (280, nLine)
			? m_Layout.Viewport.Width - OsdScalePixels (80, nLine)
			: m_Layout.Viewport.Width;
	unsigned nHeight = OsdScalePixels (120, nLine);
	unsigned nX = m_Layout.Viewport.X + (m_Layout.Viewport.Width - nWidth) / 2;
	unsigned nY = m_Layout.Viewport.Y + (m_Layout.Viewport.Height - nHeight) / 2;

	m_pVideo->DrawRect (nX, nY, nWidth, nHeight, m_Theme.Dark);
	m_pVideo->DrawRectOutline (nX, nY, nWidth, nHeight, m_Theme.Light);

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
	m_pVideo->DrawText (nX + nPad10, nY + nPad10, m_Theme.Light, Line);

	unsigned nPercent;
	char Status[80];
	if (m_bBusy)
	{
		nPercent = m_nBusyTotal == 0 ? 100
			 : (unsigned) ((uint64_t) m_nBusyDone * 100
				       / m_nBusyTotal);
		snprintf (Status, sizeof Status, "%u%%  %u/%u files",
			  nPercent, m_nBusyDone, m_nBusyTotal);
	}
	else
	{
		nPercent = m_nOperationSize == 0 ? 100
			 : (unsigned) ((uint64_t) m_nOperationDone * 100
				       / m_nOperationSize);
		snprintf (Status, sizeof Status, "%u%%  Esc cancel", nPercent);
	}

	m_pVideo->DrawText (nX + nPad10, nY + nPad10 + nLine,
			    m_Theme.Light, Status);

	unsigned nBarY = nY + nPad14 + nLine * 2;
	unsigned nBarWidth = nWidth - nPad20;
	unsigned nBarHeight = OsdScalePixels (10, nLine);
	m_pVideo->DrawRect (nX + nPad10, nBarY, nBarWidth, nBarHeight,
			    ATARI_COLOR_GREY);
	if (nPercent > 0)
	{
		m_pVideo->DrawRect (nX + nPad10, nBarY,
				    nBarWidth * nPercent / 100, nBarHeight,
				    ATARI_COLOR_TITLE);
	}
}

unsigned CFileManager::ViewerColumns (void) const
{
	if (m_pVideo == 0)
	{
		return 0;
	}
	unsigned nChar = m_pVideo->GetTextWidth ();
	unsigned nPad = OsdScalePixels (8, m_Layout.nLineHeight);
	unsigned nWidth = m_Layout.Viewport.Width - 2 * m_Layout.nInset;
	return nChar != 0 && nWidth > 2 * nPad
		? (nWidth - 2 * nPad) / nChar : 0;
}

unsigned CFileManager::ViewerBytesPerRow (void) const
{
	unsigned nColumns = ViewerColumns ();
	if (nColumns >= 65) return 16;
	if (nColumns >= 49) return 12;
	if (nColumns >= 33) return 8;
	if (nColumns >= 25) return 6;
	if (nColumns >= 17) return 4;
	return 2;
}

void CFileManager::CloseViewer (void)
{
	if (m_pViewFile != 0)
	{
		ATARI_VFS_Close (m_pViewFile);
		m_pViewFile = 0;
	}
	delete[] m_pViewData;
	m_pViewData = 0;
	delete[] m_pViewBuffer;
	m_pViewBuffer = 0;
	m_nViewBufferOffset = 0;
	m_nViewBufferLength = 0;
	m_nViewSize = 0;
	m_nViewTop = 0;
	m_nViewLine = 0;
	m_bViewer = FALSE;
	m_nRepeatKey = ATARI_KEY_NONE;
	m_nMessageFrames = 0;
}

boolean CFileManager::StartViewer (void)
{
	TPanel &Panel = m_Panels[m_nActive];
	if (Panel.nCursor == 0 || Panel.nCursor >= Panel.nViewCount)
	{
		snprintf (m_Message, sizeof m_Message, "Select a file to view");
		m_nMessageFrames = 100;
		return FALSE;
	}

	TEntry &Entry = EntryAt (Panel, Panel.nCursor);
	if (Entry.Kind == FileKindDirectory)
	{
		snprintf (m_Message, sizeof m_Message, "Select a file to view");
		m_nMessageFrames = 100;
		return FALSE;
	}

	u8 *pViewData = 0;
	FILE *pViewFile = 0;
	unsigned long nViewSize = 0;

	if (Panel.pAtr != 0)
	{
		unsigned nLength = 0;
		if (!Panel.pAtr->ReadEntry (Entry.Path, &pViewData, &nLength))
		{
			snprintf (m_Message, sizeof m_Message,
				  "Cannot read %s", Entry.pName);
			m_nMessageFrames = 100;
			return FALSE;
		}
		nViewSize = nLength;
	}
	else
	{
		pViewFile = ATARI_VFS_Open (Entry.Path, "rb");
		if (pViewFile == 0)
		{
			snprintf (m_Message, sizeof m_Message,
				  "Cannot open %s", Entry.pName);
			m_nMessageFrames = 100;
			return FALSE;
		}
		long nSize = ATARI_VFS_Size (pViewFile);
		if (nSize < 0)
		{
			ATARI_VFS_Close (pViewFile);
			snprintf (m_Message, sizeof m_Message,
				  "Cannot read %s", Entry.pName);
			m_nMessageFrames = 100;
			return FALSE;
		}
		nViewSize = (unsigned long) nSize;
	}

	u8 *pViewBuffer = 0;
	if (pViewFile != 0)
	{
		pViewBuffer = new u8[FILE_MANAGER_VIEW_BUFFER];
		if (pViewBuffer == 0)
		{
			ATARI_VFS_Close (pViewFile);
			snprintf (m_Message, sizeof m_Message,
				  "Not enough memory to view %s", Entry.pName);
			m_nMessageFrames = 100;
			return FALSE;
		}
	}

	m_pViewData = pViewData;
	m_pViewFile = pViewFile;
	m_pViewBuffer = pViewBuffer;
	m_nViewBufferOffset = 0;
	m_nViewBufferLength = 0;
	m_nViewSize = nViewSize;
	m_nViewTop = 0;
	m_nViewLine = 1;
	CopyString (m_ViewName, sizeof m_ViewName, Entry.pName);
	m_bViewer = TRUE;
	m_nMessageFrames = 0;
	m_nRepeatKey = ATARI_KEY_NONE;
	return TRUE;
}

void CFileManager::ViewFillWindow (unsigned long nOffset)
{
	if (m_pViewBuffer == 0 || m_pViewFile == 0)
	{
		return;
	}

	unsigned long nStart = nOffset & ~(unsigned long) (FILE_MANAGER_VIEW_BUFFER - 1);
	if (nStart == m_nViewBufferOffset && m_nViewBufferLength > 0)
	{
		return;
	}
	m_nViewBufferOffset = nStart;
	m_nViewBufferLength = 0;
	if (nStart >= m_nViewSize)
	{
		return;
	}
	if (ATARI_VFS_Seek (m_pViewFile, (long) nStart, SEEK_SET) != 0)
	{
		return;
	}
	unsigned long nWanted = m_nViewSize - nStart;
	if (nWanted > FILE_MANAGER_VIEW_BUFFER)
	{
		nWanted = FILE_MANAGER_VIEW_BUFFER;
	}
	size_t nGot = ATARI_VFS_Read (m_pViewBuffer, 1, (size_t) nWanted,
				      m_pViewFile);
	m_nViewBufferLength = (unsigned) nGot;
}

boolean CFileManager::ViewReadByte (unsigned long nOffset, u8 *pByte)
{
	if (pByte == 0 || nOffset >= m_nViewSize)
	{
		return FALSE;
	}
	if (m_pViewData != 0)
	{
		*pByte = m_pViewData[nOffset];
		return TRUE;
	}
	if (   nOffset < m_nViewBufferOffset
	    || nOffset >= m_nViewBufferOffset + m_nViewBufferLength)
	{
		ViewFillWindow (nOffset);
	}
	if (   nOffset < m_nViewBufferOffset
	    || nOffset >= m_nViewBufferOffset + m_nViewBufferLength)
	{
		return FALSE;
	}
	*pByte = m_pViewBuffer[nOffset - m_nViewBufferOffset];
	return TRUE;
}

boolean CFileManager::ViewDecodeTextRow (unsigned long nOffset,
					 u8 *pCharacters, boolean *pInverse,
					 unsigned nColumns, unsigned &nUsed,
					 unsigned long &nNext)
{
	nUsed = 0;
	nNext = nOffset;
	if (nOffset >= m_nViewSize)
	{
		return FALSE;
	}

	while (nOffset < m_nViewSize && nUsed < nColumns)
	{
		u8 b = 0;
		if (!ViewReadByte (nOffset, &b))
		{
			break;
		}

		if (m_nViewMode == ViewAscii)
		{
			if (b == '\r')
			{
				nOffset++;
				u8 c = 0;
				if (   nOffset < m_nViewSize
				    && ViewReadByte (nOffset, &c) && c == '\n')
				{
					nOffset++;
				}
				break;
			}
			if (b == '\n')
			{
				nOffset++;
				break;
			}
			if (b == '\t')
			{
				nOffset++;
				do
				{
					pCharacters[nUsed] = ' ';
					pInverse[nUsed++] = FALSE;
				}
				while (nUsed < nColumns
				       && (nUsed % FILE_MANAGER_VIEW_TAB) != 0);
				continue;
			}
			if (b >= 0x20 && b <= 0x7E)
			{
				pCharacters[nUsed] = b;
				pInverse[nUsed++] = FALSE;
			}
			else
			{
				pCharacters[nUsed] = '.';
				pInverse[nUsed++] = FALSE;
			}
			nOffset++;
			continue;
		}

		if (b == 0x9B)
		{
			nOffset++;
			break;
		}
		if (b == 0x7F)
		{
			nOffset++;
			do
			{
				pCharacters[nUsed] = ' ';
				pInverse[nUsed++] = FALSE;
			}
			while (nUsed < nColumns
			       && (nUsed % FILE_MANAGER_VIEW_TAB) != 0);
			continue;
		}
		u8 base = b & 0x7F;
		if (base >= 0x20 && base <= 0x7E)
		{
			pCharacters[nUsed] = base;
			pInverse[nUsed++] = (b & 0x80) != 0;
		}
		else
		{
			pCharacters[nUsed] = '.';
			pInverse[nUsed++] = FALSE;
		}
		nOffset++;
	}

	/*
	 * A full-width row followed immediately by a line terminator is one
	 * line, not a line plus an empty continuation row.
	 */
	if (nUsed == nColumns && nOffset < m_nViewSize)
	{
		u8 b = 0;
		if (ViewReadByte (nOffset, &b))
		{
			if (m_nViewMode == ViewAscii)
			{
				if (b == '\r')
				{
					nOffset++;
					u8 c = 0;
					if (   nOffset < m_nViewSize
					    && ViewReadByte (nOffset, &c) && c == '\n')
					{
						nOffset++;
					}
				}
				else if (b == '\n')
				{
					nOffset++;
				}
			}
			else if (b == 0x9B)
			{
				nOffset++;
			}
		}
	}

	nNext = nOffset;
	return TRUE;
}

boolean CFileManager::ViewRowEndsLine (unsigned long nNext)
{
	if (nNext == 0)
	{
		return FALSE;
	}
	u8 b = 0;
	if (!ViewReadByte (nNext - 1, &b))
	{
		return FALSE;
	}
	if (m_nViewMode == ViewAscii)
	{
		return b == '\n' || b == '\r';
	}
	return b == 0x9B;
}

boolean CFileManager::ViewIsLineStart (unsigned long nOffset)
{
	if (nOffset == 0)
	{
		return TRUE;
	}
	u8 b = 0;
	if (!ViewReadByte (nOffset - 1, &b))
	{
		return FALSE;
	}
	if (m_nViewMode == ViewAscii)
	{
		return b == '\n' || b == '\r';
	}
	return b == 0x9B;
}

unsigned long CFileManager::ViewLineNumber (unsigned long nOffset)
{
	unsigned long nLine = 1;
	unsigned long nRow = 0;
	unsigned nColumns = ViewerColumns ();
	if (nColumns == 0) nColumns = 1;
	if (nColumns > 240) nColumns = 240;
	u8 Characters[240];
	boolean Inverse[240];

	while (nRow < nOffset)
	{
		unsigned nUsed = 0;
		unsigned long nNext = nRow;
		if (   !ViewDecodeTextRow (nRow, Characters, Inverse, nColumns,
					   nUsed, nNext)
		    || nNext <= nRow || nNext > nOffset)
		{
			break;
		}
		if (ViewRowEndsLine (nNext))
		{
			nLine++;
		}
		nRow = nNext;
	}
	return nLine;
}

unsigned long CFileManager::ViewPreviousTextRow (unsigned long nOffset)
{
	if (nOffset == 0 || m_nViewSize == 0)
	{
		return 0;
	}
	unsigned nColumns = ViewerColumns ();
	if (nColumns == 0) nColumns = 1;
	if (nColumns > 240) nColumns = 240;
	u8 Characters[240];
	boolean Inverse[240];

	/*
	 * A wrapped row has no marker of its own, and many interior byte offsets
	 * can decode to the same end offset.  Searching backwards for any
	 * matching start therefore picks an ambiguous point inside the text and
	 * can jump far up the file when several rows are full width.
	 *
	 * Instead find the logical line that contains the row before nOffset,
	 * then replay that line's wrapping from its real beginning.  The last
	 * row start before nOffset is the row Up must land on.
	 */
	unsigned long nProbe = nOffset - 1;
	if (m_nViewMode == ViewAscii && nProbe > 0)
	{
		u8 b = 0, Prev = 0;
		if (ViewReadByte (nProbe, &b) && b == '\n'
		    && ViewReadByte (nProbe - 1, &Prev) && Prev == '\r')
		{
			/*
			 * The line before nOffset ends in CR+LF; step past both
			 * before looking for the terminator of the line before it.
			 */
			nProbe--;
		}
	}

	unsigned long nLineStart = 0;
	for (unsigned long nPos = nProbe; nPos > 0; nPos--)
	{
		u8 b = 0;
		if (!ViewReadByte (nPos - 1, &b))
		{
			break;
		}
		boolean bTerminator = m_nViewMode == ViewAscii
			? (b == '\n' || b == '\r') : b == 0x9B;
		if (bTerminator)
		{
			nLineStart = nPos;
			break;
		}
	}

	unsigned long nRow = nLineStart;
	unsigned long nPrevious = nLineStart;
	while (nRow < nOffset)
	{
		unsigned nUsed = 0;
		unsigned long nNext = nRow;
		if (   !ViewDecodeTextRow (nRow, Characters, Inverse, nColumns,
					   nUsed, nNext)
		    || nNext <= nRow)
		{
			break;
		}
		nPrevious = nRow;
		if (nNext >= nOffset)
		{
			break;
		}
		nRow = nNext;
	}
	return nPrevious;
}

unsigned long CFileManager::ViewNormalizeTextTop (unsigned long nOffset)
{
	if (m_nViewSize == 0)
	{
		return 0;
	}
	if (nOffset >= m_nViewSize)
	{
		nOffset = m_nViewSize - 1;
	}
	if (m_nViewMode == ViewAscii && nOffset > 0)
	{
		u8 b = 0, Prev = 0;
		if (ViewReadByte (nOffset, &b) && b == '\n'
		    && ViewReadByte (nOffset - 1, &Prev) && Prev == '\r')
		{
			nOffset--;
		}
	}

	unsigned long nLineStart = 0;
	for (unsigned long nPos = nOffset; nPos > 0; nPos--)
	{
		u8 b = 0;
		if (!ViewReadByte (nPos - 1, &b)) break;
		boolean bBreak = m_nViewMode == ViewAtascii
			? b == 0x9B : (b == '\n' || b == '\r');
		if (bBreak)
		{
			nLineStart = nPos;
			break;
		}
	}

	unsigned nColumns = ViewerColumns ();
	if (nColumns == 0) nColumns = 1;
	if (nColumns > 240) nColumns = 240;
	u8 Characters[240];
	boolean Inverse[240];
	unsigned long nRow = nLineStart;
	while (nRow < nOffset)
	{
		unsigned nUsed = 0;
		unsigned long nNext = nRow;
		if (   !ViewDecodeTextRow (nRow, Characters, Inverse, nColumns,
					   nUsed, nNext)
		    || nNext <= nRow || nNext > nOffset)
		{
			break;
		}
		nRow = nNext;
	}
	return nRow < m_nViewSize ? nRow : 0;
}

void CFileManager::ViewerSetMode (unsigned nMode)
{
	if (m_nViewMode == nMode)
	{
		return;
	}
	m_nViewMode = nMode;
	if (m_nViewSize == 0)
	{
		m_nViewTop = 0;
		m_nViewLine = 1;
		return;
	}
	if (m_nViewMode == ViewBinary)
	{
		unsigned nRow = ViewerBytesPerRow ();
		m_nViewTop = (m_nViewTop / nRow) * nRow;
		if (m_nViewTop >= m_nViewSize)
		{
			m_nViewTop = ((m_nViewSize - 1) / nRow) * nRow;
		}
	}
	else
	{
		m_nViewTop = ViewNormalizeTextTop (m_nViewTop);
		m_nViewLine = ViewLineNumber (m_nViewTop);
	}
}

void CFileManager::ViewerMove (int nDelta)
{
	if (!m_bViewer || m_nViewSize == 0 || nDelta == 0)
	{
		return;
	}
	if (m_nViewMode == ViewBinary)
	{
		unsigned nRow = ViewerBytesPerRow ();
		if (nDelta < 0)
		{
			m_nViewTop = m_nViewTop >= nRow ? m_nViewTop - nRow : 0;
		}
		else if (m_nViewTop + nRow < m_nViewSize)
		{
			m_nViewTop += nRow;
		}
		return;
	}

	if (nDelta < 0)
	{
		boolean bLineStart = ViewIsLineStart (m_nViewTop);
		unsigned long nPrevious = ViewPreviousTextRow (m_nViewTop);
		if (nPrevious < m_nViewTop && bLineStart && m_nViewLine > 1)
		{
			m_nViewLine--;
		}
		m_nViewTop = nPrevious;
		return;
	}

	unsigned nColumns = ViewerColumns ();
	if (nColumns == 0) nColumns = 1;
	if (nColumns > 240) nColumns = 240;
	u8 Characters[240];
	boolean Inverse[240];
	unsigned nUsed = 0;
	unsigned long nNext = m_nViewTop;
	if (   ViewDecodeTextRow (m_nViewTop, Characters, Inverse, nColumns,
				  nUsed, nNext)
	    && nNext > m_nViewTop && nNext < m_nViewSize)
	{
		boolean bEndsLine = ViewRowEndsLine (nNext);
		m_nViewTop = nNext;
		if (bEndsLine)
		{
			m_nViewLine++;
		}
	}
}

void CFileManager::ViewerPage (int nDelta)
{
	unsigned nLine = m_Layout.nLineHeight;
	unsigned nPad = OsdScalePixels (8, nLine);
	unsigned nHeight = m_Layout.Viewport.Height - m_Layout.nHeaderHeight
			   - m_Layout.nFooterHeight - 2 * nPad;
	unsigned nRows = nHeight > 2 * nLine ? (nHeight - 2 * nLine) / nLine : 1;
	if (nRows == 0) nRows = 1;
	for (unsigned i = 0; i < nRows; i++)
	{
		unsigned long nBefore = m_nViewTop;
		ViewerMove (nDelta);
		if (m_nViewTop == nBefore)
		{
			break;
		}
	}
}

boolean CFileManager::HandleViewerKey (int nKey, char c)
{
	(void) c;
	if (nKey == ATARI_KEY_ESCAPE)
	{
		CloseViewer ();
		return TRUE;
	}
	if (   (c >= '1' && c <= '3')
	    || nKey == ATARI_KEY_1 || nKey == ATARI_KEY_2 || nKey == ATARI_KEY_3)
	{
		unsigned nMode = c >= '1' && c <= '3'
			       ? (unsigned) (c - '1')
			       : (nKey == ATARI_KEY_1 ? ViewAtascii
				  : nKey == ATARI_KEY_2 ? ViewAscii : ViewBinary);
		ViewerSetMode (nMode);
		m_nMessageFrames = 0;
		m_nRepeatKey = ATARI_KEY_NONE;
		return TRUE;
	}
	if (c == 'H' || c == 'h')
	{
		m_bHelp = TRUE;
		m_nHelpTop = 0;
		m_nRepeatKey = ATARI_KEY_NONE;
		return TRUE;
	}
	if (   nKey == ATARI_KEY_UP || nKey == ATARI_KEY_DOWN
	    || nKey == ATARI_KEY_LEFT || nKey == ATARI_KEY_RIGHT)
	{
		if (nKey == ATARI_KEY_UP) ViewerMove (-1);
		else if (nKey == ATARI_KEY_DOWN) ViewerMove (1);
		else if (nKey == ATARI_KEY_LEFT) ViewerPage (-1);
		else ViewerPage (1);
		m_nRepeatKey = nKey;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (FILE_MANAGER_REPEAT_DELAY_MS);
		return TRUE;
	}
	return TRUE;
}

void CFileManager::DrawViewCells (unsigned nX, unsigned nY,
				  const u8 *pCharacters,
				  const boolean *pInverse, unsigned nCount)
{
	if (m_pVideo == 0)
	{
		return;
	}
	unsigned nCharWidth = m_pVideo->GetTextWidth ();
	for (unsigned i = 0; i < nCount; )
	{
		if (pInverse[i])
		{
			m_pVideo->DrawInverseChar (nX + i * nCharWidth, nY,
						   m_Theme.Light, m_Theme.Dark,
						   (char) pCharacters[i]);
			i++;
			continue;
		}
		unsigned nStart = i;
		char Text[241];
		while (i < nCount && !pInverse[i])
		{
			Text[i - nStart] = (char) pCharacters[i];
			i++;
			if (i - nStart >= sizeof Text - 1) break;
		}
		Text[i - nStart] = '\0';
		m_pVideo->DrawText (nX + nStart * nCharWidth, nY,
				    m_Theme.Light, Text);
	}
}

void CFileManager::DrawViewer (void)
{
	if (!m_bViewer || m_pVideo == 0)
	{
		return;
	}

	unsigned nLine = m_Layout.nLineHeight;
	unsigned nPad = OsdScalePixels (8, nLine);
	unsigned nX = m_Layout.Viewport.X + m_Layout.nInset;
	unsigned nY = m_Layout.Viewport.Y + m_Layout.nHeaderHeight + nPad;
	unsigned nWidth = m_Layout.Viewport.Width - 2 * m_Layout.nInset;
	unsigned nHeight = m_Layout.Viewport.Height - m_Layout.nHeaderHeight
			   - m_Layout.nFooterHeight - 2 * nPad;
	m_pVideo->DrawRect (nX, nY, nWidth, nHeight, m_Theme.Dark);
	m_pVideo->DrawRectOutline (nX, nY, nWidth, nHeight, m_Theme.Light);

	const char *pMode = m_nViewMode == ViewAtascii ? "ATASCII"
			   : m_nViewMode == ViewAscii ? "ASCII" : "BINARY";
	char Title[STORAGE_NAME_MAX + 64];
	snprintf (Title, sizeof Title, "View [%s]  %s", pMode, m_ViewName);
	unsigned nTextX = nX + nPad;
	unsigned nTextY = nY + OsdScalePixels (6, nLine);
	OsdTruncateToWidth (m_pVideo, Title, nWidth - 2 * nPad);
	m_pVideo->DrawText (nTextX, nTextY, ATARI_COLOR_TITLE, Title);

	char Status[96];
	if (m_nViewMode == ViewBinary)
	{
		snprintf (Status, sizeof Status, "Offset 0x%08lX  Size 0x%08lX",
			  m_nViewTop, m_nViewSize);
	}
	else
	{
		snprintf (Status, sizeof Status, "Line %lu  Size 0x%08lX",
			  m_nViewLine, m_nViewSize);
	}
	nTextY += nLine;
	OsdTruncateToWidth (m_pVideo, Status, nWidth - 2 * nPad);
	m_pVideo->DrawText (nTextX, nTextY, m_Theme.Light, Status);
	nTextY += nLine;

	unsigned nRows = nHeight > nTextY - nY
		       ? (nHeight - (nTextY - nY)) / nLine : 0;
	if (m_nViewSize == 0)
	{
		m_pVideo->DrawText (nTextX, nTextY, m_Theme.Light, "(empty file)");
		return;
	}

	if (m_nViewMode == ViewBinary)
	{
		unsigned nBytes = ViewerBytesPerRow ();
		u8 Characters[16];
		boolean Inverse[16];
		char Hex[64];
		unsigned nCharWidth = m_pVideo->GetTextWidth ();
		for (unsigned nRow = 0; nRow < nRows; nRow++)
		{
			unsigned long nBase = m_nViewTop + (unsigned long) nRow * nBytes;
			if (nBase >= m_nViewSize) break;
			unsigned nCount = 0;
			for (unsigned j = 0; j < nBytes && nBase + j < m_nViewSize; j++)
			{
				u8 b = 0;
				if (!ViewReadByte (nBase + j, &b)) break;
				u8 base = b & 0x7F;
				if (base >= 0x20 && base <= 0x7E
				    && (b & 0x80) != 0)
				{
					Characters[nCount] = base;
					Inverse[nCount++] = TRUE;
				}
				else if (b >= 0x20 && b <= 0x7E)
				{
					Characters[nCount] = b;
					Inverse[nCount++] = FALSE;
				}
				else
				{
					Characters[nCount] = '.';
					Inverse[nCount++] = FALSE;
				}
			}
			DrawViewCells (nTextX, nTextY, Characters, Inverse, nCount);

			unsigned nHex = 0;
			for (unsigned j = 0; j < nCount; j++)
			{
				if (j != 0) Hex[nHex++] = ' ';
				static const char s_Hex[] = "0123456789ABCDEF";
				u8 b = 0;
				if (ViewReadByte (nBase + j, &b))
				{
					Hex[nHex++] = s_Hex[b >> 4];
					Hex[nHex++] = s_Hex[b & 0x0F];
				}
			}
			Hex[nHex] = '\0';
			unsigned nHexX = nX + nWidth - nPad - nHex * nCharWidth;
			m_pVideo->DrawText (nHexX, nTextY, m_Theme.Light, Hex);
			nTextY += nLine;
		}
		return;
	}

	unsigned nColumns = ViewerColumns ();
	if (nColumns == 0) return;
	if (nColumns > 240) nColumns = 240;
	u8 Characters[240];
	boolean Inverse[240];
	unsigned long nRow = m_nViewTop;
	for (unsigned i = 0; i < nRows && nRow < m_nViewSize; i++)
	{
		unsigned nUsed = 0;
		unsigned long nNext = nRow;
		if (   !ViewDecodeTextRow (nRow, Characters, Inverse, nColumns,
					   nUsed, nNext))
		{
			break;
		}
		DrawViewCells (nTextX, nTextY, Characters, Inverse, nUsed);
		nTextY += nLine;
		if (nNext <= nRow) break;
		nRow = nNext;
	}
}

void CFileManager::Draw (void)
{
	if (!m_bOpen || m_pVideo == 0)
	{
		return;
	}

	m_pVideo->DrawRect (m_Layout.Viewport.X, m_Layout.Viewport.Y, m_Layout.Viewport.Width, m_Layout.Viewport.Height, m_Theme.Dark);
	DrawHeader ();
	if (m_bHelp)
	{
		DrawHelp ();
	}
	else if (m_bViewer)
	{
		DrawViewer ();
	}
	else
	{
		DrawPanel (m_Panels[0], PanelX (0));
		DrawPanel (m_Panels[1], PanelX (1));
	}
	DrawFooter ();
	if (!m_bHelp && !m_bViewer)
	{
		DrawMessage ();
		DrawProgress ();
	}
}
