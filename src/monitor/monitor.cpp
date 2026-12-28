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
}

CMonitor::~CMonitor (void)
{
	ClearIncludes ();
	delete m_pAssembler;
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
	m_nMode = ModeConsole;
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
	m_nRepeatKey = 0;
	m_cRepeatChar = 0;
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
	if (nReason == ATARI_DEBUG_STOP_STEP)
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
			SourceKey (0, TRUE, FALSE, FALSE, c);
		}
		return TRUE;
	}

	int nKey = m_nRepeatKey;
	m_nRepeatKey = 0;
	boolean bHandled = (m_nMode == ModeSource)
			 ? SourceKey (nKey, TRUE, FALSE, FALSE, 0)
			 : ConsoleKey (nKey, TRUE, FALSE, FALSE, 0);
	m_nRepeatKey = nKey;
	return bHandled;
}

const char *CMonitor::GetFooterHint (void) const
{
	if (m_nMode == ModeSource)
	{
		return "Arrows move  Shift+Up/Down page  F5 asm  Esc done";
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
		}
		if (   m_cRepeatChar != 0
		    && (nKey == ATARI_KEY_SPACE || nKey == ATARI_KEY_BACKSPACE))
		{
			m_cRepeatChar = 0;
		}
		return TRUE;
	}

	m_nRepeatKey = 0;
	m_cRepeatChar = 0;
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
			m_nRepeatIntervalMs = 70;
			m_nRepeatAtTicks = CTimer::Get ()->GetTicks () + MSEC2HZ (400);
		}
		else if (m_nMode == ModeSource && (c == ' ' || c == 8))
		{
			m_cRepeatChar = c;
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

	char Path[512];
	const char *pRelative = pFilespec;
	if ((pRelative[0] == 'D' || pRelative[0] == 'd')
	    && (pRelative[1] == ':' || pRelative[1] == '1'))
	{
		if (pRelative[1] == ':' && pRelative[2] != '\0')
		{
			pRelative += 2;
		}
		else if (pRelative[1] == '1' && pRelative[2] == ':')
		{
			pRelative += 3;
		}
	}

	boolean bHasVolume = StartsWithIgnoreCase (pRelative, "SD:")
			  || StartsWithIgnoreCase (pRelative, "USB:");
	if (m_pStorage != 0 && !bHasVolume)
	{
		CAtariStorage::MakePath (Path, sizeof Path,
					 m_pStorage->GetUserBase (), pRelative);
	}
	else
	{
		CopyText (Path, sizeof Path, pRelative);
	}

	long nSize = CAtariStorage::FileSize (Path);
	if (nSize < 0 || nSize > 262144)
	{
		return 0;
	}

	char *pData = (char *) malloc ((size_t) nSize + 1);
	if (pData == 0)
	{
		return 0;
	}
	FILE *pFile = ATARI_VFS_Open (Path, "rb");
	if (pFile == 0)
	{
		free (pData);
		return 0;
	}
	size_t nRead = fread (pData, 1, (size_t) nSize, pFile);
	fclose (pFile);
	if (nRead != (size_t) nSize)
	{
		free (pData);
		return 0;
	}
	pData[nSize] = '\0';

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
	}
	SourceEnsureCursorVisible ();
	return TRUE;
}

void CMonitor::CloseSource (void)
{
	m_nMode = ModeConsole;
	m_bEditorError = FALSE;
	ResetInput ();
}

boolean CMonitor::EnsureSourceCapacity (unsigned nExtra)
{
	unsigned nNeed = m_nSourceLength + nExtra + 1;
	if (nNeed <= m_nSourceCapacity)
	{
		return TRUE;
	}

	unsigned nCapacity = m_nSourceCapacity > 0 ? m_nSourceCapacity : SourceInitialCapacity;
	while (nCapacity < nNeed)
	{
		nCapacity *= 2;
	}
	char *pNew = (char *) realloc (m_pSource, nCapacity);
	if (pNew == 0)
	{
		PrintLine ("Editor: out of memory for source.");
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
	if (!EnsureSourceCapacity (1))
	{
		return;
	}
	memmove (m_pSource + m_nCursor + 1, m_pSource + m_nCursor,
		 m_nSourceLength - m_nCursor + 1);
	m_pSource[m_nCursor++] = c;
	m_nSourceLength++;
	SourceResetColumn ();
	SourceEnsureCursorVisible ();
}

void CMonitor::SourceNewline (void)
{
	/*
	 * Repeat the leading whitespace of the line the cursor is on.  The editor
	 * inserts indentation as spaces (Tab inserts two spaces), so leading tabs
	 * in imported source are simply carried over as one space per character.
	 */
	unsigned nLineStart = SourceLineStart (m_nCursor);
	unsigned nIndent = 0;
	while (nLineStart + nIndent < m_nSourceLength)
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
	if (m_nCursor == 0)
	{
		return;
	}
	memmove (m_pSource + m_nCursor - 1, m_pSource + m_nCursor,
		 m_nSourceLength - m_nCursor + 1);
	m_nCursor--;
	m_nSourceLength--;
	SourceResetColumn ();
	SourceEnsureCursorVisible ();
}

void CMonitor::SourceDelete (void)
{
	if (m_nCursor >= m_nSourceLength)
	{
		return;
	}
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
		if (m_nCursor > nStart) m_nCursor--;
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

boolean CMonitor::SourceKey (int nKey, boolean bPressed, boolean bShift,
			     boolean bControl, char c)
{
	(void) bPressed;
	(void) bControl;
	if (m_pSource == 0)
	{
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

	if (bShift && nKey == ATARI_KEY_UP)
	{
		SourceMovePage (-1);
		return TRUE;
	}
	if (bShift && nKey == ATARI_KEY_DOWN)
	{
		SourceMovePage (1);
		return TRUE;
	}

	switch (nKey)
	{
	case ATARI_KEY_LEFT:
		SourceMoveHorizontal (-1);
		return TRUE;

	case ATARI_KEY_RIGHT:
		SourceMoveHorizontal (1);
		return TRUE;

	case ATARI_KEY_UP:
		SourceMoveVertical (-1);
		return TRUE;

	case ATARI_KEY_DOWN:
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
		CloseSource ();
		return TRUE;

	default:
		return TRUE;
	}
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

	if (nRows > 1 && m_bEditorError && m_AsmErrorText[0] != '\0')
	{
		char Visible[201];
		unsigned n = 0;
		while (m_AsmErrorText[n] != '\0' && n < nColumns && n < 200)
		{
			Visible[n] = m_AsmErrorText[n];
			n++;
		}
		Visible[n] = '\0';
		m_pVideo->DrawText (nX, nY + m_nEditorRows * nLineHeight,
				    TextColor, Visible);
	}
}
