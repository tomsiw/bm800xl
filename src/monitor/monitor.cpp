/*
 * monitor.cpp -- the Atari 6502 Monitor's console, editor and commands.
 *
 * All emulated-machine access goes through the four ATARI_Monitor* calls in
 * atari_port.h.  Reads are side-effect-free; writes use the normal Atari
 * write map.  The Monitor itself uses only heap storage, and the source is
 * plain text without line numbers: the numbers in the editor gutter are
 * generated from newline positions.
 */

#include "monitor.h"

#include <circle/timer.h>

#include "asm6502.h"
#include "atari_port.h"
#include "command_line.h"
#include "port/vfs.h"
#include "storage.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

const char *SkipSpaces (const char *p)
{
	while (*p == ' ' || *p == '\t')
	{
		p++;
	}
	return p;
}

char Upper (char c)
{
	return (c >= 'a' && c <= 'z') ? (char) (c - 'a' + 'A') : c;
}

boolean StartsWithIgnoreCase (const char *pText, const char *pPrefix)
{
	while (*pPrefix != '\0')
	{
		if (Upper (*pText++) != Upper (*pPrefix++))
		{
			return FALSE;
		}
	}
	return TRUE;
}

boolean IsHex (char c)
{
	return (c >= '0' && c <= '9')
	    || (c >= 'a' && c <= 'f')
	    || (c >= 'A' && c <= 'F');
}

unsigned HexValue (char c)
{
	if (c >= '0' && c <= '9') return (unsigned) (c - '0');
	if (c >= 'a' && c <= 'f') return (unsigned) (c - 'a' + 10);
	return (unsigned) (c - 'A' + 10);
}

void CopyText (char *pDst, unsigned nSize, const char *pSrc)
{
	if (pSrc == 0) pSrc = "";
	unsigned n = 0;
	while (pSrc[n] != '\0' && n + 1 < nSize)
	{
		pDst[n] = pSrc[n];
		n++;
	}
	pDst[n] = '\0';
}

boolean SameTextIgnoreCase (const char *pA, const char *pB)
{
	if (pA == 0 || pB == 0)
	{
		return pA == pB;
	}

	while (*pA != '\0' && *pB != '\0')
	{
		if (Upper (*pA++) != Upper (*pB++))
		{
			return FALSE;
		}
	}

	return *pA == '\0' && *pB == '\0';
}

boolean ContainsIgnoreCase (const char *pText, const char *pNeedle)
{
	if (pNeedle == 0 || pNeedle[0] == '\0')
	{
		return TRUE;
	}
	if (pText == 0)
	{
		return FALSE;
	}

	for (const char *p = pText; *p != '\0'; p++)
	{
		const char *pA = p;
		const char *pB = pNeedle;

		while (*pA != '\0' && *pB != '\0' && Upper (*pA) == Upper (*pB))
		{
			pA++;
			pB++;
		}
		if (*pB == '\0')
		{
			return TRUE;
		}
	}
	return FALSE;
}

boolean IsVolumeRootPath (const char *pPath)
{
	if (pPath == 0)
	{
		return FALSE;
	}

	unsigned nLength = (unsigned) strlen (pPath);
	while (nLength > 0 && pPath[nLength - 1] == '/')
	{
		nLength--;
	}
	return nLength > 0 && pPath[nLength - 1] == ':';
}

/*
 * Strips the D:/D1: prefix the assembler uses for the active user volume.
 * Returns the remaining name and reports whether the alias was present.
 */
const char *StripUserDrivePrefix (const char *pName, boolean *pbUserVolume)
{
	if (pbUserVolume != 0)
	{
		*pbUserVolume = FALSE;
	}
	if (pName == 0)
	{
		return 0;
	}

	if (   (pName[0] == 'D' || pName[0] == 'd')
	    && (pName[1] == ':' || pName[1] == '1'))
	{
		if (pName[1] == ':' && pName[2] != '\0')
		{
			if (pbUserVolume != 0) *pbUserVolume = TRUE;
			return pName + 2;
		}
		if (pName[1] == '1' && pName[2] == ':')
		{
			if (pbUserVolume != 0) *pbUserVolume = TRUE;
			return pName + 3;
		}
	}

	return pName;
}

/*
 * Resolves NAME against BASE.  An explicit user-volume alias uses USERBASE
 * instead of BASE; SD:/USB: names are already absolute.  The caller's output
 * buffer is left empty when the name is empty or does not fit.
 */
boolean ResolveUserPath (const char *pName, const char *pBase,
			 const char *pUserBase, char *pOut, unsigned nSize)
{
	if (pOut == 0 || nSize == 0)
	{
		return FALSE;
	}
	pOut[0] = '\0';
	if (pName == 0 || pName[0] == '\0')
	{
		return FALSE;
	}

	boolean bUserVolume = FALSE;
	const char *pRelative = StripUserDrivePrefix (pName, &bUserVolume);
	if (pRelative == 0 || pRelative[0] == '\0')
	{
		return FALSE;
	}

	const char *pDirectory = bUserVolume ? pUserBase : pBase;
	if (pDirectory == 0 || pDirectory[0] == '\0')
	{
		if (   !StartsWithIgnoreCase (pRelative, "SD:")
		    && !StartsWithIgnoreCase (pRelative, "USB:"))
		{
			return FALSE;
		}
		pDirectory = "";
	}

	CAtariStorage::MakePath (pOut, nSize, pDirectory, pRelative);
	return pOut[0] != '\0';
}

/*
 * Reads a whole file into a heap buffer and NUL-terminates it.
 * Returns the buffer and its raw length, or NULL on any failure.
 */
char *ReadWholeFile (const char *pPath, unsigned nMaxBytes,
		     unsigned *pLength, unsigned *pCapacity)
{
	if (pLength != 0) *pLength = 0;
	if (pCapacity != 0) *pCapacity = 0;
	if (pPath == 0 || pPath[0] == '\0')
	{
		return 0;
	}

	long nSize = CAtariStorage::FileSize (pPath);
	if (nSize < 0 || (unsigned long) nSize > nMaxBytes)
	{
		return 0;
	}

	char *pData = (char *) malloc ((size_t) nSize + 1);
	if (pData == 0)
	{
		return 0;
	}

	FILE *pFile = ATARI_VFS_Open (pPath, "rb");
	if (pFile == 0)
	{
		free (pData);
		return 0;
	}

	size_t nRead = ATARI_VFS_Read (pData, 1, (size_t) nSize, pFile);
	int nError = ATARI_VFS_Error (pFile);
	ATARI_VFS_Close (pFile);

	if (nRead != (size_t) nSize || nError != 0)
	{
		free (pData);
		return 0;
	}

	pData[nSize] = '\0';
	if (pLength != 0) *pLength = (unsigned) nSize;
	if (pCapacity != 0) *pCapacity = (unsigned) nSize + 1;
	return pData;
}

void DrawTextClip (CAtariVideoOut *pVideo, unsigned nX, unsigned nY,
		   unsigned nColumns, TAtariColor Color, const char *pText)
{
	if (pVideo == 0 || pText == 0)
	{
		return;
	}

	char Visible[512];
	unsigned n = 0;
	while (pText[n] != '\0' && n < nColumns && n + 1 < sizeof Visible)
	{
		Visible[n] = pText[n];
		n++;
	}
	Visible[n] = '\0';
	pVideo->DrawText (nX, nY, Color, Visible);
}

/*
 * Copies pText clipped to nColumns, keeping its tail.  Used for the full path
 * in the picker header, where the final directory is the useful part.
 */
void CopyClippedTail (char *pDst, unsigned nDstSize, const char *pSrc,
		      unsigned nColumns)
{
	if (pDst == 0 || nDstSize == 0)
	{
		return;
	}
	if (pSrc == 0)
	{
		pSrc = "";
	}

	if (nColumns > nDstSize - 1)
	{
		nColumns = nDstSize - 1;
	}

	unsigned nLength = (unsigned) strlen (pSrc);
	if (nLength <= nColumns)
	{
		memcpy (pDst, pSrc, nLength + 1);
		return;
	}
	if (nColumns <= 3)
	{
		memcpy (pDst, pSrc + nLength - nColumns, nColumns);
		pDst[nColumns] = '\0';
		return;
	}

	memcpy (pDst, "...", 3);
	memcpy (pDst + 3, pSrc + nLength - (nColumns - 3), nColumns - 3);
	pDst[nColumns] = '\0';
}

/*
 * Draws one full picker row.  A selected row fills every cell inversely, so
 * the highlight is visible even across the name column and the blank tail.
 */
void DrawPickerLine (CAtariVideoOut *pVideo, unsigned nX, unsigned nY,
		     unsigned nColumns, unsigned nCharWidth, const char *pText,
		     boolean bSelected, TAtariColor TextColor,
		     TAtariColor CursorBackground)
{
	if (pVideo == 0 || nColumns == 0)
	{
		return;
	}
	if (nColumns > 200)
	{
		nColumns = 200;
	}

	if (!bSelected)
	{
		char Visible[201];
		unsigned n = 0;
		while (pText != 0 && pText[n] != '\0' && n < nColumns)
		{
			Visible[n] = pText[n];
			n++;
		}
		while (n < nColumns)
		{
			Visible[n++] = ' ';
		}
		Visible[n] = '\0';
		pVideo->DrawText (nX, nY, TextColor, Visible);
		return;
	}

	unsigned nLength = pText != 0 ? (unsigned) strlen (pText) : 0;
	for (unsigned i = 0; i < nColumns; i++)
	{
		char c = i < nLength ? pText[i] : ' ';
		pVideo->DrawInverseChar (nX + i * nCharWidth, nY,
					 TextColor, CursorBackground, c);
	}
}

const unsigned SourceInitialCapacity = 4096;

const unsigned char StatusN = 0x80;
const unsigned char StatusV = 0x40;
const unsigned char StatusB = 0x10;
const unsigned char StatusD = 0x08;
const unsigned char StatusI = 0x04;
const unsigned char StatusZ = 0x02;
const unsigned char StatusC = 0x01;
}

CMonitor::CMonitor (void)
:	m_pVideo (0),
	m_nMode (ModeConsole),
	m_pOutput (0),
	m_nOutFirst (0),
	m_nOutCount (0),
	m_nOutScroll (0),
	m_nConsoleRows (0),
	m_nConsoleColumns (0),
	m_LayoutX (0),
	m_nCommandLength (0),
	m_nCommandCursor (0),
	m_nCommandLeft (0),
	m_nPointer (0),
	m_pSource (0),
	m_nSourceCapacity (0),
	m_nSourceLength (0),
	m_nCursor (0),
	m_nDesiredColumn (0),
	m_nTopLine (0),
	m_nLeftColumn (0),
	m_nEditorRows (0),
	m_nEditorColumns (0),
	m_pClipboard (0),
	m_nClipboardLength (0),
	m_nClipboardCapacity (0),
	m_bSelection (FALSE),
	m_nSelectionAnchor (0),
	m_nFilePromptLength (0),
	m_nFilePromptCursor (0),
	m_nFilePromptLeft (0),
	m_bFilePromptFresh (FALSE),
	m_nFilePrompt (FilePromptNone),
	m_bFileThenLoad (FALSE),
	m_bSourceDirty (FALSE),
	m_bFileMessage (FALSE),
	m_nPickerCount (0),
	m_nPickerSelected (0),
	m_nPickerTop (0),
	m_nPickerRows (0),
	m_bPickerParent (FALSE),
	m_bPickerBackSelected (FALSE),
	m_bPickerTruncated (FALSE),
	m_bGoRequest (FALSE),
	m_bQuitRequest (FALSE),
	m_bTrapSession (FALSE),
	m_bEditorAssemble (FALSE),
	m_bEditorError (FALSE),
	m_bHaveAsmDiagnostic (FALSE),
	m_nAsmFirstSourceLine (0),
	m_nRepeatKey (0),
	m_cRepeatChar (0),
	m_nRepeatAtTicks (0),
	m_nRepeatIntervalMs (0),
	m_bRepeatShift (FALSE),
	m_bRepeatControl (FALSE),
	m_pAssembler (0),
	m_nEmitBytes (0),
	m_nEmitFirst (0),
	m_nEmitLast (0),
	m_bEmitAny (FALSE),
	m_nAsmErrors (0),
	m_pStorage (0),
	m_pIncludes (0),
	m_nIncludeCount (0),
	m_nIncludeCapacity (0)
{
	m_pOutput = (char *) malloc (OutputLines * OutputColumns);
	if (m_pOutput != 0)
	{
		m_pOutput[0] = '\0';
	}
	memset (m_Breakpoint, 0, sizeof m_Breakpoint);
	m_Command[0] = '\0';
	m_AsmErrorText[0] = '\0';
	m_SourcePath[0] = '\0';
	m_FilePromptText[0] = '\0';
	m_FilePath[0] = '\0';
	m_FileMessage[0] = '\0';
	m_PickerDirectory[0] = '\0';
}

CMonitor::~CMonitor (void)
{
	ClearIncludes ();
	delete m_pAssembler;
	free (m_pClipboard);
	free (m_pSource);
	free (m_pOutput);
}

void CMonitor::Initialize (CAtariVideoOut *pVideo, CAtariStorage *pStorage)
{
	m_pVideo = pVideo;
	m_pStorage = pStorage;
}

void CMonitor::Open (void)
{
	m_bGoRequest = FALSE;
	m_bQuitRequest = FALSE;
	m_bTrapSession = FALSE;
	m_bEditorAssemble = FALSE;
	m_nRepeatKey = 0;
	m_cRepeatChar = 0;
	m_nFilePrompt = FilePromptNone;
	m_bFileThenLoad = FALSE;
	m_bFileMessage = FALSE;
	m_nMode = ModeConsole;
	SourceClearSelection ();
	ResetInput ();
	m_nOutScroll = 0;
	atari_cpu_state_t State;
	ATARI_MonitorGetCPU (&State);
	m_nPointer = State.pc & 0xffff;

	if (m_nOutCount == 0)
	{
		PrintLine ("Atari 6502 Monitor.  Type H for help.");
	}
}

void CMonitor::Close (void)
{
	ResetInput ();
	m_nMode = ModeConsole;
	SourceClearSelection ();
	m_nRepeatKey = 0;
	m_cRepeatChar = 0;
	m_nFilePrompt = FilePromptNone;
	m_bFileThenLoad = FALSE;
	m_bFileMessage = FALSE;
	m_bGoRequest = FALSE;
	m_bQuitRequest = FALSE;
	m_bTrapSession = FALSE;
}

void CMonitor::ResetInput (void)
{
	m_nCommandLength = 0;
	m_nCommandCursor = 0;
	m_nCommandLeft = 0;
	m_Command[0] = '\0';
	m_History.ResetBrowsing ();
}

boolean CMonitor::ConsumeGoRequest (void)
{
	boolean b = m_bGoRequest;
	m_bGoRequest = FALSE;
	return b;
}

boolean CMonitor::ConsumeQuitRequest (void)
{
	boolean b = m_bQuitRequest;
	m_bQuitRequest = FALSE;
	return b;
}

void CMonitor::NotifyTrap (const char *pReason, int nReason)
{
	m_bTrapSession = TRUE;
	m_nMode = ModeConsole;
	ResetInput ();
	m_nOutScroll = 0;
	atari_cpu_state_t State;
	ATARI_MonitorGetCPU (&State);
	m_nPointer = State.pc & 0xffff;
	Printf ("Stopped: %s", pReason != 0 ? pReason : "execution stop");
	if (   nReason == ATARI_DEBUG_STOP_STEP
	    || nReason == ATARI_DEBUG_STOP_BRK
	    || nReason == ATARI_DEBUG_STOP_FAULT)
	{
		CmdDisassemble ("");
	}
}

void CMonitor::RequestQuit (void)
{
	if (!m_bQuitRequest)
	{
		ATARI_RuntimeLog ("Monitor: closed");
	}
	ATARI_MonitorDisarm ();
	m_bQuitRequest = TRUE;
}

boolean CMonitor::Tick (void)
{
	/*
	 * The USB keyboard reports transitions, not repeats.  Monitor input
	 * repeats the navigation/editing keys, and in the source editor Space and
	 * Backspace as well.  Other printable keys remain one press each.
	 */
	if (m_nRepeatKey == 0 && m_cRepeatChar == 0)
	{
		return FALSE;
	}

	unsigned nNow = CTimer::Get ()->GetTicks ();
	if ((int) (nNow - m_nRepeatAtTicks) < 0)
	{
		return FALSE;
	}
	m_nRepeatAtTicks = nNow + MSEC2HZ (m_nRepeatIntervalMs);
	if (m_cRepeatChar != 0)
	{
		char c = m_cRepeatChar;
		if (m_nMode == ModeSource)
		{
			SourceKey (0, TRUE, m_bRepeatShift, m_bRepeatControl, c);
		}
		return TRUE;
	}

	int nKey = m_nRepeatKey;
	m_nRepeatKey = 0;
	boolean bHandled = (m_nMode == ModeSource)
			 ? SourceKey (nKey, TRUE, m_bRepeatShift,
				      m_bRepeatControl, 0)
			 : ConsoleKey (nKey, TRUE, FALSE, FALSE, 0);
	m_nRepeatKey = nKey;
	return bHandled;
}

