/*
 * monitor.h -- the Atari 6502 Monitor.
 *
 * This is the screen and command interpreter behind Machine and memory ->
 * Monitor.  It deliberately lives outside the emulation core: the OSD owns
 * the text input, the Monitor owns its console, source workspace and command
 * state, and the small accessors at the end of atari_port.h are the only way
 * it touches emulated memory and CPU state.
 */

#ifndef ATARI_PI_MONITOR_H
#define ATARI_PI_MONITOR_H

#include <circle/types.h>

#include "osd_chrome.h"
#include "video_out.h"
#include "atari_port.h"
#include "command_history.h"

class CAsm6502;
class CAtariStorage;

class CMonitor
{
public:
	CMonitor (void);
	~CMonitor (void);

	void Initialize (CAtariVideoOut *pVideo, CAtariStorage *pStorage = 0);

	/// Called when the Monitor screen is entered and left.
	void Open (void);
	void Close (void);

	/// Handles one keyboard transition.  Returns TRUE when it was consumed.
	boolean HandleKeyEvent (int nKey, boolean bPressed, boolean bShift,
				boolean bControl, char c);

	/// Called once per frame while the screen is open; advances held-key
	/// repeats for the source editor and console input.
	boolean Tick (void);

	/// Draws the content area inside the OSD panel.
	void Draw (const TOsdLayout &Layout, unsigned nContentTop,
		   unsigned nContentBottom, TAtariColor TextColor,
		   TAtariColor DimColor, TAtariColor CursorBackground);

	/// Footer hint for the current mode.
	const char *GetFooterHint (void) const;

	boolean IsEditingSource (void) const	{ return m_nMode == ModeSource; }

	/// G requested leaving the OSD and resuming the machine.
	boolean ConsumeGoRequest (void);

	/// Q/Esc requested returning to Machine and memory.
	boolean ConsumeQuitRequest (void);

	/// Called by the debugger when execution stopped.  The reason is shown as
	/// a console message; the screen is switched to the console.  A completed
	/// single step also shows the disassembly at the new PC.
	void NotifyTrap (const char *pReason, int nReason = 0);

	/// TRUE while this Monitor invocation came from an execution stop rather
	/// than from the OSD menu.
	boolean IsTrapSession (void) const	{ return m_bTrapSession; }

	/// Host-level exit request (for example F12 while stopped).
	void RequestQuit (void);

private:
	enum TMode
	{
		ModeConsole = 0,
		ModeSource,
	};

	static const unsigned ConsoleLineMax	= 127;
	static const unsigned OutputLines	= 96;
	static const unsigned OutputColumns	= 100;
	static const unsigned MaxDepositBytes	= 6;
	static const unsigned SourcePathMax	= 256;
	static const unsigned SourceMaxBytes	= 262144;
	static const unsigned FileMessageMax	= 127;

	enum TFilePrompt
	{
		FilePromptNone = 0,
		FilePromptLoad,
		FilePromptSaveAs,
		FilePromptOverwrite,
		FilePromptUnsaved
	};

	CAtariVideoOut	*m_pVideo;
	TMode		 m_nMode;
	char		*m_pOutput;
	unsigned	 m_nOutFirst;
	unsigned	 m_nOutCount;
	unsigned	 m_nOutScroll;
	unsigned	 m_nConsoleRows;
	unsigned	 m_nConsoleColumns;
	unsigned	 m_LayoutX;

	char		 m_Command[ConsoleLineMax + 1];
	unsigned	 m_nCommandLength;
	unsigned	 m_nCommandCursor;
	unsigned	 m_nCommandLeft;
	CMonitorHistory	 m_History;

	unsigned	 m_nPointer;

	char		*m_pSource;
	unsigned	 m_nSourceCapacity;
	unsigned	 m_nSourceLength;
	unsigned	 m_nCursor;
	unsigned	 m_nDesiredColumn;
	unsigned	 m_nTopLine;
	unsigned	 m_nLeftColumn;
	unsigned	 m_nEditorRows;
	unsigned	 m_nEditorColumns;

	char		*m_pClipboard;
	unsigned	 m_nClipboardLength;
	unsigned	 m_nClipboardCapacity;
	boolean		 m_bSelection;
	unsigned	 m_nSelectionAnchor;

