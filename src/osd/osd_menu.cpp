/*
 * osd_menu.cpp -- the on-screen menu.  See osd_menu.h for what it is for and
 * why it is written as a state machine rather than a table.
 *
 * The layout is a simple list: a title bar, a column of "Label   Value" rows
 * with the selection highlighted, and a line of key hints at the bottom.  The
 * picture keeps running behind a dimmed panel so that the user can see what
 * they are changing.
 */

#include "osd_menu.h"

#include "version.h"

#include <circle/logger.h>
#include <circle/timer.h>

#include "bootlog.h"
#include "input/usb_keymap.h"
#include "input/usb_keymap_file.h"
#include "monitor/monitor.h"
#include "port/vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * OSD auto-repeat.  The keyboard reports presses and releases; how long a held
 * arrow waits and how often it fires is the menu's policy.
 */
#define MENU_REPEAT_DELAY_MS	400
#define MENU_REPEAT_INTERVAL_MS	80
#define MENU_PAGE_REPEAT_DELAY_MS	400
#define MENU_PAGE_REPEAT_INTERVAL_MS	200

// Close an untouched OSD after this many seconds.  The clock is checked in
// the existing menu tick, and only while the menu is open.
#define OSD_IDLE_TIMEOUT_SECONDS	300

// Upper bound on the runtime-log line index.  The viewer shows the newest
// RUNTIME_LOG_MAX_LINES lines when the file is longer.
#define RUNTIME_LOG_MAX_LINES	4096

/* One cached runtime-log row: the text plus its terminating NUL. */
#define RUNTIME_LOG_LINE_SIZE	(CBootLog::MaxLineLength + 2)

// How the menu is laid out.  These are pixels in the framebuffer.
//
// The menu is drawn over the *picture*, not over the framebuffer.  The picture
// is a 4:3 rectangle inside a wider display -- 960x720 centred in 1280x720 --
// so it starts at x=160, and margins measured from the framebuffer's corner put
// the menu in the black bar beside the picture.  These values are the default
// position for a display where the picture fills the framebuffer; the real
// position is computed from the video geometry in Initialize(), which is why
// they are variables rather than constants.
/*
 * Initial viewport of the current panel-style OSD.  A future full-screen OSD
 * can choose another TOsdLayout.Viewport; the shared chrome helpers do not
 * depend on this particular size.
 */
static const unsigned InitialOsdWidth	= 900;
static const unsigned InitialOsdHeight	= 480;

// Longest text the menu builds on the stack.
#define MENU_TEXT_MAX 128

// How many frames a transient message stays on screen (about two seconds).
#define MESSAGE_FRAMES 120
#define UPDATE_CONFIRM_FRAMES 600

// How strongly the menu darkens the live picture when STATIC_OSD is off.
#define MENU_TINT_PERCENT 70

// Numbers of entries on each screen.  All five switch statements keyed on
// m_Screen have to agree with these, so they are named rather than repeated.
static const unsigned MainItemCount		= 14;

/* Main-screen shortcut per row; 0 means none. */
static const char MainShortcuts[MainItemCount] =
{
	'D',	// Disk drives
	'T',	// Cartridges
	'C',	// Cassettes
	0,	// Joysticks
	0,	// Machine and memory
	0,	// Screen
	0,	// Sound
	0,	// Save states
	0,	// Other options
	0,	// Cold reset
	0,	// Warm reset
	0,	// Power cycle
	'R',	// Restart Pi
	0	// Close menu
};
static const unsigned DiskItemCount		= SETTINGS_MAX_DRIVES * 2 + 1;	// insert, eject, load XEX
static const unsigned CartridgeItemCount	= 2;	// insert, eject
static const unsigned CassetteItemCount		= 3;	// insert, rewind, eject
static const unsigned JoystickItemCount		= 2;	// interface, swap ports
static const unsigned MachineItemCount		= 4;	// machine, RAM, monitor, restore defaults
/* Snapshot names: characters taken from each media name, and the whole media part. */
static const unsigned MAX_SNAPSHOT_NAME_PART	= 8;
static const unsigned MAX_SNAPSHOT_MEDIA	= 24;

static const unsigned VideoItemCount		= 7;	// standard, artifacting, resolution, cropping, aspect, scanlines, factor
static const unsigned SoundItemCount		= 4;	// enable, volume, stereo, output
static const unsigned SnapshotItemCount		= 4;	// save, save new, load, erase
static const unsigned OtherItemCount		= 12;	// static OSD, theme, BRK, numpad, keyboard, key bindings, user dir, crash action, pause, view log, file manager, updates

static const char FromMenu[] = "menu";

static TOsdTheme ThemeFor (int nTheme)
{
	switch (nTheme)
	{
	case AtariOsdThemeRed:
		return { ATARI_COLOR_RGB (0xc0, 0x30, 0x30),
			 ATARI_COLOR_RGB (0x30, 0x08, 0x08) };

	case AtariOsdThemeGreen:
		return { ATARI_COLOR_RGB (0x20, 0x80, 0x40),
			 ATARI_COLOR_RGB (0x08, 0x28, 0x10) };

	case AtariOsdThemeBlack:
		return { ATARI_COLOR_RGB (0x60, 0x60, 0x60),
			 ATARI_COLOR_RGB (0x00, 0x00, 0x00) };

	case AtariOsdThemeOrange:
		return { ATARI_COLOR_RGB (0xc0, 0x60, 0x00),
			 ATARI_COLOR_RGB (0x30, 0x18, 0x00) };

	case AtariOsdThemePurple:
		return { ATARI_COLOR_RGB (0x70, 0x40, 0xc0),
			 ATARI_COLOR_RGB (0x1a, 0x10, 0x30) };

	case AtariOsdThemeTeal:
		return { ATARI_COLOR_RGB (0x00, 0x80, 0x80),
			 ATARI_COLOR_RGB (0x00, 0x2a, 0x2a) };

	case AtariOsdThemeMagenta:
		return { ATARI_COLOR_RGB (0xb0, 0x30, 0x80),
			 ATARI_COLOR_RGB (0x30, 0x08, 0x18) };

	case AtariOsdThemeLagoon:
		return { ATARI_COLOR_RGB (0x08, 0x7c, 0x80),
			 ATARI_COLOR_RGB (0x00, 0x18, 0x20) };

	case AtariOsdThemeSunset:
		return { ATARI_COLOR_RGB (0xb0, 0x48, 0x28),
			 ATARI_COLOR_RGB (0x28, 0x10, 0x08) };

	case AtariOsdThemeMeadow:
		return { ATARI_COLOR_RGB (0x28, 0x6c, 0x30),
			 ATARI_COLOR_RGB (0x08, 0x1c, 0x08) };

	case AtariOsdThemeLilac:
		return { ATARI_COLOR_RGB (0x60, 0x50, 0x98),
			 ATARI_COLOR_RGB (0x18, 0x14, 0x30) };

	case AtariOsdThemeCranberry:
		return { ATARI_COLOR_RGB (0x98, 0x2c, 0x60),
			 ATARI_COLOR_RGB (0x28, 0x08, 0x18) };

	case AtariOsdThemeCocoa:
		return { ATARI_COLOR_RGB (0x98, 0x54, 0x20),
			 ATARI_COLOR_RGB (0x20, 0x10, 0x00) };

	case AtariOsdThemeOcean:
		return { ATARI_COLOR_RGB (0x08, 0x64, 0x90),
			 ATARI_COLOR_RGB (0x00, 0x14, 0x20) };

	case AtariOsdThemeOlive:
		return { ATARI_COLOR_RGB (0x78, 0x70, 0x00),
			 ATARI_COLOR_RGB (0x18, 0x14, 0x00) };

	case AtariOsdThemeBlue:
	default:
		return { ATARI_COLOR_RGB (0x00, 0x60, 0xc0),
			 ATARI_COLOR_RGB (0x10, 0x18, 0x28) };
	}
}

int CAtariMenu::PickRandomOsdTheme (void)
{
	static const int Themes[] =
	{
		AtariOsdThemeBlue,
		AtariOsdThemeRed,
		AtariOsdThemeGreen,
		AtariOsdThemeBlack,
		AtariOsdThemeOrange,
		AtariOsdThemePurple,
		AtariOsdThemeTeal,
		AtariOsdThemeMagenta,
		AtariOsdThemeLagoon,
		AtariOsdThemeSunset,
		AtariOsdThemeMeadow,
		AtariOsdThemeLilac,
		AtariOsdThemeCranberry,
		AtariOsdThemeCocoa,
		AtariOsdThemeOcean,
		AtariOsdThemeOlive
	};
	const unsigned nCount = sizeof Themes / sizeof Themes[0];

	if (m_nRandomState == 0)
	{
		m_nRandomState = (unsigned) CTimer::GetClockTicks64 ()
			       ^ (unsigned) (uintptr) this;
	}

	m_nRandomState = m_nRandomState * 1664525u + 1013904223u;

	unsigned nIndex = m_nRandomState % nCount;
	int nTheme = Themes[nIndex];

	/*
	 * Avoid making "Random" look broken by returning the colour already on
	 * screen, when another predefined theme is available.
	 */
	if (nTheme == m_nActiveOsdTheme)
	{
		nTheme = Themes[(nIndex + 1) % nCount];
	}

	return nTheme;
}

void CAtariMenu::SelectOsdTheme (int nTheme)
{
	if (nTheme == AtariOsdThemeRandom)
	{
		m_nActiveOsdTheme = PickRandomOsdTheme ();
	}
	else if (nTheme >= AtariOsdThemeBlue && nTheme < AtariOsdThemeRandom)
	{
		m_nActiveOsdTheme = nTheme;
	}
	else
	{
		m_nActiveOsdTheme = AtariOsdThemeBlue;
	}
}

/*
 * Copies SOURCE into DESTINATION, always terminating and never overflowing.
 *
 * strncpy is not used because it neither terminates when it truncates nor
 * tolerates a source that fills the buffer exactly, and the compiler is right
 * to warn about it here.
 */
static void CopyText (char *pDestination, const char *pSource, unsigned nSize)
{
	if (pDestination == 0 || nSize == 0)
	{
		return;
	}

	unsigned nLength = 0;
	if (pSource != 0)
	{
		nLength = strlen (pSource);
		if (nLength > nSize - 1)
		{
			nLength = nSize - 1;
		}
		memcpy (pDestination, pSource, nLength);
	}
	pDestination[nLength] = '\0';
}

CAtariMenu::CAtariMenu (void)
:	m_pVideo (0),
	m_pStorage (0),
	m_pHost (0),
	m_pSettings (0),
	m_bOpen (FALSE),
	m_bTrapUI (FALSE),
	m_bSuppressOsdLog (FALSE),
	m_bShortcutSession (FALSE),
	m_bTransparentBackgroundPrepared (FALSE),
	m_nActiveOsdTheme (AtariOsdThemeBlue),
	m_nRandomState (0),
	m_Screen (ScreenMain),
	m_nSelected (0),
	m_bBackSelected (FALSE),
#if RASPPI == 5
	m_bSelectionMoved (FALSE),
	m_bDrawnValid (FALSE),
	m_nDrawnScreen (0),
	m_nDrawnRow (0),
	m_nDrawnCount (0),
	m_nDrawnTheme (0),
#endif
	m_nRepeatKey (ATARI_KEY_NONE),
	m_nRepeatAtTicks (0),
	m_nRepeatIntervalMs (MENU_REPEAT_INTERVAL_MS),
	m_bRepeatDispatch (FALSE),
	m_bSavePending (FALSE),
	m_nIdleDeadlineSeconds (0),
	m_BrowseTarget (BrowseNone),
	m_nBrowseSearchLength (0),
	m_pBrowserView (0),
	m_nBrowserViewCapacity (0),
	m_nBrowserViewCount (0),
	m_nBrowseTop (0),
	m_nBrowserSelected (0),
	m_bBrowserBackSelected (FALSE),
	m_nEraseFrames (0),
	m_nMessageFrames (0),
	m_bKeyEditorPrompt (FALSE),
	m_nKeyEditorPromptChoice (KeyEditorPromptContinue),
	m_bKeyEditorDirty (FALSE),
	m_nKeyEditorLength (0),
	m_nKeyEditorCursor (0),
	m_nKeyEditorTopLine (0),
	m_nKeyEditorLeftColumn (0),
	m_nKeyEditorDesiredColumn (0),
	m_nKeyEditorRepeat (KeyEditorRepeatNone),
	m_bRewindPrompt (FALSE),
	m_bRewindFresh (FALSE),
	m_nNavDepth (0),
	m_nUpdateFrames (0),
	m_pLogFile (0),
	m_pLogOffsets (0),
	m_pLogCache (0),
	m_pLogCacheValid (0),
	m_nLogCacheRows (0),
	m_nLogCacheTop (0),
	m_bLogCacheFilled (FALSE),
	m_nLogLineCount (0),
	m_nLogFirst (0),
	m_nLogTotalLines (0),
	m_nLogTopLine (0),
	m_nLogLeft (0),
	m_nLogMaxLength (0),
	m_bLogTruncated (FALSE),
	m_pMonitor (0),
	m_Layout ({ { 40, 30, InitialOsdWidth, InitialOsdHeight },
		    16, 26, 40, 34, 16, 16 }),
	m_nLabelColumn (450),
	m_nItemTop (60),
	m_nStatusOffset (60),
	m_nMessageOffset (78),
	m_nVisibleRows (20)
{
	m_SettingsPath[0] = '\0';
	m_SnapshotPath[0] = '\0';
	m_BrowseDirectory[0] = '\0';
	m_BrowseFilter[0] = '\0';
	m_BrowseSearch[0] = '\0';
	m_ErasePath[0] = '\0';
	m_Message[0] = '\0';
	m_RewindInput[0] = '\0';
	m_RewindError[0] = '\0';
}

CAtariMenu::~CAtariMenu (void)
{
	free (m_pBrowserView);
	CloseRuntimeLog ();
	delete m_pMonitor;
	m_pMonitor = 0;
}

void CAtariMenu::Initialize (CAtariVideoOut *pVideo, CAtariStorage *pStorage,
			     CAtariMenuHost *pHost, TAtariSettings *pSettings,
			     const char *pSettingsPath)
{
	m_pVideo = pVideo;
	m_pStorage = pStorage;
	m_pHost = pHost;
	m_pSettings = pSettings;

	m_FileManager.Initialize (pVideo, pStorage, this);

	if (pSettingsPath != 0)
	{
		CopyText (m_SettingsPath, pSettingsPath, sizeof m_SettingsPath);
	}

	/*
	 * The font variant selects the whole OSD variant.  The base measurements
	 * below are for the 16x16 AtariFont at 900x480; every pixel dimension is
	 * scaled by the same factor, preserving the grid of rows and columns while
	 * making the panel proportional to the display.
	 */
	unsigned nLine = pVideo != 0 ? pVideo->GetTextHeight () : 16;

	m_Layout.Viewport.Width  = OsdScalePixels (900, nLine);
	m_Layout.Viewport.Height = OsdScalePixels (480, nLine);
	m_Layout.nInset          = OsdScalePixels (16, nLine);
	m_Layout.nHeaderInset    = OsdScalePixels (16, nLine);
	m_Layout.nLineHeight    = nLine;
	m_Layout.nRowPitch      = OsdScalePixels (24, nLine);
	m_Layout.nHeaderHeight  = OsdScalePixels (34, nLine);
	m_Layout.nFooterHeight  = OsdScalePixels (32, nLine);
	m_nItemTop       = OsdScalePixels (42, nLine);
	m_nStatusOffset  = OsdScalePixels (48, nLine);
	m_nMessageOffset = OsdScalePixels (62, nLine);

	/*
	 * Centre the menu on the picture.
	 *
	 * The picture does not fill the framebuffer: it is a 4:3 rectangle centred
	 * inside it, so on a 1280x720 display it occupies x=160..1120.  Margins
	 * measured from the framebuffer's corner therefore draw the menu over the
	 * left black bar, which is what "moved to the left top corner" was.
	 *
	 * Clamped at the plain margins so that a display where the picture does fill
	 * the framebuffer -- or a panel too small for the menu -- still looks right.
	 */
	Layout ();
}

/*
 * Positions the panel from the picture rectangle.
 *
 * Called at start-up and whenever the picture changes shape -- the aspect ratio
 * is applied live, and an integer mode makes the picture narrower than the panel,
 * so a stale position would leave the menu hanging over the black border.
 */
void CAtariMenu::Layout (void)
{
	if (m_pVideo != 0)
	{
		unsigned nPictureLeft = m_pVideo->GetPictureLeft ();
		unsigned nPictureWidth = m_pVideo->GetPictureWidth ();
		unsigned nPictureTop = m_pVideo->GetPictureTop ();
		unsigned nPictureHeight = m_pVideo->GetPictureHeight ();

		/*
		 * Centre the panel in the picture, and put it against the picture's
		 * edge when it is too big to be centred.
		 *
		 * The margin used to be compared against the panel's left margin,
		 * which is an absolute position rather than a margin: at 720p the
		 * picture is 960
		 * wide, a 900-wide panel needs a 30-pixel margin, 30 is less than the
		 * default 40, and the comparison fell through to "no margin at all" --
		 * leaving the panel flush with the left edge of the picture and 30
		 * pixels short on the right.  That is the offset that looked like a
		 * panel leaning left.  1080p has a wide enough margin that the fault
		 * never showed there.
		 *
		 * A panel WIDER than the picture is centred on the picture's centre, not
		 * pushed against its left edge: an integer scale makes the picture
		 * narrower than 900 pixels, and aligning to the left edge moved the whole
		 * menu to the right of the screen.  The picture is centred in the
		 * framebuffer, so its centre is the framebuffer's, and the panel lands
		 * where it does in every other mode.  The margin is computed signed for
		 * that, and floored at zero so it cannot step off the left edge.
		 */
		int nMarginX = (int) nPictureLeft
			     + ((int) nPictureWidth - (int) m_Layout.Viewport.Width) / 2;
		if (nMarginX < 0)
		{
			nMarginX = 0;
		}
		m_Layout.Viewport.X = (unsigned) nMarginX;

		int nMarginY = (int) nPictureTop
			     + ((int) nPictureHeight - (int) m_Layout.Viewport.Height) / 2;
		if (nMarginY < 0)
		{
			nMarginY = 0;
		}
		m_Layout.Viewport.Y = (unsigned) nMarginY;
	}

	/*
	 * Keep the viewport-derived layout in step with any future change to the
	 * viewport source.  Today only X/Y move here, but a full-screen OSD can
	 * change Width/Height without touching the drawing code.
	 */
	m_nLabelColumn = m_Layout.Viewport.Width / 2;
	unsigned nAvailable = m_Layout.Viewport.Height > m_nItemTop + m_nMessageOffset
			    ? m_Layout.Viewport.Height - m_nItemTop - m_nMessageOffset : 0;
	m_nVisibleRows = nAvailable / m_Layout.nRowPitch;
	if (m_nVisibleRows == 0)
	{
		m_nVisibleRows = 1;
	}

	m_FileManager.SetViewport (m_Layout.Viewport);
}

void CAtariMenu::Toggle (void)
{
	if (m_bOpen)
	{
		if (m_Screen == ScreenKeyBindings)
		{
			KeyEditorRequestExit ();
			return;
		}

		/*
		 * F12 closes the OSD while the Monitor screen is open, which also
		 * leaves the Monitor.  A G/I exit is handled below and suppresses
		 * its OSD close because it is reported as a Monitor continue.
		 */
		if (   !m_bSuppressOsdLog
		    && m_Screen == ScreenMonitor
		    && !m_bTrapUI
		    && m_pMonitor != 0)
		{
			CBootLog::Get ()->RecordRuntime ("Monitor: closed");
		}

		ExitMenu (ExitClose);
		return;
	}

	m_bOpen = TRUE;
	m_bShortcutSession = FALSE;
	NoteActivity ();
#if RASPPI == 5
	m_bDrawnValid = FALSE;
	m_bSelectionMoved = FALSE;
#endif

	if (m_pSettings != 0)
	{
		SelectOsdTheme (m_pSettings->nOsdTheme);
	}

	m_nNavDepth = 0;
	SwitchScreen (ScreenMain);
	m_nSelected = 0;
	m_bBackSelected = FALSE;
	m_nBrowseTop = 0;
	m_nBrowserSelected = 0;

	if (m_pHost != 0)
	{
		m_pHost->MenuOpened ();
	}

	/*
	 * The OSD's presence changes how the frame is paced -- while it is open the
	 * picture is redrawn on a reduced cadence, and with STATIC_OSD it is not
	 * redrawn at all -- so the log says when it opened.  The trap Monitor uses
	 * the same surface but is not an OSD session; its caller suppresses this
	 * line.  Closing is logged in Close(), which every route out of the menu
	 * goes through.
	 */
	if (!m_bSuppressOsdLog)
	{
		CBootLog::Get ()->RecordRuntime ("OSD: opened");
	}
}

void CAtariMenu::OpenMonitorFromShortcut (void)
{
	if (!m_bOpen)
	{
		Toggle ();
	}
	if (!m_bOpen)
	{
		return;
	}

	OpenMonitor ();
	if (m_Screen == ScreenMonitor)
	{
		m_bShortcutSession = TRUE;
		CBootLog::Get ()->RecordRuntime ("Monitor: opened");
	}
}

void CAtariMenu::OpenFileManagerFromShortcut (void)
{
	if (!m_bOpen)
	{
		Toggle ();
	}
	if (!m_bOpen)
	{
		return;
	}

	OpenScreen (ScreenFileManager);
	if (m_Screen == ScreenFileManager)
	{
		m_bShortcutSession = TRUE;
	}
}

void CAtariMenu::OpenRuntimeLogFromShortcut (void)
{
	if (!m_bOpen)
	{
		Toggle ();
	}
	if (!m_bOpen)
	{
		return;
	}

	OpenRuntimeLog ();
	if (m_Screen == ScreenRuntimeLog)
	{
		m_bShortcutSession = TRUE;
	}
}

void CAtariMenu::ExitMenu (TMenuExit Action)
{
	CancelUpdate ();

	/*
	 * A tape that needs the other SIO mode is resolved here, whatever the user
	 * asked for: see the declaration.  The rebuild replaces the requested
	 * action, because none of them can change the mode.
	 */
	if (   m_pHost != 0
	    && m_pHost->CassetteModeMismatch ()
	    && Action != ExitRestartPi)
	{
		Action = ExitPowerCycle;
	}

	switch (Action)
	{
	case ExitPowerCycle:
		/*
		 * The host logs the rebuild and why; see ATARI_PowerCycle().  Its
		 * outcome has to be reported before the menu closes, or a failure would
		 * leave a closed menu over a machine that did not restart.
		 */
		if (m_pHost != 0 && !m_pHost->PowerCycle ())
		{
			snprintf (m_Message, sizeof m_Message, "Could not restart: %s",
				  m_pHost->GetLastError ());
			m_nMessageFrames = MESSAGE_FRAMES;

			return;		// stay in the menu
		}
		break;

	case ExitColdReset:
		if (m_pHost != 0)
		{
			m_pHost->ColdReset ();
		}
		break;

	case ExitWarmReset:
		if (m_pHost != 0)
		{
			m_pHost->WarmReset ();
		}
		break;

	case ExitRestartPi:
		/*
		 * The host only sets a flag; the frame loop returns ShutdownReboot
		 * after this frame, and main() calls reboot().  Close() still runs so
		 * that the menu has been left and any pending settings are committed.
		 */
		if (m_pHost != 0)
		{
			m_pHost->RestartPi ();
		}
		break;

	case ExitClose:
	default:
		break;
	}

	Close ();
}