const char *CMonitor::GetFooterHint (void) const
{
	if (m_nMode == ModeSource)
	{
		if (m_nFilePrompt == FilePromptLoad)
		{
			return SourcePickerPathMode ()
			     ? "Enter opens path  Esc cancel"
			     : "Type to filter  Enter open  Esc cancel";
		}
		return "Ctrl+L/S load/save  F5 asm  Esc done";
	}
	return "H help  G go  A asm  Q/Esc exit";
}

void CMonitor::PrintLine (const char *pText)
{
	if (m_pOutput == 0 || pText == 0)
	{
		return;
	}

	char Text[OutputColumns];
	unsigned nLength = 0;
	while (pText[nLength] != '\0' && nLength + 1 < OutputColumns)
	{
		char c = pText[nLength];
		if (c == '\r' || c == '\n' || c == '\t')
		{
			c = ' ';
		}
		Text[nLength++] = c;
	}

	unsigned nWidth = m_nConsoleColumns != 0 ? m_nConsoleColumns : 54;
	if (nWidth < 16) nWidth = 16;
	if (nWidth > OutputColumns - 1) nWidth = OutputColumns - 1;

	if (nLength == 0)
	{
		AppendOutputLine (Text, 0);
	}
	else
	{
		unsigned nPos = 0;
		while (nPos < nLength)
		{
			unsigned nTake = nLength - nPos;
			if (nTake > nWidth)
			{
				nTake = nWidth;
				/* Prefer a word break; a long word is split. */
				unsigned nBreak = nTake;
				for (unsigned i = nTake; i > 0; i--)
				{
					if (Text[nPos + i - 1] == ' ')
					{
						nBreak = i - 1;
						break;
					}
				}
				if (nBreak > 0)
				{
					nTake = nBreak;
				}
			}

			unsigned nChunk = nTake;
			while (nChunk > 0 && Text[nPos + nChunk - 1] == ' ')
			{
				nChunk--;
			}
			AppendOutputLine (Text + nPos, nChunk);
			nPos += nTake;
			while (nPos < nLength && Text[nPos] == ' ')
			{
				nPos++;
			}
		}
	}

	m_nOutScroll = 0;
}

void CMonitor::AppendOutputLine (const char *pText, unsigned nLength)
{
	if (m_pOutput == 0)
	{
		return;
	}
	if (nLength > OutputColumns - 1)
	{
		nLength = OutputColumns - 1;
	}

	if (m_nOutCount == OutputLines)
	{
		/* Drop the oldest line. */
		m_nOutFirst = (m_nOutFirst + 1) % OutputLines;
		m_nOutCount--;
	}

	unsigned nSlot = (m_nOutFirst + m_nOutCount) % OutputLines;
	if (nLength != 0)
	{
		memcpy (m_pOutput + nSlot * OutputColumns, pText, nLength);
	}
	m_pOutput[nSlot * OutputColumns + nLength] = '\0';
	m_nOutCount++;
}

void CMonitor::Printf (const char *pFormat, ...)
{
	char Text[OutputColumns];
	va_list Args;
	va_start (Args, pFormat);
	vsnprintf (Text, sizeof Text, pFormat, Args);
	va_end (Args);
	PrintLine (Text);
}

boolean CMonitor::ParseHex (const char **ppText, unsigned *pValue)
{
	const char *p = SkipSpaces (*ppText);
	if (*p == '$')
	{
		p++;
	}
	else if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
	{
		p += 2;
	}

	if (!IsHex (*p))
	{
		return FALSE;
	}

	unsigned nValue = 0;
	unsigned nDigits = 0;
	while (IsHex (*p))
	{
		nValue = (nValue << 4) | HexValue (*p++);
		nDigits++;
		if (nDigits > 4)
		{
			return FALSE;
		}
	}

	*ppText = p;
	*pValue = nValue;
	return TRUE;
}

boolean CMonitor::ParseHexBytes (const char **ppText, unsigned char *pBytes,
				  unsigned nMaxBytes, unsigned *pCount)
{
	const char *p = SkipSpaces (*ppText);
	unsigned nCount = 0;
	int nHigh = -1;

	while (*p != '\0')
	{
		if (*p == ' ' || *p == '\t' || *p == ',')
		{
			p++;
			continue;
		}
		if (!IsHex (*p))
		{
			break;
		}
		if (nCount >= nMaxBytes)
		{
			return FALSE;
		}

		if (nHigh < 0)
		{
			nHigh = (int) HexValue (*p++);
		}
		else
		{
			pBytes[nCount++] = (unsigned char) ((nHigh << 4)
							   | (int) HexValue (*p++));
			nHigh = -1;
		}
	}

	/*
	 * DDT accepts an odd final nibble as the low nibble of a byte:
	 * 01AAB means 01 AA 0B.  Keep that useful behaviour.
	 */
	if (nHigh >= 0)
	{
		if (nCount >= nMaxBytes)
		{
			return FALSE;
		}
		pBytes[nCount++] = (unsigned char) nHigh;
	}

	*ppText = p;
	*pCount = nCount;
	return TRUE;
}

char CMonitor::Atascii (unsigned char c) const
{
	if (c >= 0x20 && c <= 0x7e)
	{
		return (char) c;
	}
	if (c == 0x9b)
	{
		return '.';
	}
	return '.';
}

boolean CMonitor::HandleKeyEvent (int nKey, boolean bPressed, boolean bShift,
				  boolean bControl, char c)
{
	if (!bPressed)
	{
		if (nKey == m_nRepeatKey)
		{
			m_nRepeatKey = 0;
			m_bRepeatShift = FALSE;
			m_bRepeatControl = FALSE;
		}
		if (   m_cRepeatChar != 0
		    && (nKey == ATARI_KEY_SPACE || nKey == ATARI_KEY_BACKSPACE))
		{
			m_cRepeatChar = 0;
			m_bRepeatShift = FALSE;
			m_bRepeatControl = FALSE;
		}
		return TRUE;
	}

	m_nRepeatKey = 0;
	m_cRepeatChar = 0;
	m_bRepeatShift = FALSE;
	m_bRepeatControl = FALSE;
	boolean bHandled = m_nMode == ModeSource
			 ? SourceKey (nKey, bPressed, bShift, bControl, c)
			 : ConsoleKey (nKey, bPressed, bShift, bControl, c);

	/*
	 * A few navigation and editing keys repeat while held.  Printable keys
	 * do not: a held key must not fill the console or source with characters.
	 */
	if (bHandled)
	{
		boolean bRepeat = nKey == ATARI_KEY_LEFT
			       || nKey == ATARI_KEY_RIGHT
			       || nKey == ATARI_KEY_UP
			       || nKey == ATARI_KEY_DOWN
			       || nKey == ATARI_KEY_BACKSPACE
			       || nKey == ATARI_KEY_DELETE_CHAR;
		if (bRepeat && c == 0)
		{
			m_nRepeatKey = nKey;
			m_bRepeatShift = bShift;
			m_bRepeatControl = bControl;
			m_nRepeatIntervalMs = 70;
			m_nRepeatAtTicks = CTimer::Get ()->GetTicks () + MSEC2HZ (400);
		}
		else if (m_nMode == ModeSource && (c == ' ' || c == 8))
		{
			m_cRepeatChar = c;
			m_bRepeatShift = bShift;
			m_bRepeatControl = bControl;
			m_nRepeatIntervalMs = 70;
			m_nRepeatAtTicks = CTimer::Get ()->GetTicks () + MSEC2HZ (400);
		}
	}

	return bHandled;
}

boolean CMonitor::ConsoleKey (int nKey, boolean bPressed, boolean bShift,
			      boolean bControl, char c)
{
	(void) bPressed;
	(void) bControl;

	if (c != 0)
	{
		if (c == 8 || c == 127)
		{
			if (m_nCommandCursor > 0)
			{
				memmove (m_Command + m_nCommandCursor - 1,
					 m_Command + m_nCommandCursor,
					 m_nCommandLength - m_nCommandCursor + 1);
				m_nCommandCursor--;
				m_nCommandLength--;
			}
			return TRUE;
		}
		if (c >= 32 && c < 127)
		{
			if (m_nCommandLength < ConsoleLineMax)
			{
				memmove (m_Command + m_nCommandCursor + 1,
					 m_Command + m_nCommandCursor,
					 m_nCommandLength - m_nCommandCursor + 1);
				m_Command[m_nCommandCursor++] = c;
				m_nCommandLength++;
			}
			return TRUE;
		}
	}

	if (bShift && nKey == ATARI_KEY_UP)
	{
		unsigned nRows = m_nConsoleRows > 4 ? m_nConsoleRows - 3 : 1;
		m_nOutScroll += nRows;
		return TRUE;
	}
	if (bShift && nKey == ATARI_KEY_DOWN)
	{
		unsigned nRows = m_nConsoleRows > 4 ? m_nConsoleRows - 3 : 1;
		m_nOutScroll = m_nOutScroll > nRows ? m_nOutScroll - nRows : 0;
		return TRUE;
	}

	switch (nKey)
	{
	case ATARI_KEY_LEFT:
		if (m_nCommandCursor > 0) m_nCommandCursor--;
		return TRUE;

	case ATARI_KEY_RIGHT:
		if (m_nCommandCursor < m_nCommandLength) m_nCommandCursor++;
		return TRUE;

	case ATARI_KEY_UP:
	case ATARI_KEY_DOWN:
	{
		const char *pLine = nKey == ATARI_KEY_UP
				  ? m_History.Up (m_Command)
				  : m_History.Down ();
		if (pLine != 0)
		{
			CopyText (m_Command, sizeof m_Command, pLine);
			m_nCommandLength = (unsigned) strlen (m_Command);
			m_nCommandCursor = m_nCommandLength;
			m_nCommandLeft = 0;
		}
		return TRUE;
	}

	case ATARI_KEY_BACKSPACE:
		if (m_nCommandCursor > 0)
		{
			memmove (m_Command + m_nCommandCursor - 1,
				 m_Command + m_nCommandCursor,
				 m_nCommandLength - m_nCommandCursor + 1);
			m_nCommandCursor--;
			m_nCommandLength--;
		}
		return TRUE;

	case ATARI_KEY_DELETE_CHAR:
		if (m_nCommandCursor < m_nCommandLength)
		{
			memmove (m_Command + m_nCommandCursor,
				 m_Command + m_nCommandCursor + 1,
				 m_nCommandLength - m_nCommandCursor);
			m_nCommandLength--;
		}
		return TRUE;

	case ATARI_KEY_RETURN:
		ExecuteCommand ();
		return TRUE;

	case ATARI_KEY_ESCAPE:
		/* Esc and Q leave the same way, including disarming execution. */
		RequestQuit ();
		return TRUE;

	default:
		return TRUE;
	}
}

boolean CMonitor::ParseHexBytesArgs (const char *pArgs, unsigned char *pBytes,
				     unsigned *pCount)
{
	const char *p = SkipSpaces (pArgs);
	return ParseHexBytes (&p, pBytes, MaxDepositBytes, pCount)
	    && *SkipSpaces (p) == '\0';
}

void CMonitor::ExecuteCommand (void)
{
	Printf ("> %s", m_Command);
	if (*SkipSpaces (m_Command) != '\0')
	{
		m_History.Add (m_Command);
	}

	char Command[16];
	const char *pArgs;
	MonitorSplitCommand (m_Command, Command, sizeof Command, &pArgs);

	if (strcmp (Command, "E") == 0)
	{
		CmdExamine (pArgs);
	}
	else if (strcmp (Command, "L") == 0 || strcmp (Command, "U") == 0)
	{
		CmdDisassemble (pArgs);
	}
	else if (strcmp (Command, "D") == 0)
	{
		CmdDeposit (pArgs);
	}
	else if (strcmp (Command, "G") == 0)
	{
		CmdGo (pArgs);
	}
	else if (strcmp (Command, "I") == 0 || strcmp (Command, "T") == 0)
	{
		CmdStep (pArgs);
	}
	else if (strcmp (Command, "*") == 0)
	{
		CmdSetAddress (pArgs);
	}
	else if (strcmp (Command, "R") == 0)
	{
		CmdRegisters (pArgs);
	}
	else if (strcmp (Command, "B") == 0)
	{
		CmdBreakpoints (pArgs);
	}
	else if (strcmp (Command, "S") == 0)
	{
		CmdSearch (pArgs);
	}
	else if (strcmp (Command, "A") == 0 || strcmp (Command, "EDIT") == 0)
	{
		if (OpenSource ())
		{
			m_nMode = ModeSource;
			m_nOutScroll = 0;
		}
	}
	else if (strcmp (Command, "ASM") == 0)
	{
		CmdAssemble (pArgs);
	}
	else if (strcmp (Command, "CLS") == 0)
	{
		m_nOutFirst = 0;
		m_nOutCount = 0;
		m_nOutScroll = 0;
	}
	else if (strcmp (Command, "H") == 0 || strcmp (Command, "?") == 0)
	{
		CmdHelp ();
	}
	else if (strcmp (Command, "Q") == 0 || strcmp (Command, "QUIT") == 0)
	{
		RequestQuit ();
	}
	else if (Command[0] == '\0')
	{
		/* Empty command: nothing but a fresh prompt. */
	}
	else
	{
		Printf ("Unknown command '%s'.  Type H for help.", Command);
	}

	ResetInput ();
}

void CMonitor::CmdExamine (const char *pArgs)
{
	unsigned nStart = m_nPointer;
	unsigned nEnd = 0;
	boolean bHaveEnd = FALSE;
	const char *p = SkipSpaces (pArgs);

	if (*p != '\0')
	{
		if (!ParseHex (&p, &nStart))
		{
			PrintLine ("E: start address must be hexadecimal.");
			return;
		}
		m_nPointer = nStart;
		p = SkipSpaces (p);
		if (*p == ',')
		{
			p = SkipSpaces (p + 1);
		}
		if (*p != '\0')
		{
			if (!ParseHex (&p, &nEnd) || *SkipSpaces (p) != '\0')
			{
				PrintLine ("E: bad end address.");
				return;
			}
			bHaveEnd = TRUE;
		}
	}

	unsigned nCount;
	if (bHaveEnd)
	{
		if ((nEnd & 0xffff) < nStart)
		{
			PrintLine ("E: range crosses the 16-bit address boundary.");
			return;
		}
		nCount = (nEnd & 0xffff) - nStart + 1;
	}
	else
	{
		/*
		 * Eight rows of eight bytes.  The default range follows the 6502's
		 * 16-bit wrap so it is always eight full rows, including at $FFF0.
		 */
		nCount = 64;
	}

	if (nCount > 256)
	{
		nCount = 256;
		PrintLine ("E: range limited to 256 bytes.");
	}

	for (unsigned n = 0; n < nCount; n += 8)
	{
		char Line[OutputColumns];
		unsigned nRow = nStart + n;
		unsigned nLen = nCount - n;
		if (nLen > 8) nLen = 8;
		snprintf (Line, sizeof Line, "%04X ", nRow & 0xffff);
		char *pOut = Line + 5;
		for (unsigned i = 0; i < 8; i++)
		{
			unsigned nAddr = (nStart + n + i) & 0xffff;
			if (i < nLen)
			{
				pOut += snprintf (pOut, sizeof Line - (unsigned) (pOut - Line),
						  "%02X ", ATARI_MonitorPeek (nAddr));
			}
			else
			{
				pOut += snprintf (pOut, sizeof Line - (unsigned) (pOut - Line),
						  "   ");
			}
		}
		*pOut++ = '|';
		*pOut++ = ' ';
		for (unsigned i = 0; i < nLen; i++)
		{
			unsigned nAddr = (nStart + n + i) & 0xffff;
			*pOut++ = Atascii (ATARI_MonitorPeek (nAddr));
		}
		*pOut = '\0';
		PrintLine (Line);
	}
}