	char		 m_SourcePath[SourcePathMax];
	char		 m_FilePromptText[SourcePathMax];
	char		 m_FilePath[SourcePathMax];
	unsigned	 m_nFilePromptLength;
	unsigned	 m_nFilePromptCursor;
	unsigned	 m_nFilePromptLeft;
	boolean		 m_bFilePromptFresh;
	TFilePrompt	 m_nFilePrompt;
	boolean		 m_bFileThenLoad;
	boolean		 m_bSourceDirty;
	boolean		 m_bFileMessage;
	char		 m_FileMessage[FileMessageMax + 1];

	/*
	 * Source-file picker (FilePromptLoad).  The directory is a full path,
	 * including its volume.  Count and selection refer to the entries that
	 * match the current filter; ".." is tracked separately.  The storage
	 * listing itself is borrowed, not copied.
	 */
	char		 m_PickerDirectory[SourcePathMax];
	unsigned	 m_nPickerCount;
	unsigned	 m_nPickerSelected;
	unsigned	 m_nPickerTop;
	unsigned	 m_nPickerRows;
	boolean		 m_bPickerParent;
	boolean		 m_bPickerBackSelected;
	boolean		 m_bPickerTruncated;

	boolean		 m_bGoRequest;
	boolean		 m_bQuitRequest;
	boolean		 m_bTrapSession;
	boolean		 m_bEditorAssemble;
	boolean		 m_bEditorError;
	boolean		 m_bHaveAsmDiagnostic;
	unsigned	 m_nAsmFirstSourceLine;
	char		 m_AsmErrorText[128];

	int		 m_nRepeatKey;
	char		 m_cRepeatChar;
	unsigned	 m_nRepeatAtTicks;
	unsigned	 m_nRepeatIntervalMs;
	boolean		 m_bRepeatShift;
	boolean		 m_bRepeatControl;

	typedef struct {
		unsigned short	address;
		boolean		enabled;
	} TBreakpoint;

	TBreakpoint	 m_Breakpoint[8];

	CAsm6502	*m_pAssembler;
	unsigned	 m_nEmitBytes;
	unsigned	 m_nEmitFirst;
	unsigned	 m_nEmitLast;
	boolean		 m_bEmitAny;
	unsigned	 m_nAsmErrors;

	CAtariStorage	*m_pStorage;
	struct TInclude
	{
		char	*pName;
		char	*pData;
		unsigned nLength;
	};
	TInclude	*m_pIncludes;
	unsigned	 m_nIncludeCount;
	unsigned	 m_nIncludeCapacity;

	void PrintLine (const char *pText);
	void Printf (const char *pFormat, ...);
	void AppendOutputLine (const char *pText, unsigned nLength);
	void ResetInput (void);
	void ExecuteCommand (void);

	void CmdExamine (const char *pArgs);
	void CmdDisassemble (const char *pArgs);
	void CmdDeposit (const char *pArgs);
	void CmdGo (const char *pArgs);
	void CmdStep (const char *pArgs);
	void CmdSetAddress (const char *pArgs);
	void CmdRegisters (const char *pArgs);
	void CmdBreakpoints (const char *pArgs);
	void CmdSearch (const char *pArgs);
	boolean CmdAssemble (const char *pArgs);
	void CmdHelp (void);
	void SyncBreakpoints (void);

