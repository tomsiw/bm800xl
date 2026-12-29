/*
 * file_manager.h -- two-panel file manager for the OSD.
 *
 * This is intentionally a separate class from CAtariMenu.  The menu owns it,
 * routes keys to it, and calls Draw() while the file-manager screen is active.
 */
#ifndef ATARI_PI_FILE_MANAGER_H
#define ATARI_PI_FILE_MANAGER_H

#include <circle/types.h>

#include "atari_port.h"
#include "atr_disk.h"
#include "storage.h"
#include "video_out.h"
#include "osd_chrome.h"
#include "vfs.h"

#include <ff.h>

#define FILE_MANAGER_SOURCES	2
#define FILE_MANAGER_MAX_PENDING	64

class CFileManagerHost
{
public:
	virtual ~CFileManagerHost (void) { }

	/* Re-enumerate USB after a mass-storage failure. */
	virtual void RecoverUSBStorage (void) = 0;

	/* Check for Escape while a synchronous operation is running. */
	virtual boolean ConsumeCancelRequest (void) = 0;
};

class CFileManager
{
public:
	CFileManager (void);
	~CFileManager (void);

	void Initialize (CAtariVideoOut *pVideo, CAtariStorage *pStorage,
			 CFileManagerHost *pHost);
	void SetViewport (const TOsdRect &Viewport);
	void SetTheme (const TOsdTheme &Theme);
	void SetOsdTitle (const char *pTitle);

	void Open (void);
	void Close (void);
	boolean IsOpen (void) const		{ return m_bOpen; }

	/*
	 * Returns TRUE when the key was consumed.  bControl is required for
	 * Ctrl-1/Ctrl-2; F5/F6/F8 arrive through the Atari key codes that the USB
	 * driver maps them to (HELP/START/OPTION).
	 */
	boolean HandleKeyEvent (int nKey, boolean bPressed, boolean bShift,
				boolean bControl, char c);

	/* Advances an operation by one bounded chunk. */
	boolean Tick (void);

	/* TRUE while an incremental or synchronous file operation is running. */
	boolean IsBusy (void) const	{ return m_bOperation || m_bBusy; }

	/* Reports and clears the flag set when an internal key repeat ran. */
	boolean ConsumeInputActivity (void);

	void Draw (void);

private:
	enum TFileKind
	{
		FileKindNone = 0,
		FileKindFile,
		FileKindDirectory,
		FileKindAtr
	};

	struct TEntry
	{
		char		*pName;
		char		Path[STORAGE_PATH_MAX];
		uint32_t	Size;
		TFileKind	Kind;
		boolean		bSelected;
	};

	struct TPanel
	{
		int		nSource;		// 0 = SD:/USERDATA, 1 = USB:
		char		Root[STORAGE_PATH_MAX];
		char		Directory[STORAGE_PATH_MAX];
		TEntry		*pEntries;
		unsigned	nCount;
		unsigned	nCapacity;
		unsigned	nCursor;
		unsigned	nTop;
		char		Filter[32];
		unsigned	nFilterLength;
		unsigned	*pView;		// visible entries, as indices into pEntries
		unsigned	nViewCount;
		boolean		bActive;
		CAtrDisk	*pAtr;			// non-zero inside an ATR
		char		AtrPath[STORAGE_PATH_MAX];
		char		AtrDirectory[STORAGE_PATH_MAX];
	};

	void SetSource (unsigned nPanel);
	void LoadPanel (TPanel &Panel);
	void FreePanel (TPanel &Panel);
	void SortPanel (TPanel &Panel);

	unsigned VisibleRows (void) const;
	unsigned PanelWidth (void) const;
	unsigned PanelX (unsigned nPanel) const;
	void DrawPanel (TPanel &Panel, unsigned x);
	void DrawProgress (void);
	void DrawHeader (void);
	void DrawFooter (void);
	void DrawMessage (void);
	const char *FooterText (void) const;
	void DrawHelp (void);
	void ScrollHelp (int nDelta);
	unsigned HelpVisibleRows (void) const;