void CMonitor::CmdDisassemble (const char *pArgs)
{
	unsigned nAddr = m_nPointer;
	unsigned nCount = 16;
	const char *p = SkipSpaces (pArgs);
	if (*p != '\0')
	{
		if (!ParseHex (&p, &nAddr))
		{
			PrintLine ("L: address must be hexadecimal.");
			return;
		}
		p = SkipSpaces (p);
		if (*p != '\0')
		{
			if (!ParseHex (&p, &nCount) || *SkipSpaces (p) != '\0')
			{
				PrintLine ("L: bad instruction count.");
				return;
			}
		}
	}
	if (nCount == 0) nCount = 1;
	if (nCount > 64)
	{
		nCount = 64;
		PrintLine ("L: count limited to 64.");
	}

	for (unsigned n = 0; n < nCount; n++)
	{
		char Disasm[64];
		unsigned nLen = Asm6502Disassemble (nAddr, DisassemblerRead, this,
						    Disasm, sizeof Disasm);
		if (nLen == 0 || nLen > 3)
		{
			nLen = 1;
			CopyText (Disasm, sizeof Disasm, ".BYTE");
		}

		char Line[OutputColumns];
		int nPos = snprintf (Line, sizeof Line, "%04X  ", nAddr & 0xffff);
		for (unsigned i = 0; i < 3; i++)
		{
			if (i < nLen)
			{
				nPos += snprintf (Line + nPos, sizeof Line - (unsigned) nPos,
						  "%02X ", ATARI_MonitorPeek ((nAddr + i) & 0xffff));
			}
			else
			{
				nPos += snprintf (Line + nPos, sizeof Line - (unsigned) nPos,
						  "   ");
			}
		}
		nPos += snprintf (Line + nPos, sizeof Line - (unsigned) nPos, " %s", Disasm);
		(void) nPos;
		PrintLine (Line);
		nAddr = (nAddr + nLen) & 0xffff;
	}
}

void CMonitor::CmdDeposit (const char *pArgs)
{
	const char *p = SkipSpaces (pArgs);
	unsigned nAddr;
	if (!ParseHex (&p, &nAddr))
	{
		PrintLine ("D: address must be hexadecimal.");
		return;
	}
	p = SkipSpaces (p);
	if (*p != ',')
	{
		PrintLine ("D: address must be followed by a comma.");
		return;
	}
	p++;

	unsigned char Bytes[MaxDepositBytes];
	unsigned nCount = 0;
	if (!ParseHexBytes (&p, Bytes, MaxDepositBytes, &nCount)
	    || nCount == 0 || *SkipSpaces (p) != '\0')
	{
		PrintLine ("D: one to six hex bytes after the comma.");
		return;
	}

	for (unsigned i = 0; i < nCount; i++)
	{
		ATARI_MonitorPoke ((nAddr + i) & 0xffff, Bytes[i]);
	}
	char Line[OutputColumns];
	int nPos = snprintf (Line, sizeof Line, "D %04X:", nAddr & 0xffff);
	for (unsigned i = 0; i < nCount; i++)
	{
		nPos += snprintf (Line + nPos, sizeof Line - (unsigned) nPos,
				  " %02X", Bytes[i]);
	}
	(void) nPos;
	PrintLine (Line);
	m_nPointer = (nAddr + nCount) & 0xffff;
}

void CMonitor::CmdGo (const char *pArgs)
{
	unsigned nAddr;
	const char *p = SkipSpaces (pArgs);
	atari_cpu_state_t State;
	ATARI_MonitorGetCPU (&State);

	if (*p != '\0')
	{
		if (!ParseHex (&p, &nAddr) || *SkipSpaces (p) != '\0')
		{
			PrintLine ("G: address must be hexadecimal.");
			return;
		}
		State.pc = nAddr & 0xffff;
		ATARI_MonitorSetCPU (&State);
	}

	SyncBreakpoints ();
	ATARI_MonitorArmGo (State.pc);
	ATARI_RuntimeLog ("Monitor: continue at PC 0x%04X",
			  State.pc & 0xffff);
	m_bGoRequest = TRUE;
}

void CMonitor::CmdStep (const char *pArgs)
{
	unsigned nCount = 1;
	const char *p = SkipSpaces (pArgs);
	if (*p != '\0'
	    && (!ParseHex (&p, &nCount) || *SkipSpaces (p) != '\0'))
	{
		PrintLine ("I: count must be hexadecimal.");
		return;
	}
	if (nCount == 0)
	{
		nCount = 1;
	}

	atari_cpu_state_t State;
	ATARI_MonitorGetCPU (&State);
	SyncBreakpoints ();
	ATARI_MonitorArmStep (State.pc, nCount);
	m_bGoRequest = TRUE;
}

void CMonitor::CmdSetAddress (const char *pArgs)
{
	unsigned nAddress;
	const char *p = SkipSpaces (pArgs);
	if (!ParseHex (&p, &nAddress) || *SkipSpaces (p) != '\0')
	{
		PrintLine ("*: address must be hexadecimal, e.g. * 5000");
		return;
	}

	atari_cpu_state_t State;
	ATARI_MonitorGetCPU (&State);
	State.pc = nAddress & 0xffff;
	ATARI_MonitorSetCPU (&State);

	/*
	 * The Monitor pointer drives the E, L and S defaults and is separate from
	 * the CPU pointer.  Move both so "* 5000" is followed by E, L or S at
	 * 5000; nothing is executed.
	 */
	m_nPointer = nAddress & 0xffff;
	Printf ("PC %04X.", nAddress & 0xffff);
}

void CMonitor::SyncBreakpoints (void)
{
	unsigned short Addresses[8];
	unsigned char Enabled[8];
	for (unsigned i = 0; i < 8; i++)
	{
		Addresses[i] = m_Breakpoint[i].address;
		Enabled[i] = m_Breakpoint[i].enabled ? 1 : 0;
	}
	ATARI_MonitorSetBreakpoints (Addresses, Enabled, 8);
}

void CMonitor::CmdRegisters (const char *pArgs)
{
	atari_cpu_state_t State;
	ATARI_MonitorGetCPU (&State);

	const char *p = SkipSpaces (pArgs);
	if (*p == '\0')
	{
		PrintRegisters (&State);
		return;
	}

	char Name[8];
	unsigned n = 0;
	while (*p != '\0' && *p != ' ' && *p != '\t' && n + 1 < sizeof Name)
	{
		Name[n++] = Upper (*p++);
	}
	Name[n] = '\0';
	p = SkipSpaces (p);

	unsigned nValue;
	if (!ParseHex (&p, &nValue) || *SkipSpaces (p) != '\0')
	{
		PrintLine ("R: register value must be hexadecimal.");
		return;
	}

	if (strcmp (Name, "PC") == 0)
	{
		State.pc = nValue & 0xffff;
	}
	else if (strcmp (Name, "A") == 0) State.a = (unsigned char) nValue;
	else if (strcmp (Name, "X") == 0) State.x = (unsigned char) nValue;
	else if (strcmp (Name, "Y") == 0) State.y = (unsigned char) nValue;
	else if (strcmp (Name, "S") == 0 || strcmp (Name, "SP") == 0)
		State.s = (unsigned char) nValue;
	else if (strcmp (Name, "P") == 0) State.p = (unsigned char) nValue;
	else
	{
		PrintLine ("R: use PC, A, X, Y, S or P.");
		return;
	}

	ATARI_MonitorSetCPU (&State);
	PrintRegisters (&State);
}

void CMonitor::PrintRegisters (const atari_cpu_state_t *pState)
{
	char Flags[9];
	const unsigned char Bits[8] =
	{
		StatusN, StatusV, 0x20, StatusB,
		StatusD, StatusI, StatusZ, StatusC
	};
	const char Names[8] = { 'N', 'V', '-', 'B', 'D', 'I', 'Z', 'C' };
	for (unsigned i = 0; i < 8; i++)
	{
		Flags[i] = (Bits[i] != 0 && (pState->p & Bits[i]) != 0)
			 ? Names[i] : '-';
	}
	Flags[8] = '\0';
	Printf ("PC %04X  A %02X  X %02X  Y %02X  SP %02X  P %02X  %s",
		pState->pc & 0xffff, pState->a & 0xff, pState->x & 0xff,
		pState->y & 0xff, pState->s & 0xff, pState->p & 0xff, Flags);
}

void CMonitor::CmdBreakpoints (const char *pArgs)
{
	const char *p = SkipSpaces (pArgs);
	if (*p == '\0')
	{
		boolean bAny = FALSE;
		for (unsigned i = 0; i < 8; i++)
		{
			if (m_Breakpoint[i].enabled)
			{
				Printf ("B %u %04X", i + 1, m_Breakpoint[i].address);
				bAny = TRUE;
			}
		}
		if (!bAny)
		{
			PrintLine ("No breakpoints.");
		}
		return;
	}

	unsigned nSlot;
	if (!ParseHex (&p, &nSlot) || nSlot < 1 || nSlot > 8)
	{
		PrintLine ("B: slot must be 1 to 8.");
		return;
	}
	p = SkipSpaces (p);
	if (*p == ',') p++;
	p = SkipSpaces (p);

	if (*p == '\0')
	{
		m_Breakpoint[nSlot - 1].enabled = FALSE;
		Printf ("Breakpoint %u cleared.", nSlot);
		return;
	}

	unsigned nAddr;
	if (!ParseHex (&p, &nAddr) || *SkipSpaces (p) != '\0')
	{
		PrintLine ("B: address must be hexadecimal.");
		return;
	}
	m_Breakpoint[nSlot - 1].address = (unsigned short) (nAddr & 0xffff);
	m_Breakpoint[nSlot - 1].enabled = TRUE;
	Printf ("Breakpoint %u set at %04X.", nSlot, nAddr & 0xffff);
}

void CMonitor::CmdSearch (const char *pArgs)
{
	unsigned char Bytes[MaxDepositBytes];
	unsigned nCount = 0;
	if (!ParseHexBytesArgs (pArgs, Bytes, &nCount) || nCount == 0)
	{
		PrintLine ("S: up to six hexadecimal bytes to search for.");
		return;
	}

	unsigned nMatches = 0;
	for (unsigned nAddr = m_nPointer; nAddr <= 0xffff; nAddr++)
	{
		boolean bMatch = TRUE;
		for (unsigned i = 0; i < nCount; i++)
		{
			if (nAddr + i > 0xffff
			    || ATARI_MonitorPeek ((nAddr + i) & 0xffff) != Bytes[i])
			{
				bMatch = FALSE;
				break;
			}
		}
		if (bMatch)
		{
			Printf ("Found at %04X", nAddr);
			nMatches++;
			if (nMatches >= 32)
			{
				PrintLine ("S: stopped after 32 matches.");
				break;
			}
		}
	}
	if (nMatches == 0)
	{
		PrintLine ("No match.");
	}
}

boolean CMonitor::CmdAssemble (const char *pArgs)
{
	m_bEditorError = FALSE;
	m_bHaveAsmDiagnostic = FALSE;
	m_nAsmFirstSourceLine = 0;
	m_AsmErrorText[0] = '\0';

	if (!OpenSource ())
	{
		return FALSE;
	}

	unsigned nOrigin = m_nPointer;
	const char *p = SkipSpaces (pArgs);
	if (*p != '\0' && (!ParseHex (&p, &nOrigin) || *SkipSpaces (p) != '\0'))
	{
		PrintLine ("ASM: origin must be hexadecimal.");
		return FALSE;
	}

	if (m_pAssembler == 0)
	{
		m_pAssembler = new CAsm6502;
		if (m_pAssembler == 0)
		{
			PrintLine ("Assembler: out of memory.");
			return FALSE;
		}
	}

	m_pAssembler->SetEmitHandler (AssemblerEmit, this);
	m_pAssembler->SetDiagHandler (AssemblerDiagnostic, this);
	m_pAssembler->SetIncludeResolver (AssemblerInclude, this);
	m_pAssembler->Reset ();
	m_nAsmErrors = 0;
	m_nEmitBytes = 0;
	m_bEmitAny = FALSE;
	ClearIncludes ();

	boolean bOk = m_pAssembler->Assemble (m_pSource, m_nSourceLength, nOrigin);
	ClearIncludes ();
	if (!bOk)
	{
		Printf ("Assembly failed: %u error%s.", m_nAsmErrors,
			m_nAsmErrors == 1 ? "" : "s");
		if (!m_bHaveAsmDiagnostic)
		{
			CopyText (m_AsmErrorText, sizeof m_AsmErrorText,
				  "Assembly failed.");
		}
	}
	else if (!m_bEmitAny)
	{
		PrintLine ("Assembly complete; no bytes emitted.");
	}
	else
	{
		Printf ("Assembled %u bytes: %04X-%04X.", m_nEmitBytes,
			m_nEmitFirst & 0xffff, m_nEmitLast & 0xffff);
	}
	return bOk;
}

void CMonitor::CmdHelp (void)
{
	PrintLine ("E [addr [end]]  examine memory");
	PrintLine ("L [addr [n]]    disassemble");
	PrintLine ("D addr, bytes   deposit at address");
	PrintLine ("* addr          set PC and pointer");
	PrintLine ("R [reg value]   show/set registers");
	PrintLine ("G [addr]        go");
	PrintLine ("I [count]       step");
	PrintLine ("B n,addr        set breakpoint");
	PrintLine ("B n,            clear breakpoint");
	PrintLine ("B               list breakpoints");
	PrintLine ("S bytes...      search memory");
	PrintLine ("A               source editor");
	PrintLine ("ASM [origin]    assemble source");
	PrintLine ("CLS             clear console");
	PrintLine ("Up/Down         command history");
	PrintLine ("H / ?           help");
	PrintLine ("Q / Esc         return to OSD");
}

void CMonitor::AssemblerEmit (void *pContext, unsigned nAddress,
			      unsigned char nByte)
{
	CMonitor *p = (CMonitor *) pContext;
	if (p == 0) return;
	ATARI_MonitorPoke (nAddress & 0xffff, nByte);
	if (!p->m_bEmitAny)
	{
		p->m_nEmitFirst = nAddress & 0xffff;
		p->m_bEmitAny = TRUE;
	}
	p->m_nEmitLast = nAddress & 0xffff;
	p->m_nEmitBytes++;
}

void CMonitor::AssemblerDiagnostic (void *pContext, unsigned nLine,
				    const char *pMessage)
{
	CMonitor *p = (CMonitor *) pContext;
	if (p == 0) return;
	p->m_nAsmErrors++;
	boolean bSourceError = nLine > 0
			     && !p->DiagnosticFromInclude (pMessage);
	/*
	 * The status line follows the cursor: if any main-source error exists,
	 * show the first of those; otherwise show the first error overall
	 * (a global failure or an included-file error).
	 */
	if (!p->m_bHaveAsmDiagnostic
	    || (bSourceError && p->m_nAsmFirstSourceLine == 0))
	{
		p->m_bHaveAsmDiagnostic = TRUE;
		if (nLine > 0)
		{
			snprintf (p->m_AsmErrorText, sizeof p->m_AsmErrorText,
				  "Line %u: %s", nLine,
				  pMessage != 0 ? pMessage : "error");
		}
		else
		{
			snprintf (p->m_AsmErrorText, sizeof p->m_AsmErrorText,
				  "Error: %s",
				  pMessage != 0 ? pMessage : "error");
		}
	}
	if (bSourceError && p->m_nAsmFirstSourceLine == 0)
	{
		p->m_nAsmFirstSourceLine = nLine;
	}
	p->Printf ("%u: %s", nLine, pMessage != 0 ? pMessage : "error");
}

boolean CMonitor::DiagnosticFromInclude (const char *pMessage) const
{
	if (pMessage == 0)
	{
		return FALSE;
	}

	for (unsigned i = 0; i < m_nIncludeCount; i++)
	{
		const char *pName = m_pIncludes[i].pName;
		if (pName == 0)
		{
			continue;
		}
		unsigned n = 0;
		while (pName[n] != '\0' && n < 32)
		{
			n++;
		}
		if (n > 0
		    && strncmp (pMessage, pName, n) == 0
		    && pMessage[n] == ':' && pMessage[n + 1] == ' ')
		{
			return TRUE;
		}
	}
	return FALSE;
}

void CMonitor::ClearIncludes (void)
{
	if (m_pIncludes != 0)
	{
		for (unsigned i = 0; i < m_nIncludeCount; i++)
		{
			free (m_pIncludes[i].pName);
			free (m_pIncludes[i].pData);
		}
		free (m_pIncludes);
	}
	m_pIncludes = 0;
	m_nIncludeCount = 0;
	m_nIncludeCapacity = 0;
}

const char *CMonitor::AssemblerInclude (void *pContext, const char *pFilespec,
					unsigned *pLength)
{
	CMonitor *p = (CMonitor *) pContext;
	return p != 0 ? p->ResolveInclude (pFilespec, pLength) : 0;
}