	boolean OpenSource (void);
	void CloseSource (void);
	boolean EnsureSourceCapacity (unsigned nExtra);
	void SourceInsert (char c);
	void SourceNewline (void);
	void SourceBackspace (void);
	void SourceDelete (void);
	void SourceMoveVertical (int nDelta);
	void SourceMovePage (int nDelta);
	void SourceMoveHorizontal (int nDelta);
	void SourceClearSelection (void);
	boolean SourceSelectionActive (void) const;
	unsigned SourceSelectionStart (void) const;
	unsigned SourceSelectionEnd (void) const;
	boolean SourceDeleteSelection (void);
	boolean SourceSetClipboard (const char *pData, unsigned nLength);
	boolean SourceCopySelection (void);
	boolean SourceCutSelection (void);
	boolean SourcePasteClipboard (void);
	void SourceResetColumn (void);
	void SourceEnsureCursorVisible (void);
	void SourceGotoLine (unsigned nLine);
	unsigned SourceLineStart (unsigned nPosition) const;
	unsigned SourceLineEnd (unsigned nLineStart) const;
	unsigned SourceLineNumber (unsigned nPosition) const;
	unsigned SourceLineStartAt (unsigned nLine) const;
	unsigned SourceLineCount (void) const;
	boolean SourceKey (int nKey, boolean bPressed, boolean bShift,
			   boolean bControl, char c);
	boolean SourcePromptKey (int nKey, boolean bPressed, boolean bShift,
				 boolean bControl, char c);
	void SourceOpenPrompt (TFilePrompt Prompt, const char *pDefault,
			       boolean bFresh, boolean bThenLoad);
	void SourceClosePrompt (void);
	void SourceSetMessage (const char *pFormat, ...);
	void SourceStartLoad (void);
	void SourceStartSave (void);
	void SourceStartSaveAs (boolean bThenLoad);
	void SourceSubmitPrompt (void);
	boolean SourceLoadFile (const char *pPath);
	boolean SourceSaveFile (const char *pPath);
	void SourceCommitSave (const char *pPath, boolean bThenLoad);
	void SourceBaseDirectory (char *pDir, unsigned nSize) const;
	boolean SourceResolvePath (const char *pInput, char *pPath,
				   unsigned nSize) const;
	boolean SourceDisplayPath (const char *pPath, char *pOut,
				   unsigned nSize) const;
	const char *SourceVolumeProblem (const char *pPath) const;
	void SourceOpenPicker (void);
	boolean SourcePickerLoadDirectory (const char *pDirectory,
					   boolean bSelectCurrent);
	void SourcePickerRebuild (void);
	boolean SourcePickerMatches (unsigned nEntry) const;
	unsigned SourcePickerMatchCount (void) const;
	int SourcePickerRawIndex (unsigned nVisible) const;
	boolean SourcePickerPathMode (void) const;
	void SourcePickerMove (int nDelta);
	void SourcePickerEnter (void);
	void SourcePickerResolveTyped (void);
	void SourcePickerClearField (void);
	boolean SourcePickerKey (int nKey, boolean bPressed, boolean bShift,
				 boolean bControl, char c);
	boolean ConsoleKey (int nKey, boolean bPressed, boolean bShift,
			    boolean bControl, char c);
	void EditorRepeat (int nKey);

	void DrawConsole (unsigned nX, unsigned nY, unsigned nColumns,
			  unsigned nRows, TAtariColor TextColor,
			  TAtariColor DimColor, TAtariColor CursorBackground);
	void DrawSource (unsigned nX, unsigned nY, unsigned nColumns,
			 unsigned nRows, TAtariColor TextColor,
			 TAtariColor DimColor, TAtariColor CursorBackground);
	void DrawSourcePicker (unsigned nX, unsigned nY, unsigned nColumns,
			       unsigned nRows, TAtariColor TextColor,
			       TAtariColor DimColor,
			       TAtariColor CursorBackground);
	void DrawSourceStatus (unsigned nX, unsigned nY, unsigned nColumns,
			       TAtariColor TextColor, TAtariColor DimColor,
			       TAtariColor CursorBackground);
	void DrawRegisters (unsigned nY, unsigned nColumns, TAtariColor Color);
	void PrintRegisters (const atari_cpu_state_t *pState);
	char Atascii (unsigned char c) const;

	boolean ParseHex (const char **ppText, unsigned *pValue);
	boolean ParseHexBytes (const char **ppText, unsigned char *pBytes,
			       unsigned nMaxBytes, unsigned *pCount);
	boolean ParseHexBytesArgs (const char *pArgs, unsigned char *pBytes,
				   unsigned *pCount);

	static void AssemblerEmit (void *pContext, unsigned nAddress,
				   unsigned char nByte);
	static void AssemblerDiagnostic (void *pContext, unsigned nLine,
					 const char *pMessage);
	boolean DiagnosticFromInclude (const char *pMessage) const;
	static const char *AssemblerInclude (void *pContext,
					     const char *pFilespec,
					     unsigned *pLength);
	const char *ResolveInclude (const char *pFilespec, unsigned *pLength);
	void ClearIncludes (void);
	static unsigned char DisassemblerRead (void *pContext, unsigned nAddress);
};

#endif