	void MoveCursor (int nDelta);
	void ToggleSelection (void);
	void InvertSelection (void);
	void EnterSelected (void);
	void Page (int nDelta);
	void SetCursorToPath (TPanel &Panel, const char *pPath);
	void FormatTitle (const TPanel &Panel, char *pText, unsigned nSize) const;
	TEntry &EntryAt (TPanel &Panel, unsigned nViewIndex);
	const TEntry &EntryAt (const TPanel &Panel, unsigned nViewIndex) const;
	void RebuildView (TPanel &Panel);
	void ResetFilter (TPanel &Panel);
	void ClearFilter (TPanel &Panel);
	void ApplyFilterChange (TPanel &Panel);
	void StartFilter (void);
	boolean HandleFilterKey (int nKey, char c);
	void StartRename (void);
	void CancelRename (void);
	void SubmitRename (void);
	boolean HandleRenameKey (int nKey, char c);
	void DrawRenamePrompt (void);
	boolean StartViewer (void);
	void CloseViewer (void);
	boolean HandleViewerKey (int nKey, char c);
	void ViewerSetMode (unsigned nMode);
	void ViewerMove (int nDelta);
	void ViewerPage (int nDelta);
	unsigned ViewerColumns (void) const;
	unsigned ViewerBytesPerRow (void) const;
	boolean ViewReadByte (unsigned long nOffset, u8 *pByte);
	void ViewFillWindow (unsigned long nOffset);
	boolean ViewDecodeTextRow (unsigned long nOffset, u8 *pCharacters,
				   boolean *pInverse, unsigned nColumns,
				   unsigned &nUsed, unsigned long &nNext);
	boolean ViewRowEndsLine (unsigned long nNext);
	boolean ViewIsLineStart (unsigned long nOffset);
	unsigned long ViewLineNumber (unsigned long nOffset);
	unsigned long ViewPreviousTextRow (unsigned long nOffset);
	unsigned long ViewNormalizeTextTop (unsigned long nOffset);
	void DrawViewCells (unsigned nX, unsigned nY, const u8 *pCharacters,
			    const boolean *pInverse, unsigned nCount);
	void DrawViewer (void);

	boolean SelectedOrCursor (TPanel &Panel, unsigned &nFirst);
	boolean CopyOrMove (boolean bMove);
	boolean DeleteSelected (void);
	boolean StartFileOperation (const char *pSource, const char *pDestination,
				    boolean bMove);
	void FinishFileOperation (boolean bCancelled);
	boolean HandleConfirmation (int nKey);
	void ResumePending (void);
	void BeginBusy (const char *pText, unsigned nTotal = 0);
	void BusyStep (void);
	void EndBusy (void);
	unsigned CountTreeFiles (const char *pPath, unsigned nDepth = 0) const;
	void RecoverUSB (void);
	boolean CheckCancel (void);
	boolean CopyFile (const char *pSource, const char *pDestination);
	boolean CopyDirectory (const char *pSource, const char *pDestination);
	boolean DeletePath (const char *pPath);
	boolean CopyFromAtr (void);
	boolean GoUp (void);

	enum TCreateStage
	{
		CreateNone = 0,
		CreateType,
		CreateName,
		CreateSize,
		CreateFormat,
		CreateDirectory
	};

	void StartCreate (void);
	void StartCreateDirectory (void);
	void CancelCreate (void);
	boolean HandleCreateKey (int nKey, char c);
	void DrawCreatePrompt (void);
	boolean MakeCreatePath (char *pPath, unsigned nSize);
	boolean MakeDirectoryPath (char *pPath, unsigned nSize);
	void FinishCreate (void);
	void FinishCreateDirectory (void);

	static int CompareEntries (const void *pA, const void *pB);
	static const char *BaseName (const char *pPath);
	static boolean MakeChildPath (char *pPath, unsigned nSize,
				      const char *pDir, const char *pName);
	static boolean SamePath (const char *pA, const char *pB);
	static boolean PathWithin (const char *pParent, const char *pChild);

private:
	CAtariVideoOut	*m_pVideo;
	CAtariStorage	*m_pStorage;
	CFileManagerHost *m_pHost;
	const char	*m_pOsdTitle;