const char *CMonitor::ResolveInclude (const char *pFilespec, unsigned *pLength)
{
	if (pLength == 0) return 0;
	*pLength = 0;
	if (pFilespec == 0 || *pFilespec == '\0') return 0;

	/*
	 * The assembler calls this once per include per pass.  Cache the text for
	 * the duration of Assemble(); the API promises the pointer stays valid
	 * until Assemble() returns, and included files are commonly reused by the
	 * validation and emission passes.
	 */
	for (unsigned i = 0; i < m_nIncludeCount; i++)
	{
		if (strcmp (m_pIncludes[i].pName, pFilespec) == 0)
		{
			*pLength = m_pIncludes[i].nLength;
			return m_pIncludes[i].pData;
		}
	}

	if (m_nIncludeCount >= 32)
	{
		return 0;
	}

	char Path[SourcePathMax];
	boolean bUserVolume = FALSE;
	const char *pRelative = StripUserDrivePrefix (pFilespec, &bUserVolume);
	if (pRelative == 0 || pRelative[0] == '\0')
	{
		return 0;
	}

	const char *pUserBase = m_pStorage != 0
			      ? m_pStorage->GetUserBase () : 0;
	boolean bHasVolume = StartsWithIgnoreCase (pRelative, "SD:")
			  || StartsWithIgnoreCase (pRelative, "USB:");

	char Directory[SourcePathMax];
	SourceBaseDirectory (Directory, sizeof Directory);

	unsigned nSize = 0;
	char *pData = 0;

	if (bHasVolume)
	{
		if (ResolveUserPath (pRelative, "", pUserBase, Path, sizeof Path))
		{
			pData = ReadWholeFile (Path, SourceMaxBytes, &nSize, 0);
		}
	}
	else if (bUserVolume)
	{
		if (ResolveUserPath (pRelative, pUserBase, pUserBase,
				     Path, sizeof Path))
		{
			pData = ReadWholeFile (Path, SourceMaxBytes, &nSize, 0);
		}
	}
	else
	{
		if (ResolveUserPath (pRelative, Directory, pUserBase,
				     Path, sizeof Path))
		{
			pData = ReadWholeFile (Path, SourceMaxBytes, &nSize, 0);
		}

		if (   pData == 0
		    && pUserBase != 0
		    && !SameTextIgnoreCase (Directory, pUserBase)
		    && ResolveUserPath (pRelative, pUserBase, pUserBase,
					Path, sizeof Path))
		{
			pData = ReadWholeFile (Path, SourceMaxBytes, &nSize, 0);
		}
	}

	if (pData == 0)
	{
		return 0;
	}

	if (m_nIncludeCount == m_nIncludeCapacity)
	{
		unsigned nCapacity = m_nIncludeCapacity == 0
				   ? 4 : m_nIncludeCapacity * 2;
		TInclude *pNew = (TInclude *) realloc (
			m_pIncludes, nCapacity * sizeof (TInclude));
		if (pNew == 0)
		{
			free (pData);
			return 0;
		}
		m_pIncludes = pNew;
		m_nIncludeCapacity = nCapacity;
	}

	char *pName = (char *) malloc (strlen (pFilespec) + 1);
	if (pName == 0)
	{
		free (pData);
		return 0;
	}
	strcpy (pName, pFilespec);

	m_pIncludes[m_nIncludeCount].pName = pName;
	m_pIncludes[m_nIncludeCount].pData = pData;
	m_pIncludes[m_nIncludeCount].nLength = (unsigned) nSize;
	m_nIncludeCount++;
	*pLength = (unsigned) nSize;
	return pData;
}

unsigned char CMonitor::DisassemblerRead (void *pContext, unsigned nAddress)
{
	(void) pContext;
	return ATARI_MonitorPeek (nAddress & 0xffff);
}

/* ---------------------------------------------------------------------------
 * Source editor
 * ------------------------------------------------------------------------- */

boolean CMonitor::OpenSource (void)
{
	if (m_pSource == 0)
	{
		m_pSource = (char *) malloc (SourceInitialCapacity);
		if (m_pSource == 0)
		{
			PrintLine ("Editor: out of memory.");
			return FALSE;
		}
		m_nSourceCapacity = SourceInitialCapacity;
		m_nSourceLength = 0;
		m_pSource[0] = '\0';
		m_nCursor = 0;
		m_nDesiredColumn = 0;
		m_nTopLine = 0;
		m_nLeftColumn = 0;
		m_SourcePath[0] = '\0';
		m_bSourceDirty = FALSE;
	}
	m_nFilePrompt = FilePromptNone;
	m_bFileThenLoad = FALSE;
	m_bFileMessage = FALSE;
	m_nRepeatKey = 0;
	m_cRepeatChar = 0;
	SourceClearSelection ();
	SourceEnsureCursorVisible ();
	return TRUE;
}

void CMonitor::CloseSource (void)
{
	m_nMode = ModeConsole;
	SourceClearSelection ();
	m_bEditorError = FALSE;
	m_nFilePrompt = FilePromptNone;
	m_bFileThenLoad = FALSE;
	m_bFileMessage = FALSE;
	m_nRepeatKey = 0;
	m_cRepeatChar = 0;
	ResetInput ();
}

boolean CMonitor::EnsureSourceCapacity (unsigned nExtra)
{
	unsigned nNeed = m_nSourceLength + nExtra + 1;
	if (nNeed <= m_nSourceCapacity)
	{
		return TRUE;
	}

	unsigned nMaxCapacity = SourceMaxBytes + 1;
	if (nNeed > nMaxCapacity)
	{
		SourceSetMessage ("Source limit 256 KiB.");
		return FALSE;
	}

	unsigned nCapacity = m_nSourceCapacity > 0 ? m_nSourceCapacity : SourceInitialCapacity;
	while (nCapacity < nNeed)
	{
		if (nCapacity > nMaxCapacity / 2)
		{
			nCapacity = nMaxCapacity;
			break;
		}
		nCapacity *= 2;
	}
	char *pNew = (char *) realloc (m_pSource, nCapacity);
	if (pNew == 0)
	{
		PrintLine ("Editor: out of memory for source.");
		SourceSetMessage ("Out of memory for source.");
		return FALSE;
	}
	m_pSource = pNew;
	m_nSourceCapacity = nCapacity;
	return TRUE;
}

unsigned CMonitor::SourceLineStart (unsigned nPosition) const
{
	unsigned n = nPosition;
	while (n > 0 && m_pSource[n - 1] != '\n')
	{
		n--;
	}
	return n;
}

unsigned CMonitor::SourceLineEnd (unsigned nLineStart) const
{
	unsigned n = nLineStart;
	while (n < m_nSourceLength && m_pSource[n] != '\n')
	{
		n++;
	}
	return n;
}

unsigned CMonitor::SourceLineNumber (unsigned nPosition) const
{
	unsigned nLine = 1;
	unsigned n = 0;
	while (n < nPosition && n < m_nSourceLength)
	{
		if (m_pSource[n++] == '\n')
		{
			nLine++;
		}
	}
	return nLine;
}

unsigned CMonitor::SourceLineStartAt (unsigned nLine) const
{
	if (nLine <= 1)
	{
		return 0;
	}
	unsigned nLineNow = 1;
	unsigned n = 0;
	while (nLineNow < nLine && n < m_nSourceLength)
	{
		if (m_pSource[n++] == '\n')
		{
			nLineNow++;
		}
	}
	return n;
}

unsigned CMonitor::SourceLineCount (void) const
{
	unsigned nLines = 1;
	for (unsigned n = 0; n < m_nSourceLength; n++)
	{
		if (m_pSource[n] == '\n') nLines++;
	}
	return nLines;
}

void CMonitor::SourceResetColumn (void)
{
	unsigned nStart = SourceLineStart (m_nCursor);
	m_nDesiredColumn = m_nCursor - nStart;
}

void CMonitor::SourceEnsureCursorVisible (void)
{
	unsigned nLine = SourceLineNumber (m_nCursor) - 1;
	if (nLine < m_nTopLine)
	{
		m_nTopLine = nLine;
	}
	else if (m_nEditorRows > 0 && nLine >= m_nTopLine + m_nEditorRows)
	{
		m_nTopLine = nLine - m_nEditorRows + 1;
	}

	unsigned nStart = SourceLineStart (m_nCursor);
	unsigned nColumn = m_nCursor - nStart;
	if (nColumn < m_nLeftColumn)
	{
		m_nLeftColumn = nColumn;
	}
	else if (m_nEditorColumns > 0
		 && nColumn >= m_nLeftColumn + m_nEditorColumns)
	{
		m_nLeftColumn = nColumn - m_nEditorColumns + 1;
	}
}

void CMonitor::SourceGotoLine (unsigned nLine)
{
	if (m_pSource == 0)
	{
		return;
	}
	SourceClearSelection ();
	if (nLine < 1) nLine = 1;
	unsigned nLines = SourceLineCount ();
	if (nLine > nLines) nLine = nLines;

	m_nCursor = SourceLineStartAt (nLine);
	m_nDesiredColumn = 0;
	m_nLeftColumn = 0;
	SourceEnsureCursorVisible ();
}

void CMonitor::SourceInsert (char c)
{
	if (SourceSelectionActive ())
	{
		SourceDeleteSelection ();
	}
	else
	{
		SourceClearSelection ();
	}

	if (!EnsureSourceCapacity (1))
	{
		return;
	}
	m_bSourceDirty = TRUE;
	memmove (m_pSource + m_nCursor + 1, m_pSource + m_nCursor,
		 m_nSourceLength - m_nCursor + 1);
	m_pSource[m_nCursor++] = c;
	m_nSourceLength++;
	SourceResetColumn ();
	SourceEnsureCursorVisible ();
}

void CMonitor::SourceNewline (void)
{
	if (SourceSelectionActive ())
	{
		SourceDeleteSelection ();
	}
	else
	{
		SourceClearSelection ();
	}

	/*
	 * Repeat only the leading whitespace that is before the cursor.  Any
	 * whitespace after the cursor moves to the new line; inserting the full
	 * line's indentation in front of it would duplicate it and make the indent
	 * grow each time Enter is pressed inside it.  The editor inserts
	 * indentation as spaces (Tab inserts two spaces), so leading tabs in
	 * imported source are carried over as one space per character.
	 */
	unsigned nLineStart = SourceLineStart (m_nCursor);
	unsigned nIndent = 0;
	while (   nLineStart + nIndent < m_nCursor
	       && nLineStart + nIndent < m_nSourceLength)
	{
		char c = m_pSource[nLineStart + nIndent];
		if (c != ' ' && c != '\t')
		{
			break;
		}
		nIndent++;
	}

	SourceInsert ('\n');
	for (unsigned i = 0; i < nIndent; i++)
	{
		SourceInsert (' ');
	}
}

void CMonitor::SourceBackspace (void)
{
	if (SourceSelectionActive ())
	{
		SourceDeleteSelection ();
		return;
	}
	SourceClearSelection ();

	if (m_nCursor == 0)
	{
		return;
	}
	m_bSourceDirty = TRUE;
	memmove (m_pSource + m_nCursor - 1, m_pSource + m_nCursor,
		 m_nSourceLength - m_nCursor + 1);
	m_nCursor--;
	m_nSourceLength--;
	SourceResetColumn ();
	SourceEnsureCursorVisible ();
}

void CMonitor::SourceDelete (void)
{
	if (SourceSelectionActive ())
	{
		SourceDeleteSelection ();
		return;
	}
	SourceClearSelection ();

	if (m_nCursor >= m_nSourceLength)
	{
		return;
	}
	m_bSourceDirty = TRUE;
	memmove (m_pSource + m_nCursor, m_pSource + m_nCursor + 1,
		 m_nSourceLength - m_nCursor);
	m_nSourceLength--;
	SourceEnsureCursorVisible ();
}

void CMonitor::SourceMoveVertical (int nDelta)
{
	unsigned nStart = SourceLineStart (m_nCursor);
	if (nDelta < 0)
	{
		if (nStart == 0) return;
		unsigned nPrevEnd = nStart - 1;
		unsigned nPrevStart = SourceLineStart (nPrevEnd);
		unsigned nColumn = m_nDesiredColumn;
		if (nColumn > nPrevEnd - nPrevStart)
		{
			nColumn = nPrevEnd - nPrevStart;
		}
		m_nCursor = nPrevStart + nColumn;
	}
	else
	{
		unsigned nEnd = SourceLineEnd (nStart);
		if (nEnd >= m_nSourceLength) return;
		unsigned nNextStart = nEnd + 1;
		unsigned nNextEnd = SourceLineEnd (nNextStart);
		unsigned nColumn = m_nDesiredColumn;
		if (nColumn > nNextEnd - nNextStart)
		{
			nColumn = nNextEnd - nNextStart;
		}
		m_nCursor = nNextStart + nColumn;
	}
	SourceEnsureCursorVisible ();
}

void CMonitor::SourceMovePage (int nDelta)
{
	unsigned nRows = m_nEditorRows > 1 ? m_nEditorRows - 1 : 1;
	for (unsigned i = 0; i < nRows; i++)
	{
		SourceMoveVertical (nDelta);
	}
}

void CMonitor::SourceMoveHorizontal (int nDelta)
{
	unsigned nStart = SourceLineStart (m_nCursor);
	if (nDelta < 0)
	{
		if (m_nCursor > nStart)
		{
			m_nCursor--;
		}
		else if (nStart > 0)
		{
			/*
			 * At the first character, wrap to the previous line.  The
			 * newline before this line is the previous line's end; land
			 * on its last real character, or on that single position
			 * when the previous line is empty.
			 */
			unsigned nPrevEnd = nStart - 1;
			unsigned nPrevStart = SourceLineStart (nPrevEnd);
			m_nCursor = nPrevEnd > nPrevStart
				  ? nPrevEnd - 1 : nPrevEnd;
		}
	}
	else
	{
		unsigned nEnd = SourceLineEnd (nStart);
		if (m_nCursor < nEnd) m_nCursor++;
		else if (nEnd < m_nSourceLength && m_nCursor == nEnd)
			m_nCursor++;	/* onto the newline, which begins the next line */
	}
	SourceResetColumn ();
	SourceEnsureCursorVisible ();
}

void CMonitor::SourceClearSelection (void)
{
	m_bSelection = FALSE;
	m_nSelectionAnchor = 0;
}

boolean CMonitor::SourceSelectionActive (void) const
{
	return m_pSource != 0 && m_bSelection
	    && m_nSelectionAnchor != m_nCursor;
}

unsigned CMonitor::SourceSelectionStart (void) const
{
	return m_nSelectionAnchor < m_nCursor
	     ? m_nSelectionAnchor : m_nCursor;
}

unsigned CMonitor::SourceSelectionEnd (void) const
{
	return m_nSelectionAnchor < m_nCursor
	     ? m_nCursor : m_nSelectionAnchor;
}

boolean CMonitor::SourceDeleteSelection (void)
{
	if (!SourceSelectionActive ())
	{
		return FALSE;
	}

	unsigned nStart = SourceSelectionStart ();
	unsigned nEnd = SourceSelectionEnd ();

	memmove (m_pSource + nStart, m_pSource + nEnd,
		 m_nSourceLength - nEnd + 1);
	m_nSourceLength -= nEnd - nStart;
	m_nCursor = nStart;
	m_bSourceDirty = TRUE;
	SourceClearSelection ();
	SourceResetColumn ();
	SourceEnsureCursorVisible ();
	return TRUE;
}

boolean CMonitor::SourceSetClipboard (const char *pData, unsigned nLength)
{
	if (pData == 0 && nLength != 0)
	{
		return FALSE;
	}
	if (nLength > SourceMaxBytes)
	{
		return FALSE;
	}

	unsigned nNeed = nLength + 1;
	if (nNeed > m_nClipboardCapacity)
	{
		unsigned nMaxCapacity = SourceMaxBytes + 1;
		unsigned nCapacity = m_nClipboardCapacity > 0
				   ? m_nClipboardCapacity : SourceInitialCapacity;
		while (nCapacity < nNeed)
		{
			if (nCapacity > nMaxCapacity / 2)
			{
				nCapacity = nMaxCapacity;
				break;
			}
			nCapacity *= 2;
		}
		if (nCapacity < nNeed)
		{
			nCapacity = nNeed;
		}

		char *pNew = (char *) realloc (m_pClipboard, nCapacity);
		if (pNew == 0)
		{
			return FALSE;
		}
		m_pClipboard = pNew;
		m_nClipboardCapacity = nCapacity;
	}

	if (nLength > 0)
	{
		memcpy (m_pClipboard, pData, nLength);
	}
	m_pClipboard[nLength] = '\0';
	m_nClipboardLength = nLength;
	return TRUE;
}