void CAtariMenu::RecoverUSBStorage (void)
{
	if (m_pHost != 0)
	{
		m_pHost->RecoverUSBStorage ();
	}
}

boolean CAtariMenu::ConsumeCancelRequest (void)
{
	return m_pHost != 0 && m_pHost->ConsumeCancelRequest ();
}

void CAtariMenu::Close (void)
{
	boolean bWasOpen = m_bOpen;

	if (m_bSavePending)
	{
		SaveSettings ();
	}

	m_bOpen = FALSE;
	m_bTrapUI = FALSE;
	m_bShortcutSession = FALSE;
#if RASPPI == 5
	m_bDrawnValid = FALSE;
	m_bSelectionMoved = FALSE;
#endif
	m_Screen = ScreenMain;
	m_nSelected = 0;
	m_bBackSelected = FALSE;
	m_nNavDepth = 0;
	m_nRepeatKey = ATARI_KEY_NONE;
	m_nKeyEditorRepeat = KeyEditorRepeatNone;
	m_bKeyEditorPrompt = FALSE;
	m_BrowseTarget = BrowseNone;
	m_nBrowseSearchLength = 0;
	m_BrowseSearch[0] = '\0';
	CloseRuntimeLog ();
	ClearPendingErase (FALSE);
	m_FileManager.Close ();
	if (m_pMonitor != 0)
	{
		m_pMonitor->Close ();
	}
	CloseCassetteRewind ();

	if (m_pHost != 0)
	{
		m_pHost->SetTextInputActive (FALSE);
	}

	if (bWasOpen && m_pHost != 0)
	{
		m_pHost->MenuClosed ();
	}

	/*
	 * The panel is drawn over the black margins when the picture is narrower than
	 * it is -- which every integer scale makes it -- and those margins are
	 * otherwise written once and forgotten.  Asking for them again is what stops
	 * the strips where the panel was from staying on screen after the menu goes.
	 */
	if (m_pVideo != 0)
	{
		m_pVideo->InvalidatePadding ();
	}

	/*
	 * Logged here rather than in each exit: F12, Escape, Close menu, the three
	 * reset items and the fallback key path all end up in this one function, so
	 * this is the only place that can say the OSD closed whichever way it was
	 * left.  Trap Monitor transitions and leaving the Monitor to run a program
	 * suppress the line: they are reported as Monitor events instead.
	 */
	if (bWasOpen && !m_bSuppressOsdLog)
	{
		CBootLog::Get ()->RecordRuntime ("OSD: closed");
	}
}

void CAtariMenu::SwitchScreen (TMenuScreen Screen)
{
	if (m_Screen == ScreenRuntimeLog && Screen != ScreenRuntimeLog)
	{
		CloseRuntimeLog ();
	}

	if (m_Screen == ScreenFileManager && Screen != ScreenFileManager)
	{
		m_FileManager.Close ();
	}

	if (m_bRewindPrompt)
	{
		CloseCassetteRewind ();
	}

	if (m_Screen == ScreenMonitor && Screen != ScreenMonitor
	    && m_pMonitor != 0)
	{
		m_pMonitor->Close ();
	}

	/*
	 * Printable-key input belongs to the two screens that use it: the main
	 * menu for shortcuts, and the browser for filtering.  This is driven by
	 * screen transitions, not polled per frame.
	 */
	if (m_pHost != 0)
	{
		m_pHost->SetTextInputActive (Screen == ScreenMain
					  || Screen == ScreenBrowse
					  || Screen == ScreenFileManager
					  || Screen == ScreenKeyBindings
					  || Screen == ScreenMonitor);
	}

	if (m_Screen == ScreenKeyBindings && Screen != ScreenKeyBindings)
	{
		m_bKeyEditorPrompt = FALSE;
		m_nKeyEditorRepeat = KeyEditorRepeatNone;
	}

	m_Screen = Screen;
	m_nRepeatKey = ATARI_KEY_NONE;

	if (Screen == ScreenFileManager)
	{
		m_FileManager.Open ();
	}
	if (Screen == ScreenMonitor && m_pMonitor != 0)
	{
		m_pMonitor->Open ();
	}
}

void CAtariMenu::PushCurrentScreen (void)
{
	if (m_nNavDepth >= MenuNavMax)
	{
		return;
	}

	TMenuNavEntry &Entry = m_NavStack[m_nNavDepth++];
	Entry.Screen = m_Screen;
	Entry.nSelected = m_nSelected;
	Entry.bBackSelected = m_bBackSelected;
}

void CAtariMenu::OpenScreen (TMenuScreen Screen)
{
	PushCurrentScreen ();
	SwitchScreen (Screen);

	m_nSelected = 0;
	m_bBackSelected = HasBackItem ();
	m_nBrowseTop = 0;
	m_nBrowserSelected = 0;
}

boolean CAtariMenu::ReturnToParent (void)
{
	if (m_nNavDepth == 0)
	{
		return FALSE;
	}

	TMenuNavEntry Entry = m_NavStack[--m_nNavDepth];
	SwitchScreen (Entry.Screen);

	m_nSelected = Entry.nSelected;
	m_bBackSelected = Entry.bBackSelected;
	m_nBrowseTop = 0;
	m_nBrowserSelected = 0;
	return TRUE;
}

boolean CAtariMenu::ReturnToParentOrOpen (TMenuScreen Fallback)
{
	if (ReturnToParent ())
	{
		return TRUE;
	}

	OpenScreen (Fallback);
	return FALSE;
}

/* ---------------------------------------------------------------------------
 * Item descriptions
 * ------------------------------------------------------------------------- */

unsigned CAtariMenu::GetItemCount (void) const
{
	unsigned nCount;

	switch (m_Screen)
	{
	case ScreenMain:
		nCount = MainItemCount;
		break;
	case ScreenDisks:
		nCount = DiskItemCount;
		break;
	case ScreenCartridge:
		nCount = CartridgeItemCount;
		break;
	case ScreenCassette:
		nCount = CassetteItemCount;
		break;
	case ScreenJoysticks:
		nCount = JoystickItemCount;
		break;
	case ScreenMachine:
		nCount = MachineItemCount;
		break;
	case ScreenVideo:
		nCount = VideoItemCount;
		break;
	case ScreenSound:
		nCount = SoundItemCount;
		break;
	case ScreenSnapshots:
		nCount = SnapshotItemCount;
		break;
	case ScreenOther:
		nCount = OtherItemCount;
		break;
	default:
		nCount = 0;
		break;
	}

	return nCount + (HasBackItem () ? 1 : 0);
}

boolean CAtariMenu::HasBackItem (void) const
{
	return m_Screen != ScreenMain && m_Screen != ScreenBrowse
	    && m_Screen != ScreenRuntimeLog
	    && m_Screen != ScreenFileManager
	    && m_Screen != ScreenKeyBindings
	    && m_Screen != ScreenMonitor;
}

boolean CAtariMenu::IsItemSelected (unsigned nIndex) const
{
	if (HasBackItem ())
	{
		if (nIndex == 0)
		{
			return m_bBackSelected;
		}

		nIndex--;
	}

	return !m_bBackSelected && nIndex == m_nSelected;
}

boolean CAtariMenu::SamePath (const char *pA, const char *pB)
{
	if (pA == 0 || pB == 0)
	{
		return FALSE;
	}

	for (unsigned i = 0; ; i++)
	{
		char a = pA[i];
		char b = pB[i];

		if (a >= 'a' && a <= 'z')
		{
			a = (char) (a - 'a' + 'A');
		}
		if (b >= 'a' && b <= 'z')
		{
			b = (char) (b - 'a' + 'A');
		}

		if (a != b)
		{
			return FALSE;
		}
		if (a == '\0')
		{
			return TRUE;
		}
	}
}

boolean CAtariMenu::IsWithinUserBase (const char *pPath) const
{
	if (m_pStorage == 0 || pPath == 0)
	{
		return FALSE;
	}

	const char *pBase = m_pStorage->GetUserBase ();
	unsigned nBase = strlen (pBase);

	if (strlen (pPath) < nBase)
	{
		return FALSE;
	}

	char Prefix[SETTINGS_PATH_MAX];
	CopyText (Prefix, pPath, nBase + 1);

	if (!SamePath (Prefix, pBase))
	{
		return FALSE;
	}

	// The base itself, or something below it -- not a sibling whose name merely
	// begins with the same characters, such as "SD:/USERDATA2".
	return pPath[nBase] == '\0' || pPath[nBase] == '/';
}

const char *CAtariMenu::GetItemLabel (unsigned nIndex) const
{
	if (HasBackItem ())
	{
		if (nIndex == 0)
		{
			return "..";
		}

		nIndex--;
	}

	switch (m_Screen)
	{
	case ScreenMain:
		switch (nIndex)
		{
		case 0: return "Disk drives";
		case 1: return "Cartridges";
		case 2: return "Cassettes";
		case 3: return "Joysticks";
		case 4: return "Machine and memory";
		case 5: return "Screen";
		case 6: return "Sound";
		case 7: return "Save states";
		case 8: return "Other options";
		case 9: return "Cold reset";
		case 10: return "Warm reset";
		case 11: return "Power cycle";
		case 12: return "Restart Pi";
		case 13: return "Close menu";
		}
		break;

	case ScreenDisks:
		{
			if (nIndex == DiskItemCount - 1)
			{
				return "Load executable";
			}

			// The rows are interleaved: an insert row and an eject row for
			// each drive, so ejecting never means loading another image
			// first to get a row to press Delete on.
			static const char *Names[SETTINGS_MAX_DRIVES] =
				{ "Drive 1", "Drive 2", "Drive 3", "Drive 4" };
			static const char *EjectNames[SETTINGS_MAX_DRIVES] =
				{ "Eject drive 1", "Eject drive 2",
				  "Eject drive 3", "Eject drive 4" };

			unsigned nDrive = nIndex / 2;
			if (nDrive >= SETTINGS_MAX_DRIVES)
			{
				break;
			}

			return (nIndex % 2) == 0 ? Names[nDrive] : EjectNames[nDrive];
		}
		break;

	case ScreenCartridge:
		if (nIndex == 0)
		{
			return "Cartridge";
		}
		return "Eject cartridge";

	case ScreenCassette:
		switch (nIndex)
		{
		case 0: return "Cassette";
		case 1: return "Rewind cassette";
		case 2: return "Eject cassette";
		}
		break;

	case ScreenJoysticks:
		switch (nIndex)
		{
		case 0: return "Interface";
		case 1: return "Swap ports";
		}
		break;

	case ScreenMachine:
		switch (nIndex)
		{
		case 0: return "Machine";
		case 1: return "Memory";
		case 2: return "Monitor";
		case 3: return "Restore defaults";
		}
		break;

	case ScreenVideo:
		switch (nIndex)
		{
		case 0: return "Video standard";
		case 1: return "Artifacting";
		case 2: return "Resolution";
		case 3: return "Cropping";
		case 4: return "Aspect ratio";
		case 5: return "Scanlines";
		case 6: return "Scanline factor";
		}
		break;

	case ScreenSound:
		switch (nIndex)
		{
		case 0: return "Enabled";
		case 1: return "Volume";
		case 2: return "Stereo (two POKEYs)";
		case 3: return "Output";
		}
		break;

	case ScreenSnapshots:
		switch (nIndex)
		{
		case 0: return "Save snapshot";
		case 1: return "Save as new snapshot";
		case 2: return "Load snapshot";
		case 3: return "Erase snapshot";
		}
		break;

	case ScreenOther:
		switch (nIndex)
		{
		case 0: return "Static OSD";
		case 1: return "OSD theme";
		case 2: return "Continue on BRK";
		case 3: return "NumPad as cursor";
		case 4: return "Keyboard";
		case 5: return "Edit USB key bindings";
		case 6: return "User directory";
		case 7: return "CPU crash";
		case 8: return "Pause on OSD";
		case 9: return "View runtime log";
		case 10: return "File manager";
		case 11: return "Check for updates";
		}
		break;

	default:
		break;
	}

	return "";
}

const char *CAtariMenu::MachineName (int nMachine)
{
	switch (nMachine)
	{
	case ATARI_MACHINE_XL:   return "Atari XL";
	case ATARI_MACHINE_XE:   return "Atari XE";
	default:                 return "?";
	}
}

const char *CAtariMenu::RamName (int nRamKB)
{
	switch (nRamKB)
	{
	case ATARI_RAM_KB_64:   return "64 kB";
	case ATARI_RAM_KB_128:  return "128 kB";
	case ATARI_RAM_KB_192:  return "192 kB";
	case ATARI_RAM_KB_320:  return "320 kB (RAMBO XL)";
	case ATARI_RAM_KB_320C: return "320 kB (Compy Shop)";
	case ATARI_RAM_KB_576:  return "576 kB";
	case ATARI_RAM_KB_1088: return "1088 kB (1 MB)";
	default:                return "?";
	}
}

const char *CAtariMenu::VideoName (int nStandard)
{
	return nStandard == ATARI_VIDEO_PAL ? "PAL" : "NTSC";
}

const char *CAtariMenu::ArtifactName (int nArtifact)
{
	switch (nArtifact)
	{
	case ATARI_ARTIFACT_NONE:       return "Off";
	case ATARI_ARTIFACT_NTSC_OLD:   return "NTSC artifacting (old)";
	case ATARI_ARTIFACT_NTSC_NEW:   return "NTSC artifacting (new)";
	case ATARI_ARTIFACT_PAL_SIMPLE: return "PAL blending (simple)";
	case ATARI_ARTIFACT_PAL_BLEND:  return "PAL blending (accurate)";
	default:                        return "?";
	}
}

const char *CAtariMenu::KeyboardName (int nMode)
{
	switch (nMode)
	{
	case AtariKeyboardModeUSB:  return "USB keyboard";
	case AtariKeyboardModePico: return "ATARI keyboard";
	default:                    return "?";
	}
}

const char *CAtariMenu::JoystickInterfaceName (int nInterface)
{
	switch (nInterface)
	{
	case AtariJoystickInterfaceUSB:  return "USB gamepads";
	case AtariJoystickInterfaceGPIO: return "9-pin GPIO ports";
	case AtariJoystickInterfaceKeyboard: return "keyboard keys";
	default:                         return "?";
	}
}

/*
 * Whether this scale fits the framebuffer that was actually created.
 *
 * Asked of the video layer rather than of the RESOLUTION setting, because a
 * display that refuses 1080p falls back to 720p, and 4x would not fit there.
 */
boolean CAtariMenu::FitsAspect (int nAspect) const
{
	if (m_pVideo == 0 || nAspect < 2)
	{
		return TRUE;		/* the 4:3 fit always fits */
	}

	return    m_pVideo->GetWidth ()  >= (unsigned) (336 * nAspect)
	       && m_pVideo->GetHeight () >= (unsigned) (240 * nAspect);
}
const char *CAtariMenu::ScanlineFactorName (int nPercent)
{
	switch (nPercent)
	{
	case 85: return "85%";
	case 95: return "95%";
	default: return "90%";
	}
}

const char *CAtariMenu::AspectName (int nAspect)
{
	switch (nAspect)
	{
	case AtariAspect2x: return "2x";
	case AtariAspect3x: return "3x";
	case AtariAspect4x: return "4x";
	default:            return "4:3";
	}
}

const char *CAtariMenu::CroppingName (int nCropping)
{
	switch (nCropping)
	{
	case AtariCropping8:  return "8 lines";
	case AtariCropping16: return "16 lines";
	case AtariCropping20: return "20 lines";
	case AtariCropping24: return "24 lines";
	default:              return "Off";
	}
}

/*
 * The native mode shows the picture's actual aspect, which Cropping widens
 * while preserving the source pixels' proportions.  Integer scales keep their
 * names and ignore Cropping.
 */
const char *CAtariMenu::PictureAspectName (int nAspect, int nCropping)
{
	if (nAspect != AtariAspect43)
	{
		return AspectName (nAspect);
	}

	switch (nCropping)
	{
	case AtariCropping8:  return "10:7";
	case AtariCropping16: return "20:13";
	case AtariCropping20: return "8:5";
	case AtariCropping24: return "5:3";
	default:              return "4:3";
	}
}

const char *CAtariMenu::ResolutionName (int nResolution)
{
	switch (nResolution)
	{
	case AtariResolution720p:    return "1280x720";
	case AtariResolution1080p:   return "1920x1080";
	case AtariResolution1024x768:return "1024x768";
	case AtariResolution480p:    return "720x480";
	case AtariResolution576p:    return "720x576";
	default:                     return "?";
	}
}

/* The last path component, for showing a file name instead of a full path. */
const char *CAtariMenu::BaseName (const char *pPath)
{
	const char *pSlash;

	if (pPath == 0 || pPath[0] == '\0')
	{
		return "(none)";
	}

	pSlash = strrchr (pPath, '/');
	return pSlash != 0 ? pSlash + 1 : pPath;
}

const char *CAtariMenu::GetItemValue (unsigned nIndex) const
{
	static char Text[MENU_TEXT_MAX];
	const TAtariSettings &S = *m_pSettings;

	if (HasBackItem ())
	{
		if (nIndex == 0)
		{
			return "";
		}

		nIndex--;
	}

	switch (m_Screen)
	{
	case ScreenMain:
		switch (nIndex)
		{
		case 0:
			{
				unsigned nMounted = 0;
				for (int i = 0; i < SETTINGS_MAX_DRIVES; i++)
				{
					if (S.DiskPath[i][0] != '\0')
					{
						nMounted++;
					}
				}
				snprintf (Text, sizeof Text, "%u of %d loaded",
					  nMounted, SETTINGS_MAX_DRIVES);
				return Text;
			}
		case 1:
			return BaseName (S.CartridgePath);
		case 2:
			return BaseName (S.CassettePath);
		case 3:
			snprintf (Text, sizeof Text, "%s%s",
				  JoystickInterfaceName (S.nJoystickInterface),
				  S.bSwapJoystickPorts ? ", swapped" : "");
			return Text;
		case 4:
			snprintf (Text, sizeof Text, "%s, %s",
				  MachineName (S.nMachine), RamName (S.nRamKB));
			return Text;
		case 5:
			snprintf (Text, sizeof Text, "%s, %s, %s",
				  VideoName (S.nVideoStandard),
				  ResolutionName (S.nResolution),
				  PictureAspectName (S.nAspect, S.nCropping));
			return Text;
		case 6:
			if (!S.bSoundEnabled)
			{
				return "Off";
			}
			snprintf (Text, sizeof Text, "%d%%%s", S.nSoundVolume,
				  S.bSoundStereo ? ", stereo" : "");
			return Text;
		case 7:
			return "Save / load / erase";
		case 8:
			return "";
		case 10:
			{
				char Shortcut[32];
				if (   m_pHost != 0
				    && m_pHost->GetResetShortcut (Shortcut,
								  sizeof Shortcut))
				{
					snprintf (Text, sizeof Text, "<%s>", Shortcut);
					return Text;
				}

				return m_pHost != 0 ? "<unbound>" : "<F10>";
			}
		case 11:
			{
				char Shortcut[32];
				if (   m_pHost != 0
				    && m_pHost->GetPowerCycleShortcut (Shortcut,
								       sizeof Shortcut))
				{
					snprintf (Text, sizeof Text, "<%s>", Shortcut);
					return Text;
				}

				return m_pHost != 0 ? "<unbound>" : "<Shift+F10>";
			}
		case 13:
			if (m_pHost != 0)
			{
				return m_pHost->GetCloseMenuHint ();
			}

			return "<F12> / <Esc>";
		}
		break;

	case ScreenDisks:
		{
			if (nIndex == DiskItemCount - 1)
			{
				return "XEX";
			}

			unsigned nDrive = nIndex / 2;
			if (nDrive >= SETTINGS_MAX_DRIVES)
			{
				break;
			}

			// Only the insert row shows what is mounted; the eject row acts
			// on the same drive, so repeating the name would be noise.
			if ((nIndex % 2) != 0)
			{
				return "";
			}

			if (S.DiskPath[nDrive][0] == '\0')
			{
				return "(empty)";
			}
			snprintf (Text, sizeof Text, "%s%s",
				  BaseName (S.DiskPath[nDrive]),
				  S.DiskReadOnly[nDrive] ? "  [ro]" : "");
			return Text;
		}
		break;

	case ScreenCartridge:
		if (nIndex == 0)
		{
			return BaseName (S.CartridgePath);
		}
		return "";

	case ScreenCassette:
		// Shown like the disks: the name, and the protection state, because
		// Left/Right changes it and the row is the only place that says so.
		if (nIndex != 0)
		{
			return "";
		}
		if (S.CassettePath[0] == '\0')
		{
			return "(empty)";
		}
		snprintf (Text, sizeof Text, "%s%s",
			  BaseName (S.CassettePath),
			  S.bCassetteReadOnly ? "  [ro]" : "");
		return Text;

	case ScreenJoysticks:
		switch (nIndex)
		{
		case 0: return JoystickInterfaceName (S.nJoystickInterface);
		case 1: return S.bSwapJoystickPorts ? "On" : "Off";
		}
		break;

	case ScreenMachine:
		switch (nIndex)
		{
		case 0: return MachineName (S.nMachine);
		case 1: return RamName (S.nRamKB);
		case 2: return "press to open";
		case 3: return "press to reset";
		}
		break;

	case ScreenVideo:
		switch (nIndex)
		{
		case 0: return VideoName (S.nVideoStandard);
		case 1: return ArtifactName (S.nArtifact);
		case 2: return ResolutionName (S.nResolution);
		case 3: return CroppingName (S.nCropping);
		case 4: return PictureAspectName (S.nAspect, S.nCropping);
		case 5: return S.bScanlines ? "on" : "off";
		case 6: return ScanlineFactorName (S.nScanlineFactor);
		}
		break;

	case ScreenSound:
		switch (nIndex)
		{
		case 0: return S.bSoundEnabled ? "On" : "Off";
		case 1:
			snprintf (Text, sizeof Text, "%d%%", S.nSoundVolume);
			return Text;
		case 2: return S.bSoundStereo ? "On" : "Off";
		case 3:
			return S.nAudioOutput == AtariAudioOutputJack ? "Audio jack"
			     : S.nAudioOutput == AtariAudioOutputBoth
				? "HDMI + audio jack" : "HDMI";
		}
		break;

	case ScreenSnapshots:
		/*
		 * The snapshot screens carry no value column: every entry either acts
		 * immediately or opens the browser, so there is nothing to show.
		 */
		return "";

	case ScreenOther:
		switch (nIndex)
		{
		case 0: return S.bStaticOSD ? "On" : "Off";
		case 1:
			switch (S.nOsdTheme)
			{
			case AtariOsdThemeRed:		return "Red";
			case AtariOsdThemeGreen:	return "Green";
			case AtariOsdThemeBlack:	return "Black";
			case AtariOsdThemeOrange:	return "Orange";
			case AtariOsdThemePurple:	return "Purple";
			case AtariOsdThemeTeal:		return "Teal";
			case AtariOsdThemeMagenta:	return "Magenta";
			case AtariOsdThemeLagoon:	return "Lagoon";
			case AtariOsdThemeSunset:	return "Sunset";
			case AtariOsdThemeMeadow:	return "Meadow";
			case AtariOsdThemeLilac:		return "Lilac";
			case AtariOsdThemeCranberry:	return "Cranberry";
			case AtariOsdThemeCocoa:	return "Cocoa";
			case AtariOsdThemeOcean:	return "Ocean";
			case AtariOsdThemeOlive:	return "Olive";
			case AtariOsdThemeRandom:	return "Random";
			case AtariOsdThemeBlue:
			default:			return "Blue";
			}
		case 2: return S.bContinueOnBrk ? "On" : "Off";
		case 3: return S.bNumpadAsCursor ? "On" : "Off";
		case 4: return KeyboardName (S.nKeyboardMode);
		case 5: return "";
		case 6:
			return (m_pStorage != 0
				&& m_pStorage->OnSystemVolume (S.UserDirectory))
				? "SD:" : "USB:";
		case 7:
			switch (S.nCrashAction)
			{
			case AtariCrashActionRestart:
				return "Restart";
			case AtariCrashActionRedHalt:
				return "Red halt";
			case AtariCrashActionMonitor:
				return "Monitor";
			case AtariCrashActionColoursRestart:
			default:
				return "Colours+Restart";
			}
		case 8: return S.bPauseOnOSD ? "On" : "Off";
		case 9:
		case 10:
		case 11:
			return "";
		}
		break;

	default:
		break;
	}

	return "";
}