	boolean		m_bOpen;
	TPanel		m_Panels[2];
	unsigned	m_nActive;

	char		m_Message[96];
	unsigned	m_nMessageFrames;

	/* Create flow: C on a real directory. */
	TCreateStage	m_CreateStage;
	boolean		m_CreateIsDisk;
	boolean		m_bCreateFresh;
	char		m_CreateName[STORAGE_NAME_MAX];
	char		m_CreateError[64];
	unsigned	m_nCreateSizeKB;
	unsigned	m_nCreateFormat;

	TOsdTheme	m_Theme;
	TOsdLayout	m_Layout;

	/* Overwrite confirmation. */
	boolean		m_bConfirm;
	boolean		m_bConfirmMove;
	char		m_ConfirmSource[STORAGE_PATH_MAX];
	char		m_ConfirmDestination[STORAGE_PATH_MAX];
	char		m_ConfirmName[STORAGE_NAME_MAX];

	/* Chunked single-file copy/move. */
	boolean		m_bOperation;
	boolean		m_bOperationMove;
	boolean		m_bOperationCancel;
	FIL		m_OperationSource;
	FIL		m_OperationDestination;
	uint32_t	m_nOperationSize;
	uint32_t	m_nOperationDone;
	u8		*m_pOperationBuffer;
	char		m_OperationName[STORAGE_NAME_MAX];
	char		m_OperationSourcePath[STORAGE_PATH_MAX];
	char		m_OperationDestinationPath[STORAGE_PATH_MAX];

	/* Coarse progress for synchronous directory/multi-item work. */
	boolean		m_bBusy;
	unsigned	m_nBusyDone;
	unsigned	m_nBusyTotal;
	boolean		m_bStorageError;
	boolean		m_bUSBRecoveryAttempted;
	boolean		m_bSuppressDeleteProgress;
	boolean		m_bBusyCancel;
	char		m_BusyName[64];

	/* Multi-selection copy continued after an overwrite confirmation. */
	struct TPendingCopy
	{
		char	Source[STORAGE_PATH_MAX];
		char	Destination[STORAGE_PATH_MAX];
		char	Name[STORAGE_NAME_MAX];
		boolean	bDirectory;
	};

	boolean		m_bPendingActive;
	boolean		m_bPendingMove;
	unsigned	m_nPendingCount;
	TPendingCopy	m_Pending[FILE_MANAGER_MAX_PENDING];

	/* Held navigation key, for auto-repeat. */
	int		m_nRepeatKey;
	unsigned	m_nRepeatAtTicks;
	boolean		m_bInputActivity;

	unsigned	m_nPanelHeaderHeight;
	unsigned	m_nTop;

	/* Rename prompt. */
	boolean		m_bRename;
	char		m_RenameName[STORAGE_NAME_MAX];
	unsigned	m_nRenameLength;
	unsigned	m_nRenameCursor;
	char		m_RenameSource[STORAGE_PATH_MAX];
	char		m_RenameError[64];

	/* Filter input mode; the filter itself lives per panel. */
	boolean		m_bFilterEdit;

	/* Help overlay. */
	boolean		m_bHelp;
	unsigned	m_nHelpTop;

	/* Read-only file viewer. */
	enum TViewMode
	{
		ViewAtascii = 0,
		ViewAscii,
		ViewBinary
	};

	boolean		m_bViewer;
	unsigned	m_nViewMode;
	char		m_ViewName[STORAGE_NAME_MAX];
	FILE		*m_pViewFile;
	u8		*m_pViewData;
	unsigned long	m_nViewSize;
	unsigned long	m_nViewTop;
	unsigned long	m_nViewLine;
	u8		*m_pViewBuffer;
	unsigned long	m_nViewBufferOffset;
	unsigned	m_nViewBufferLength;
};

#endif