boolean CMonitor::SourceCopySelection (void)
{
	if (!SourceSelectionActive ())
	{
		SourceSetMessage ("Nothing selected.");
		return FALSE;
	}

	unsigned nStart = SourceSelectionStart ();
	unsigned nLength = SourceSelectionEnd () - nStart;
	if (!SourceSetClipboard (m_pSource + nStart, nLength))
	{
		SourceSetMessage ("Out of memory for clipboard.");
		return FALSE;
	}
	SourceSetMessage ("Copied %u bytes.", nLength);
	return TRUE;
}

boolean CMonitor::SourceCutSelection (void)
{
	if (!SourceSelectionActive ())
	{
		SourceSetMessage ("Nothing selected.");
		return FALSE;
	}

	unsigned nStart = SourceSelectionStart ();
	unsigned nLength = SourceSelectionEnd () - nStart;
	if (!SourceSetClipboard (m_pSource + nStart, nLength))
	{
		SourceSetMessage ("Out of memory for clipboard.");
		return FALSE;
	}

	SourceDeleteSelection ();
	SourceSetMessage ("Cut %u bytes.", nLength);
	return TRUE;
}

boolean CMonitor::SourcePasteClipboard (void)
{
	if (m_pClipboard == 0 || m_nClipboardLength == 0)
	{
		SourceSetMessage ("Clipboard is empty.");
		return FALSE;
	}

	unsigned nStart = m_nCursor;
	unsigned nEnd = m_nCursor;
	if (SourceSelectionActive ())
	{
		nStart = SourceSelectionStart ();
		nEnd = SourceSelectionEnd ();
	}

	unsigned nRemoved = nEnd - nStart;
	if (m_nSourceLength - nRemoved + m_nClipboardLength > SourceMaxBytes)
	{
		SourceSetMessage ("Paste would exceed the 256 KiB source limit.");
		return FALSE;
	}

	unsigned nNewLength = m_nSourceLength - nRemoved + m_nClipboardLength;
	if (nNewLength > m_nSourceLength)
	{
		if (!EnsureSourceCapacity (nNewLength - m_nSourceLength))
		{
			return FALSE;
		}
	}

	if (nRemoved > 0)
	{
		memmove (m_pSource + nStart, m_pSource + nEnd,
			 m_nSourceLength - nEnd + 1);
		m_nSourceLength -= nRemoved;
	}

	memmove (m_pSource + nStart + m_nClipboardLength, m_pSource + nStart,
		 m_nSourceLength - nStart + 1);
	memcpy (m_pSource + nStart, m_pClipboard, m_nClipboardLength);
	m_nSourceLength += m_nClipboardLength;
	m_nCursor = nStart + m_nClipboardLength;
	m_bSourceDirty = TRUE;
	SourceClearSelection ();
	SourceResetColumn ();
	SourceEnsureCursorVisible ();
	SourceSetMessage ("Pasted %u bytes.", m_nClipboardLength);
	return TRUE;
}

boolean CMonitor::SourceKey (int nKey, boolean bPressed, boolean bShift,
			     boolean bControl, char c)
{
	(void) bPressed;
	if (m_pSource == 0)
	{
		return TRUE;
	}

	if (m_nFilePrompt == FilePromptLoad)
	{
		return SourcePickerKey (nKey, bPressed, bShift, bControl, c);
	}
	if (m_nFilePrompt != FilePromptNone)
	{
		return SourcePromptKey (nKey, bPressed, bShift, bControl, c);
	}

	m_bFileMessage = FALSE;

	if (bControl && nKey == (int) ATARI_KeyCodeForLetter ('L'))
	{
		SourceStartLoad ();
		return TRUE;
	}
	if (bControl && nKey == (int) ATARI_KeyCodeForLetter ('S'))
	{
		if (bShift)
		{
			SourceStartSaveAs (FALSE);
		}
		else
		{
			SourceStartSave ();
		}
		return TRUE;
	}
	if (bControl && nKey == (int) ATARI_KeyCodeForLetter ('A'))
	{
		m_nSelectionAnchor = 0;
		m_nCursor = m_nSourceLength;
		m_bSelection = TRUE;
		SourceResetColumn ();
		SourceEnsureCursorVisible ();
		return TRUE;
	}
	if (bControl && nKey == (int) ATARI_KeyCodeForLetter ('C'))
	{
		SourceCopySelection ();
		return TRUE;
	}
	if (bControl && nKey == (int) ATARI_KeyCodeForLetter ('X'))
	{
		SourceCutSelection ();
		return TRUE;
	}
	if (bControl && nKey == (int) ATARI_KeyCodeForLetter ('V'))
	{
		SourcePasteClipboard ();
		return TRUE;
	}

	if (c != 0)
	{
		if (c == '\r')
		{
			SourceNewline ();
		}
		else if (c == 8 || c == 127)
		{
			SourceBackspace ();
		}
		else if (c >= 32 && c < 127)
		{
			SourceInsert (c);
		}
		return TRUE;
	}

	if (bShift && (   nKey == ATARI_KEY_LEFT
		       || nKey == ATARI_KEY_RIGHT
		       || nKey == ATARI_KEY_UP
		       || nKey == ATARI_KEY_DOWN))
	{
		if (!m_bSelection)
		{
			m_nSelectionAnchor = m_nCursor;
			m_bSelection = TRUE;
		}

		if (nKey == ATARI_KEY_LEFT)
		{
			SourceMoveHorizontal (-1);
		}
		else if (nKey == ATARI_KEY_RIGHT)
		{
			SourceMoveHorizontal (1);
		}
		else if (nKey == ATARI_KEY_UP)
		{
			SourceMoveVertical (-1);
		}
		else
		{
			SourceMoveVertical (1);
		}
		return TRUE;
	}
	if (bControl && !bShift
	    && (nKey == ATARI_KEY_UP || nKey == ATARI_KEY_DOWN))
	{
		if (SourceSelectionActive ())
		{
			m_nCursor = nKey == ATARI_KEY_UP
				  ? SourceSelectionStart ()
				  : SourceSelectionEnd ();
			SourceResetColumn ();
			SourceEnsureCursorVisible ();
		}
		SourceClearSelection ();
		SourceMovePage (nKey == ATARI_KEY_UP ? -1 : 1);
		return TRUE;
	}

	switch (nKey)
	{
	case ATARI_KEY_LEFT:
		if (SourceSelectionActive ())
		{
			m_nCursor = SourceSelectionStart ();
			SourceResetColumn ();
			SourceEnsureCursorVisible ();
		}
		else
		{
			SourceMoveHorizontal (-1);
		}
		SourceClearSelection ();
		return TRUE;

	case ATARI_KEY_RIGHT:
		if (SourceSelectionActive ())
		{
			m_nCursor = SourceSelectionEnd ();
			SourceResetColumn ();
			SourceEnsureCursorVisible ();
		}
		else
		{
			SourceMoveHorizontal (1);
		}
		SourceClearSelection ();
		return TRUE;

	case ATARI_KEY_UP:
		if (SourceSelectionActive ())
		{
			m_nCursor = SourceSelectionStart ();
			SourceResetColumn ();
			SourceEnsureCursorVisible ();
		}
		SourceClearSelection ();
		SourceMoveVertical (-1);
		return TRUE;

	case ATARI_KEY_DOWN:
		if (SourceSelectionActive ())
		{
			m_nCursor = SourceSelectionEnd ();
			SourceResetColumn ();
			SourceEnsureCursorVisible ();
		}
		SourceClearSelection ();
		SourceMoveVertical (1);
		return TRUE;

	case ATARI_KEY_RETURN:
		SourceNewline ();
		return TRUE;

	case ATARI_KEY_TAB:
		SourceInsert (' ');
		SourceInsert (' ');
		return TRUE;

	case ATARI_KEY_BACKSPACE:
		SourceBackspace ();
		return TRUE;

	case ATARI_KEY_DELETE_CHAR:
		SourceDelete ();
		return TRUE;

	case ATARI_KEY_HELP:
		if (CmdAssemble (""))
		{
			/*
			 * A source that already has a file name is saved after a
			 * successful assembly.  A new, never-saved source is left
			 * alone: it still closes without prompting for a name.
			 * If the save fails, keep the editor open with the save
			 * error rather than discarding the evidence.
			 */
			if (   m_SourcePath[0] != '\0'
			    && m_bSourceDirty
			    && !SourceSaveFile (m_SourcePath))
			{
				return TRUE;
			}
			CloseSource ();
		}
		else
		{
			m_bEditorError = TRUE;
			if (m_AsmErrorText[0] == '\0')
			{
				CopyText (m_AsmErrorText, sizeof m_AsmErrorText,
					  "Assembly failed.");
			}
			if (m_nAsmFirstSourceLine > 0)
			{
				SourceGotoLine (m_nAsmFirstSourceLine);
			}
		}
		return TRUE;

	case ATARI_KEY_ESCAPE:
		if (m_bSelection)
		{
			SourceClearSelection ();
			return TRUE;
		}
		CloseSource ();
		return TRUE;

	default:
		return TRUE;
	}
}

void CMonitor::SourceOpenPrompt (TFilePrompt Prompt, const char *pDefault,
				 boolean bFresh, boolean bThenLoad)
{
	m_nFilePrompt = Prompt;
	m_bFileThenLoad = bThenLoad;
	m_bFileMessage = FALSE;
	m_bFilePromptFresh = bFresh;
	m_nRepeatKey = 0;
	m_cRepeatChar = 0;
	m_FilePath[0] = '\0';

	CopyText (m_FilePromptText, sizeof m_FilePromptText,
		  pDefault != 0 ? pDefault : "");
	m_nFilePromptLength = (unsigned) strlen (m_FilePromptText);
	m_nFilePromptCursor = m_nFilePromptLength;
	m_nFilePromptLeft = 0;
}

void CMonitor::SourceClosePrompt (void)
{
	m_nFilePrompt = FilePromptNone;
	m_bFileThenLoad = FALSE;
	m_bFilePromptFresh = FALSE;
	m_nFilePromptLength = 0;
	m_nFilePromptCursor = 0;
	m_nFilePromptLeft = 0;
	m_FilePromptText[0] = '\0';
	m_FilePath[0] = '\0';
	m_PickerDirectory[0] = '\0';
	m_nPickerCount = 0;
	m_nPickerSelected = 0;
	m_nPickerTop = 0;
	m_nPickerRows = 0;
	m_bPickerParent = FALSE;
	m_bPickerBackSelected = FALSE;
	m_bPickerTruncated = FALSE;
	m_nRepeatKey = 0;
	m_cRepeatChar = 0;
}

void CMonitor::SourceSetMessage (const char *pFormat, ...)
{
	va_list Args;
	va_start (Args, pFormat);
	vsnprintf (m_FileMessage, sizeof m_FileMessage, pFormat, Args);
	va_end (Args);

	m_FileMessage[sizeof m_FileMessage - 1] = '\0';
	m_bFileMessage = TRUE;
}

void CMonitor::SourceStartLoad (void)
{
	if (m_bSourceDirty)
	{
		SourceOpenPrompt (FilePromptUnsaved, 0, FALSE, FALSE);
	}
	else
	{
		SourceOpenPicker ();
	}
}

void CMonitor::SourceStartSave (void)
{
	if (m_SourcePath[0] != '\0')
	{
		SourceSaveFile (m_SourcePath);
		return;
	}

	SourceStartSaveAs (FALSE);
}

void CMonitor::SourceStartSaveAs (boolean bThenLoad)
{
	char Default[SourcePathMax];

	if (m_SourcePath[0] != '\0')
	{
		CopyText (Default, sizeof Default,
			  CAtariStorage::BaseName (m_SourcePath));
	}
	else
	{
		CopyText (Default, sizeof Default, "SOURCE.ASM");
	}

	SourceOpenPrompt (FilePromptSaveAs, Default, TRUE, bThenLoad);
}

void CMonitor::SourceOpenPicker (void)
{
	char Directory[SourcePathMax];

	SourceBaseDirectory (Directory, sizeof Directory);
	SourceOpenPrompt (FilePromptLoad, "", FALSE, FALSE);
	SourcePickerLoadDirectory (Directory, TRUE);
}

void CMonitor::SourcePickerClearField (void)
{
	m_FilePromptText[0] = '\0';
	m_nFilePromptLength = 0;
	m_nFilePromptCursor = 0;
	m_nFilePromptLeft = 0;
	m_bFilePromptFresh = FALSE;
}

boolean CMonitor::SourcePickerPathMode (void) const
{
	for (unsigned i = 0; i < m_nFilePromptLength; i++)
	{
		if (m_FilePromptText[i] == '/' || m_FilePromptText[i] == ':')
		{
			return TRUE;
		}
	}
	return FALSE;
}

boolean CMonitor::SourcePickerMatches (unsigned nEntry) const
{
	if (m_pStorage == 0)
	{
		return FALSE;
	}

	const char *pEntry = m_pStorage->GetEntry (nEntry);
	if (pEntry == 0)
	{
		return FALSE;
	}
	if (SourcePickerPathMode () || m_nFilePromptLength == 0)
	{
		return TRUE;
	}
	if (m_pStorage->IsEntryDirectory (nEntry) && pEntry[0] == '/')
	{
		pEntry++;
	}
	return ContainsIgnoreCase (pEntry, m_FilePromptText);
}

unsigned CMonitor::SourcePickerMatchCount (void) const
{
	if (m_pStorage == 0)
	{
		return 0;
	}

	unsigned nCount = 0;
	unsigned nEntries = m_pStorage->GetEntryCount ();
	for (unsigned i = 0; i < nEntries; i++)
	{
		if (SourcePickerMatches (i))
		{
			nCount++;
		}
	}
	return nCount;
}

int CMonitor::SourcePickerRawIndex (unsigned nVisible) const
{
	if (m_pStorage == 0)
	{
		return -1;
	}

	unsigned nSeen = 0;
	unsigned nEntries = m_pStorage->GetEntryCount ();
	for (unsigned i = 0; i < nEntries; i++)
	{
		if (!SourcePickerMatches (i))
		{
			continue;
		}
		if (nSeen == nVisible)
		{
			return (int) i;
		}
		nSeen++;
	}
	return -1;
}

void CMonitor::SourcePickerRebuild (void)
{
	m_nPickerCount = SourcePickerMatchCount ();
	m_nPickerSelected = 0;
	m_nPickerTop = 0;
	m_bPickerBackSelected = m_nPickerCount == 0 && m_bPickerParent;
}

boolean CMonitor::SourcePickerLoadDirectory (const char *pDirectory,
					     boolean bSelectCurrent)
{
	m_bFileMessage = FALSE;

	if (m_pStorage == 0 || pDirectory == 0 || pDirectory[0] == '\0')
	{
		m_nPickerCount = 0;
		m_nPickerSelected = 0;
		m_nPickerTop = 0;
		m_bPickerParent = FALSE;
		m_bPickerBackSelected = FALSE;
		m_bPickerTruncated = FALSE;
		SourceSetMessage ("Storage is not available.");
		return FALSE;
	}

	CopyText (m_PickerDirectory, sizeof m_PickerDirectory, pDirectory);

	char Parent[SourcePathMax];
	CopyText (Parent, sizeof Parent, m_PickerDirectory);
	m_bPickerParent = CAtariStorage::TruncateToParent (Parent);

	if (StartsWithIgnoreCase (m_PickerDirectory, "USB:"))
	{
		m_pStorage->RefreshUserVolume ();
	}

	const char *pProblem = SourceVolumeProblem (m_PickerDirectory);
	if (pProblem != 0)
	{
		m_nPickerCount = 0;
		m_nPickerSelected = 0;
		m_nPickerTop = 0;
		m_bPickerBackSelected = FALSE;
		m_bPickerTruncated = FALSE;
		SourceSetMessage ("%s", pProblem);
		return FALSE;
	}

	char Volume[STORAGE_VOLUME_MAX];
	char Directory[SourcePathMax];
	CAtariStorage::SplitPath (m_PickerDirectory, Volume, sizeof Volume,
				  Directory, sizeof Directory);

	m_pStorage->ListWithDirectories (Volume, Directory, "");
	m_bPickerTruncated = m_pStorage->IsListingTruncated ();
	SourcePickerRebuild ();

	if (bSelectCurrent && m_SourcePath[0] != '\0')
	{
		const char *pName = CAtariStorage::BaseName (m_SourcePath);
		for (unsigned i = 0; i < m_nPickerCount; i++)
		{
			int nRaw = SourcePickerRawIndex (i);
			if (nRaw < 0)
			{
				continue;
			}
			if (m_pStorage->IsEntryDirectory ((unsigned) nRaw))
			{
				continue;
			}
			const char *pEntry = m_pStorage->GetEntry ((unsigned) nRaw);
			if (pEntry != 0 && SameTextIgnoreCase (pEntry, pName))
			{
				m_nPickerSelected = i;
				break;
			}
		}
	}

	return TRUE;
}