/* ---------------------------------------------------------------------------
 * Navigation
 * ------------------------------------------------------------------------- */

void CAtariMenu::CancelUpdate (void)
{
	if (m_Updater.HasFiles () || m_nUpdateFrames != 0)
	{
		m_Updater.Clear ();
		m_nUpdateFrames = 0;
		m_Message[0] = '\0';
		m_nMessageFrames = 0;
	}
}

void CAtariMenu::MoveSelection (int nDelta)
{
	CancelUpdate ();
	unsigned nCount = GetItemCount ();

	if (nCount == 0)
	{
		return;
	}

#if RASPPI == 5
	m_bSelectionMoved = TRUE;
#endif

	if (HasBackItem ())
	{
		/*
		 * The synthetic row is above native item 0.  Moving up from the first
		 * real item selects it, moving down from the last real item wraps to
		 * it, and moving off it enters the first or last real item.
		 */
		if (m_bBackSelected)
		{
			m_bBackSelected = FALSE;
			m_nSelected = nDelta > 0 ? 0 : nCount - 2;
			return;
		}

		int nSelected = (int) m_nSelected + nDelta;
		if (nSelected < 0 || nSelected >= (int) nCount - 1)
		{
			m_bBackSelected = TRUE;
			m_nSelected = 0;
			return;
		}

		m_nSelected = (unsigned) nSelected;
		return;
	}

	int nSelected = (int) m_nSelected + nDelta;

	// Wrap, so the user never gets stuck at an end of the list.
	while (nSelected < 0)
	{
		nSelected += (int) nCount;
	}
	while (nSelected >= (int) nCount)
	{
		nSelected -= (int) nCount;
	}

	m_nSelected = (unsigned) nSelected;
}

/*
 * Left and right change the value of the selected item, where the item has a
 * value that can be stepped.  Actions ignore this.
 */
/*
 * Steps the selected row.
 *
 * NDELTA is -1 for Left and +1 for Right, and every row that offers more than
 * two values has to step by it: Right goes to the next value, Left to the
 * previous one.  A switch of fixed cases can only ever go one way, which is the
 * fault that made Left advance instead of retreat on the aspect ratio and the
 * joystick interface -- so those rows walk an array and step the index, and any
 * row added later should do the same.
 *
 * Two-valued rows -- video standard, resolution, sound on and off, stereo,
 * write protection, port swap -- are toggles, where next and previous are the
 * same value and the direction has no meaning.
 */
void CAtariMenu::AdjustSetting (int nDelta)
{
	if (m_bBackSelected)
	{
		return;
	}

	TAtariSettings &S = *m_pSettings;
	boolean bChanged = TRUE;

	switch (m_Screen)
	{
	case ScreenMachine:
		if (m_nSelected == 0)
		{
			int nValue = S.nMachine + nDelta;
			if (nValue < ATARI_MACHINE_XL) nValue = ATARI_MACHINE_XE;
			if (nValue > ATARI_MACHINE_XE) nValue = ATARI_MACHINE_XL;
			S.nMachine = nValue;
		}
		else if (m_nSelected == 1)
		{
			// Only the sizes the emulation core actually implements.  There
			// is deliberately no 256 kB: the core has no such configuration.
			static const int Sizes[] =
				{ ATARI_RAM_KB_64, ATARI_RAM_KB_128, ATARI_RAM_KB_192,
				  ATARI_RAM_KB_320, ATARI_RAM_KB_320C,
				  ATARI_RAM_KB_576, ATARI_RAM_KB_1088 };
			const int nCount = (int) (sizeof Sizes / sizeof Sizes[0]);

			int nIndex = 0;
			for (int i = 0; i < nCount; i++)
			{
				if (Sizes[i] == S.nRamKB)
				{
					nIndex = i;
					break;
				}
			}
			nIndex = (nIndex + nDelta + nCount) % nCount;
			S.nRamKB = Sizes[nIndex];
		}
		else
		{
			// "Restore defaults" is an action, not a value to step.
			bChanged = FALSE;
		}
		break;

	case ScreenVideo:
		if (m_nSelected == 0)
		{
			S.nVideoStandard = S.nVideoStandard == ATARI_VIDEO_PAL
					 ? ATARI_VIDEO_NTSC : ATARI_VIDEO_PAL;
		}
		else if (m_nSelected == 1)
		{
			int nValue = S.nArtifact + nDelta;
			if (nValue < ATARI_ARTIFACT_NONE) nValue = ATARI_ARTIFACT_PAL_BLEND;
			if (nValue > ATARI_ARTIFACT_PAL_BLEND) nValue = ATARI_ARTIFACT_NONE;
			S.nArtifact = nValue;
		}
		else if (m_nSelected == 2)
		{
#if RASPPI == 5
			/*
			 * Circle's Pi 5 firmware framebuffer cannot change the HDMI
			 * scanout mode.  Keep the value at 1080p so a 720p or 1024x768
			 * buffer is never placed in the top-left of the native display.
			 */
			S.nResolution = AtariResolution1080p;
			snprintf (m_Message, sizeof m_Message,
				  "1920x1080: fixed on Pi 5");
			m_nMessageFrames = MESSAGE_FRAMES;
#else
			/*
			 * The output mode is chosen when the framebuffer is created, which
			 * is before the emulator is built -- changing it means tearing the
			 * framebuffer down and building another, with the display
			 * renegotiating its mode underneath a running machine.  So the
			 * setting is written here and applied by the next start, and the
			 * menu says as much instead of leaving the row looking as if it
			 * had taken effect.
			 */
			/*
			 * Menu order only.  The persisted numeric RESOLUTION values
			 * keep their historical order.
			 */
			static const int Resolutions[] =
			{
				AtariResolution1080p,
				AtariResolution720p,
				AtariResolution1024x768,
				AtariResolution576p,
				AtariResolution480p
			};
			const int nResolutionCount =
				(int) (sizeof Resolutions / sizeof Resolutions[0]);

			int nIndex = 0;
			for (int i = 0; i < nResolutionCount; i++)
			{
				if (Resolutions[i] == S.nResolution)
				{
					nIndex = i;
					break;
				}
			}

			nIndex = (nIndex + nDelta + nResolutionCount)
				 % nResolutionCount;
			S.nResolution = Resolutions[nIndex];

			snprintf (m_Message, sizeof m_Message,
				  "%s: switch the Pi off and on",
				  ResolutionName (S.nResolution));
			m_nMessageFrames = MESSAGE_FRAMES;
#endif
		}
		else if (m_nSelected == 3)
		{
			/*
			 * Cropping is live.  It removes source rows from both edges and
			 * keeps the source pixels' proportions, so the native picture
			 * becomes wider instead of taller.
			 */
			static const int Crops[] =
			{
				AtariCroppingOff,
				AtariCropping8,
				AtariCropping16,
				AtariCropping20,
				AtariCropping24
			};
			const int nCropCount =
				(int) (sizeof Crops / sizeof Crops[0]);

			int nIndex = 0;
			for (int i = 0; i < nCropCount; i++)
			{
				if (Crops[i] == S.nCropping)
				{
					nIndex = i;
					break;
				}
			}

			nIndex = (nIndex + nDelta + nCropCount) % nCropCount;
			S.nCropping = Crops[nIndex];

			if (m_pVideo != 0)
			{
				m_pVideo->SetCropping (S.nCropping);
				Layout ();
			}
		}
		else if (m_nSelected == 4)
		{
			/*
			 * The aspect ratio is live: the same framebuffer, drawn in a
			 * different rectangle, so the geometry is recomputed once and the
			 * next frame uses it.  The panel is re-laid out because an integer
			 * mode makes the picture narrower than the panel is.
			 */
			/*
			 * Walked as a list rather than switched, so that Right goes forward
			 * and Left goes back; a switch of cases can only ever go one way.
			 *
			 * 4x is 1344x960, so it exists only on a display that can hold it --
			 * in practice 1080p.  It is left OUT of the list rather than offered
			 * and reduced, because a row that reads 4x while the picture is 3x is
			 * worse than a row that does not offer it.
			 */
			static const int Aspects[] =
				{ AtariAspect43, AtariAspect2x, AtariAspect3x, AtariAspect4x };
			const int nAspectCount = FitsAspect (AtariAspect4x) ? 4 : 3;

			int nIndex = 0;
			for (int i = 0; i < nAspectCount; i++)
			{
				if (Aspects[i] == S.nAspect)
				{
					nIndex = i;
					break;
				}
			}
			if (nIndex >= nAspectCount)
			{
				nIndex = 0;
			}

			nIndex = (nIndex + nDelta + nAspectCount) % nAspectCount;
			S.nAspect = Aspects[nIndex];

			if (m_pVideo != 0)
			{
				/*
				 * No re-layout: the picture is centred in the framebuffer in
				 * every mode, so the panel's position does not depend on the
				 * aspect.  Moving the panel about when nothing moved would be
				 * visible for no reason.
				 */
				m_pVideo->SetAspect (S.nAspect);

				/*
				 * A factor the framebuffer cannot hold is reduced, and the row
				 * would then show a mode that is not the one in use -- so say
				 * which one it is.
				 */
				if (m_pVideo->GetPixelScale () != (unsigned) S.nAspect)
				{
					snprintf (m_Message, sizeof m_Message,
						  "%s does not fit; using %ux",
						  AspectName (S.nAspect),
						  m_pVideo->GetPixelScale ());
					m_nMessageFrames = MESSAGE_FRAMES;
				}
			}
		}
		else if (m_nSelected == 5)
		{
			/* Live, like the aspect ratio: it changes the next frame only. */
			S.bScanlines = S.bScanlines ? FALSE : TRUE;

			if (m_pVideo != 0)
			{
				m_pVideo->SetScanlines (S.bScanlines);
			}
		}
		else
		{
			/*
			 * Three fixed factors, all the same cost: the choice is the look.
			 * Walked as a list so Right goes forward and Left goes back, as on
			 * every other row with more than two values.
			 */
			static const int Factors[] = { 85, 90, 95 };
			const int nFactorCount =
				(int) (sizeof Factors / sizeof Factors[0]);

			int nIndex = 0;
			for (int i = 0; i < nFactorCount; i++)
			{
				if (Factors[i] == S.nScanlineFactor)
				{
					nIndex = i;
					break;
				}
			}

			nIndex = (nIndex + nDelta + nFactorCount) % nFactorCount;
			S.nScanlineFactor = Factors[nIndex];

			if (m_pVideo != 0)
			{
				m_pVideo->SetScanlineFactor (S.nScanlineFactor);
			}
		}
		break;

	case ScreenSound:
		if (m_nSelected == 0)
		{
			S.bSoundEnabled = S.bSoundEnabled ? FALSE : TRUE;
		}
		else if (m_nSelected == 1)
		{
			int nValue = S.nSoundVolume + nDelta * 5;
			if (nValue < 0) nValue = 0;
			if (nValue > 100) nValue = 100;
			S.nSoundVolume = nValue;
		}
		else if (m_nSelected == 2)
		{
			S.bSoundStereo = S.bSoundStereo ? FALSE : TRUE;
		}
		else
		{
			int nOutput = (S.nAudioOutput + nDelta + 3) % 3;
			S.nAudioOutput = nOutput;

			snprintf (m_Message, sizeof m_Message,
				  "%s: switch the Pi off and on",
				  nOutput == AtariAudioOutputJack ? "Audio jack"
				  : nOutput == AtariAudioOutputBoth
					? "HDMI + audio jack" : "HDMI");
			m_nMessageFrames = MESSAGE_FRAMES;
		}
		break;

	case ScreenDisks:
		{
			/*
			 * Left/Right toggles the read-only flag of the drive the
			 * selection is on.  Only the insert rows carry that flag; the
			 * eject rows are actions, and there is nothing to step.
			 */
			if ((m_nSelected % 2) != 0)
			{
				bChanged = FALSE;
				break;
			}

			unsigned nDrive = m_nSelected / 2;
			if (nDrive >= SETTINGS_MAX_DRIVES
			    || S.DiskPath[nDrive][0] == '\0')
			{
				bChanged = FALSE;
				break;
			}
			S.DiskReadOnly[nDrive] = S.DiskReadOnly[nDrive] ? FALSE : TRUE;

			/*
			 * Apply it now.  Read-only is decided when the image file is
			 * opened, so an open drive can never be changed: it has to be
			 * re-opened for the new mode to reach the machine.  Without this
			 * the row said one thing and the drive did another, until the disk
			 * happened to be inserted again.
			 */
			if (   m_pHost == 0
			    || !m_pHost->MountDisk (nDrive + 1, S.DiskPath[nDrive],
						    S.DiskReadOnly[nDrive]))
			{
				snprintf (m_Message, sizeof m_Message, "Could not re-open: %s",
					  m_pHost != 0 ? m_pHost->GetLastError ()
						       : "the emulator is not available");
				m_nMessageFrames = MESSAGE_FRAMES;

				// The drive did not change, so neither should the row.
				S.DiskReadOnly[nDrive] = S.DiskReadOnly[nDrive] ? FALSE : TRUE;
				bChanged = FALSE;
			}
			else
			{
				/*
				 * The core has the last word: ATX/VAPI images and
				 * write-protected files stay read-only whatever was
				 * requested.  Show that result instead of a row that
				 * claims a mode the drive does not have.
				 */
				const boolean bActualReadOnly =
					m_pHost->DiskIsReadOnly (nDrive + 1);

				if (bActualReadOnly != S.DiskReadOnly[nDrive])
				{
					S.DiskReadOnly[nDrive] = bActualReadOnly;
					snprintf (m_Message, sizeof m_Message,
						  bActualReadOnly
						  ? "This disk is read-only"
						  : "This disk is writable");
					m_nMessageFrames = MESSAGE_FRAMES;
				}
			}
		}
		break;

	case ScreenCartridge:
		/*
		 * A cartridge has no flag -- it is ROM -- so the row reports that
		 * rather than silently doing nothing.
		 */
		bChanged = FALSE;
		if (m_nSelected == 0)
		{
			snprintf (m_Message, sizeof m_Message,
				  "A cartridge is read-only by nature");
			m_nMessageFrames = MESSAGE_FRAMES;
		}
		break;

	case ScreenCassette:
		// Write protection is a flag of the cassette, so it toggles on the
		// insert row; the eject row is an action.
		if (m_nSelected == 0)
		{
			S.bCassetteReadOnly = S.bCassetteReadOnly ? FALSE : TRUE;

			/*
			 * Re-mounting would rewind the tape, so the port changes the
			 * protection in place; the tape keeps its position.
			 */
			if (   m_pHost == 0
			    || !m_pHost->SetCassetteWriteProtect (S.bCassetteReadOnly))
			{
				snprintf (m_Message, sizeof m_Message, "Could not apply: %s",
					  m_pHost != 0 ? m_pHost->GetLastError ()
						       : "the emulator is not available");
				m_nMessageFrames = MESSAGE_FRAMES;

				S.bCassetteReadOnly = S.bCassetteReadOnly ? FALSE : TRUE;
				bChanged = FALSE;
			}
		}
		else
		{
			bChanged = FALSE;
		}
		break;

	case ScreenJoysticks:
		if (m_nSelected == 0)
		{
			/*
			 * The interface is fixed when the controllers are created, which is
			 * before the emulator runs: the USB drivers are cached in the factory
			 * and the GPIO ports claim header pins.  So the choice is stored and
			 * the next start applies it, and the menu says so rather than leaving
			 * the row looking as if it had taken effect.
			 */
			static const int Interfaces[] =
			{
				AtariJoystickInterfaceUSB,
				AtariJoystickInterfaceGPIO,
				AtariJoystickInterfaceKeyboard
			};
			const int nInterfaceCount =
				(int) (sizeof Interfaces / sizeof Interfaces[0]);

			int nIndex = 0;
			for (int i = 0; i < nInterfaceCount; i++)
			{
				if (Interfaces[i] == S.nJoystickInterface)
				{
					nIndex = i;
					break;
				}
			}

			nIndex = (nIndex + nDelta + nInterfaceCount) % nInterfaceCount;
			S.nJoystickInterface = Interfaces[nIndex];

			snprintf (m_Message, sizeof m_Message,
				  "%s: switch the Pi off and on",
				  JoystickInterfaceName (S.nJoystickInterface));
			m_nMessageFrames = MESSAGE_FRAMES;
		}
		else
		{
			/*
			 * Swapping is applied at once: it is only a question of which
			 * controller the platform layer finds in which port, so the two are
			 * re-bound rather than recreated.
			 */
			S.bSwapJoystickPorts = S.bSwapJoystickPorts ? FALSE : TRUE;

			if (m_pHost != 0)
			{
				m_pHost->SwapJoystickPorts ();
			}

			snprintf (m_Message, sizeof m_Message, "Ports %s",
				  S.bSwapJoystickPorts ? "swapped" : "back to normal");
			m_nMessageFrames = MESSAGE_FRAMES;
		}
		break;

	case ScreenOther:
		switch (m_nSelected)
		{
		case 0:
			S.bStaticOSD = S.bStaticOSD ? FALSE : TRUE;
			break;

		case 1:
			{
				static const int Themes[] =
				{
					AtariOsdThemeBlue,
					AtariOsdThemeRed,
					AtariOsdThemeGreen,
					AtariOsdThemeBlack,
					AtariOsdThemeOrange,
					AtariOsdThemePurple,
					AtariOsdThemeTeal,
					AtariOsdThemeMagenta,
					AtariOsdThemeLagoon,
					AtariOsdThemeSunset,
					AtariOsdThemeMeadow,
					AtariOsdThemeLilac,
					AtariOsdThemeCranberry,
					AtariOsdThemeCocoa,
					AtariOsdThemeOcean,
					AtariOsdThemeOlive,
					AtariOsdThemeRandom
				};
				const int nCount = (int) (sizeof Themes / sizeof Themes[0]);

				int nIndex = 0;
				for (int i = 0; i < nCount; i++)
				{
					if (Themes[i] == S.nOsdTheme)
					{
						nIndex = i;
						break;
					}
				}

				nIndex = (nIndex + nDelta + nCount) % nCount;
				S.nOsdTheme = Themes[nIndex];
				SelectOsdTheme (S.nOsdTheme);
			}
			break;

		case 2:
			S.bContinueOnBrk = S.bContinueOnBrk ? FALSE : TRUE;
			break;

		case 3:
			S.bNumpadAsCursor = S.bNumpadAsCursor ? FALSE : TRUE;
			break;

		case 4:
			S.nKeyboardMode = S.nKeyboardMode == AtariKeyboardModeUSB
					? AtariKeyboardModePico : AtariKeyboardModeUSB;
			snprintf (m_Message, sizeof m_Message,
				  "%s: switch the Pi off and on",
				  KeyboardName (S.nKeyboardMode));
			m_nMessageFrames = MESSAGE_FRAMES;
			break;

		case 5:
			/* The key-binding editor is opened with Return. */
			bChanged = FALSE;
			break;

		case 6:
			{
				boolean bOnSD = m_pStorage != 0
					     && m_pStorage->OnSystemVolume (
							S.UserDirectory);

				snprintf (S.UserDirectory, sizeof S.UserDirectory,
					  "%s", bOnSD ? STORAGE_VOLUME_USER
						      : STORAGE_VOLUME_SYSTEM);

				if (m_pStorage != 0)
				{
					m_pStorage->SetUserVolume (!bOnSD);
				}

				snprintf (m_Message, sizeof m_Message,
					  "Media directory: %s",
					  S.UserDirectory);
				m_nMessageFrames = MESSAGE_FRAMES;
			}
			break;

		case 7:
			{
				static const int Actions[] =
				{
					AtariCrashActionColoursRestart,
					AtariCrashActionRestart,
					AtariCrashActionRedHalt,
					AtariCrashActionMonitor
				};
				const int nCount = (int) (sizeof Actions / sizeof Actions[0]);

				int nIndex = 0;
				for (int i = 0; i < nCount; i++)
				{
					if (Actions[i] == S.nCrashAction)
					{
						nIndex = i;
						break;
					}
				}

				nIndex = (nIndex + nDelta + nCount) % nCount;
				S.nCrashAction = Actions[nIndex];
			}
			break;

		case 8:
			S.bPauseOnOSD = S.bPauseOnOSD ? FALSE : TRUE;
			break;

		case 9:
		case 10:
		case 11:
			bChanged = FALSE;
			break;

		default:
			bChanged = FALSE;
			break;
		}
		break;

	default:
		bChanged = FALSE;
		break;
	}

	if (bChanged)
	{
		if (m_pHost != 0 && !m_pHost->ApplySettings (S))
		{
			snprintf (m_Message, sizeof m_Message, "Could not apply: %s",
				  m_pHost->GetLastError ());
			m_nMessageFrames = MESSAGE_FRAMES;
		}
		/*
		 * A held volume key updates the live volume on every repeat, but
		 * writing the settings file on each step would turn a repeat into a
		 * stream of SD writes.  Save once when the repeat ends or the menu
		 * closes instead.
		 */
		if (m_bRepeatDispatch)
		{
			m_bSavePending = TRUE;
		}
		else
		{
			SaveSettings ();
		}
	}
}

/*
 * Builds the media part of a snapshot's name: the disk in drive 1, the cassette and
 * the cartridge, in that order, each included only if it is mounted and joined by
 * underscores.
 *
 * Each part is reduced to letters, digits, dash and underscore, capped at eight
 * characters, so a name that would not fit a file system or a shell stays usable
 * on a PC later.  An extension is dropped: "Bruce Lee.atr" contributes
 * "BruceLee".
 */