void CMonitor::SourcePickerMove (int nDelta)
{
	if (nDelta == 0 || SourcePickerPathMode () || m_pStorage == 0)
	{
		return;
	}

	if (nDelta < 0)
	{
		for (int i = 0; i < -nDelta; i++)
		{
			if (m_bPickerBackSelected)
			{
				return;
			}
			if (m_nPickerSelected > 0)
			{
				m_nPickerSelected--;
			}
			else if (m_bPickerParent)
			{
				m_bPickerBackSelected = TRUE;
				m_nPickerSelected = 0;
				m_nPickerTop = 0;
			}
			else
			{
				return;
			}
		}
	}
	else
	{
		for (int i = 0; i < nDelta; i++)
		{
			if (m_bPickerBackSelected)
			{
				if (m_nPickerCount == 0)
				{
					return;
				}
				m_bPickerBackSelected = FALSE;
				m_nPickerSelected = 0;
				m_nPickerTop = 0;
			}
			else if (m_nPickerSelected + 1 < m_nPickerCount)
			{
				m_nPickerSelected++;
			}
			else
			{
				return;
			}
		}
	}

	unsigned nRows = m_nPickerRows > 0 ? m_nPickerRows : 1;
	if (m_bPickerBackSelected)
	{
		m_nPickerTop = 0;
	}
	else
	{
		if (m_nPickerSelected < m_nPickerTop)
		{
			m_nPickerTop = m_nPickerSelected;
		}
		if (m_nPickerSelected >= m_nPickerTop + nRows)
		{
			m_nPickerTop = m_nPickerSelected - nRows + 1;
		}
	}
}

void CMonitor::SourcePickerResolveTyped (void)
{
	if (m_nFilePromptLength == 0)
	{
		SourceSetMessage ("File name required.");
		return;
	}
	if (m_pStorage == 0)
	{
		SourceSetMessage ("Storage is not available.");
		return;
	}

	char Path[SourcePathMax];
	const char *pUserBase = m_pStorage->GetUserBase ();
	if (!ResolveUserPath (m_FilePromptText, m_PickerDirectory, pUserBase,
			      Path, sizeof Path))
	{
		SourceSetMessage ("Invalid source name or path too long.");
		return;
	}

	if (StartsWithIgnoreCase (Path, "USB:"))
	{
		m_pStorage->RefreshUserVolume ();
	}

	const char *pProblem = SourceVolumeProblem (Path);
	if (pProblem != 0)
	{
		SourceSetMessage ("%s", pProblem);
		return;
	}

	if (IsVolumeRootPath (Path))
	{
		SourcePickerClearField ();
		SourcePickerLoadDirectory (Path, FALSE);
		return;
	}

	if (!CAtariStorage::FileExists (Path))
	{
		SourceSetMessage ("File not found: %s",
				  CAtariStorage::BaseName (Path));
		return;
	}

	if (CAtariStorage::FileSize (Path) < 0)
	{
		SourcePickerClearField ();
		SourcePickerLoadDirectory (Path, FALSE);
		return;
	}

	SourceLoadFile (Path);
}

void CMonitor::SourcePickerEnter (void)
{
	if (SourcePickerPathMode ())
	{
		SourcePickerResolveTyped ();
		return;
	}

	if (m_bPickerBackSelected)
	{
		if (!m_bPickerParent)
		{
			return;
		}

		char Parent[SourcePathMax];
		CopyText (Parent, sizeof Parent, m_PickerDirectory);
		if (!CAtariStorage::TruncateToParent (Parent))
		{
			return;
		}
		SourcePickerClearField ();
		SourcePickerLoadDirectory (Parent, FALSE);
		return;
	}

	if (m_nPickerCount == 0 || m_pStorage == 0)
	{
		return;
	}

	int nRaw = SourcePickerRawIndex (m_nPickerSelected);
	if (nRaw < 0)
	{
		return;
	}

	const char *pEntry = m_pStorage->GetEntry ((unsigned) nRaw);
	if (pEntry == 0)
	{
		return;
	}

	if (m_pStorage->IsEntryDirectory ((unsigned) nRaw))
	{
		char NewDirectory[SourcePathMax];
		CAtariStorage::MakePath (NewDirectory, sizeof NewDirectory,
					 m_PickerDirectory, pEntry + 1);
		if (NewDirectory[0] == '\0')
		{
			SourceSetMessage ("Path too long.");
			return;
		}
		SourcePickerClearField ();
		SourcePickerLoadDirectory (NewDirectory, FALSE);
		return;
	}

	char Path[SourcePathMax];
	CAtariStorage::MakePath (Path, sizeof Path, m_PickerDirectory, pEntry);
	if (Path[0] == '\0')
	{
		SourceSetMessage ("Path too long.");
		return;
	}
	SourceLoadFile (Path);
}

boolean CMonitor::SourcePickerKey (int nKey, boolean bPressed, boolean bShift,
				   boolean bControl, char c)
{
	(void) bPressed;
	(void) bControl;

	if (m_nFilePrompt != FilePromptLoad)
	{
		return TRUE;
	}

	m_bFileMessage = FALSE;

	if (nKey == ATARI_KEY_ESCAPE)
	{
		SourceClosePrompt ();
		return TRUE;
	}

	if (nKey == ATARI_KEY_RETURN || c == '\r')
	{
		SourcePickerEnter ();
		return TRUE;
	}

	if (!SourcePickerPathMode ())
	{
		if (nKey == ATARI_KEY_UP || nKey == ATARI_KEY_DOWN)
		{
			int nRows = m_nPickerRows > 0 ? (int) m_nPickerRows : 1;
			int nStep = bShift ? nRows : 1;
			SourcePickerMove (nKey == ATARI_KEY_UP ? -nStep : nStep);
			return TRUE;
		}
	}

	if (nKey == ATARI_KEY_LEFT)
	{
		if (m_nFilePromptCursor > 0)
		{
			m_nFilePromptCursor--;
		}
		m_bFilePromptFresh = FALSE;
		return TRUE;
	}
	if (nKey == ATARI_KEY_RIGHT)
	{
		if (m_nFilePromptCursor < m_nFilePromptLength)
		{
			m_nFilePromptCursor++;
		}
		m_bFilePromptFresh = FALSE;
		return TRUE;
	}

	if (c == 8 || c == 127 || nKey == ATARI_KEY_BACKSPACE)
	{
		if (m_nFilePromptCursor > 0)
		{
			memmove (m_FilePromptText + m_nFilePromptCursor - 1,
				 m_FilePromptText + m_nFilePromptCursor,
				 m_nFilePromptLength - m_nFilePromptCursor + 1);
			m_nFilePromptCursor--;
			m_nFilePromptLength--;
			SourcePickerRebuild ();
		}
		m_bFilePromptFresh = FALSE;
		return TRUE;
	}

	if (nKey == ATARI_KEY_DELETE_CHAR)
	{
		if (m_nFilePromptCursor < m_nFilePromptLength)
		{
			memmove (m_FilePromptText + m_nFilePromptCursor,
				 m_FilePromptText + m_nFilePromptCursor + 1,
				 m_nFilePromptLength - m_nFilePromptCursor);
			m_nFilePromptLength--;
			SourcePickerRebuild ();
		}
		m_bFilePromptFresh = FALSE;
		return TRUE;
	}

	if (c >= 32 && c < 127)
	{
		if (m_nFilePromptLength < sizeof m_FilePromptText - 1)
		{
			memmove (m_FilePromptText + m_nFilePromptCursor + 1,
				 m_FilePromptText + m_nFilePromptCursor,
				 m_nFilePromptLength - m_nFilePromptCursor + 1);
			m_FilePromptText[m_nFilePromptCursor++] = c;
			m_nFilePromptLength++;
			SourcePickerRebuild ();
		}
		m_bFilePromptFresh = FALSE;
	}
	return TRUE;
}

boolean CMonitor::SourcePromptKey (int nKey, boolean bPressed, boolean bShift,
				   boolean bControl, char c)
{
	(void) bPressed;
	(void) bShift;
	(void) bControl;

	if (m_nFilePrompt == FilePromptUnsaved)
	{
		if (c == 's' || c == 'S')
		{
			if (m_SourcePath[0] != '\0')
			{
				char Path[SourcePathMax];
				CopyText (Path, sizeof Path, m_SourcePath);
				SourceClosePrompt ();
				if (SourceSaveFile (Path))
				{
					SourceOpenPicker ();
				}
			}
			else
			{
				SourceStartSaveAs (TRUE);
			}
		}
		else if (c == 'd' || c == 'D')
		{
			SourceOpenPicker ();
		}
		else if (nKey == ATARI_KEY_ESCAPE)
		{
			SourceClosePrompt ();
		}
		return TRUE;
	}

	if (m_nFilePrompt == FilePromptOverwrite)
	{
		if (c == 'y' || c == 'Y')
		{
			char Path[SourcePathMax];
			CopyText (Path, sizeof Path, m_FilePath);
			boolean bThenLoad = m_bFileThenLoad;
			SourceClosePrompt ();
			SourceCommitSave (Path, bThenLoad);
		}
		else if (c == 'n' || c == 'N')
		{
			m_nFilePrompt = FilePromptSaveAs;
			m_nFilePromptCursor = m_nFilePromptLength;
			m_nFilePromptLeft = 0;
			m_bFilePromptFresh = FALSE;
		}
		else if (nKey == ATARI_KEY_ESCAPE)
		{
			SourceClosePrompt ();
		}
		return TRUE;
	}

	if (m_nFilePrompt == FilePromptSaveAs)
	{
		if (nKey == ATARI_KEY_ESCAPE)
		{
			SourceClosePrompt ();
			return TRUE;
		}

		if (nKey == ATARI_KEY_RETURN || c == '\r')
		{
			SourceSubmitPrompt ();
			return TRUE;
		}

		if (c == 8 || c == 127 || nKey == ATARI_KEY_BACKSPACE)
		{
			if (m_nFilePromptCursor > 0)
			{
				memmove (m_FilePromptText + m_nFilePromptCursor - 1,
					 m_FilePromptText + m_nFilePromptCursor,
					 m_nFilePromptLength
					 - m_nFilePromptCursor + 1);
				m_nFilePromptCursor--;
				m_nFilePromptLength--;
			}
			m_bFilePromptFresh = FALSE;
			return TRUE;
		}

		if (nKey == ATARI_KEY_DELETE_CHAR)
		{
			if (m_nFilePromptCursor < m_nFilePromptLength)
			{
				memmove (m_FilePromptText + m_nFilePromptCursor,
					 m_FilePromptText + m_nFilePromptCursor + 1,
					 m_nFilePromptLength - m_nFilePromptCursor);
				m_nFilePromptLength--;
			}
			m_bFilePromptFresh = FALSE;
			return TRUE;
		}

		if (nKey == ATARI_KEY_LEFT)
		{
			if (m_nFilePromptCursor > 0)
			{
				m_nFilePromptCursor--;
			}
			m_bFilePromptFresh = FALSE;
			return TRUE;
		}

		if (nKey == ATARI_KEY_RIGHT)
		{
			if (m_nFilePromptCursor < m_nFilePromptLength)
			{
				m_nFilePromptCursor++;
			}
			m_bFilePromptFresh = FALSE;
			return TRUE;
		}

		if (c >= 32 && c < 127)
		{
			if (m_bFilePromptFresh)
			{
				m_FilePromptText[0] = '\0';
				m_nFilePromptLength = 0;
				m_nFilePromptCursor = 0;
				m_nFilePromptLeft = 0;
				m_bFilePromptFresh = FALSE;
			}

			if (m_nFilePromptLength < sizeof m_FilePromptText - 1)
			{
				memmove (m_FilePromptText + m_nFilePromptCursor + 1,
					 m_FilePromptText + m_nFilePromptCursor,
					 m_nFilePromptLength
					 - m_nFilePromptCursor + 1);
				m_FilePromptText[m_nFilePromptCursor++] = c;
				m_nFilePromptLength++;
			}
		}
		return TRUE;
	}

	return TRUE;
}

void CMonitor::SourceSubmitPrompt (void)
{
	if (m_nFilePrompt != FilePromptSaveAs)
	{
		return;
	}

	if (m_nFilePromptLength == 0)
	{
		SourceClosePrompt ();
		SourceSetMessage ("File name required.");
		return;
	}

	char Path[SourcePathMax];
	if (!SourceResolvePath (m_FilePromptText, Path, sizeof Path))
	{
		SourceClosePrompt ();
		SourceSetMessage ("Invalid source name or path too long.");
		return;
	}

	if (m_pStorage != 0 && StartsWithIgnoreCase (Path, "USB:"))
	{
		m_pStorage->RefreshUserVolume ();
	}
	const char *pProblem = SourceVolumeProblem (Path);
	if (pProblem != 0)
	{
		SourceClosePrompt ();
		SourceSetMessage ("%s", pProblem);
		ATARI_RuntimeLog ("Monitor: source save failed: %s: %s",
				  Path, pProblem);
		return;
	}

	long nSize = CAtariStorage::FileSize (Path);
	if (nSize < 0 && CAtariStorage::FileExists (Path))
	{
		SourceClosePrompt ();
		SourceSetMessage ("Cannot save over a directory.");
		return;
	}

	boolean bSame = m_SourcePath[0] != '\0'
		     && SameTextIgnoreCase (m_SourcePath, Path);
	if (nSize >= 0 && !bSame)
	{
		CopyText (m_FilePath, sizeof m_FilePath, Path);
		m_nFilePrompt = FilePromptOverwrite;
		m_bFilePromptFresh = FALSE;
		m_nFilePromptCursor = m_nFilePromptLength;
		m_nFilePromptLeft = 0;
		return;
	}

	boolean bThenLoad = m_bFileThenLoad;
	SourceClosePrompt ();
	SourceCommitSave (Path, bThenLoad);
}

void CMonitor::SourceCommitSave (const char *pPath, boolean bThenLoad)
{
	if (SourceSaveFile (pPath) && bThenLoad)
	{
		SourceOpenPicker ();
	}
}

void CMonitor::SourceBaseDirectory (char *pDir, unsigned nSize) const
{
	if (pDir == 0 || nSize == 0)
	{
		return;
	}

	if (m_SourcePath[0] == '\0')
	{
		if (m_pStorage != 0)
		{
			CopyText (pDir, nSize, m_pStorage->GetUserBase ());
		}
		else
		{
			CopyText (pDir, nSize, "SD:");
		}
		return;
	}

	const char *pSlash = strrchr (m_SourcePath, '/');
	if (pSlash == 0)
	{
		if (m_pStorage != 0)
		{
			CopyText (pDir, nSize, m_pStorage->GetUserBase ());
		}
		else
		{
			CopyText (pDir, nSize, "SD:");
		}
		return;
	}

	unsigned nLength = (unsigned) (pSlash - m_SourcePath);
	if (nLength >= nSize)
	{
		nLength = nSize - 1;
	}
	memcpy (pDir, m_SourcePath, nLength);
	pDir[nLength] = '\0';
}

boolean CMonitor::SourceResolvePath (const char *pInput, char *pPath,
				     unsigned nSize) const
{
	char Directory[SourcePathMax];
	SourceBaseDirectory (Directory, sizeof Directory);

	const char *pUserBase = m_pStorage != 0
			      ? m_pStorage->GetUserBase () : 0;
	return ResolveUserPath (pInput, Directory, pUserBase, pPath, nSize);
}

boolean CMonitor::SourceDisplayPath (const char *pPath, char *pOut,
				     unsigned nSize) const
{
	if (pOut == 0 || nSize == 0)
	{
		return FALSE;
	}

	if (pPath == 0 || pPath[0] == '\0')
	{
		CopyText (pOut, nSize, "(unsaved)");
		return TRUE;
	}

	if (m_pStorage != 0)
	{
		const char *pBase = m_pStorage->GetUserBase ();
		unsigned nBase = (unsigned) strlen (pBase);

		if (   strlen (pPath) > nBase
		    && StartsWithIgnoreCase (pPath, pBase)
		    && pPath[nBase] == '/')
		{
			CopyText (pOut, nSize, pPath + nBase + 1);
			return TRUE;
		}
	}

	CopyText (pOut, nSize, pPath);
	return TRUE;
}

const char *CMonitor::SourceVolumeProblem (const char *pPath) const
{
	if (m_pStorage == 0)
	{
		return "Storage is not available.";
	}
	if (   StartsWithIgnoreCase (pPath, "USB:")
	    && !m_pStorage->IsUSBVolumeAvailable ())
	{
		return "USB storage is not available.";
	}
	if (   StartsWithIgnoreCase (pPath, "SD:")
	    && !m_pStorage->IsSystemVolumeAvailable ())
	{
		return "SD card is not available.";
	}
	return 0;
}

boolean CMonitor::SourceLoadFile (const char *pPath)
{
	if (pPath == 0 || pPath[0] == '\0')
	{
		SourceSetMessage ("File name required.");
		return FALSE;
	}

	if (m_pStorage != 0 && StartsWithIgnoreCase (pPath, "USB:"))
	{
		m_pStorage->RefreshUserVolume ();
	}

	const char *pProblem = SourceVolumeProblem (pPath);
	if (pProblem != 0)
	{
		SourceSetMessage ("%s", pProblem);
		ATARI_RuntimeLog ("Monitor: source load failed: %s: %s",
				  pPath, pProblem);
		return FALSE;
	}

	const char *pName = CAtariStorage::BaseName (pPath);
	if (!CAtariStorage::FileExists (pPath))
	{
		SourceSetMessage ("File not found: %s", pName);
		ATARI_RuntimeLog ("Monitor: source load failed: %s not found",
				  pPath);
		return FALSE;
	}

	long nSize = CAtariStorage::FileSize (pPath);
	if (nSize < 0)
	{
		SourceSetMessage ("Not a file: %s", pName);
		ATARI_RuntimeLog ("Monitor: source load failed: %s is not a file",
				  pPath);
		return FALSE;
	}
	if ((unsigned long) nSize > SourceMaxBytes)
	{
		SourceSetMessage ("Source too large (limit 256 KiB): %s", pName);
		ATARI_RuntimeLog ("Monitor: source load failed: %s is larger than 256 KiB",
				  pPath);
		return FALSE;
	}

	unsigned nRawLength = 0;
	unsigned nCapacity = 0;
	char *pData = ReadWholeFile (pPath, SourceMaxBytes, &nRawLength,
				     &nCapacity);
	if (pData == 0)
	{
		SourceSetMessage ("Cannot read: %s", pName);
		ATARI_RuntimeLog ("Monitor: source load failed: %s could not be read",
				  pPath);
		return FALSE;
	}

	unsigned nStart = 0;
	if (   nRawLength >= 3
	    && (unsigned char) pData[0] == 0xef
	    && (unsigned char) pData[1] == 0xbb
	    && (unsigned char) pData[2] == 0xbf)
	{
		nStart = 3;
	}

	unsigned nOut = 0;
	boolean bBad = FALSE;
	for (unsigned i = nStart; i < nRawLength; i++)
	{
		unsigned char c = (unsigned char) pData[i];
		if (c == 0)
		{
			bBad = TRUE;
			break;
		}
		if (c == '\r')
		{
			if (i + 1 < nRawLength && pData[i + 1] == '\n')
			{
				i++;
			}
			pData[nOut++] = '\n';
		}
		else
		{
			pData[nOut++] = (char) c;
		}
	}

	if (bBad)
	{
		free (pData);
		SourceSetMessage ("Not a text source file: %s", pName);
		ATARI_RuntimeLog ("Monitor: source load failed: %s contains a NUL byte",
				  pPath);
		return FALSE;
	}
	pData[nOut] = '\0';

	free (m_pSource);
	m_pSource = pData;
	m_nSourceCapacity = nCapacity;
	m_nSourceLength = nOut;
	m_nCursor = 0;
	m_nDesiredColumn = 0;
	m_nTopLine = 0;
	m_nLeftColumn = 0;
	SourceClearSelection ();
	CopyText (m_SourcePath, sizeof m_SourcePath, pPath);
	m_bSourceDirty = FALSE;
	m_bEditorError = FALSE;
	m_bHaveAsmDiagnostic = FALSE;
	m_nAsmFirstSourceLine = 0;
	m_AsmErrorText[0] = '\0';
	ClearIncludes ();
	SourceClosePrompt ();
	SourceSetMessage ("Loaded %s", pName);
	ATARI_RuntimeLog ("Monitor: loaded source %s (%u bytes)",
			  pPath, m_nSourceLength);
	return TRUE;
}

boolean CMonitor::SourceSaveFile (const char *pPath)
{
	if (pPath == 0 || pPath[0] == '\0')
	{
		SourceSetMessage ("File name required.");
		return FALSE;
	}

	if (m_pStorage != 0 && StartsWithIgnoreCase (pPath, "USB:"))
	{
		m_pStorage->RefreshUserVolume ();
	}

	const char *pProblem = SourceVolumeProblem (pPath);
	if (pProblem != 0)
	{
		SourceSetMessage ("%s", pProblem);
		ATARI_RuntimeLog ("Monitor: source save failed: %s: %s",
				  pPath, pProblem);
		return FALSE;
	}

	const char *pName = CAtariStorage::BaseName (pPath);
	if (   CAtariStorage::FileExists (pPath)
	    && CAtariStorage::FileSize (pPath) < 0)
	{
		SourceSetMessage ("Cannot save over a directory: %s", pName);
		ATARI_RuntimeLog ("Monitor: source save failed: %s is a directory",
				  pPath);
		return FALSE;
	}

	FILE *pFile = ATARI_VFS_Open (pPath, "wb");
	if (pFile == 0)
	{
		SourceSetMessage ("Cannot save: %s", pName);
		ATARI_RuntimeLog ("Monitor: source save failed: %s could not be opened",
				  pPath);
		return FALSE;
	}

	boolean bOK = TRUE;
	if (m_nSourceLength > 0)
	{
		size_t nWritten = ATARI_VFS_Write (m_pSource, 1, m_nSourceLength,
						   pFile);
		if (nWritten != (size_t) m_nSourceLength)
		{
			bOK = FALSE;
		}
	}
	if (bOK && ATARI_VFS_Flush (pFile) != 0)
	{
		bOK = FALSE;
	}
	if (bOK && ATARI_VFS_Error (pFile) != 0)
	{
		bOK = FALSE;
	}
	if (ATARI_VFS_Close (pFile) != 0)
	{
		bOK = FALSE;
	}

	if (!bOK)
	{
		SourceSetMessage ("Save failed: %s", pName);
		ATARI_RuntimeLog ("Monitor: source save failed: %s", pPath);
		return FALSE;
	}

	CopyText (m_SourcePath, sizeof m_SourcePath, pPath);
	m_bSourceDirty = FALSE;
	SourceSetMessage ("Saved %s", pName);
	ATARI_RuntimeLog ("Monitor: saved source %s (%u bytes)",
			  pPath, m_nSourceLength);
	return TRUE;
}

/* ---------------------------------------------------------------------------
 * Drawing
 * ------------------------------------------------------------------------- */

void CMonitor::Draw (const TOsdLayout &Layout, unsigned nContentTop,
		     unsigned nContentBottom, TAtariColor TextColor,
		     TAtariColor DimColor, TAtariColor CursorBackground)
{
	if (m_pVideo == 0)
	{
		return;
	}

	unsigned nCharWidth = m_pVideo->GetTextWidth ();
	unsigned nLineHeight = m_pVideo->GetTextHeight ();
	if (nCharWidth == 0) nCharWidth = 8;
	if (nLineHeight == 0) nLineHeight = 16;

	unsigned nX = Layout.Viewport.X + Layout.nInset;
	unsigned nAvailableWidth = Layout.Viewport.Width > 2 * Layout.nInset
				  ? Layout.Viewport.Width - 2 * Layout.nInset : 1;
	unsigned nColumns = nAvailableWidth / nCharWidth;
	if (nColumns == 0) nColumns = 1;
	unsigned nRows = nContentBottom > nContentTop
		       ? (nContentBottom - nContentTop) / nLineHeight : 1;

	if (m_nMode == ModeSource)
	{
		DrawSource (nX, nContentTop, nColumns, nRows, TextColor,
			    DimColor, CursorBackground);
	}
	else
	{
		DrawConsole (nX, nContentTop, nColumns, nRows, TextColor,
			     DimColor, CursorBackground);
	}
}

void CMonitor::DrawRegisters (unsigned nY, unsigned nColumns, TAtariColor Color)
{
	atari_cpu_state_t State;
	ATARI_MonitorGetCPU (&State);
	char Flags[9];
	const unsigned char Bits[8] =
	{
		StatusN, StatusV, 0x20, StatusB,
		StatusD, StatusI, StatusZ, StatusC
	};
	const char Names[8] = { 'N', 'V', '-', 'B', 'D', 'I', 'Z', 'C' };
	for (unsigned i = 0; i < 8; i++)
	{
		Flags[i] = (Bits[i] != 0 && (State.p & Bits[i]) != 0)
			 ? Names[i] : '-';
	}
	Flags[8] = '\0';

	char Text[96];
	snprintf (Text, sizeof Text,
		  "PC %04X  A %02X  X %02X  Y %02X  SP %02X  P %02X  %s",
		  State.pc & 0xffff, State.a & 0xff, State.x & 0xff,
		  State.y & 0xff, State.s & 0xff, State.p & 0xff, Flags);
	char Visible[sizeof Text];
	unsigned n = 0;
	while (Text[n] != '\0' && n < nColumns && n + 1 < sizeof Visible)
	{
		Visible[n] = Text[n];
		n++;
	}
	Visible[n] = '\0';
	m_pVideo->DrawText (m_LayoutX, nY, Color, Visible);
}

void CMonitor::DrawConsole (unsigned nX, unsigned nY, unsigned nColumns,
			    unsigned nRows, TAtariColor TextColor,
			    TAtariColor DimColor, TAtariColor CursorBackground)
{
	m_LayoutX = nX;
	unsigned nLineHeight = m_pVideo->GetTextHeight ();
	if (nLineHeight == 0) nLineHeight = 16;

	m_nConsoleColumns = nColumns;
	m_nConsoleRows = nRows;
	DrawRegisters (nY, nColumns, TextColor);

	if (nRows < 3)
	{
		return;
	}

	unsigned nOutRows = nRows >= 4 ? nRows - 3 : 0;
	unsigned nMaxScroll = m_nOutCount > nOutRows
			    ? m_nOutCount - nOutRows : 0;
	if (m_nOutScroll > nMaxScroll) m_nOutScroll = nMaxScroll;
	unsigned nEnd = m_nOutCount > m_nOutScroll
		      ? m_nOutCount - m_nOutScroll : 0;
	unsigned nBegin = nEnd > nOutRows ? nEnd - nOutRows : 0;

	unsigned nRowY = nY + 2 * nLineHeight;
	for (unsigned i = nBegin; i < nEnd; i++)
	{
		unsigned nSlot = (m_nOutFirst + i) % OutputLines;
		char Visible[OutputColumns + 1];
		unsigned n = 0;
		const char *pLine = m_pOutput + nSlot * OutputColumns;
		while (pLine[n] != '\0' && n < nColumns && n < OutputColumns)
		{
			Visible[n] = pLine[n];
			n++;
		}
		Visible[n] = '\0';
		m_pVideo->DrawText (nX, nRowY, TextColor,
				    Visible);
		nRowY += nLineHeight;
	}

	/* Prompt and input on the last row. */
	nRowY = nY + (nRows - 1) * nLineHeight;
	unsigned nPromptWidth = 2;
	unsigned nVisible = nColumns > nPromptWidth ? nColumns - nPromptWidth : 1;
	if (nVisible > ConsoleLineMax)
	{
		nVisible = ConsoleLineMax;
	}
	if (m_nCommandCursor < m_nCommandLeft)
	{
		m_nCommandLeft = m_nCommandCursor;
	}
	if (m_nCommandCursor >= m_nCommandLeft + nVisible)
	{
		m_nCommandLeft = m_nCommandCursor - nVisible + 1;
	}
	if (m_nCommandLeft > m_nCommandLength)
	{
		m_nCommandLeft = m_nCommandLength;
	}

	m_pVideo->DrawText (nX, nRowY, DimColor, "> ");
	char Text[ConsoleLineMax + 1];
	unsigned n = 0;
	for (unsigned i = 0; i < nVisible; i++)
	{
		unsigned nPos = m_nCommandLeft + i;
		Text[n++] = nPos < m_nCommandLength ? m_Command[nPos] : ' ';
	}
	Text[n] = '\0';
	m_pVideo->DrawText (nX + nPromptWidth * m_pVideo->GetTextWidth (),
			    nRowY, TextColor, Text);

	unsigned nCursorColumn = m_nCommandCursor - m_nCommandLeft;
	if (nCursorColumn < nVisible)
	{
		char cCursor = nCursorColumn < m_nCommandLength - m_nCommandLeft
			     ? m_Command[m_nCommandCursor] : ' ';
		m_pVideo->DrawInverseChar (
			nX + (nPromptWidth + nCursorColumn) * m_pVideo->GetTextWidth (),
			nRowY, TextColor, CursorBackground, cCursor);
	}
}

void CMonitor::DrawSource (unsigned nX, unsigned nY, unsigned nColumns,
			   unsigned nRows, TAtariColor TextColor,
			   TAtariColor DimColor, TAtariColor CursorBackground)
{
	unsigned nCharWidth = m_pVideo->GetTextWidth ();
	unsigned nLineHeight = m_pVideo->GetTextHeight ();
	if (nCharWidth == 0) nCharWidth = 8;
	if (nLineHeight == 0) nLineHeight = 16;

	if (m_nFilePrompt == FilePromptLoad)
	{
		DrawSourcePicker (nX, nY, nColumns, nRows, TextColor,
				  DimColor, CursorBackground);
		return;
	}

	unsigned nGutter = 5;
	m_nEditorRows = nRows > 1 ? nRows - 1 : 1;
	m_nEditorColumns = nColumns > nGutter ? nColumns - nGutter : 1;
	if (m_nEditorColumns > 200)
	{
		m_nEditorColumns = 200;
	}

	unsigned nLine = m_nTopLine + 1;
	unsigned nStart = SourceLineStartAt (nLine);
	unsigned nCursorStart = SourceLineStart (m_nCursor);
	boolean bSelection = SourceSelectionActive ();
	unsigned nSelectionStart = bSelection ? SourceSelectionStart () : 0;
	unsigned nSelectionEnd = bSelection ? SourceSelectionEnd () : 0;

	for (unsigned nRow = 0; nRow < m_nEditorRows; nRow++)
	{
		if (nLine > SourceLineCount())
		{
			break;
		}

		unsigned nEnd = SourceLineEnd (nStart);
		char Text[201];
		unsigned n = 0;
		for (unsigned i = 0; i < m_nEditorColumns; i++)
		{
			unsigned nPos = nStart + m_nLeftColumn + i;
			if (nPos >= nEnd)
			{
				Text[n++] = ' ';
			}
			else
			{
				char c = m_pSource[nPos];
				if ((unsigned char) c < 32 || (unsigned char) c >= 127)
					c = ' ';
				Text[n++] = c;
			}
		}
		Text[n] = '\0';

		char Number[16];
		snprintf (Number, sizeof Number, "%4u ", nLine);
		m_pVideo->DrawText (nX, nY + nRow * nLineHeight, DimColor, Number);
		m_pVideo->DrawText (nX + nGutter * nCharWidth, nY + nRow * nLineHeight,
				    TextColor, Text);

		if (bSelection)
		{
			for (unsigned i = 0; i < m_nEditorColumns; i++)
			{
				unsigned nPos = nStart + m_nLeftColumn + i;
				boolean bSelected = FALSE;
				if (nPos < nEnd)
				{
					bSelected = nPos >= nSelectionStart
						 && nPos < nSelectionEnd;
				}
				else if (nPos == nEnd)
				{
					bSelected = nEnd >= nSelectionStart
						 && nEnd < nSelectionEnd;
				}
				if (!bSelected)
				{
					continue;
				}

				char cCell = ' ';
				if (nPos < nEnd)
				{
					cCell = m_pSource[nPos];
					if ((unsigned char) cCell < 32
					    || (unsigned char) cCell >= 127)
					{
						cCell = ' ';
					}
				}
				m_pVideo->DrawInverseChar (
					nX + (nGutter + i) * nCharWidth,
					nY + nRow * nLineHeight,
					CursorBackground, TextColor, cCell);
			}
		}

		if (nStart == nCursorStart)
		{
			unsigned nColumn = m_nCursor - nStart;
			if (nColumn >= m_nLeftColumn
			    && nColumn < m_nLeftColumn + m_nEditorColumns)
			{
				char cCursor = nColumn < nEnd - nStart
					     ? m_pSource[m_nCursor] : ' ';
				m_pVideo->DrawInverseChar (
					nX + (nGutter + nColumn - m_nLeftColumn) * nCharWidth,
					nY + nRow * nLineHeight, TextColor,
					CursorBackground, cCursor);
			}
		}

		if (nEnd >= m_nSourceLength)
		{
			break;
		}
		nStart = nEnd + 1;
		nLine++;
	}

	if (nRows > 1)
	{
		DrawSourceStatus (nX, nY + m_nEditorRows * nLineHeight, nColumns,
				  TextColor, DimColor, CursorBackground);
	}
}