static void AppendNamePart (char *pBuffer, unsigned nSize, const char *pPath)
{
	if (pPath == 0 || pPath[0] == '\0')
	{
		return;
	}

	const char *pBase = pPath;
	for (const char *p = pPath; *p != '\0'; p++)
	{
		if (*p == '/' || *p == '\\' || *p == ':')
		{
			pBase = p + 1;
		}
	}

	unsigned nUsed = strlen (pBuffer);
	if (nUsed > 0 && nUsed + 1 < nSize)
	{
		pBuffer[nUsed++] = '_';
		pBuffer[nUsed] = '\0';
	}

	unsigned nAdded = 0;

	for (const char *p = pBase; *p != '\0' && nAdded < MAX_SNAPSHOT_NAME_PART; p++)
	{
		char c = *p;

		if (c == '.')
		{
			break;			/* the extension is not part of the name */
		}

		if (   (c >= 'a' && c <= 'z')
		    || (c >= '0' && c <= '9')
		    || c == '-')
		{
			if (nUsed + 1 >= nSize)
			{
				break;
			}

			pBuffer[nUsed++] = c;
			pBuffer[nUsed] = '\0';
			nAdded++;
		}
		else if (c >= 'A' && c <= 'Z')
		{
			if (nUsed + 1 >= nSize)
			{
				break;
			}

			pBuffer[nUsed++] = c;
			pBuffer[nUsed] = '\0';
			nAdded++;
		}
		else if (nAdded > 0)
		{
			/* Spaces and punctuation become one underscore, not several. */
			if (pBuffer[nUsed - 1] != '_' && nUsed + 1 < nSize)
			{
				pBuffer[nUsed++] = '_';
				pBuffer[nUsed] = '\0';
			}
		}
	}
}

unsigned CAtariMenu::BuildSnapshotMedia (char *pBuffer, unsigned nSize) const
{
	if (pBuffer == 0 || nSize == 0 || m_pSettings == 0)
	{
		return 0;
	}

	pBuffer[0] = '\0';

	if (m_pSettings->DiskPath[0][0] != '\0')
	{
		AppendNamePart (pBuffer, nSize, m_pSettings->DiskPath[0]);
	}

	if (m_pSettings->CassettePath[0] != '\0')
	{
		AppendNamePart (pBuffer, nSize, m_pSettings->CassettePath);
	}

	if (m_pSettings->CartridgePath[0] != '\0')
	{
		AppendNamePart (pBuffer, nSize, m_pSettings->CartridgePath);
	}

	return (unsigned) strlen (pBuffer);
}

boolean CAtariMenu::SaveCurrentSnapshot (void)
{
	if (m_pHost == 0 || m_pStorage == 0 || m_pSettings == 0)
	{
		return FALSE;
	}

	/*
	 * A missing file is treated like no current snapshot.  That covers a card
	 * whose snapshot was erased or replaced outside the emulator, and keeps the
	 * first save after such a change from opening the browser.
	 */
	if (   m_SnapshotPath[0] == '\0'
	    || !m_pStorage->FileExists (m_SnapshotPath))
	{
		m_SnapshotPath[0] = '\0';
		return SaveNewSnapshot ();
	}

	if (m_pHost->SaveSnapshot (m_SnapshotPath))
	{
		snprintf (m_Message, sizeof m_Message, "Saved %s",
			  BaseName (m_SnapshotPath));
		m_nMessageFrames = MESSAGE_FRAMES;

		return TRUE;
	}

	snprintf (m_Message, sizeof m_Message, "Could not save: %s",
		  m_pHost->GetLastError ());
	m_nMessageFrames = MESSAGE_FRAMES;

	return FALSE;
}

boolean CAtariMenu::SaveNewSnapshot (void)
{
	if (m_pHost == 0 || m_pStorage == 0 || m_pSettings == 0)
	{
		return FALSE;
	}

	/*
	 * Saves under the first unused name built from what is mounted.
	 *
	 * The browser can only offer files that already exist, so on a fresh card
	 * it has nothing to offer and the first snapshot could never be created.
	 * This item is the way out of that: a name is chosen here rather than typed,
	 * because there is no text entry in the menu and adding one would need a
	 * full key-entry widget for a once-per-card operation.
	 *
	 * The name says what the snapshot is of: disk 1, the cassette and the cartridge,
	 * each if mounted, then a number.  "Bruce Lee" in drive 1 alone is
	 * Snap_Bruce_Lee_1.sav; a tape on its own is Snap_Tape_1.sav.
	 * So a card with a dozen snapshots can be read without loading them.
	 */
	char Name[STORAGE_NAME_MAX];
	char Path[SETTINGS_PATH_MAX];
	char Media[MAX_SNAPSHOT_MEDIA];
	unsigned nMedia = BuildSnapshotMedia (Media, sizeof Media);

	for (unsigned n = 1; n <= 99; n++)
	{
		if (nMedia > 0)
		{
			snprintf (Name, sizeof Name, "Snap_%s_%u.sav", Media, n);
		}
		else
		{
			snprintf (Name, sizeof Name, "Snap_%u.sav", n);
		}

		m_pStorage->MakeSystemPath (Path, sizeof Path, Name);

		if (!m_pStorage->FileExists (Path))
		{
			if (m_pHost->SaveSnapshot (Path))
			{
				CopyText (m_SnapshotPath, Path, SETTINGS_PATH_MAX);
				snprintf (m_Message, sizeof m_Message, "Saved as %s", Name);
				m_nMessageFrames = MESSAGE_FRAMES;

				return TRUE;
			}

			snprintf (m_Message, sizeof m_Message, "Could not save: %s",
				  m_pHost->GetLastError ());
			m_nMessageFrames = MESSAGE_FRAMES;

			return FALSE;
		}
	}

	snprintf (m_Message, sizeof m_Message,
		  "SNAPSHOT1.SAV to SNAPSHOT99.SAV are all in use");
	m_nMessageFrames = MESSAGE_FRAMES;

	return FALSE;
}

boolean CAtariMenu::LoadLastSnapshot (void)
{
	if (m_pHost == 0 || m_pStorage == 0 || m_pSettings == 0)
	{
		return FALSE;
	}

	if (   m_SnapshotPath[0] == '\0'
	    || !m_pStorage->FileExists (m_SnapshotPath))
	{
		m_SnapshotPath[0] = '\0';
		OpenBrowser (BrowseSnapshotLoad);

		return FALSE;
	}

	if (!m_pHost->LoadSnapshot (m_SnapshotPath))
	{
		snprintf (m_Message, sizeof m_Message, "Failed: %s",
			  m_pHost->GetLastError ());
		m_nMessageFrames = MESSAGE_FRAMES;

		return FALSE;
	}

	const char *pNotice = m_pHost->GetCassetteModeMessage ();
	const char *pSnapshotNotice = m_pHost->GetSnapshotNotice ();

	if (pSnapshotNotice != 0 && pSnapshotNotice[0] != '\0')
	{
		pNotice = pSnapshotNotice;
	}

	if (pNotice != 0)
	{
		snprintf (m_Message, sizeof m_Message, "%s", pNotice);
	}
	else
	{
		snprintf (m_Message, sizeof m_Message, "Loaded %s",
			  BaseName (m_SnapshotPath));
	}

	m_nMessageFrames = MESSAGE_FRAMES;
	SaveSettings ();

	return TRUE;
}

void CAtariMenu::EjectSelection (void)
{
	if (m_bBackSelected)
	{
		return;
	}

	if (m_pHost == 0 || m_pSettings == 0)
	{
		return;
	}

	TAtariSettings &S = *m_pSettings;
	const char *pWhat = 0;

	switch (m_Screen)
	{
	case ScreenDisks:
		{
			// Both rows of a drive pair name the same drive, so Delete on
			// either of them ejects it.
			unsigned nDrive = m_nSelected / 2;
			if (nDrive >= SETTINGS_MAX_DRIVES)
			{
				return;
			}

			if (S.DiskPath[nDrive][0] == '\0')
			{
				pWhat = "That drive is already empty";
				break;
			}

			// An empty path is what the host reads as "eject this drive".
			m_pHost->MountDisk (nDrive + 1, "",
					    S.DiskReadOnly[nDrive]);
			S.DiskPath[nDrive][0] = '\0';

			/*
			 * The read-only choice stays with the drive, not with the image:
			 * ejecting and inserting the same disk again keeps the mode it was
			 * given, and inserting a different one starts the way the drive was
			 * left.  It is shown on the row, and Left/Right changes it.
			 */
			pWhat = "Drive ejected";
		}
		break;

	case ScreenCartridge:
		if (S.CartridgePath[0] == '\0')
		{
			pWhat = "No cartridge is loaded";
			break;
		}
		m_pHost->MountCartridge ("");
		S.CartridgePath[0] = '\0';
		pWhat = "Cartridge removed; reset on close";
		break;

	case ScreenCassette:
		if (S.CassettePath[0] == '\0')
		{
			pWhat = "No cassette is loaded";
			break;
		}
		m_pHost->MountCassette ("", S.bCassetteReadOnly);
		S.CassettePath[0] = '\0';
		pWhat = "Cassette ejected";
		break;

	default:
		return;
	}

	SaveSettings ();

	snprintf (m_Message, sizeof m_Message, "%s", pWhat);
	m_nMessageFrames = MESSAGE_FRAMES;
}

void CAtariMenu::ActivateSelection (void)
{
	TAtariSettings &S = *m_pSettings;

	if (m_bBackSelected)
	{
		ReturnToParentOrOpen (ScreenMain);
		return;
	}

	switch (m_Screen)
	{
	case ScreenMain:
		switch (m_nSelected)
		{
		case 0: OpenScreen (ScreenDisks); break;
		case 1: OpenScreen (ScreenCartridge); break;
		case 2: OpenScreen (ScreenCassette); break;
		case 3: OpenScreen (ScreenJoysticks); break;
		case 4: OpenScreen (ScreenMachine); break;
		case 5: OpenScreen (ScreenVideo); break;
		case 6: OpenScreen (ScreenSound); break;
		case 7: OpenScreen (ScreenSnapshots); break;
		case 8: OpenScreen (ScreenOther); break;
		case 9: ExitMenu (ExitColdReset); break;
		case 10: ExitMenu (ExitWarmReset); break;
		case 11: ExitMenu (ExitPowerCycle); break;
		case 12: ExitMenu (ExitRestartPi); break;
		case 13: ExitMenu (ExitClose); break;
		}
		break;

	case ScreenDisks:
		if (m_nSelected == DiskItemCount - 1)
		{
			OpenBrowser (BrowseExecutable);
		}
		else if ((m_nSelected % 2) == 0)
		{
			OpenBrowser ((TBrowseTarget) (BrowseDisk1 + m_nSelected / 2));
		}
		else
		{
			EjectSelection ();
		}
		break;

	case ScreenCartridge:
		if (m_nSelected == 0)
		{
			OpenBrowser (BrowseCartridge);
		}
		else
		{
			EjectSelection ();
		}
		break;

	case ScreenCassette:
		if (m_nSelected == 0)
		{
			OpenBrowser (BrowseCassette);
		}
		else if (m_nSelected == 1)
		{
			OpenCassetteRewind ();
		}
		else
		{
			EjectSelection ();
		}
		break;

	case ScreenMachine:
		if (m_nSelected == 2)
		{
			OpenMonitor ();
			if (m_Screen == ScreenMonitor)
			{
				CBootLog::Get ()->RecordRuntime ("Monitor: opened");
			}
		}
		else if (m_nSelected == 3)
		{
			// "Restore defaults" only resets the machine settings, not the
			// user's mounted media, which they would not expect to lose.
			S.nMachine = ATARI_MACHINE_XL;
			S.nRamKB = ATARI_RAM_KB_64;
			S.nVideoStandard = ATARI_VIDEO_PAL;
			S.nArtifact = ATARI_ARTIFACT_NONE;

			if (m_pHost != 0)
			{
				m_pHost->ApplySettings (S);
			}
			SaveSettings ();
		}
		break;

	case ScreenSnapshots:
		switch (m_nSelected)
		{
		case 0: SaveCurrentSnapshot (); break;
		case 1: SaveNewSnapshot (); break;
		case 2: OpenBrowser (BrowseSnapshotLoad); break;
		case 3: OpenBrowser (BrowseSnapshotErase); break;
		}
		break;

	case ScreenOther:
		if (m_nSelected == 5)
		{
			OpenKeyEditor ();
		}
		else if (m_nSelected == 9)
		{
			OpenRuntimeLog ();
		}
		else if (m_nSelected == 10)
		{
			OpenScreen (ScreenFileManager);
		}
		else if (m_nSelected == 11)
		{
			if (m_Updater.HasFiles () && m_nUpdateFrames != 0)
			{
				/*
				 * Apply() blocks until the copy and verification finish.  Put
				 * the status on screen and present it before entering that
				 * blocking call, otherwise the last visible frame remains the
				 * confirmation question for the whole update.
				 */
				m_nUpdateFrames = 0;
				snprintf (m_Message, sizeof m_Message,
					  "Updating, please wait...");
				m_nMessageFrames = UPDATE_CONFIRM_FRAMES;
				Draw ();
				if (m_pVideo != 0)
				{
					m_pVideo->Present ();
				}

				if (m_pStorage != 0
				    && m_Updater.Apply (*m_pStorage, m_Message,
							sizeof m_Message))
				{
					if (m_pHost != 0)
					{
						m_pHost->RestartPi ();
					}
				}
				else
				{
					m_nMessageFrames = MESSAGE_FRAMES;
					Draw ();
					if (m_pVideo != 0)
					{
						m_pVideo->Present ();
					}
				}
			}
			else if (m_pStorage != 0
				 && m_Updater.Scan (*m_pStorage, m_Message,
						    sizeof m_Message))
			{
				m_nUpdateFrames = UPDATE_CONFIRM_FRAMES;
				m_nMessageFrames = UPDATE_CONFIRM_FRAMES;

				char Text[sizeof m_Message];
				CopyText (Text, m_Message, sizeof Text);
				snprintf (m_Message, sizeof m_Message,
					  "%s. Return=Update Esc=Cancel", Text);
			}
			else
			{
				m_nUpdateFrames = 0;
				m_nMessageFrames = MESSAGE_FRAMES;
			}
		}
		break;

	default:
		break;
	}
}

/* ---------------------------------------------------------------------------
 * File browser
 * ------------------------------------------------------------------------- */

CAtariMenu::TMenuScreen CAtariMenu::BrowseOrigin (TBrowseTarget Target) const
{
	switch (Target)
	{
	case BrowseCartridge:
		return ScreenCartridge;
	case BrowseCassette:
		return ScreenCassette;
	case BrowseExecutable:
		return ScreenDisks;
	case BrowseSnapshotLoad:
	case BrowseSnapshotSave:
	case BrowseSnapshotErase:
		return ScreenSnapshots;
	case BrowseDisk1:
	case BrowseDisk2:
	case BrowseDisk3:
	case BrowseDisk4:
	default:
		return ScreenDisks;
	}
}

void CAtariMenu::OpenCassetteRewind (void)
{
	TAtariSettings &S = *m_pSettings;

	if (S.CassettePath[0] == '\0')
	{
		snprintf (m_Message, sizeof m_Message, "No cassette is loaded");
		m_nMessageFrames = MESSAGE_FRAMES;
		return;
	}

	m_bRewindPrompt = TRUE;
	m_bRewindFresh = TRUE;
	CopyText (m_RewindInput, "1", sizeof m_RewindInput);
	m_RewindError[0] = '\0';
	m_Message[0] = '\0';
	m_nMessageFrames = 0;

	if (m_pHost != 0)
	{
		m_pHost->SetTextInputActive (TRUE);
	}
}

void CAtariMenu::CloseCassetteRewind (void)
{
	m_bRewindPrompt = FALSE;
	m_bRewindFresh = FALSE;
	m_RewindInput[0] = '\0';
	m_RewindError[0] = '\0';

	if (m_pHost != 0)
	{
		m_pHost->SetTextInputActive (FALSE);
	}
}

static boolean ParseRewindPosition (const char *pText, unsigned &nValue)
{
	unsigned nResult = 0;
	boolean bAny = FALSE;

	for (const char *p = pText; p != 0 && *p != '\0'; p++)
	{
		if (*p < '0' || *p > '9')
		{
			return FALSE;
		}

		nResult = nResult * 10 + (unsigned) (*p - '0');
		bAny = TRUE;
	}

	if (!bAny)
	{
		return FALSE;
	}

	nValue = nResult;
	return TRUE;
}

boolean CAtariMenu::HandleCassetteRewindKey (int nKey, char c)
{
	/*
	 * Digits arrive as printable characters because the prompt enables text
	 * input.  Backspace is both a character on some sources and a key code on
	 * others, so accept either form.
	 */
	if (c >= '0' && c <= '9')
	{
		if (m_bRewindFresh)
		{
			m_RewindInput[0] = '\0';
			m_bRewindFresh = FALSE;
		}

		size_t nLength = strlen (m_RewindInput);
		if (nLength < 9)
		{
			m_RewindInput[nLength] = c;
			m_RewindInput[nLength + 1] = '\0';
		}

		m_RewindError[0] = '\0';
		return TRUE;
	}

	if (   c == 8
	    || nKey == ATARI_KEY_BACKSPACE
	    || nKey == ATARI_KEY_DELETE_CHAR)
	{
		m_bRewindFresh = FALSE;
		size_t nLength = strlen (m_RewindInput);
		if (nLength > 0)
		{
			m_RewindInput[nLength - 1] = '\0';
		}

		m_RewindError[0] = '\0';
		return TRUE;
	}

	if (nKey == ATARI_KEY_ESCAPE)
	{
		CloseCassetteRewind ();
		return TRUE;
	}

	if (nKey != ATARI_KEY_RETURN)
	{
		return TRUE;
	}

	unsigned nPosition;
	if (!ParseRewindPosition (m_RewindInput, nPosition))
	{
		CopyText (m_RewindError, "Enter a position", sizeof m_RewindError);
		return TRUE;
	}

	unsigned nSize = m_pHost != 0 ? m_pHost->GetCassetteSize () : 0;
	if (   (nSize == 0 && nPosition != 1)
	    || (nSize != 0 && (nPosition < 1 || nPosition > nSize)))
	{
		if (nSize == 0)
		{
			CopyText (m_RewindError, "Tape is empty; use 1",
				  sizeof m_RewindError);
		}
		else
		{
			snprintf (m_RewindError, sizeof m_RewindError,
				  "Range is 1-%u", nSize);
		}
		return TRUE;
	}

	if (m_pHost == 0 || !m_pHost->RewindCassette (nPosition))
	{
		snprintf (m_RewindError, sizeof m_RewindError, "Could not rewind: %s",
			  m_pHost != 0 ? m_pHost->GetLastError ()
				       : "the emulator is not available");
		return TRUE;
	}

	CloseCassetteRewind ();

	if (nPosition == 1)
	{
		snprintf (m_Message, sizeof m_Message, "Cassette rewound to start");
	}
	else
	{
		snprintf (m_Message, sizeof m_Message,
			  "Cassette positioned at block %u", nPosition);
	}
	m_nMessageFrames = MESSAGE_FRAMES;

	return TRUE;
}

void CAtariMenu::DrawCassetteRewind (void)
{
	if (!m_bRewindPrompt)
	{
		return;
	}

	unsigned nPosition = m_pHost != 0 ? m_pHost->GetCassettePosition () : 0;
	unsigned nSize = m_pHost != 0 ? m_pHost->GetCassetteSize () : 0;

	char Current[48];
	if (nSize == 0)
	{
		CopyText (Current, "Current: empty", sizeof Current);
	}
	else if (nPosition > nSize)
	{
		snprintf (Current, sizeof Current, "Current: End/%u", nSize);
	}
	else
	{
		snprintf (Current, sizeof Current, "Current: %u/%u",
			  nPosition, nSize);
	}

	char Text[160];
	snprintf (Text, sizeof Text, "%s   Rewind to: %s   %s",
		  Current, m_RewindInput[0] != '\0' ? m_RewindInput : "-",
		  m_RewindError[0] != '\0' ? m_RewindError
					   : "Enter=accept  Esc=cancel");
	OsdTruncateToWidth (m_pVideo, Text,
			    m_Layout.Viewport.Width
			    - OsdScalePixels (8, m_Layout.nLineHeight));

	m_pVideo->DrawText (m_Layout.Viewport.X
			    + OsdScalePixels (4, m_Layout.nLineHeight),
			    m_Layout.Viewport.Y + m_Layout.Viewport.Height - m_nMessageOffset,
			    ATARI_COLOR_WHITE, Text);
}

void CAtariMenu::OpenBrowser (TBrowseTarget Target)
{
	const char *pExtensions = 0;

	m_BrowseTarget = Target;
	m_nBrowseSearchLength = 0;
	m_BrowseSearch[0] = '\0';

	switch (Target)
	{
	case BrowseDisk1:
	case BrowseDisk2:
	case BrowseDisk3:
	case BrowseDisk4:
		pExtensions = "ATR;XFD;ATX";
		break;
	case BrowseCartridge:
		pExtensions = "CAR;ROM";
		break;
	case BrowseCassette:
		pExtensions = "CAS";
		break;
	case BrowseExecutable:
		pExtensions = "XEX";
		break;
	case BrowseSnapshotLoad:
	case BrowseSnapshotSave:
	case BrowseSnapshotErase:
		pExtensions = "SAV";
		break;
	default:
		break;
	}

	CopyText (m_BrowseFilter, pExtensions != 0 ? pExtensions : "",
		  sizeof m_BrowseFilter);

	if (m_pStorage == 0)
	{
		return;
	}

	// Reopen where the user was last time, if that is where this kind of file
	// lives; otherwise start at the volume root.
	if (   Target == BrowseSnapshotLoad
	    || Target == BrowseSnapshotSave
	    || Target == BrowseSnapshotErase)
	{
		CopyText (m_BrowseDirectory, m_pStorage->GetSystemDirectory (),
			  sizeof m_BrowseDirectory);
	}
	else
	{
		/*
		 * Media: reopen where the user was last time, but only inside the user
		 * volume.  A path left in the settings from the other volume -- the
		 * usual thing after switching between USB and SD by hand -- is outside
		 * it, and the browser starts at the base instead.
		 */
		const char *pStart = m_pSettings->UserDirectory;

		if (!IsWithinUserBase (pStart))
		{
			pStart = m_pStorage->GetUserBase ();
		}

		CopyText (m_BrowseDirectory, pStart, sizeof m_BrowseDirectory);
	}

	m_pStorage->RefreshUserVolume ();

	ListBrowserDirectory ();

	ClearPendingErase (FALSE);

	OpenScreen (ScreenBrowse);
	BrowserResetSelection ();
}

/*
 * Lists m_BrowseDirectory into the storage layer.
 *
 * The directory and its volume have to be handed over separately: a listing
 * wants the volume on its own plus the directory within it.  Passing the whole
 * path as both builds "USB:USB:/disks" and opens nothing, which presents itself
 * as an empty browser rather than as an error.
 */