void CMonitor::DrawSourcePicker (unsigned nX, unsigned nY,
				 unsigned nColumns, unsigned nRows,
				 TAtariColor TextColor,
				 TAtariColor DimColor,
				 TAtariColor CursorBackground)
{
	unsigned nCharWidth = m_pVideo->GetTextWidth ();
	unsigned nLineHeight = m_pVideo->GetTextHeight ();
	if (nCharWidth == 0) nCharWidth = 8;
	if (nLineHeight == 0) nLineHeight = 16;
	if (nColumns > 200)
	{
		nColumns = 200;
	}
	if (nColumns == 0 || nRows == 0)
	{
		return;
	}

	const char *pProblem = m_pStorage != 0
			      ? SourceVolumeProblem (m_PickerDirectory)
			      : "Storage is not available.";

	char Line[201];
	Line[nColumns] = '\0';

	/* Header: message, volume problem, or directory plus position. */
	if (m_bFileMessage)
	{
		snprintf (Line, sizeof Line, "%.*s", (int) nColumns,
			  m_FileMessage);
	}
	else if (pProblem != 0)
	{
		snprintf (Line, sizeof Line, "%.*s", (int) nColumns, pProblem);
	}
	else
	{
		char Full[SourcePathMax + 64];
		snprintf (Full, sizeof Full, "%s%s",
			  m_bPickerTruncated
				? "Load source [truncated]  "
				: "Load source  ",
			  m_PickerDirectory);

		char Count[32];
		Count[0] = '\0';
		if (!SourcePickerPathMode ())
		{
			unsigned nSelected = m_bPickerBackSelected ? 0
					   : (m_nPickerCount > 0
					      ? m_nPickerSelected + 1 : 0);
			snprintf (Count, sizeof Count, "%u/%u",
				  nSelected, m_nPickerCount);
		}

		unsigned nCount = (unsigned) strlen (Count);
		if (nCount + 1 >= nColumns)
		{
			nCount = 0;
		}
		unsigned nTitleCols = nColumns - (nCount > 0 ? nCount + 1 : 0);

		char Title[201];
		CopyClippedTail (Title, sizeof Title, Full, nTitleCols);

		for (unsigned i = 0; i < nColumns; i++)
		{
			Line[i] = ' ';
		}
		unsigned nTitleLength = (unsigned) strlen (Title);
		if (nTitleLength > nTitleCols)
		{
			nTitleLength = nTitleCols;
		}
		memcpy (Line, Title, nTitleLength);
		if (nCount > 0)
		{
			memcpy (Line + nColumns - nCount, Count, nCount);
		}
	}
	m_pVideo->DrawText (nX, nY, TextColor, Line);

	unsigned nListRows = nRows > 2 ? nRows - 2 : 0;
	unsigned nEntryRows = nListRows;
	if (m_bPickerParent && nEntryRows > 0)
	{
		nEntryRows--;
	}
	m_nPickerRows = nEntryRows;

	if (nListRows > 0 && pProblem == 0)
	{
		unsigned nListY = nY + nLineHeight;

		if (SourcePickerPathMode ())
		{
			const char *pHint = "Enter opens the typed path; Esc cancels.";
			snprintf (Line, sizeof Line, "%.*s", (int) nColumns, pHint);
			m_pVideo->DrawText (nX, nListY, DimColor, Line);
		}
		else
		{
			unsigned nVisibleRows = nEntryRows > 0 ? nEntryRows : 1;
			if (m_bPickerBackSelected)
			{
				m_nPickerTop = 0;
			}
			else
			{
				if (m_nPickerSelected < m_nPickerTop)
				{
					m_nPickerTop = m_nPickerSelected;
				}
				if (m_nPickerSelected
				    >= m_nPickerTop + nVisibleRows)
				{
					m_nPickerTop = m_nPickerSelected
						     - nVisibleRows + 1;
				}
				if (m_nPickerTop + nVisibleRows > m_nPickerCount)
				{
					m_nPickerTop = m_nPickerCount > nVisibleRows
						     ? m_nPickerCount - nVisibleRows : 0;
				}
				if (m_nPickerTop > m_nPickerCount)
				{
					m_nPickerTop = m_nPickerCount;
				}
			}

			unsigned nRowY = nListY;
			if (m_bPickerParent)
			{
				for (unsigned i = 0; i < nColumns; i++)
				{
					Line[i] = ' ';
				}
				memcpy (Line, "../", 3);
				DrawPickerLine (m_pVideo, nX, nRowY, nColumns,
						nCharWidth, Line,
						m_bPickerBackSelected,
						TextColor, CursorBackground);
				nRowY += nLineHeight;
			}

			if (m_nPickerCount == 0)
			{
				const char *pMessage = m_nFilePromptLength == 0
						     ? "No files in this directory."
						     : "No matching files.";
				snprintf (Line, sizeof Line, "%.*s",
					  (int) nColumns, pMessage);
				m_pVideo->DrawText (nX, nRowY, DimColor, Line);
			}
			else
			{
				for (unsigned nRow = 0; nRow < nEntryRows; nRow++)
				{
					unsigned nOrdinal = m_nPickerTop + nRow;
					if (nOrdinal >= m_nPickerCount)
					{
						break;
					}

					int nRaw = SourcePickerRawIndex (nOrdinal);
					if (nRaw < 0)
					{
						break;
					}
					const char *pEntry = m_pStorage->GetEntry (
						(unsigned) nRaw);
					if (pEntry == 0)
					{
						break;
					}

					boolean bDirectory =
						m_pStorage->IsEntryDirectory (
							(unsigned) nRaw);
					char Name[STORAGE_NAME_MAX + 2];
					if (bDirectory)
					{
						unsigned nLead = pEntry[0] == '/'
							       ? 1 : 0;
						snprintf (Name, sizeof Name, "%s/",
							  pEntry + nLead);
					}
					else
					{
						snprintf (Name, sizeof Name, "%s",
							  pEntry);
					}

					char SizeText[24];
					SizeText[0] = '\0';
					if (!bDirectory)
					{
						uint32_t nSize =
							m_pStorage->GetEntrySize (
								(unsigned) nRaw);
						if (nSize < 1024)
						{
							snprintf (SizeText,
								  sizeof SizeText,
								  "%uB",
								  (unsigned) nSize);
						}
						else
						{
							snprintf (SizeText,
								  sizeof SizeText,
								  "%luK",
								  (unsigned long)
								  ((nSize + 1023u) / 1024u));
						}
					}

					unsigned nSizeCols = (unsigned) strlen (SizeText);
					if (nSizeCols + 1 >= nColumns)
					{
						nSizeCols = 0;
					}
					unsigned nNameCols = nColumns
							   - (nSizeCols > 0
							      ? nSizeCols + 1 : 0);

					for (unsigned i = 0; i < nColumns; i++)
					{
						Line[i] = ' ';
					}

					unsigned nNameLength = (unsigned) strlen (Name);
					if (nNameLength <= nNameCols)
					{
						memcpy (Line, Name, nNameLength);
					}
					else if (nNameCols > 3)
					{
						memcpy (Line, Name, nNameCols - 3);
						memcpy (Line + nNameCols - 3,
							"...", 3);
					}
					else if (nNameCols > 0)
					{
						memcpy (Line, Name, nNameCols);
					}

					if (nSizeCols > 0)
					{
						memcpy (Line + nColumns - nSizeCols,
							SizeText, nSizeCols);
					}

					boolean bSelected =
						!m_bPickerBackSelected
						&& nOrdinal == m_nPickerSelected;
					DrawPickerLine (m_pVideo, nX, nRowY,
							nColumns, nCharWidth,
							Line, bSelected,
							TextColor,
							CursorBackground);
					nRowY += nLineHeight;
				}
			}
		}
	}

	unsigned nStatusY = nY + (nRows - 1) * nLineHeight;
	const char *pLabel = SourcePickerPathMode () ? "Path: " : "Find: ";
	unsigned nLabel = (unsigned) strlen (pLabel);
	if (nLabel >= nColumns)
	{
		snprintf (Line, sizeof Line, "%.*s", (int) nColumns, pLabel);
		m_pVideo->DrawText (nX, nStatusY, DimColor, Line);
		return;
	}
	m_pVideo->DrawText (nX, nStatusY, DimColor, pLabel);

	unsigned nFieldCols = nColumns - nLabel;
	if (nFieldCols > SourcePathMax)
	{
		nFieldCols = SourcePathMax;
	}
	if (nFieldCols == 0)
	{
		return;
	}

	if (m_nFilePromptCursor < m_nFilePromptLeft)
	{
		m_nFilePromptLeft = m_nFilePromptCursor;
	}
	if (m_nFilePromptCursor >= m_nFilePromptLeft + nFieldCols)
	{
		m_nFilePromptLeft = m_nFilePromptCursor - nFieldCols + 1;
	}
	if (m_nFilePromptLeft > m_nFilePromptLength)
	{
		m_nFilePromptLeft = m_nFilePromptLength;
	}

	char Text[SourcePathMax + 1];
	unsigned n = 0;
	for (unsigned i = 0; i < nFieldCols; i++)
	{
		unsigned nPos = m_nFilePromptLeft + i;
		Text[n++] = nPos < m_nFilePromptLength
			  ? m_FilePromptText[nPos] : ' ';
	}
	Text[n] = '\0';

	unsigned nFieldX = nX + nLabel * nCharWidth;
	m_pVideo->DrawText (nFieldX, nStatusY, TextColor, Text);

	unsigned nCursorCol = m_nFilePromptCursor - m_nFilePromptLeft;
	if (nCursorCol < nFieldCols)
	{
		char cCursor = nCursorCol
			     < m_nFilePromptLength - m_nFilePromptLeft
			     ? m_FilePromptText[m_nFilePromptCursor] : ' ';
		m_pVideo->DrawInverseChar (nFieldX + nCursorCol * nCharWidth,
					   nStatusY, TextColor,
					   CursorBackground, cCursor);
	}
}

void CMonitor::DrawSourceStatus (unsigned nX, unsigned nY, unsigned nColumns,
				 TAtariColor TextColor, TAtariColor DimColor,
				 TAtariColor CursorBackground)
{
	unsigned nCharWidth = m_pVideo->GetTextWidth ();
	if (nCharWidth == 0)
	{
		nCharWidth = 8;
	}

	if (m_nFilePrompt == FilePromptSaveAs)
	{
		char Directory[SourcePathMax];
		SourceBaseDirectory (Directory, sizeof Directory);

		const char *pLabel = "Save in ";
		unsigned nLabel = (unsigned) strlen (pLabel);
		unsigned nSuffix = 2;	/* ": " */
		unsigned nDir = (unsigned) strlen (Directory);

		unsigned nFieldMin = nColumns > 24 ? 16
				   : (nColumns > 1 ? nColumns / 2 : 1);
		unsigned nBudget = nColumns > nFieldMin
				 ? nColumns - nFieldMin : 1;

		char Prefix[SourcePathMax + 32];
		if (nLabel + nDir + nSuffix <= nBudget)
		{
			snprintf (Prefix, sizeof Prefix, "%s%s: ",
				  pLabel, Directory);
		}
		else if (nBudget > nLabel + 3 + nSuffix + 1)
		{
			unsigned nKeep = nBudget - nLabel - 3 - nSuffix;
			if (nKeep > nDir)
			{
				nKeep = nDir;
			}
			snprintf (Prefix, sizeof Prefix, "%s...%s: ",
				  pLabel, Directory + (nDir - nKeep));
		}
		else
		{
			unsigned nKeep = nBudget > nSuffix
				       ? nBudget - nSuffix : 0;
			if (nKeep > nDir)
			{
				nKeep = nDir;
			}
			snprintf (Prefix, sizeof Prefix, "%s: ",
				  Directory + (nDir - nKeep));
		}

		unsigned nPrefix = (unsigned) strlen (Prefix);
		if (nPrefix > nColumns)
		{
			nPrefix = nColumns;
			Prefix[nPrefix] = '\0';
		}
		m_pVideo->DrawText (nX, nY, DimColor, Prefix);

		unsigned nFieldCols = nColumns > nPrefix
				    ? nColumns - nPrefix : 0;
		if (nFieldCols > SourcePathMax)
		{
			nFieldCols = SourcePathMax;
		}
		if (nFieldCols == 0)
		{
			return;
		}

		if (m_nFilePromptCursor < m_nFilePromptLeft)
		{
			m_nFilePromptLeft = m_nFilePromptCursor;
		}
		if (m_nFilePromptCursor >= m_nFilePromptLeft + nFieldCols)
		{
			m_nFilePromptLeft = m_nFilePromptCursor - nFieldCols + 1;
		}
		if (m_nFilePromptLeft > m_nFilePromptLength)
		{
			m_nFilePromptLeft = m_nFilePromptLength;
		}

		char Text[SourcePathMax + 1];
		unsigned n = 0;
		for (unsigned i = 0; i < nFieldCols; i++)
		{
			unsigned nPos = m_nFilePromptLeft + i;
			Text[n++] = nPos < m_nFilePromptLength
				  ? m_FilePromptText[nPos] : ' ';
		}
		Text[n] = '\0';

		unsigned nFieldX = nX + nPrefix * nCharWidth;
		m_pVideo->DrawText (nFieldX, nY, TextColor, Text);

		unsigned nCursorCol = m_nFilePromptCursor - m_nFilePromptLeft;
		if (nCursorCol < nFieldCols)
		{
			char cCursor = nCursorCol
				     < m_nFilePromptLength - m_nFilePromptLeft
				     ? m_FilePromptText[m_nFilePromptCursor] : ' ';
			m_pVideo->DrawInverseChar (nFieldX + nCursorCol * nCharWidth,
						   nY, TextColor,
						   CursorBackground, cCursor);
		}
		return;
	}

	if (m_nFilePrompt == FilePromptOverwrite)
	{
		const char *pBase = CAtariStorage::BaseName (m_FilePath);
		const char *pTail = "? Y/N";
		unsigned nFixed = (unsigned) strlen ("Overwrite ")
				+ (unsigned) strlen (pTail);
		unsigned nRoom = nColumns > nFixed ? nColumns - nFixed : 1;

		char Text[SourcePathMax + 32];
		snprintf (Text, sizeof Text, "Overwrite %.*s? Y/N",
			  (int) nRoom, pBase);
		DrawTextClip (m_pVideo, nX, nY, nColumns, TextColor, Text);
		return;
	}

	if (m_nFilePrompt == FilePromptUnsaved)
	{
		DrawTextClip (m_pVideo, nX, nY, nColumns, TextColor,
			      "Unsaved changes: S save, D discard, Esc cancel");
		return;
	}

	if (m_bFileMessage)
	{
		DrawTextClip (m_pVideo, nX, nY, nColumns, TextColor,
			      m_FileMessage);
		return;
	}

	if (m_bEditorError && m_AsmErrorText[0] != '\0')
	{
		DrawTextClip (m_pVideo, nX, nY, nColumns, TextColor,
			      m_AsmErrorText);
		return;
	}

	char Path[SourcePathMax];
	SourceDisplayPath (m_SourcePath, Path, sizeof Path);

	char Text[SourcePathMax + 8];
	snprintf (Text, sizeof Text, "%s%s",
		  m_bSourceDirty ? "* " : "", Path);

	if (strlen (Text) <= nColumns)
	{
		DrawTextClip (m_pVideo, nX, nY, nColumns, TextColor, Text);
		return;
	}

	unsigned nKeep = nColumns > 3 ? nColumns - 3 : nColumns;
	char Truncated[SourcePathMax + 8];
	if (nColumns > 3)
	{
		snprintf (Truncated, sizeof Truncated, "...%s",
			  Text + strlen (Text) - nKeep);
	}
	else
	{
		CopyText (Truncated, sizeof Truncated,
			  Text + strlen (Text) - nKeep);
	}
	DrawTextClip (m_pVideo, nX, nY, nColumns, TextColor, Truncated);
}