void CAtariMenu::ListBrowserDirectory (void)
{
	char Volume[STORAGE_VOLUME_MAX];
	char Directory[SETTINGS_PATH_MAX];

	CAtariStorage::SplitPath (m_BrowseDirectory, Volume, sizeof Volume,
				  Directory, sizeof Directory);

	// The listing shows names, not paths, so a volume root needs no leading
	// separator; everywhere else the directory is passed as-is.
	m_pStorage->ListWithDirectories (Volume, Directory, m_BrowseFilter);

	if (m_pStorage->IsListingTruncated ())
	{
		snprintf (m_Message, sizeof m_Message,
			  "Listing truncated at %u entries",
			  m_pStorage->GetEntryCount ());
		m_nMessageFrames = MESSAGE_FRAMES;
	}

	BrowserRebuildView ();
}

/*
 * Case-insensitive substring search used by the browser filter.
 */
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

		while (*a != '\0' && *b != '\0')
		{
			char ca = *a;
			char cb = *b;

			if (ca >= 'a' && ca <= 'z') ca = (char) (ca - 'a' + 'A');
			if (cb >= 'a' && cb <= 'z') cb = (char) (cb - 'a' + 'A');

			if (ca != cb)
			{
				break;
			}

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

void CAtariMenu::BrowserRebuildView (void)
{
	m_nBrowserViewCount = 0;

	if (m_pStorage == 0)
	{
		return;
	}

	unsigned nEntries = m_pStorage->GetEntryCount ();

	if (nEntries > m_nBrowserViewCapacity)
	{
		unsigned nCapacity = m_nBrowserViewCapacity != 0
				   ? m_nBrowserViewCapacity * 2 : 128;
		if (nCapacity < nEntries)
		{
			nCapacity = nEntries;
		}

		unsigned *pView = (unsigned *)
			malloc (nCapacity * sizeof (unsigned));
		if (pView == 0)
		{
			return;
		}

		free (m_pBrowserView);
		m_pBrowserView = pView;
		m_nBrowserViewCapacity = nCapacity;
	}

	for (unsigned n = 0; n < nEntries; n++)
	{
		const char *pEntry = m_pStorage->GetEntry (n);
		if (pEntry == 0)
		{
			continue;
		}

		boolean bDirectory = m_pStorage->IsEntryDirectory (n);

		/*
		 * The filter applies to directories as well as files, so a filter with
		 * no matches leaves only "..".  The leading '/' that marks a directory
		 * is not part of the name being searched.
		 */
		const char *pName = bDirectory && pEntry[0] == '/' ? pEntry + 1 : pEntry;

		if (   m_nBrowseSearchLength == 0
		    || ContainsIgnoreCase (pName, m_BrowseSearch))
		{
			m_pBrowserView[m_nBrowserViewCount++] = n;
		}
	}
}

const char *CAtariMenu::BrowserEntryAt (unsigned nIndex) const
{
	if (m_pStorage == 0 || nIndex >= m_nBrowserViewCount)
	{
		return 0;
	}

	return m_pStorage->GetEntry (m_pBrowserView[nIndex]);
}

const char *CAtariMenu::BrowserEntry (void) const
{
	return BrowserEntryAt (m_nBrowserSelected);
}

void CAtariMenu::CloseRuntimeLog (void)
{
	if (m_pLogFile != 0)
	{
		ATARI_VFS_Close (m_pLogFile);
		m_pLogFile = 0;
	}

	free (m_pLogCache);
	m_pLogCache = 0;
	free (m_pLogCacheValid);
	m_pLogCacheValid = 0;
	m_nLogCacheRows = 0;
	m_nLogCacheTop = 0;
	m_bLogCacheFilled = FALSE;

	free (m_pLogOffsets);
	m_pLogOffsets = 0;
	m_nLogLineCount = 0;
	m_nLogFirst = 0;
	m_nLogTotalLines = 0;
	m_nLogTopLine = 0;
	m_nLogLeft = 0;
	m_nLogMaxLength = 0;
	m_bLogTruncated = FALSE;
}

unsigned CAtariMenu::RuntimeLogRows (void) const
{
	return m_nVisibleRows > 0 ? m_nVisibleRows : 1;
}

void CAtariMenu::OpenRuntimeLog (void)
{
	CloseRuntimeLog ();

	OpenScreen (ScreenRuntimeLog);

	if (m_pStorage == 0)
	{
		return;
	}

	char Path[SETTINGS_PATH_MAX];
	m_pStorage->MakeSystemPath (Path, sizeof Path, RUNTIME_LOG_FILE_NAME);

	m_pLogFile = ATARI_VFS_Open (Path, "rb");
	if (m_pLogFile == 0)
	{
		return;
	}

	m_pLogOffsets = (unsigned *)
		malloc (RUNTIME_LOG_MAX_LINES * sizeof (unsigned));
	if (m_pLogOffsets == 0)
	{
		ATARI_VFS_Close (m_pLogFile);
		m_pLogFile = 0;
		return;
	}

	char Buffer[256];
	unsigned nWrite = 0;
	unsigned nLineLength = 0;
	unsigned long nOffset = 0;
	boolean bAtLineStart = TRUE;

	for (;;)
	{
		size_t nRead = ATARI_VFS_Read (Buffer, 1, sizeof Buffer, m_pLogFile);
		if (nRead == 0)
		{
			break;
		}

		for (size_t i = 0; i < nRead; i++)
		{
			if (bAtLineStart)
			{
				unsigned nSlot;

				if (m_nLogLineCount < RUNTIME_LOG_MAX_LINES)
				{
					nSlot = nWrite++;
					m_nLogLineCount++;
				}
				else
				{
					nSlot = nWrite % RUNTIME_LOG_MAX_LINES;
					nWrite = (nWrite + 1) % RUNTIME_LOG_MAX_LINES;
					m_bLogTruncated = TRUE;
				}

				m_pLogOffsets[nSlot] = (unsigned) nOffset;
				m_nLogTotalLines++;
				nLineLength = 0;
				bAtLineStart = FALSE;
			}

			if (Buffer[i] == '\n')
			{
				if (nLineLength > m_nLogMaxLength)
				{
					m_nLogMaxLength = nLineLength;
				}
				bAtLineStart = TRUE;
				nLineLength = 0;
			}
			else if (Buffer[i] != '\r')
			{
				nLineLength++;
			}
			nOffset++;
		}
	}

	if (nLineLength > m_nLogMaxLength)
	{
		m_nLogMaxLength = nLineLength;
	}

	m_nLogFirst = m_bLogTruncated ? nWrite : 0;

	unsigned nRows = RuntimeLogRows ();
	m_nLogTopLine = m_nLogLineCount > nRows
		      ? m_nLogLineCount - nRows : 0;

	/*
	 * Cache just the visible page.  The file is still read through
	 * ReadRuntimeLogLine(), one read per row, but horizontal scrolling no
	 * longer re-reads all the rows.  If this small allocation fails the
	 * viewer still works through the uncached path.
	 */
	m_nLogCacheRows = nRows;
	m_pLogCache = (char *) malloc (m_nLogCacheRows * RUNTIME_LOG_LINE_SIZE);
	m_pLogCacheValid = (u8 *) malloc (m_nLogCacheRows * sizeof (u8));

	if (m_pLogCache == 0 || m_pLogCacheValid == 0)
	{
		free (m_pLogCache);
		m_pLogCache = 0;
		free (m_pLogCacheValid);
		m_pLogCacheValid = 0;
		m_nLogCacheRows = 0;
	}
}

boolean CAtariMenu::ReadRuntimeLogLine (unsigned nLine, char *pLine,
					unsigned nSize)
{
	if (pLine == 0 || nSize == 0 || m_pLogFile == 0
	    || nLine >= m_nLogLineCount || m_pLogOffsets == 0)
	{
		return FALSE;
	}

	unsigned nSlot = (m_nLogFirst + nLine) % RUNTIME_LOG_MAX_LINES;

	if (ATARI_VFS_Seek (m_pLogFile, (long) m_pLogOffsets[nSlot],
			    SEEK_SET) != 0)
	{
		return FALSE;
	}

	/*
	 * One bounded read for the whole row.  The previous version issued one VFS
	 * read per character; a draw of the visible page therefore made hundreds
	 * of tiny calls.  This may read into the following rows, which is harmless:
	 * every row is looked up by its own offset and the NUL is put at this row's
	 * newline (or at the buffer limit for an over-long line).
	 */
	size_t nRead = ATARI_VFS_Read (pLine, 1, nSize - 1, m_pLogFile);
	if (nRead == 0)
	{
		pLine[0] = '\0';
		return TRUE;
	}

	unsigned nLength = 0;
	for (size_t i = 0; i < nRead; i++)
	{
		char c = pLine[i];

		if (c == '\n')
		{
			break;
		}
		if (c != '\r')
		{
			pLine[nLength++] = c;
		}
	}

	pLine[nLength] = '\0';

	return TRUE;
}

boolean CAtariMenu::EnsureRuntimeLogCache (void)
{
	if (   m_pLogCache == 0 || m_pLogCacheValid == 0
	    || m_nLogCacheRows == 0)
	{
		return FALSE;
	}

	if (m_bLogCacheFilled && m_nLogCacheTop == m_nLogTopLine)
	{
		return TRUE;
	}

	for (unsigned n = 0; n < m_nLogCacheRows; n++)
	{
		unsigned nLine = m_nLogTopLine + n;
		char *pLine = m_pLogCache + n * RUNTIME_LOG_LINE_SIZE;

		m_pLogCacheValid[n] = FALSE;
		if (nLine < m_nLogLineCount
		    && ReadRuntimeLogLine (nLine, pLine, RUNTIME_LOG_LINE_SIZE))
		{
			m_pLogCacheValid[n] = TRUE;
		}
	}

	m_nLogCacheTop = m_nLogTopLine;
	m_bLogCacheFilled = TRUE;
	return TRUE;
}

void CAtariMenu::ScrollRuntimeLog (int nDelta)
{
	unsigned nRows = RuntimeLogRows ();

	if (nDelta < 0)
	{
		if (m_nLogTopLine > 0)
		{
			m_nLogTopLine--;
		}
	}
	else
	{
		if (m_nLogTopLine + nRows < m_nLogLineCount)
		{
			m_nLogTopLine++;
		}
	}
}

void CAtariMenu::ScrollRuntimeLogHorizontal (int nDelta)
{
	unsigned nColumns = OsdTextColumns (m_pVideo,
					    m_Layout.Viewport.Width - 2 * m_Layout.nInset);
	unsigned nMaxLeft = m_nLogMaxLength > nColumns
			  ? m_nLogMaxLength - nColumns : 0;

	if (nDelta < 0)
	{
		if (m_nLogLeft > 0)
		{
			m_nLogLeft--;
		}
	}
	else
	{
		if (m_nLogLeft < nMaxLeft)
		{
			m_nLogLeft++;
		}
	}
}

void CAtariMenu::DrawRuntimeLog (void)
{
	DrawHeader (m_bLogTruncated ? "Runtime log (tail)" : "Runtime log");

	unsigned nRows = RuntimeLogRows ();
	unsigned nY = m_Layout.Viewport.Y + m_nItemTop;

	if (m_pLogFile == 0)
	{
		m_pVideo->DrawText (m_Layout.Viewport.X + m_Layout.nInset, nY,
				    ATARI_COLOR_TITLE,
				    "Cannot open runtimelog.txt");
	}
	else if (m_nLogLineCount == 0)
	{
		m_pVideo->DrawText (m_Layout.Viewport.X + m_Layout.nInset, nY,
				    ATARI_COLOR_TITLE, "Runtime log is empty");
	}
	else
	{
		boolean bCache = EnsureRuntimeLogCache ();

		for (unsigned n = 0; n < nRows; n++)
		{
			unsigned nLine = m_nLogTopLine + n;
			if (nLine >= m_nLogLineCount)
			{
				break;
			}

			char Line[CBootLog::MaxLineLength + 2];
			const char *pLine = 0;

			if (bCache && n < m_nLogCacheRows)
			{
				if (m_pLogCacheValid[n])
				{
					pLine = m_pLogCache + n * RUNTIME_LOG_LINE_SIZE;
				}
			}
			else if (ReadRuntimeLogLine (nLine, Line, sizeof Line))
			{
				pLine = Line;
			}

			if (pLine != 0)
			{
				unsigned nLength = strlen (pLine);
				unsigned nColumns =
					OsdTextColumns (m_pVideo,
							m_Layout.Viewport.Width - 2 * m_Layout.nInset);
				unsigned nLeft = m_nLogLeft < nLength
					       ? m_nLogLeft : nLength;

				boolean bLeft = m_nLogLeft > 0
					     && m_nLogLeft < nLength;
				unsigned nStart = nLeft;
				if (bLeft)
				{
					/*
					 * The '<' occupies the first cell.  Start the text one
					 * character later as well, so the visible content really
					 * shifts left instead of merely replacing its first
					 * character with the indicator.
					 */
					nStart++;
				}

				unsigned nContentColumns = nColumns;
				if (bLeft && nContentColumns > 0)
				{
					nContentColumns--;
				}

				boolean bRight = nLength > nStart + nContentColumns;
				if (bRight && nContentColumns > 0)
				{
					nContentColumns--;
				}

				char Display[CBootLog::MaxLineLength + 4];
				unsigned nOut = 0;

				if (bLeft)
				{
					Display[nOut++] = '<';
				}

				unsigned nCopy = nLength > nStart ? nLength - nStart : 0;
				if (nCopy > nContentColumns)
				{
					nCopy = nContentColumns;
				}
				for (unsigned i = 0; i < nCopy; i++)
				{
					Display[nOut++] = pLine[nStart + i];
				}

				if (bRight)
				{
					Display[nOut++] = '>';
				}
				Display[nOut] = '\0';

				m_pVideo->DrawText (m_Layout.Viewport.X + m_Layout.nInset, nY,
						    ATARI_COLOR_GREY, Display);
			}
			else
			{
				m_pVideo->DrawText (m_Layout.Viewport.X + m_Layout.nInset, nY,
						    ATARI_COLOR_TITLE, "<read error>");
			}

			nY += m_Layout.nRowPitch;
		}
	}

	char Footer[80];

	if (m_nLogLineCount != 0)
	{
		unsigned nBase = m_nLogTotalLines - m_nLogLineCount;
		unsigned nFirst = nBase + m_nLogTopLine + 1;
		unsigned nLast = nBase + m_nLogTopLine + nRows;
		if (nLast > m_nLogTotalLines)
		{
			nLast = m_nLogTotalLines;
		}

		snprintf (Footer, sizeof Footer,
			  "Up/Down  Left/Right  Esc=back  %u-%u/%u",
			  nFirst, nLast, m_nLogTotalLines);
	}
	else
	{
		snprintf (Footer, sizeof Footer, "Up/Down  Left/Right  Esc=back");
	}

	DrawFooter (Footer);
}

void CAtariMenu::BrowserAddFilterChar (char c)
{
	if (m_nBrowseSearchLength + 1 >= sizeof m_BrowseSearch)
	{
		return;
	}

	m_BrowseSearch[m_nBrowseSearchLength++] = c;
	m_BrowseSearch[m_nBrowseSearchLength] = '\0';

	BrowserRebuildView ();
	BrowserResetSelection ();
}

void CAtariMenu::BrowserRemoveFilterChar (void)
{
	if (m_nBrowseSearchLength == 0)
	{
		return;
	}

	m_BrowseSearch[--m_nBrowseSearchLength] = '\0';

	BrowserRebuildView ();
	BrowserResetSelection ();
}

void CAtariMenu::BrowserClearFilter (void)
{
	if (m_nBrowseSearchLength == 0)
	{
		return;
	}

	m_nBrowseSearchLength = 0;
	m_BrowseSearch[0] = '\0';

	BrowserRebuildView ();
	BrowserResetSelection ();
}

void CAtariMenu::ActivateMainShortcut (char c)
{
	char wanted = c;
	if (wanted >= 'a' && wanted <= 'z')
	{
		wanted = (char) (wanted - 'a' + 'A');
	}

	for (unsigned i = 0; i < MainItemCount; i++)
	{
		if (MainShortcuts[i] == 0)
		{
			continue;
		}

		char shortcut = MainShortcuts[i];
		if (shortcut >= 'a' && shortcut <= 'z')
		{
			shortcut = (char) (shortcut - 'a' + 'A');
		}

		if (shortcut == wanted)
		{
			m_nSelected = i;
			m_bBackSelected = FALSE;
			ActivateSelection ();
			return;
		}
	}
}

void CAtariMenu::BrowserResetSelection (void)
{
	m_nBrowseTop = 0;
	m_nBrowserSelected = 0;
	m_bBrowserBackSelected = m_nBrowserViewCount == 0;
}

void CAtariMenu::BrowserEnterDirectory (void)
{
	if (m_pStorage == 0)
	{
		return;
	}

	const char *pEntry = BrowserEntry ();
	if (pEntry == 0 || pEntry[0] != '/')
	{
		return;
	}

	// The listing marks directories with a leading '/', which is stripped
	// again here to build the child path.
	char Name[STORAGE_NAME_MAX];
	char NewDirectory[SETTINGS_PATH_MAX];

	CopyText (Name, pEntry + 1, sizeof Name);

	CAtariStorage::MakePath (NewDirectory, sizeof NewDirectory,
				 m_BrowseDirectory, Name);

	CopyText (m_BrowseDirectory, NewDirectory, sizeof m_BrowseDirectory);

	m_nBrowseSearchLength = 0;
	m_BrowseSearch[0] = '\0';

	ListBrowserDirectory ();
	ClearPendingErase (TRUE);
	BrowserResetSelection ();
}

/*
 * Moves the browser up one directory, or reports that it could not.
 *
 * Going up is not always possible: a volume root such as "USB:" has no parent.
 * When there is nowhere to go the caller leaves the browser rather than staying
 * put, so that Escape always does something visible.
 *
 * \return TRUE if the listing now shows the parent directory
 */
boolean CAtariMenu::AtBrowserRoot (void) const
{
	if (m_pStorage == 0)
	{
		return FALSE;
	}

	if (   m_BrowseTarget == BrowseDisk1 || m_BrowseTarget == BrowseDisk2
	    || m_BrowseTarget == BrowseDisk3 || m_BrowseTarget == BrowseDisk4
	    || m_BrowseTarget == BrowseCartridge
	    || m_BrowseTarget == BrowseCassette
	    || m_BrowseTarget == BrowseExecutable)
	{
		return SamePath (m_BrowseDirectory, m_pStorage->GetUserBase ());
	}

	if (   m_BrowseTarget == BrowseSnapshotLoad
	    || m_BrowseTarget == BrowseSnapshotSave
	    || m_BrowseTarget == BrowseSnapshotErase)
	{
		return SamePath (m_BrowseDirectory,
				 m_pStorage->GetSystemDirectory ());
	}

	return FALSE;
}

void CAtariMenu::BrowserMovePage (int nDelta)
{
	if (m_pStorage == 0)
	{
		return;
	}

	ClearPendingErase (TRUE);

	unsigned nCount = m_nBrowserViewCount;
	if (nCount == 0)
	{
		m_bBrowserBackSelected = TRUE;
		m_nBrowserSelected = 0;
		m_nBrowseTop = 0;
		return;
	}

	unsigned nRows = m_nVisibleRows > 0 ? m_nVisibleRows - 1 : 0;
	if (nRows == 0)
	{
		nRows = 1;
	}

	if (nDelta < 0)
	{
		if (m_bBrowserBackSelected)
		{
			return;
		}

		if (m_nBrowserSelected < nRows)
		{
			m_bBrowserBackSelected = TRUE;
			m_nBrowseTop = 0;
			return;
		}

		m_nBrowserSelected -= nRows;
	}
	else
	{
		if (m_bBrowserBackSelected)
		{
			m_bBrowserBackSelected = FALSE;
			m_nBrowserSelected = 0;
			m_nBrowseTop = 0;
			return;
		}

		if (m_nBrowserSelected + nRows >= nCount)
		{
			m_nBrowserSelected = nCount - 1;
		}
		else
		{
			m_nBrowserSelected += nRows;
		}
	}

	m_nBrowseTop = (m_nBrowserSelected / nRows) * nRows;
}

void CAtariMenu::BrowserBack (void)
{
	ClearPendingErase (TRUE);

	if (!BrowserGoUp ())
	{
		ReturnToParentOrOpen (BrowseOrigin (m_BrowseTarget));
	}
}

boolean CAtariMenu::BrowserGoUp (void)
{
	if (m_pStorage == 0)
	{
		return FALSE;
	}

	/*
	 * Media browsers never leave the user volume.  Snapshot browsers never
	 * leave the system directory: Escape from a subdirectory returns to that
	 * directory, and Escape from it leaves for the snapshot screen rather than
	 * showing SD:/ or whatever is above it.
	 */
	if (AtBrowserRoot ())
	{
		return FALSE;
	}

	if (!CAtariStorage::TruncateToParent (m_BrowseDirectory))
	{
		return FALSE;
	}

	m_nBrowseSearchLength = 0;
	m_BrowseSearch[0] = '\0';

	/*
	 * A directory that lists nothing is not somewhere the user can be: it is
	 * either a volume that failed to mount, or a directory that has since been
	 * removed.  Walk up until the listing is non-empty or the browser's own
	 * root is reached, with a bound so that a volume which never lists cannot
	 * spin here.
	 */
	for (unsigned nAttempt = 0; nAttempt < 16; nAttempt++)
	{
		ListBrowserDirectory ();
		if (m_nBrowserViewCount > 0)
		{
			break;
		}
		if (AtBrowserRoot ())
		{
			break;
		}
		if (!CAtariStorage::TruncateToParent (m_BrowseDirectory))
		{
			break;
		}
	}

	ClearPendingErase (TRUE);
	BrowserResetSelection ();

	return TRUE;
}

void CAtariMenu::BrowserChoose (void)
{
	if (m_pStorage == 0)
	{
		return;
	}

	if (m_bBrowserBackSelected)
	{
		BrowserBack ();
		return;
	}

	const char *pEntry = BrowserEntry ();
	if (pEntry == 0)
	{
		return;
	}

	/*
	 * The erase screen is the one place where choosing a file does not mount or
	 * load it, so it is handled before the rest: the confirmation it needs is
	 * the same state the Delete key uses, and BrowserErase() owns it.
	 */
	if (   m_BrowseTarget == BrowseSnapshotErase
	    && pEntry[0] != '/')
	{
		BrowserErase ();

		return;
	}

	if (m_pHost == 0)
	{
		return;
	}

	ClearPendingErase (TRUE);

	if (pEntry[0] == '/')
	{
		BrowserEnterDirectory ();
		return;
	}

	char Path[SETTINGS_PATH_MAX];
	CAtariStorage::MakePath (Path, sizeof Path, m_BrowseDirectory, pEntry);

	boolean bOK = FALSE;

	switch (m_BrowseTarget)
	{
	case BrowseDisk1:
	case BrowseDisk2:
	case BrowseDisk3:
	case BrowseDisk4:
		{
			int nDrive = m_BrowseTarget - BrowseDisk1;
			bOK = m_pHost->MountDisk (nDrive + 1, Path,
						  m_pSettings->DiskReadOnly[nDrive]);
			if (bOK)
			{
				CopyText (m_pSettings->DiskPath[nDrive], Path, SETTINGS_PATH_MAX);
				m_pSettings->DiskReadOnly[nDrive] =
					m_pHost->DiskIsReadOnly (nDrive + 1) ? TRUE : FALSE;
			}
		}
		break;

	case BrowseCartridge:
		bOK = m_pHost->MountCartridge (Path);
		if (bOK)
		{
			CopyText (m_pSettings->CartridgePath, Path, SETTINGS_PATH_MAX);
		}
		break;

	case BrowseCassette:
		bOK = m_pHost->MountCassette (Path, m_pSettings->bCassetteReadOnly);
		if (bOK)
		{
			CopyText (m_pSettings->CassettePath, Path, SETTINGS_PATH_MAX);
		}
		break;

	case BrowseExecutable:
		bOK = m_pHost != 0 && m_pHost->LoadExecutable (Path);
		break;

	case BrowseSnapshotLoad:
		bOK = m_pHost->LoadSnapshot (Path);
		if (bOK)
		{
			CopyText (m_SnapshotPath, Path, SETTINGS_PATH_MAX);
		}
		break;

	case BrowseSnapshotSave:
		bOK = m_pHost->SaveSnapshot (Path);
		if (bOK)
		{
			CopyText (m_SnapshotPath, Path, SETTINGS_PATH_MAX);
		}
		break;

	default:
		break;
	}

	/*
	 * An executable is queued, not loaded here: BINLOAD performs a cold
	 * start, which must happen after the OSD has released the machine.
	 */
	if (bOK && m_BrowseTarget == BrowseExecutable)
	{
		ExitMenu (ExitClose);
		return;
	}

	// Remember where the user was browsing, for next time.
	if (   m_BrowseTarget != BrowseSnapshotLoad
	    && m_BrowseTarget != BrowseSnapshotSave
	    && m_BrowseTarget != BrowseSnapshotErase)
	{
		CopyText (m_pSettings->UserDirectory, m_BrowseDirectory, SETTINGS_PATH_MAX);
	}

	if (bOK)
	{
		/*
		 * A tape that needs the other SIO mode replaces "Loaded" with what has to
		 * happen next: the mode is fixed when the machine is built, so a power
		 * cycle is the only way to load it.  Leaving the menu performs that cycle
		 * -- see ExitMenu().
		 */
		const char *pNotice = m_pHost != 0
				    ? m_pHost->GetCassetteModeMessage () : 0;

		/*
		 * A snapshot can load and still leave something behind: an image it names
		 * that is no longer on the card.  Its own notice outranks the tape one,
		 * because the image was just dropped from the menu and the user needs to
		 * know why that drive is empty.
		 */
		if (m_BrowseTarget == BrowseSnapshotLoad && m_pHost != 0)
		{
			const char *pSnapshotNotice = m_pHost->GetSnapshotNotice ();

			if (pSnapshotNotice != 0 && pSnapshotNotice[0] != '\0')
			{
				pNotice = pSnapshotNotice;
			}
		}

		if (pNotice != 0)
		{
			snprintf (m_Message, sizeof m_Message, "%s", pNotice);
		}
		else
		{
			snprintf (m_Message, sizeof m_Message, "Loaded %s", pEntry);
		}

		m_nMessageFrames = MESSAGE_FRAMES;
		SaveSettings ();

		/*
		 * Loading a snapshot is a completed action, like loading an
		 * executable: close the whole OSD so the restored machine is visible
		 * immediately.  A failed load stays on this screen with the error.
		 */
		if (m_BrowseTarget == BrowseSnapshotLoad)
		{
			ExitMenu (ExitClose);
			return;
		}

		ReturnToParentOrOpen (BrowseOrigin (m_BrowseTarget));
	}
	else
	{
		if (m_BrowseTarget == BrowseExecutable)
		{
			CopyText (m_Message, "Not an Atari executable",
				  sizeof m_Message);
		}
		else
		{
			snprintf (m_Message, sizeof m_Message, "Failed: %s",
				  m_pHost->GetLastError ());
		}
		m_nMessageFrames = MESSAGE_FRAMES;
	}
}

void CAtariMenu::ClearPendingErase (boolean bHideMessage)
{
	if (m_ErasePath[0] == '\0' && m_nEraseFrames == 0)
	{
		return;
	}

	m_ErasePath[0] = '\0';
	m_nEraseFrames = 0;

	/*
	 * While an erasure is pending the message is the question, so hiding it is
	 * what "cancelled" has to look like: leaving it on screen after the key
	 * that cancelled it would leave the user staring at a prompt whose action
	 * has already been abandoned.
	 */
	if (bHideMessage)
	{
		m_Message[0] = '\0';
		m_nMessageFrames = 0;
	}
}

/*
 * Erases the highlighted snapshot.
 *
 * The first press only asks; the second removes the file.  Return and Delete
 * both mean "this one" on this screen, so either can answer the question, and
 * the wording does not name a key.  The question is kept open for one message
 * lifetime, so a press much later in the same place starts again rather than
 * removing something the user no longer has in mind.
 */
void CAtariMenu::BrowserErase (void)
{
	if (m_pStorage == 0)
	{
		return;
	}

	if (m_bBrowserBackSelected)
	{
		ClearPendingErase (TRUE);
		return;
	}

	const char *pEntry = BrowserEntry ();
	if (pEntry == 0 || pEntry[0] == '/')
	{
		/* Nothing to remove, or a directory: leave the question closed. */
		ClearPendingErase (TRUE);

		return;
	}

	/*
	 * Copied because the listing is rebuilt below, which overwrites the name
	 * the entry pointer points into.
	 */
	char Name[STORAGE_NAME_MAX];
	CopyText (Name, pEntry, sizeof Name);

	char Path[SETTINGS_PATH_MAX];
	CAtariStorage::MakePath (Path, sizeof Path, m_BrowseDirectory, Name);

	if (strcmp (Path, m_ErasePath) != 0)
	{
		CopyText (m_ErasePath, Path, sizeof m_ErasePath);
		m_nEraseFrames = MESSAGE_FRAMES;

		snprintf (m_Message, sizeof m_Message,
			  "Erase %s? Press again to confirm", Name);
		m_nMessageFrames = MESSAGE_FRAMES;

		return;
	}

	ClearPendingErase (FALSE);

	if (!CAtariStorage::Remove (Path))
	{
		snprintf (m_Message, sizeof m_Message, "Could not erase %s", Name);
		m_nMessageFrames = MESSAGE_FRAMES;

		return;
	}

	if (SamePath (m_SnapshotPath, Path))
	{
		m_SnapshotPath[0] = '\0';
	}

	ListBrowserDirectory ();

	/*
	 * The listing shrank by one, so the highlight may now be past the end.
	 * Leaving it where it is puts it on the row that followed the erased file,
	 * which is where the user is looking.
	 */
	unsigned nCount = m_nBrowserViewCount;
	m_bBrowserBackSelected = nCount == 0;
	if (m_bBrowserBackSelected)
	{
		m_nBrowserSelected = 0;
		m_nBrowseTop = 0;
	}
	else
	{
		if (m_nBrowserSelected >= nCount)
		{
			m_nBrowserSelected = nCount - 1;
		}
		if (m_nBrowseTop > m_nBrowserSelected)
		{
			m_nBrowseTop = m_nBrowserSelected;
		}
	}

	snprintf (m_Message, sizeof m_Message, "Erased %s", Name);
	m_nMessageFrames = MESSAGE_FRAMES;
}

/* ---------------------------------------------------------------------------
 * Settings persistence
 * ------------------------------------------------------------------------- */

void CAtariMenu::SaveSettings (void)
{
	m_bSavePending = FALSE;

	if (m_pStorage == 0 || m_pSettings == 0 || m_SettingsPath[0] == '\0')
	{
		return;
	}

	if (!Settings_Save (*m_pStorage, m_SettingsPath, *m_pSettings))
	{
		// The path can be longer than the message buffer, so it is not
		// included; the log has it.
		CopyText (m_Message, "Could not save the settings file; see the log",
			  sizeof m_Message);
		m_nMessageFrames = MESSAGE_FRAMES;
	}
}

/* ---------------------------------------------------------------------------
 * USB key-binding editor
 * ------------------------------------------------------------------------- */

static const char KeyEditorTemplate[] =
	"# usbkeys.cfg - custom USB keyboard bindings\n"
	"# Example: U(F11)=A(Joy_OnOff) assigns F11 to turning keyboard joystick on and off\n";

static unsigned KeyEditorLineStart (const char *pText, unsigned nCursor)
{
	while (nCursor > 0 && pText[nCursor - 1] != '\n')
	{
		nCursor--;
	}

	return nCursor;
}

static unsigned KeyEditorLineEnd (const char *pText, unsigned nLength,
				  unsigned nStart)
{
	while (nStart < nLength && pText[nStart] != '\n')
	{
		nStart++;
	}

	return nStart;
}

unsigned CAtariMenu::KeyEditorRows (void) const
{
	unsigned nAvailable = m_Layout.Viewport.Height > m_nItemTop
			      + m_nMessageOffset
			    ? m_Layout.Viewport.Height - m_nItemTop
			      - m_nMessageOffset : 0;
	unsigned nRows = nAvailable / m_Layout.nLineHeight;

	return nRows > 0 ? nRows : 1;
}

unsigned CAtariMenu::KeyEditorColumns (void) const
{
	unsigned nCharWidth = m_pVideo != 0 ? m_pVideo->GetTextWidth () : 8;

	if (nCharWidth == 0)
	{
		nCharWidth = 8;
	}

	unsigned nGutter = 5 * nCharWidth;
	unsigned nAvailable = m_Layout.Viewport.Width > 2 * m_Layout.nInset
			      + nGutter
			    ? m_Layout.Viewport.Width - 2 * m_Layout.nInset
			      - nGutter : 0;
	unsigned nColumns = nAvailable / nCharWidth;

	return nColumns > 0 ? nColumns : 1;
}

void CAtariMenu::KeyEditorEnsureCursorVisible (void)
{
	const char *pText = CUSBKeyMapFile::Text ();
	unsigned nLine = 0;
	unsigned nLineStart = 0;

	for (unsigned i = 0; i < m_nKeyEditorCursor; i++)
	{
		if (pText[i] == '\n')
		{
			nLine++;
			nLineStart = i + 1;
		}
	}

	unsigned nRows = KeyEditorRows ();
	if (nLine < m_nKeyEditorTopLine)
	{
		m_nKeyEditorTopLine = nLine;
	}
	else if (nLine >= m_nKeyEditorTopLine + nRows)
	{
		m_nKeyEditorTopLine = nLine - nRows + 1;
	}

	unsigned nColumn = m_nKeyEditorCursor - nLineStart;
	unsigned nColumns = KeyEditorColumns ();

	if (nColumn < m_nKeyEditorLeftColumn)
	{
		m_nKeyEditorLeftColumn = nColumn;
	}
	else if (nColumn >= m_nKeyEditorLeftColumn + nColumns)
	{
		m_nKeyEditorLeftColumn = nColumn - nColumns + 1;
	}
}

void CAtariMenu::KeyEditorResetColumn (void)
{
	const char *pText = CUSBKeyMapFile::Text ();
	unsigned nStart = KeyEditorLineStart (pText, m_nKeyEditorCursor);
	m_nKeyEditorDesiredColumn = m_nKeyEditorCursor - nStart;
}

void CAtariMenu::KeyEditorMoveVertical (int nDelta)
{
	const char *pText = CUSBKeyMapFile::Text ();
	unsigned nStart = KeyEditorLineStart (pText, m_nKeyEditorCursor);

	if (nDelta < 0)
	{
		if (nStart == 0)
		{
			return;
		}

		unsigned nPreviousEnd = nStart - 1;
		unsigned nPreviousStart = KeyEditorLineStart (pText,
							     nPreviousEnd);
		unsigned nColumn = m_nKeyEditorDesiredColumn;
		if (nColumn > nPreviousEnd - nPreviousStart)
		{
			nColumn = nPreviousEnd - nPreviousStart;
		}
		m_nKeyEditorCursor = nPreviousStart + nColumn;
	}
	else
	{
		unsigned nEnd = KeyEditorLineEnd (pText, m_nKeyEditorLength,
						 nStart);
		if (nEnd >= m_nKeyEditorLength)
		{
			return;
		}

		unsigned nNextStart = nEnd + 1;
		unsigned nNextEnd = KeyEditorLineEnd (pText,
						     m_nKeyEditorLength,
						     nNextStart);
		unsigned nColumn = m_nKeyEditorDesiredColumn;
		if (nColumn > nNextEnd - nNextStart)
		{
			nColumn = nNextEnd - nNextStart;
		}
		m_nKeyEditorCursor = nNextStart + nColumn;
	}

	KeyEditorEnsureCursorVisible ();
}

void CAtariMenu::KeyEditorMovePage (int nDelta)
{
	unsigned nRows = KeyEditorRows ();

	for (unsigned i = 0; i < nRows; i++)
	{
		KeyEditorMoveVertical (nDelta);
	}
}

void CAtariMenu::KeyEditorInsert (char c)
{
	if (m_nKeyEditorLength >= USB_KEYMAP_MAX_FILE)
	{
		snprintf (m_Message, sizeof m_Message,
			  "usbkeys.cfg is limited to %u bytes",
			  (unsigned) USB_KEYMAP_MAX_FILE);
		m_nMessageFrames = MESSAGE_FRAMES;
		return;
	}

	char *pText = CUSBKeyMapFile::Text ();
	memmove (pText + m_nKeyEditorCursor + 1,
		 pText + m_nKeyEditorCursor,
		 m_nKeyEditorLength - m_nKeyEditorCursor + 1);
	pText[m_nKeyEditorCursor++] = c;
	m_nKeyEditorLength++;
	m_bKeyEditorDirty = TRUE;
	KeyEditorResetColumn ();
	KeyEditorEnsureCursorVisible ();
}

void CAtariMenu::KeyEditorApply (TKeyEditorRepeat Repeat)
{
	char *pText = CUSBKeyMapFile::Text ();

	switch (Repeat)
	{
	case KeyEditorRepeatLeft:
		if (m_nKeyEditorCursor > 0)
		{
			m_nKeyEditorCursor--;
		}
		KeyEditorResetColumn ();
		break;

	case KeyEditorRepeatRight:
		if (m_nKeyEditorCursor < m_nKeyEditorLength)
		{
			m_nKeyEditorCursor++;
		}
		KeyEditorResetColumn ();
		break;

	case KeyEditorRepeatUp:
		KeyEditorMoveVertical (-1);
		break;

	case KeyEditorRepeatDown:
		KeyEditorMoveVertical (1);
		break;

	case KeyEditorRepeatLineStart:
		m_nKeyEditorCursor = KeyEditorLineStart (pText,
							m_nKeyEditorCursor);
		m_nKeyEditorDesiredColumn = 0;
		break;

	case KeyEditorRepeatLineEnd:
		{
			unsigned nStart = KeyEditorLineStart (
				pText, m_nKeyEditorCursor);
			m_nKeyEditorCursor = KeyEditorLineEnd (
				pText, m_nKeyEditorLength, nStart);
			m_nKeyEditorDesiredColumn = m_nKeyEditorCursor - nStart;
		}
		break;

	case KeyEditorRepeatPageUp:
		KeyEditorMovePage (-1);
		break;

	case KeyEditorRepeatPageDown:
		KeyEditorMovePage (1);
		break;

	case KeyEditorRepeatBackspace:
		if (m_nKeyEditorCursor > 0)
		{
			memmove (pText + m_nKeyEditorCursor - 1,
				 pText + m_nKeyEditorCursor,
				 m_nKeyEditorLength - m_nKeyEditorCursor + 1);
			m_nKeyEditorCursor--;
			m_nKeyEditorLength--;
			m_bKeyEditorDirty = TRUE;
			KeyEditorResetColumn ();
		}
		break;

	case KeyEditorRepeatDelete:
		if (m_nKeyEditorCursor < m_nKeyEditorLength)
		{
			memmove (pText + m_nKeyEditorCursor,
				 pText + m_nKeyEditorCursor + 1,
				 m_nKeyEditorLength - m_nKeyEditorCursor);
			m_nKeyEditorLength--;
			m_bKeyEditorDirty = TRUE;
			KeyEditorResetColumn ();
		}
		break;

	default:
		return;
	}

	KeyEditorEnsureCursorVisible ();
}

void CAtariMenu::KeyEditorArmRepeat (TKeyEditorRepeat Repeat)
{
	m_nKeyEditorRepeat = Repeat;
	m_nRepeatIntervalMs = MENU_REPEAT_INTERVAL_MS;
	m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
			 + MSEC2HZ (MENU_REPEAT_DELAY_MS);
}

void CAtariMenu::KeyEditorRequestExit (void)
{
	m_nKeyEditorRepeat = KeyEditorRepeatNone;

	if (m_bKeyEditorPrompt)
	{
		m_bKeyEditorPrompt = FALSE;
		return;
	}

	if (!m_bKeyEditorDirty)
	{
		ReturnToParent ();
		return;
	}

	m_bKeyEditorPrompt = TRUE;
	m_nKeyEditorPromptChoice = KeyEditorPromptContinue;
}

void CAtariMenu::KeyEditorExecutePrompt (void)
{
	switch (m_nKeyEditorPromptChoice)
	{
	case KeyEditorPromptSave:
		{
			CUSBKeyMap::TValidationError Error;

			if (!CUSBKeyMap::Get ().Validate (
				CUSBKeyMapFile::Text (), &Error))
			{
				m_bKeyEditorPrompt = FALSE;
				m_nKeyEditorRepeat = KeyEditorRepeatNone;
				snprintf (m_Message, sizeof m_Message,
					  "Line %u: %s",
					  Error.nLine, Error.Message);
				m_nMessageFrames = MESSAGE_FRAMES;

				const char *pText = CUSBKeyMapFile::Text ();
				unsigned nTarget = Error.nLine > 0
						 ? Error.nLine - 1 : 0;
				unsigned nPos = 0;
				for (unsigned i = 0; i < nTarget; i++)
				{
					while (   nPos < m_nKeyEditorLength
					       && pText[nPos] != '\n')
					{
						nPos++;
					}
					if (nPos < m_nKeyEditorLength)
					{
						nPos++;
					}
				}
				m_nKeyEditorCursor = nPos;
				m_nKeyEditorDesiredColumn = 0;
				m_nKeyEditorTopLine = nTarget;
				KeyEditorEnsureCursorVisible ();
				return;
			}

			char Path[SETTINGS_PATH_MAX];
			m_pStorage->MakeSystemPath (Path, sizeof Path,
						    USB_KEYMAP_FILE_NAME);
			if (!CUSBKeyMapFile::Save (Path, m_nKeyEditorLength))
			{
				m_bKeyEditorPrompt = FALSE;
				m_nKeyEditorRepeat = KeyEditorRepeatNone;
				CopyText (m_Message,
					  "Could not save usbkeys.cfg",
					  sizeof m_Message);
				m_nMessageFrames = MESSAGE_FRAMES;
				return;
			}

			m_bKeyEditorPrompt = FALSE;
			m_nKeyEditorRepeat = KeyEditorRepeatNone;
			m_bKeyEditorDirty = FALSE;
			CopyText (m_Message,
				  "Saved usbkeys.cfg - restart Pi to apply",
				  sizeof m_Message);
			m_nMessageFrames = MESSAGE_FRAMES;
			ReturnToParent ();
		}
		break;

	case KeyEditorPromptDiscard:
		m_bKeyEditorPrompt = FALSE;
		m_nKeyEditorRepeat = KeyEditorRepeatNone;
		m_bKeyEditorDirty = FALSE;
		ReturnToParent ();
		break;

	case KeyEditorPromptContinue:
	default:
		m_bKeyEditorPrompt = FALSE;
		break;
	}
}

void CAtariMenu::OpenKeyEditor (void)
{
	if (m_pStorage == 0)
	{
		return;
	}

	char Path[SETTINGS_PATH_MAX];
	m_pStorage->MakeSystemPath (Path, sizeof Path, USB_KEYMAP_FILE_NAME);

	TUsbKeyMapFileInfo Info;
	unsigned nLength = CUSBKeyMapFile::Load (Path, &Info);

	m_Message[0] = '\0';
	m_nMessageFrames = 0;

	if (Info.bTooLarge || Info.bReadError || Info.bHasNul)
	{
		if (Info.bTooLarge)
		{
			snprintf (m_Message, sizeof m_Message,
				  "usbkeys.cfg is larger than %u bytes",
				  (unsigned) USB_KEYMAP_MAX_FILE);
		}
		else if (Info.bHasNul)
		{
			CopyText (m_Message,
				  "usbkeys.cfg contains a NUL byte",
				  sizeof m_Message);
		}
		else
		{
			CopyText (m_Message, "Could not read usbkeys.cfg",
				  sizeof m_Message);
		}
		m_nMessageFrames = MESSAGE_FRAMES;
		return;
	}

	char *pText = CUSBKeyMapFile::Text ();
	if (!Info.bExists)
	{
		CopyText (pText, KeyEditorTemplate, USB_KEYMAP_MAX_FILE + 1);
		nLength = (unsigned) strlen (pText);
	}
	else
	{
		/* Save always uses LF; keep the editable buffer in the same form. */
		unsigned nOut = 0;
		for (unsigned i = 0; i < nLength; i++)
		{
			if (   pText[i] == '\r' && i + 1 < nLength
			    && pText[i + 1] == '\n')
			{
				continue;
			}
			pText[nOut++] = pText[i];
		}
		pText[nOut] = '\0';
		nLength = nOut;
	}

	OpenScreen (ScreenKeyBindings);
	m_nKeyEditorLength = nLength;
	m_nKeyEditorCursor = 0;
	m_nKeyEditorTopLine = 0;
	m_nKeyEditorLeftColumn = 0;
	m_nKeyEditorDesiredColumn = 0;
	m_nKeyEditorRepeat = KeyEditorRepeatNone;
	m_bKeyEditorPrompt = FALSE;
	m_bKeyEditorDirty = FALSE;

	if (!Info.bExists)
	{
		CopyText (m_Message,
			  "No usbkeys.cfg - built-in mapping active",
			  sizeof m_Message);
		m_nMessageFrames = MESSAGE_FRAMES;
	}
}

boolean CAtariMenu::HandleKeyEditorEvent (int nKey, boolean bPressed,
					   boolean bShift, boolean bControl,
					   char c)
{
	(void) bControl;

	if (!bPressed)
	{
		boolean bMatches = FALSE;
		switch (m_nKeyEditorRepeat)
		{
		case KeyEditorRepeatLeft:
			bMatches = nKey == ATARI_KEY_LEFT; break;
		case KeyEditorRepeatLineStart:
			bMatches = nKey == ATARI_KEY_LEFT; break;
		case KeyEditorRepeatRight:
			bMatches = nKey == ATARI_KEY_RIGHT; break;
		case KeyEditorRepeatLineEnd:
			bMatches = nKey == ATARI_KEY_RIGHT; break;
		case KeyEditorRepeatUp:
		case KeyEditorRepeatPageUp:
			bMatches = nKey == ATARI_KEY_UP; break;
		case KeyEditorRepeatDown:
		case KeyEditorRepeatPageDown:
			bMatches = nKey == ATARI_KEY_DOWN; break;
		case KeyEditorRepeatBackspace:
			bMatches = nKey == ATARI_KEY_BACKSPACE; break;
		case KeyEditorRepeatDelete:
			bMatches = nKey == ATARI_KEY_DELETE_CHAR; break;
		default:
			break;
		}

		if (bMatches)
		{
			m_nKeyEditorRepeat = KeyEditorRepeatNone;
		}
		return TRUE;
	}

	m_Message[0] = '\0';
	m_nMessageFrames = 0;

	if (m_bKeyEditorPrompt)
	{
		if (nKey == ATARI_KEY_ESCAPE)
		{
			m_bKeyEditorPrompt = FALSE;
		}
		else if (nKey == ATARI_KEY_UP)
		{
			m_nKeyEditorPromptChoice = (m_nKeyEditorPromptChoice + 2) % 3;
		}
		else if (nKey == ATARI_KEY_DOWN)
		{
			m_nKeyEditorPromptChoice = (m_nKeyEditorPromptChoice + 1) % 3;
		}
		else if (nKey == ATARI_KEY_RETURN)
		{
			KeyEditorExecutePrompt ();
		}

		return TRUE;
	}

	if (nKey == ATARI_KEY_ESCAPE)
	{
		KeyEditorRequestExit ();
		return TRUE;
	}

	if (c == 8)
	{
		KeyEditorApply (KeyEditorRepeatBackspace);
		KeyEditorArmRepeat (KeyEditorRepeatBackspace);
		return TRUE;
	}

	if (c >= 32 && c < 127)
	{
		m_nKeyEditorRepeat = KeyEditorRepeatNone;
		KeyEditorInsert (c);
		return TRUE;
	}

	TKeyEditorRepeat Repeat = KeyEditorRepeatNone;
	if (nKey == ATARI_KEY_LEFT)
	{
		Repeat = bShift ? KeyEditorRepeatLineStart
				: KeyEditorRepeatLeft;
	}
	else if (nKey == ATARI_KEY_RIGHT)
	{
		Repeat = bShift ? KeyEditorRepeatLineEnd
				: KeyEditorRepeatRight;
	}
	else if (nKey == ATARI_KEY_UP)
	{
		Repeat = bShift ? KeyEditorRepeatPageUp
				: KeyEditorRepeatUp;
	}
	else if (nKey == ATARI_KEY_DOWN)
	{
		Repeat = bShift ? KeyEditorRepeatPageDown
				: KeyEditorRepeatDown;
	}
	else if (nKey == ATARI_KEY_DELETE_CHAR)
	{
		Repeat = KeyEditorRepeatDelete;
	}

	if (Repeat != KeyEditorRepeatNone)
	{
		KeyEditorApply (Repeat);
		KeyEditorArmRepeat (Repeat);
		return TRUE;
	}

	m_nKeyEditorRepeat = KeyEditorRepeatNone;

	if (nKey == ATARI_KEY_RETURN)
	{
		KeyEditorInsert ('\n');
		return TRUE;
	}

	if (nKey == ATARI_KEY_TAB)
	{
		if (m_nKeyEditorLength + 2 > USB_KEYMAP_MAX_FILE)
		{
			snprintf (m_Message, sizeof m_Message,
				  "usbkeys.cfg is limited to %u bytes",
				  (unsigned) USB_KEYMAP_MAX_FILE);
			m_nMessageFrames = MESSAGE_FRAMES;
			return TRUE;
		}
		KeyEditorInsert (' ');
		KeyEditorInsert (' ');
		return TRUE;
	}

	return TRUE;
}

/* ---------------------------------------------------------------------------
 * Key handling
 * ------------------------------------------------------------------------- */

boolean CAtariMenu::HandleKeyEvent (int nKey, boolean bPressed, boolean bShift,
				    boolean bControl, char c)
{
	if (!m_bOpen)
	{
		return FALSE;
	}

	if (m_Screen == ScreenMonitor)
	{
		if (m_pMonitor != 0)
		{
			boolean bTrap = m_pMonitor->IsTrapSession ();
			m_pMonitor->HandleKeyEvent (nKey, bPressed, bShift,
						    bControl, c);

			/*
			 * A trap Monitor is driven by the kernel's nested UI loop,
			 * which owns the transition back to execution.  Only a
			 * Monitor opened from the OSD closes the OSD here.
			 */
			if (bTrap)
			{
				return TRUE;
			}

			if (m_pMonitor->ConsumeGoRequest ())
			{
				boolean bSuppressOsdLog = m_bSuppressOsdLog;
				m_bSuppressOsdLog = TRUE;
				ExitMenu (ExitClose);
				m_bSuppressOsdLog = bSuppressOsdLog;
				return TRUE;
			}
			if (m_pMonitor->ConsumeQuitRequest ())
			{
				if (m_bShortcutSession)
				{
					ExitMenu (ExitClose);
				}
				else
				{
					ReturnToParentOrOpen (ScreenMachine);
				}
				return TRUE;
			}
		}
		return TRUE;
	}

	if (m_Screen == ScreenFileManager)
	{
		boolean bHandled = m_FileManager.HandleKeyEvent (
			nKey, bPressed, bShift, bControl, c);
		if (!m_FileManager.IsOpen ())
		{
			if (m_bShortcutSession)
			{
				ExitMenu (ExitClose);
			}
			else
			{
				ReturnToParentOrOpen (ScreenOther);
			}
		}
		return bHandled;
	}

	if (m_Screen == ScreenKeyBindings)
	{
		return HandleKeyEditorEvent (nKey, bPressed, bShift, bControl, c);
	}

	if (m_bRewindPrompt)
	{
		if (bPressed)
		{
			HandleCassetteRewindKey (nKey, c);
		}

		return TRUE;
	}

	/*
	 * A printable character is browser search input, not a menu key.  It can
	 * arrive only while the browser has enabled text input, but ignore any that
	 * was already queued when the browser closed.
	 */
	if (bPressed && c != 0)
	{
		ClearPendingErase (TRUE);

		if (m_Screen == ScreenBrowse)
		{
			if (c == 8)
			{
				BrowserRemoveFilterChar ();
			}
			else
			{
				BrowserAddFilterChar (c);
			}
		}
		else if (m_Screen == ScreenMain)
		{
			/*
			 * S and L keep their existing snapshot meaning.  The remaining
			 * printable keys are sparse main-menu shortcuts.
			 */
			if (c == 'S' || c == 's')
			{
				if (SaveCurrentSnapshot ())
				{
					ExitMenu (ExitClose);
				}
			}
			else if (c == 'L' || c == 'l')
			{
				if (LoadLastSnapshot ())
				{
					ExitMenu (ExitClose);
				}
			}
			else
			{
				ActivateMainShortcut (c);
			}
		}

		return TRUE;
	}

	if (nKey == ATARI_KEY_NONE)
	{
		return FALSE;
	}

	/*
	 * The reset shortcut follows usbkeys.cfg.  While the menu is open the
	 * keyboard hands the effective reset stroke here, so close through
	 * ExitMenu() -- which also handles a cassette-mode mismatch and reports
	 * a failed power cycle -- and run the same action as the Warm reset and
	 * Power cycle rows.
	 */
	if (nKey == ATARI_KEY_WARMSTART)
	{
		if (bPressed)
		{
			ExitMenu (bShift ? ExitPowerCycle : ExitWarmReset);
		}

		return TRUE;
	}

	if (!bPressed)
	{
		if (nKey == m_nRepeatKey)
		{
			m_nRepeatKey = ATARI_KEY_NONE;
			if (m_bSavePending)
			{
				SaveSettings ();
			}
		}

		return TRUE;
	}

	if (m_bSavePending && nKey != m_nRepeatKey)
	{
		SaveSettings ();
	}

	/*
	 * Up and Down move the selection.  In the browser, Left and Right page
	 * through the listing and are safe to repeat.  A submenu's Left/Right
	 * normally changes and saves a setting, so it is not repeatable there.
	 * Volume is the exception: its repeats update the live volume, while the
	 * resulting settings write is deferred until the key is released.
	 */
	boolean bPageKey = m_Screen == ScreenBrowse
			&& (nKey == ATARI_KEY_LEFT || nKey == ATARI_KEY_RIGHT);
	boolean bLogKey = m_Screen == ScreenRuntimeLog
			&& (nKey == ATARI_KEY_UP || nKey == ATARI_KEY_DOWN
			    || nKey == ATARI_KEY_LEFT || nKey == ATARI_KEY_RIGHT);
	boolean bVolumeKey = m_Screen == ScreenSound
			&& m_nSelected == 1 && !m_bBackSelected
			&& (nKey == ATARI_KEY_LEFT || nKey == ATARI_KEY_RIGHT);
	boolean bRepeatable = nKey == ATARI_KEY_UP || nKey == ATARI_KEY_DOWN
			   || bPageKey || bLogKey || bVolumeKey;

	if (bRepeatable)
	{
		m_nRepeatKey = nKey;
		m_nRepeatIntervalMs = bPageKey
				    ? MENU_PAGE_REPEAT_INTERVAL_MS
				    : MENU_REPEAT_INTERVAL_MS;
		m_nRepeatAtTicks = CTimer::Get ()->GetTicks ()
				 + MSEC2HZ (bPageKey
					    ? MENU_PAGE_REPEAT_DELAY_MS
					    : MENU_REPEAT_DELAY_MS);
	}
	else
	{
		m_nRepeatKey = ATARI_KEY_NONE;
	}

	return HandleKey (nKey, bShift, bControl);
}

void CAtariMenu::NoteActivity (void)
{
	if (m_bOpen)
	{
		m_nIdleDeadlineSeconds = CTimer::Get ()->GetUptime ()
					 + OSD_IDLE_TIMEOUT_SECONDS;
	}
}

boolean CAtariMenu::Tick (void)
{
	if (!m_bOpen)
	{
		return FALSE;
	}

	boolean bChanged = FALSE;
	unsigned nNow = CTimer::Get ()->GetTicks ();

	if (m_Screen == ScreenFileManager)
	{
		/*
		 * File Manager owns the repeat timer for its own screens and also
		 * reports operation progress from Tick().  Only a real repeat is
		 * activity; a running file operation instead suspends the timeout
		 * and gives a full period after it finishes.
		 */
		boolean bWasBusy = m_FileManager.IsBusy ();
		bChanged = m_FileManager.Tick ();
		if (m_FileManager.ConsumeInputActivity ())
		{
			NoteActivity ();
		}
		if (bWasBusy || m_FileManager.IsBusy ())
		{
			NoteActivity ();
		}
	}
	else if (m_Screen == ScreenKeyBindings)
	{
		if (   m_nKeyEditorRepeat != KeyEditorRepeatNone
		    && !m_bKeyEditorPrompt
		    && (int) (nNow - m_nRepeatAtTicks) >= 0)
		{
			m_nRepeatAtTicks = nNow + MSEC2HZ (m_nRepeatIntervalMs);
			KeyEditorApply (m_nKeyEditorRepeat);
			bChanged = TRUE;
			NoteActivity ();
		}
	}
	else if (m_Screen == ScreenMonitor)
	{
		if (m_pMonitor != 0)
		{
			bChanged = m_pMonitor->Tick ();
		}
	}
	else if (m_nRepeatKey != ATARI_KEY_NONE
		 && (int) (nNow - m_nRepeatAtTicks) >= 0)
	{
		int nKey = m_nRepeatKey;
		m_nRepeatAtTicks = nNow + MSEC2HZ (m_nRepeatIntervalMs);

		m_bRepeatDispatch = TRUE;
		(void) HandleKey (nKey, FALSE, FALSE);
		m_bRepeatDispatch = FALSE;
		bChanged = TRUE;
		NoteActivity ();
	}

	if (!m_bOpen)
	{
		return bChanged;
	}

	/*
	 * An editor session may contain unsaved text.  It is deliberately not
	 * closed by the idle timer; Escape/F12 own the save-or-discard decision.
	 */
	if (m_Screen == ScreenKeyBindings || m_Screen == ScreenMonitor)
	{
		return bChanged;
	}

	if ((int) (CTimer::Get ()->GetUptime () - m_nIdleDeadlineSeconds) >= 0)
	{
		/*
		 * Re-arm before trying to close.  A close may be vetoed (for example
		 * by a failed cassette-mode power cycle), and retrying every frame
		 * would turn that into a stream of reset attempts.  ExitClose is the
		 * same path as F12 / Escape from the main screen.
		 */
		NoteActivity ();
		ExitMenu (ExitClose);
		bChanged = TRUE;
	}

	return bChanged;
}

boolean CAtariMenu::HandleKey (int nKey, boolean bShift, boolean bControl)
{
	if (!m_bOpen)
	{
		return FALSE;
	}

	if (m_Screen == ScreenMonitor)
	{
		return TRUE;
	}

	if (m_Screen == ScreenFileManager)
	{
		boolean bHandled = m_FileManager.HandleKeyEvent (
			nKey, TRUE, bShift, bControl, 0);
		if (!m_FileManager.IsOpen ())
		{
			if (m_bShortcutSession)
			{
				ExitMenu (ExitClose);
			}
			else
			{
				ReturnToParentOrOpen (ScreenOther);
			}
		}
		return bHandled;
	}

	if (m_Screen == ScreenKeyBindings)
	{
		/*
		 * The binding editor owns its repeat state so Shift+Up/Down can
		 * repeat as line-start/line-end, which the ordinary menu repeat
		 * state cannot express.
		 */
		return TRUE;
	}

	if (m_bRewindPrompt)
	{
		HandleCassetteRewindKey (nKey, 0);
		return TRUE;
	}

	if (nKey == ATARI_KEY_NONE)
	{
		return FALSE;
	}

	if (m_Screen == ScreenRuntimeLog)
	{
		switch (nKey)
		{
		case ATARI_KEY_UP:
			ScrollRuntimeLog (-1);
			return TRUE;

		case ATARI_KEY_DOWN:
			ScrollRuntimeLog (1);
			return TRUE;

		case ATARI_KEY_LEFT:
			ScrollRuntimeLogHorizontal (-1);
			return TRUE;

		case ATARI_KEY_RIGHT:
			ScrollRuntimeLogHorizontal (1);
			return TRUE;

		case ATARI_KEY_ESCAPE:
			CloseRuntimeLog ();
			if (m_bShortcutSession)
			{
				m_nRepeatKey = ATARI_KEY_NONE;
				ExitMenu (ExitClose);
				return TRUE;
			}
			if (!ReturnToParentOrOpen (ScreenOther))
			{
				m_nSelected = 9;
			}
			m_nRepeatKey = ATARI_KEY_NONE;
			return TRUE;

		default:
			return TRUE;
		}
	}

	if (m_Screen == ScreenBrowse)
	{
		unsigned nCount = m_nBrowserViewCount;

		// The ".." row takes one of the panel's rows.
		unsigned nVisibleRows = m_nVisibleRows > 0 ? m_nVisibleRows - 1 : 0;

		switch (nKey)
		{
		case ATARI_KEY_UP:
			ClearPendingErase (TRUE);
			if (m_bBrowserBackSelected)
			{
				return TRUE;
			}
			if (m_nBrowserSelected > 0)
			{
				m_nBrowserSelected--;
				if (m_nBrowserSelected < m_nBrowseTop)
				{
					m_nBrowseTop = m_nBrowserSelected;
				}
			}
			else
			{
				m_bBrowserBackSelected = TRUE;
				m_nBrowseTop = 0;
			}
			return TRUE;

		case ATARI_KEY_DOWN:
			ClearPendingErase (TRUE);
			if (m_bBrowserBackSelected)
			{
				if (nCount > 0)
				{
					m_bBrowserBackSelected = FALSE;
					m_nBrowserSelected = 0;
					m_nBrowseTop = 0;
				}
				return TRUE;
			}
			if (nCount > 0 && m_nBrowserSelected + 1 < nCount)
			{
				m_nBrowserSelected++;
				if (m_nBrowserSelected >= m_nBrowseTop + nVisibleRows)
				{
					m_nBrowseTop = m_nBrowserSelected - nVisibleRows + 1;
				}
			}
			return TRUE;

		case ATARI_KEY_LEFT:
			BrowserMovePage (-1);
			return TRUE;

		case ATARI_KEY_RIGHT:
			BrowserMovePage (1);
			return TRUE;

		case ATARI_KEY_RETURN:
			BrowserChoose ();
			return TRUE;

		case ATARI_KEY_DELETE_CHAR:
			/*
			 * A second way to answer the erase screen's question.
			 *
			 * The key does nothing in the other browsers: the save and load
			 * screens have no business removing files, and neither do the
			 * media browsers, so a file can only be erased from the screen
			 * that exists for it.
			 */
			if (m_BrowseTarget == BrowseSnapshotErase)
			{
				BrowserErase ();
			}
			return TRUE;

		case ATARI_KEY_ESCAPE:
			/*
			 * Escape clears a filter first; only the next Escape leaves the
			 * browser.  That keeps the existing exit behaviour available
			 * without losing an easy way back to the full list.
			 */
			if (m_nBrowseSearchLength > 0)
			{
				ClearPendingErase (TRUE);
				BrowserClearFilter ();
				return TRUE;
			}

			/*
			 * Escape goes up a directory, and leaves the browser at its root.
			 * See BrowserBack().
			 */
			BrowserBack ();
			return TRUE;

		default:
			/*
			 * The keyboard delivers console keys to the menu while it is
			 * open: Help, Start, Select and Option (F5-F8) are used by File
			 * manager for copy, move, create and delete.  They have no
			 * meaning in the generic file browser, so consume them instead
			 * of falling through to Close().  Escape (handled above) and
			 * F12 are the ways out.
			 */
			return TRUE;
		}
	}

	if (m_Screen == ScreenMain)
	{
		/*
		 * Main-screen shortcuts.  They are deliberately not global: in a
		 * submenu or the browser these letters must not save or load.
		 */
		if (nKey == (int) ATARI_KeyCodeForLetter ('S'))
		{
			if (SaveCurrentSnapshot ())
			{
				ExitMenu (ExitClose);
			}

			return TRUE;
		}

		if (nKey == (int) ATARI_KeyCodeForLetter ('L'))
		{
			if (LoadLastSnapshot ())
			{
				ExitMenu (ExitClose);
			}

			return TRUE;
		}
	}

	switch (nKey)
	{
	case ATARI_KEY_UP:
		MoveSelection (-1);
		return TRUE;

	case ATARI_KEY_DOWN:
		MoveSelection (1);
		return TRUE;

	case ATARI_KEY_LEFT:
		AdjustSetting (-1);
		return TRUE;

	case ATARI_KEY_RIGHT:
		AdjustSetting (1);
		return TRUE;

	case ATARI_KEY_RETURN:
	case ATARI_KEY_SPACE:
		ActivateSelection ();
		return TRUE;

	case ATARI_KEY_DELETE_CHAR:
		/*
		 * Ejects whatever the media screens have selected.
		 *
		 * Without this there is no way to remove an image once loaded: the
		 * browser can only ever supply a path, so a drive would keep its image
		 * until the machine was power-cycled.  The Atari's own DELETE key is
		 * used because it means "remove", and because on a USB keyboard it is
		 * the Delete key in the expected place.
		 */
		EjectSelection ();
		return TRUE;

	case ATARI_KEY_ESCAPE:
		CancelUpdate ();
		if (m_Screen == ScreenMain)
		{
			ExitMenu (ExitClose);
		}
		else
		{
			ReturnToParentOrOpen (ScreenMain);
		}
		return TRUE;

	default:
		return FALSE;
	}
}

/* ---------------------------------------------------------------------------
 * Drawing
 * ------------------------------------------------------------------------- */

void CAtariMenu::DrawHeader (const char *pTitle)
{
	TOsdTheme Theme = ThemeFor (m_nActiveOsdTheme);
	TOsdBand Band = {
		{ m_Layout.Viewport.X, m_Layout.Viewport.Y,
		  m_Layout.Viewport.Width, m_Layout.nHeaderHeight },
		m_Layout.nHeaderInset, Theme.Light, ATARI_COLOR_WHITE
	};

	OsdDrawBand (m_pVideo, Band, &pTitle, 1);
}

void CAtariMenu::DrawFooter (const char *pHint, char cShortcut1,
			     char cShortcut2, int nShortcutOffset1,
			     int nShortcutOffset2)
{
	unsigned nPanelY = m_Layout.Viewport.Y + m_Layout.Viewport.Height
			 - m_Layout.nFooterHeight;
	TOsdTheme Theme = ThemeFor (m_nActiveOsdTheme);
	TOsdBand Band = {
		{ m_Layout.Viewport.X, nPanelY,
		  m_Layout.Viewport.Width, m_Layout.nFooterHeight },
		m_Layout.nInset, Theme.Light, ATARI_COLOR_WHITE
	};

	unsigned nY = OsdDrawBand (m_pVideo, Band, &pHint, 1);

	if (cShortcut1 == 0 && cShortcut2 == 0)
	{
		return;
	}

	unsigned nCharWidth = m_pVideo->GetTextWidth ();

	for (unsigned i = 0; pHint[i] != '\0'; i++)
	{
		char c = pHint[i];
		char a = cShortcut1;
		char b = cShortcut2;

		if (a >= 'a' && a <= 'z') a = (char) (a - 'a' + 'A');
		if (b >= 'a' && b <= 'z') b = (char) (b - 'a' + 'A');

		boolean bInverse = FALSE;
		if (a != 0 && c == a && (int) i == nShortcutOffset1)
		{
			bInverse = TRUE;
		}
		if (b != 0 && c == b && (int) i == nShortcutOffset2)
		{
			bInverse = TRUE;
		}

		if (bInverse)
		{
			m_pVideo->DrawInverseChar (m_Layout.Viewport.X + m_Layout.nInset
						   + i * nCharWidth,
						   nY, ATARI_COLOR_WHITE,
						   Theme.Light, c);
		}
	}
}

void CAtariMenu::DrawItem (unsigned nY, boolean bSelected, const char *pLabel,
			   const char *pValue, char cShortcut, boolean bClear)
{
	TOsdTheme Theme = ThemeFor (m_nActiveOsdTheme);

	TOsdRow Row = {
		{ m_Layout.Viewport.X, nY, m_Layout.Viewport.Width,
		  m_Layout.nRowPitch },
		m_Layout.nInset,
		OsdScalePixels (4, m_Layout.nLineHeight),
		pLabel,
		0,
		0,
		cShortcut,
		bSelected ? ATARI_COLOR_WHITE : ATARI_COLOR_GREY,
		bSelected ? Theme.Light : Theme.Dark,
		Theme.Dark,
		Theme.Light,
		bClear,
		bSelected
	};

	if (pValue != 0 && pValue[0] != '\0')
	{
		char Value[64];
		CopyText (Value, pValue, sizeof Value);
		OsdTruncateToWidth (m_pVideo, Value,
				    m_Layout.Viewport.Width - m_nLabelColumn
				    - OsdScalePixels (8, m_Layout.nLineHeight));

		Row.pValue = Value;
		Row.ValueX = m_Layout.Viewport.X + m_nLabelColumn;
	}

	OsdDrawRow (m_pVideo, Row);
}

#if RASPPI == 5
void CAtariMenu::DrawRow (unsigned nRow, boolean bSelected)
{
	unsigned nY = m_Layout.Viewport.Y + m_nItemTop + nRow * m_Layout.nRowPitch;
	char cShortcut = (m_Screen == ScreenMain && nRow < MainItemCount)
			? MainShortcuts[nRow] : 0;

	DrawItem (nY, bSelected, GetItemLabel (nRow), GetItemValue (nRow),
		  cShortcut, TRUE);
}

boolean CAtariMenu::ConsumeSelectionMove (void)
{
	boolean bMoved = m_bSelectionMoved;

	m_bSelectionMoved = FALSE;
	return bMoved;
}

boolean CAtariMenu::DrawSelectionChange (void)
{
	if (!m_bOpen || m_pVideo == 0 || m_pSettings == 0
	    || !m_pSettings->bStaticOSD)
	{
		return FALSE;
	}

	if (   m_Screen == ScreenBrowse || m_Screen == ScreenRuntimeLog
	    || m_Screen == ScreenFileManager || m_Screen == ScreenKeyBindings
	    || m_bRewindPrompt
	    || NeedsPeriodicRedraw ())
	{
		return FALSE;
	}

	if (!m_bDrawnValid || m_nDrawnScreen != (unsigned) m_Screen
	    || m_nDrawnTheme != m_nActiveOsdTheme
	    || m_nDrawnCount != GetItemCount ())
	{
		return FALSE;
	}

	unsigned nCurrent = HasBackItem ()
			  ? (m_bBackSelected ? 0 : m_nSelected + 1)
			  : m_nSelected;

	if (nCurrent == m_nDrawnRow || nCurrent >= m_nDrawnCount
	    || m_nDrawnRow >= m_nDrawnCount)
	{
		return FALSE;
	}

	DrawRow (m_nDrawnRow, FALSE);
	DrawRow (nCurrent, TRUE);
	m_nDrawnRow = nCurrent;
	return TRUE;
}

#endif

/*
 * The status line shows what the emulator is doing, so that the user can tell
 * at a glance whether the machine is running at the right speed.
 */
void CAtariMenu::DrawStatusLine (void)
{
	char Text[MENU_TEXT_MAX];

	snprintf (Text, sizeof Text, "%s  %s  %s",
		  MachineName (m_pSettings->nMachine),
		  RamName (m_pSettings->nRamKB),
		  VideoName (m_pSettings->nVideoStandard));

	OsdTruncateToWidth (m_pVideo, Text,
			    m_Layout.Viewport.Width
			    - OsdScalePixels (8, m_Layout.nLineHeight));

	m_pVideo->DrawText (m_Layout.Viewport.X
			    + OsdScalePixels (4, m_Layout.nLineHeight),
			    m_Layout.Viewport.Y + m_Layout.Viewport.Height - m_nStatusOffset,
			    ATARI_COLOR_TITLE, Text);
}

void CAtariMenu::DrawMainScreen (void)
{
	DrawHeader (AtariOsdTitleForMachine (m_pSettings != 0
					    ? m_pSettings->nMachine
					    : ATARI_MACHINE_XL));

	unsigned nY = m_Layout.Viewport.Y + m_nItemTop;
	unsigned nCount = GetItemCount ();

	for (unsigned i = 0; i < nCount; i++)
	{
		char cShortcut = (m_Screen == ScreenMain && i < MainItemCount)
				? MainShortcuts[i] : 0;

		DrawItem (nY, IsItemSelected (i), GetItemLabel (i), GetItemValue (i),
			  cShortcut);
		nY += m_Layout.nRowPitch;
	}

	if (m_Screen == ScreenMain)
	{
		const char *pHint =
			"Up/Down  Left/Right  Return  Esc  S-save  L-load";
		int nSave = (int) (strstr (pHint, "S-save") - pHint);
		int nLoad = (int) (strstr (pHint, "L-load") - pHint);

		DrawFooter (pHint, 'S', 'L', nSave, nLoad);
	}
	else
	{
		DrawFooter ("Up/Down  Left/Right  Return  Esc");
	}
}

void CAtariMenu::DrawKeyEditor (void)
{
	DrawHeader (AtariOsdTitleForMachine (m_pSettings != 0
					    ? m_pSettings->nMachine
					    : ATARI_MACHINE_XL));

	if (m_pVideo == 0)
	{
		return;
	}

	const char *pText = CUSBKeyMapFile::Text ();
	TOsdTheme Theme = ThemeFor (m_nActiveOsdTheme);
	unsigned nCharWidth = m_pVideo->GetTextWidth ();
	if (nCharWidth == 0)
	{
		nCharWidth = 8;
	}

	unsigned nGutter = 5 * nCharWidth;
	unsigned nX = m_Layout.Viewport.X + m_Layout.nInset + nGutter;
	unsigned nY = m_Layout.Viewport.Y + m_nItemTop;
	unsigned nRows = KeyEditorRows ();
	unsigned nColumns = KeyEditorColumns ();
	if (nColumns > 150)
	{
		nColumns = 150;
	}

	unsigned nLineStart = 0;
	unsigned nLineNumber = 1;
	for (unsigned i = 0; i < m_nKeyEditorTopLine; i++)
	{
		if (nLineStart > m_nKeyEditorLength)
		{
			break;
		}
		unsigned nEnd = KeyEditorLineEnd (pText, m_nKeyEditorLength,
						 nLineStart);
		if (nEnd >= m_nKeyEditorLength)
		{
			break;
		}
		nLineStart = nEnd + 1;
		nLineNumber++;
	}

	unsigned nCursorStart = KeyEditorLineStart (pText,
						    m_nKeyEditorCursor);

	for (unsigned nRow = 0; nRow < nRows; nRow++)
	{
		if (nLineStart > m_nKeyEditorLength)
		{
			break;
		}

		unsigned nEnd = KeyEditorLineEnd (pText, m_nKeyEditorLength,
						 nLineStart);
		char Row[151];
		memset (Row, ' ', nColumns);
		Row[nColumns] = '\0';

		for (unsigned nColumn = 0; nColumn < nColumns; nColumn++)
		{
			unsigned nPos = nLineStart + m_nKeyEditorLeftColumn
					+ nColumn;
			if (nPos >= nEnd)
			{
				break;
			}

			char c = pText[nPos];
			if ((unsigned char) c < 32 || (unsigned char) c >= 127)
			{
				c = ' ';
			}
			Row[nColumn] = c;
		}

		char Number[16];
		snprintf (Number, sizeof Number, "%4u ", nLineNumber);
		m_pVideo->DrawText (m_Layout.Viewport.X + m_Layout.nInset,
				    nY, ATARI_COLOR_GREY, Number);
		m_pVideo->DrawText (nX, nY, ATARI_COLOR_WHITE, Row);

		if (   nCursorStart >= nLineStart && nCursorStart <= nEnd
		    && m_nKeyEditorCursor >= nLineStart
		    && m_nKeyEditorCursor <= nEnd)
		{
			unsigned nColumn = m_nKeyEditorCursor - nLineStart;
			if (   nColumn >= m_nKeyEditorLeftColumn
			    && nColumn < m_nKeyEditorLeftColumn + nColumns)
			{
				unsigned nScreenColumn =
					nColumn - m_nKeyEditorLeftColumn;
				m_pVideo->DrawInverseChar (
					nX + nScreenColumn * nCharWidth, nY,
					ATARI_COLOR_WHITE, Theme.Light,
					Row[nScreenColumn]);
			}
		}

		nY += m_Layout.nLineHeight;
		if (nEnd < m_nKeyEditorLength)
		{
			nLineStart = nEnd + 1;
			nLineNumber++;
		}
		else
		{
			nLineStart = m_nKeyEditorLength + 1;
		}
	}

	DrawFooter ("Arrows move  Shift+Up/Down page  Esc done");
}

void CAtariMenu::OpenMonitor (void)
{
	if (m_pMonitor == 0)
	{
		m_pMonitor = new CMonitor;
		if (m_pMonitor == 0)
		{
			snprintf (m_Message, sizeof m_Message,
				  "Monitor: out of memory");
			m_nMessageFrames = MESSAGE_FRAMES;
			return;
		}
		m_pMonitor->Initialize (m_pVideo, m_pStorage);
	}

	OpenScreen (ScreenMonitor);
}

void CAtariMenu::DrawMonitor (void)
{
	DrawHeader ("6502 Monitor");

	if (m_pMonitor == 0 || m_pVideo == 0)
	{
		return;
	}

	TOsdTheme Theme = ThemeFor (m_nActiveOsdTheme);
	unsigned nTop = m_Layout.Viewport.Y + m_nItemTop;
	unsigned nBottom = m_Layout.Viewport.Y + m_Layout.Viewport.Height
			 - m_nStatusOffset;

	m_pMonitor->Draw (m_Layout, nTop, nBottom, ATARI_COLOR_WHITE,
			  ATARI_COLOR_GREY, Theme.Light);
	DrawFooter (m_pMonitor->GetFooterHint ());
}

void CAtariMenu::OpenTrapMonitor (const char *pReason, int nReason)
{
	if (!m_bOpen)
	{
		boolean bSuppressOsdLog = m_bSuppressOsdLog;
		m_bSuppressOsdLog = TRUE;
		Toggle ();
		m_bSuppressOsdLog = bSuppressOsdLog;
	}
	if (!m_bOpen)
	{
		return;
	}

	if (m_pMonitor == 0)
	{
		OpenMonitor ();
	}
	else if (m_Screen != ScreenMonitor)
	{
		OpenScreen (ScreenMonitor);
	}

	m_bTrapUI = TRUE;
	if (m_pMonitor != 0)
	{
		m_pMonitor->NotifyTrap (pReason, nReason);
	}
}

void CAtariMenu::CloseTrapMonitor (void)
{
	m_bTrapUI = FALSE;
	if (m_bOpen)
	{
		boolean bSuppressOsdLog = m_bSuppressOsdLog;
		m_bSuppressOsdLog = TRUE;
		Close ();
		m_bSuppressOsdLog = bSuppressOsdLog;
	}
}

boolean CAtariMenu::IsMonitorTrapSession (void) const
{
	return m_Screen == ScreenMonitor && m_pMonitor != 0
	    && m_pMonitor->IsTrapSession ();
}

boolean CAtariMenu::ConsumeMonitorGo (void)
{
	return m_pMonitor != 0 && m_pMonitor->ConsumeGoRequest ();
}

boolean CAtariMenu::ConsumeMonitorQuit (void)
{
	return m_pMonitor != 0 && m_pMonitor->ConsumeQuitRequest ();
}

void CAtariMenu::RequestTrapQuit (void)
{
	if (m_pMonitor != 0)
	{
		m_pMonitor->RequestQuit ();
	}
}

void CAtariMenu::DrawKeyEditorPrompt (void)
{
	if (!m_bKeyEditorPrompt || m_pVideo == 0)
	{
		return;
	}

	TOsdTheme Theme = ThemeFor (m_nActiveOsdTheme);
	unsigned nLineHeight = m_Layout.nLineHeight;
	unsigned nBoxWidth = OsdScalePixels (620, nLineHeight);
	unsigned nBoxHeight = OsdScalePixels (210, nLineHeight);
	if (nBoxWidth > m_Layout.Viewport.Width)
	{
		nBoxWidth = m_Layout.Viewport.Width;
	}
	if (nBoxHeight > m_Layout.Viewport.Height)
	{
		nBoxHeight = m_Layout.Viewport.Height;
	}

	unsigned nX = m_Layout.Viewport.X
		      + (m_Layout.Viewport.Width - nBoxWidth) / 2;
	unsigned nY = m_Layout.Viewport.Y
		      + (m_Layout.Viewport.Height - nBoxHeight) / 2;
	unsigned nBorder = OsdScalePixels (2, nLineHeight);

	m_pVideo->DrawRect (nX, nY, nBoxWidth, nBoxHeight, Theme.Light);
	m_pVideo->DrawRect (nX + nBorder, nY + nBorder,
			    nBoxWidth - 2 * nBorder, nBoxHeight - 2 * nBorder,
			    Theme.Dark);

	unsigned nPad = OsdScalePixels (20, nLineHeight);
	unsigned nTextY = nY + nPad;
	m_pVideo->DrawText (nX + nPad, nTextY, ATARI_COLOR_TITLE,
			    "Save changes to usbkeys.cfg?");

	nTextY += OsdScalePixels (42, nLineHeight);
	static const char * const Choices[] =
	{
		"Save",
		"Don't save",
		"Continue editing"
	};
	unsigned nChoiceHeight = m_Layout.nRowPitch;
	for (unsigned i = 0; i < 3; i++)
	{
		boolean bSelected = i == m_nKeyEditorPromptChoice;
		if (bSelected)
		{
			m_pVideo->DrawRect (nX + nPad, nTextY,
					    nBoxWidth - 2 * nPad,
					    nChoiceHeight, Theme.Light);
		}
		m_pVideo->DrawText (nX + nPad + OsdScalePixels (8, nLineHeight),
				    nTextY, ATARI_COLOR_WHITE, Choices[i]);
		nTextY += nChoiceHeight;
	}

	m_pVideo->DrawText (nX + nPad,
			    nY + nBoxHeight - nPad - nLineHeight,
			    ATARI_COLOR_GREY,
			    "Up/Down select   Return/Fire accept");
}

void CAtariMenu::DrawBrowser (void)
{
	static const char UpArrow[] = "\x1E";
	static const char DownArrow[] = "\x1F";

	char Title[MENU_TEXT_MAX];

	unsigned nCount = m_nBrowserViewCount;
	unsigned nEntryRows = m_nVisibleRows > 0 ? m_nVisibleRows - 1 : 0;

	// A row above the first visible one, or below the last, means there is
	// more to see.  The arrows are drawn in the header/footer corners, where
	// there is no file name to collide with.
	boolean bMoreAbove = m_nBrowseTop > 0;
	boolean bMoreBelow = m_nBrowseTop + nEntryRows < nCount;

	// The browser's title is the directory being listed, which can be longer
	// than the title bar; CopyText truncates it to the buffer, and the second
	// cut is to the panel, which is what the user can see.  Leave room for the
	// up arrow when it is shown.
	CopyText (Title, m_BrowseDirectory, sizeof Title);

	unsigned nTitleWidth = m_Layout.Viewport.Width - 2 * m_Layout.nInset;
	if (bMoreAbove)
	{
		nTitleWidth -= m_pVideo->GetTextWidth (UpArrow);
	}

	OsdTruncateToWidth (m_pVideo, Title, nTitleWidth);
	DrawHeader (Title);

	unsigned nY = m_Layout.Viewport.Y + m_nItemTop;

	DrawItem (nY, m_bBrowserBackSelected, "..", "");
	nY += m_Layout.nRowPitch;

	if (nCount == 0)
	{
		/*
		 * An empty directory still explains itself.  A filter with no matches
		 * does not: the list is deliberately reduced to just the ".." row.
		 */
		if (m_nBrowseSearchLength == 0)
		{
			const char *pMessage = "No matching files here";

			if (m_pStorage == 0 || !m_pStorage->IsUserVolumeAvailable ())
			{
				pMessage = m_pStorage != 0 && m_pStorage->IsUserVolumeSD ()
					 ? "The SD card is not available"
					 : "No USB drive detected";
			}

			m_pVideo->DrawText (m_Layout.Viewport.X + m_Layout.nInset, nY,
					    ATARI_COLOR_TITLE, pMessage);
		}
	}
	else
	{
		for (unsigned nRow = 0; nRow < nEntryRows; nRow++)
		{
			unsigned nIndex = m_nBrowseTop + nRow;
			if (nIndex >= nCount)
			{
				break;
			}

			const char *pEntry = BrowserEntryAt (nIndex);

			// The leading '/' that marks a directory is not part of the
			// name; show the directory with a trailing slash instead, which
			// is how users expect to see it.
			char Name[STORAGE_NAME_MAX + 2];
			if (pEntry != 0 && pEntry[0] == '/')
			{
				snprintf (Name, sizeof Name, "%s/", pEntry + 1);
			}
			else
			{
				snprintf (Name, sizeof Name, "%s", pEntry != 0 ? pEntry : "");
			}

			OsdTruncateToWidth (m_pVideo, Name,
					    m_Layout.Viewport.Width - 2 * m_Layout.nInset);

			DrawItem (nY, !m_bBrowserBackSelected && nIndex == m_nBrowserSelected,
				  Name, "");
			nY += m_Layout.nRowPitch;
		}
	}

	char Footer[80];

	if (m_nBrowseSearchLength > 0)
	{
		char Filter[20];
		CopyText (Filter, m_BrowseSearch, sizeof Filter);
		OsdTruncate (Filter, 16);

		if (m_BrowseTarget == BrowseSnapshotErase)
		{
			snprintf (Footer, sizeof Footer,
				  "Filter: %s  Return  Esc=clear  Del erase",
				  Filter);
		}
		else
		{
			snprintf (Footer, sizeof Footer,
				  "Filter: %s  Up/Down  Return  Esc=clear",
				  Filter);
		}
	}
	else if (m_BrowseTarget == BrowseSnapshotErase)
	{
		snprintf (Footer, sizeof Footer,
			  "Up/Down  Return/Del erase  Esc  Type to filter");
	}
	else
	{
		snprintf (Footer, sizeof Footer,
			  "Up/Down  Return  Esc  Type to filter");
	}

	DrawFooter (Footer);

	unsigned nArrowX = m_Layout.Viewport.X + m_Layout.Viewport.Width - m_Layout.nInset
			 - m_pVideo->GetTextWidth (UpArrow);

	if (bMoreAbove)
	{
		m_pVideo->DrawText (nArrowX,
				    m_Layout.Viewport.Y + (m_Layout.nHeaderHeight - m_Layout.nLineHeight) / 2,
				    ATARI_COLOR_WHITE, UpArrow);
	}

	if (bMoreBelow)
	{
		m_pVideo->DrawText (nArrowX,
				    m_Layout.Viewport.Y + m_Layout.Viewport.Height - m_Layout.nFooterHeight
				    + (m_Layout.nFooterHeight - m_Layout.nLineHeight) / 2,
				    ATARI_COLOR_WHITE, DownArrow);
	}
}

void CAtariMenu::PrepareTransparentBackground (void)
{
	m_bTransparentBackgroundPrepared = FALSE;

	if (!m_bOpen || m_pVideo == 0 || m_pSettings == 0
	    || m_Screen == ScreenFileManager || m_pSettings->bStaticOSD)
	{
		return;
	}

	TOsdTheme Theme = ThemeFor (m_nActiveOsdTheme);
	m_pVideo->SetFillTint (m_Layout.Viewport.X, m_Layout.Viewport.Y,
			       m_Layout.Viewport.Width, m_Layout.Viewport.Height,
			       Theme.Dark, MENU_TINT_PERCENT);
	m_bTransparentBackgroundPrepared = TRUE;
}

void CAtariMenu::Draw (void)
{
	if (!m_bOpen || m_pVideo == 0 || m_pSettings == 0)
	{
		return;
	}

	if (m_Screen == ScreenFileManager)
	{
		TOsdTheme Theme = ThemeFor (m_nActiveOsdTheme);
		m_FileManager.SetOsdTitle (
			AtariOsdTitleForMachine (m_pSettings != 0
						 ? m_pSettings->nMachine
						 : ATARI_MACHINE_XL));
		m_FileManager.SetTheme (Theme);
		m_FileManager.Draw ();
#if RASPPI == 5
		m_bDrawnValid = FALSE;
#endif
		return;
	}

	unsigned nPanelX = m_Layout.Viewport.X;
	unsigned nPanelY = m_Layout.Viewport.Y;
	const boolean bBackgroundPrepared = m_bTransparentBackgroundPrepared;
	m_bTransparentBackgroundPrepared = FALSE;

	/*
	 * The panel's background.
	 *
	 * Normally the picture behind it is dimmed, so the menu reads clearly without
	 * hiding what the machine is doing.  With STATIC_OSD the picture is not
	 * repainted while the menu is open, so a dimmed copy of it would be a stale
	 * one: the panel gets an opaque background instead, which is also cheaper --
	 * a write, rather than a read-modify-write over 0.9 MB.
	 */
	if (m_pSettings->bStaticOSD || m_bTrapUI)
	{
		TOsdTheme Theme = ThemeFor (m_nActiveOsdTheme);

		m_pVideo->DrawRect (nPanelX, nPanelY, m_Layout.Viewport.Width, m_Layout.Viewport.Height,
				    Theme.Dark);
	}
	else
	{
		if (!bBackgroundPrepared)
		{
			TOsdTheme Theme = ThemeFor (m_nActiveOsdTheme);

			m_pVideo->TintRect (nPanelX, nPanelY,
					    m_Layout.Viewport.Width,
					    m_Layout.Viewport.Height,
					    Theme.Dark, MENU_TINT_PERCENT);
		}
	}

	if (m_Screen == ScreenBrowse)
	{
		DrawBrowser ();
	}
	else if (m_Screen == ScreenRuntimeLog)
	{
		DrawRuntimeLog ();
	}
	else if (m_Screen == ScreenKeyBindings)
	{
		DrawKeyEditor ();
	}
	else if (m_Screen == ScreenMonitor)
	{
		DrawMonitor ();
	}
	else
	{
		DrawMainScreen ();
	}

	if (m_Screen != ScreenRuntimeLog)
	{
		DrawStatusLine ();
	}

	// A transient message reports the outcome of the last action.  It can carry
	// a file name, so it is cut to the panel like everything else.  The cassette
	// rewind prompt is persistent and owns the message line while it is open.
	if (m_bRewindPrompt)
	{
		DrawCassetteRewind ();
	}
	else if (m_nMessageFrames > 0)
	{
		char Message[sizeof m_Message];
		CopyText (Message, m_Message, sizeof Message);
		OsdTruncateToWidth (m_pVideo, Message,
				    m_Layout.Viewport.Width
				    - OsdScalePixels (8, m_Layout.nLineHeight));

		m_pVideo->DrawText (m_Layout.Viewport.X
				    + OsdScalePixels (4, m_Layout.nLineHeight),
				    m_Layout.Viewport.Y + m_Layout.Viewport.Height - m_nMessageOffset,
				    ATARI_COLOR_WHITE, Message);
		m_nMessageFrames--;
	}

	if (m_Screen == ScreenKeyBindings && m_bKeyEditorPrompt)
	{
		DrawKeyEditorPrompt ();
	}

	/*
	 * An erasure is only confirmed while its question is still on screen; after
	 * that the next press asks again rather than removing a file the user has
	 * stopped thinking about.  The message is not touched: it is about to be
	 * zero, which hides it in the same frame.
	 */
	if (m_nEraseFrames > 0 && --m_nEraseFrames == 0)
	{
		m_ErasePath[0] = '\0';
	}

	/*
	 * The update question expires with its message.  A second Return much later
	 * must scan again rather than install a kernel image the user has stopped
	 * thinking about.
	 */
	if (m_nUpdateFrames > 0 && --m_nUpdateFrames == 0)
	{
		m_Updater.Clear ();
	}

#if RASPPI == 5
	m_bDrawnValid = TRUE;
	m_nDrawnScreen = (unsigned) m_Screen;
	m_nDrawnRow = HasBackItem ()
		    ? (m_bBackSelected ? 0 : m_nSelected + 1)
		    : m_nSelected;
	m_nDrawnCount = GetItemCount ();
	m_nDrawnTheme = m_nActiveOsdTheme;
#endif
}
