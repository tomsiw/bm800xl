/*
 * osd_menu.h -- the on-screen menu.
 *
 * The menu is the only user interface the emulator has, so everything the user
 * can change lives here: which disk, cartridge and cassette images are loaded,
 * how much RAM the emulated machine has, whether it is an XL or an XE, PAL or
 * NTSC, the sound volume, and saving and loading a snapshot of the machine.
 *
 * It is opened with F12 on a USB keyboard, or Shift+Help on a real Atari
 * keyboard through the Pico adapter, and it is drawn straight into the
 * framebuffer over the emulated picture.
 *
 * The menu owns its own state machine rather than a table of descriptions, for
 * one reason: a menu action here is not a value to store but something to do
 * (mount this file, reboot the machine, write a snapshot), and the arguments
 * differ from item to item.  Keeping the actions as code makes that obvious and
 * keeps the awkward cases -- the file browser, the volume slider, the settings
 * that need a confirmation -- readable.
 *
 * Settings are written to the SD card as soon as they change, so the machine
 * comes back the way it was left even if the power is cut.
 */

#ifndef ATARI_PI_OSD_MENU_H
#define ATARI_PI_OSD_MENU_H

#include <circle/types.h>
#include <stdio.h>

#include "atari_port.h"
#include "file_manager.h"
#include "settings.h"
#include "storage.h"
#include "update/updater.h"
#include "video_out.h"
#include "osd_chrome.h"

class CMonitor;

// The menu needs to be able to apply the settings it edits, and to ask for a
// reset.  The kernel implements this; the menu deliberately knows nothing about
// how the emulator is built.
class CAtariMenuHost
{
public:
	virtual ~CAtariMenuHost (void) { }

	// Applies everything in SETTINGS to the running emulator.  Called after
	// the menu changes something.  Returns FALSE if a change could not be
	// applied, in which case the caller reports it.
	virtual boolean ApplySettings (const TAtariSettings &Settings) = 0;

	// Starts, or continues, the game or program on the given image: mounts it
	// and presses the emulated Reset button, which is what an Atari does when
	// a cartridge is inserted or a disk is swapped.
	virtual boolean MountDisk (int nDrive, const char *pPath, boolean bReadOnly) = 0;
	// The write-protect state the core actually has open for the drive.
	virtual boolean DiskIsReadOnly (int nDrive) = 0;
	virtual boolean MountCartridge (const char *pPath) = 0;
	virtual boolean MountCassette (const char *pPath, boolean bReadOnly) = 0;

	/*
	 * Queues an Atari executable for loading after the OSD closes.  The core's
	 * BINLOAD performs a cold start, which must not run inside the menu's key
	 * handler.
	 */
	virtual boolean LoadExecutable (const char *pPath) = 0;

	// Changes the inserted cassette's write protection without re-inserting it,
	// which would rewind the tape.
	virtual boolean SetCassetteWriteProtect (boolean bReadOnly) = 0;

	// Current tape position and length, in blocks, using 1-based positions.
	virtual unsigned GetCassettePosition (void) = 0;
	virtual unsigned GetCassetteSize (void) = 0;

	// Moves the inserted cassette to a 1-based block position.
	virtual boolean RewindCassette (unsigned nPosition) = 0;

	/*
	 * Does the inserted tape need a different SIO mode than the machine was built
	 * with?  A tape is either standard (fast load, patched SIO) or turbo (real
	 * timing, unpatched), and the mode is fixed when the machine is built, so a
	 * mismatch can only be resolved by a power cycle.
	 */
	virtual boolean CassetteModeMismatch (void) = 0;

	// The one-line notice for that mismatch, or 0 when there is none.
	virtual const char *GetCassetteModeMessage (void) = 0;

	virtual boolean SaveSnapshot (const char *pPath) = 0;
	virtual boolean LoadSnapshot (const char *pPath) = 0;

	/*
	 * A one-line notice about the last snapshot load, or an empty string.  A load
	 * can succeed and still leave something behind: an image it names that is no
	 * longer on the card cannot be mounted, and the menu has to say so rather than
	 * show a drive that is not there.
	 */
	virtual const char *GetSnapshotNotice (void) = 0;

	virtual void ColdReset (void) = 0;
	virtual void WarmReset (void) = 0;

	/*
	 * Ends the emulator's main loop so that main() returns ShutdownReboot,
	 * which Circle turns into a Raspberry Pi reboot.  This is not a power cycle
	 * of the emulated machine: the whole Pi starts again.
	 */
	virtual void RestartPi (void) = 0;

	/*
	 * Enables printable-key reporting while a file browser is open, so typing
	 * filters the list instead of reaching the emulated machine.
	 */
	virtual void SetTextInputActive (boolean bActive) = 0;

	// Rebuilds the emulated machine from scratch: RAM cleared, every chip at its
	// power-up state, the media mounted again.  A cold reset is not this -- GTIA
	// has no reset pin, so its state (and the console-key mask software can set
	// through it) survives one.
	virtual boolean PowerCycle (void) = 0;

	/*
	 * Re-points the two Atari joystick ports at the two controllers, in the
	 * order the settings now ask for.  Called when the swap row changes: unlike
	 * the choice of interface, which is fixed when the controllers are created,
	 * this costs nothing and can be done while the machine runs.
	 */
	virtual void SwapJoystickPorts (void) = 0;

	// The message to show when the last operation failed.
	virtual const char *GetLastError (void) = 0;

	/*
	 * The effective reset shortcuts for the OSD hints, without angle
	 * brackets.  FALSE means no such shortcut exists for the current keyboard
	 * source.
	 */
	virtual boolean GetResetShortcut (char *pName, unsigned nSize) = 0;
	virtual boolean GetPowerCycleShortcut (char *pName, unsigned nSize) = 0;

	// The Close menu hint, already formatted for the value column.
	virtual const char *GetCloseMenuHint (void) = 0;

	/*
	 * Called once when the OSD actually opens or closes, whichever route was
	 * taken.  The kernel uses these to hand the controllers to the menu and to
	 * stop the emulated machine seeing their input while it is open.
	 */
	virtual void MenuOpened (void) { }
	virtual void MenuClosed (void) { }

	/*
	 * Re-enumerate USB after an unrecoverable mass-storage failure.
	 * Default is a no-op for hosts that cannot do it.
	 */
	virtual void RecoverUSBStorage (void) { }

	/* Returns TRUE if Escape was pressed while a long operation is running. */
	virtual boolean ConsumeCancelRequest (void) { return FALSE; }
};

class CAtariMenu : public CFileManagerHost
{
public:
	CAtariMenu (void);
	~CAtariMenu (void);

	void RecoverUSBStorage (void) override;
	boolean ConsumeCancelRequest (void) override;

	void Initialize (CAtariVideoOut *pVideo, CAtariStorage *pStorage,
			 CAtariMenuHost *pHost, TAtariSettings *pSettings,
			 const char *pSettingsPath);

	/// \return Is the menu currently on screen?
	boolean IsOpen (void) const		{ return m_bOpen; }

	/// \return Is the File manager screen currently open?
	boolean IsFileManagerOpen (void) const	{ return m_Screen == ScreenFileManager; }

	/// \return Is the 6502 Monitor screen currently open?
	boolean IsMonitorOpen (void) const	{ return m_Screen == ScreenMonitor; }

	/*
	 * Open a feature directly from a keyboard meta action.  These open the
	 * ordinary OSD when it is closed and remember that this session was
	 * entered by shortcut, so Escape closes the OSD as well as the feature.
	 */
	void OpenMonitorFromShortcut (void);
	void OpenFileManagerFromShortcut (void);
	void OpenRuntimeLogFromShortcut (void);

	/*
	 * Execution-stopped Monitor.  The emulation core calls back into the
	 * kernel while it is stopped at an instruction boundary; the kernel uses
	 * these methods to show the same Monitor and to drive its nested UI loop.
	 */
	void OpenTrapMonitor (const char *pReason, int nReason = 0);
	void CloseTrapMonitor (void);
	boolean IsMonitorTrapSession (void) const;
	boolean ConsumeMonitorGo (void);
	boolean ConsumeMonitorQuit (void);
	void RequestTrapQuit (void);

	/*
	 * Blend the live-picture background into the next FillScreen() when the
	 * OSD is transparent.  The menu suppresses its own TintRect() pass after
	 * this has prepared one.
	 */
	void PrepareTransparentBackground (void);

	/*
	 * Returns TRUE while a transient message, erase confirmation or update
	 * prompt is counting down.  The redraw path uses this to keep such a
	 * prompt alive without repainting an idle OSD forever.
	 */
	boolean NeedsPeriodicRedraw (void) const
	{
		return m_nMessageFrames != 0 || m_nEraseFrames != 0
		    || m_nUpdateFrames != 0;
	}

#if RASPPI == 5
	/*
	 * Pi 5 uses these for incremental OSD updates.  A selection move can
	 * redraw only the two affected rows instead of clearing and repainting
	 * the whole panel in the visible framebuffer.
	 */
	boolean ConsumeSelectionMove (void);
	boolean DrawSelectionChange (void);
#endif

	/*
	 * The snapshot path the menu currently treats as "current": the file the
	 * Save action would overwrite and the Load action last used.  Empty until
	 * a snapshot is saved or loaded in this session.
	 */
	const char *GetCurrentSnapshotPath (void) const	{ return m_SnapshotPath; }

	/// Opens or closes the menu.  Closing commits any pending setting.
	void Toggle (void);

	/// Closes the menu without applying pending changes.
	void Close (void);

	/*
	 * Routes one key transition to the menu.
	 *
	 * The keyboard layer reports presses and releases separately; the menu
	 * owns auto-repeat, so it tracks the held navigation key here.  A press
	 * is handled immediately; a release only stops a repeat.  The current
	 * reset shortcut arrives as ATARI_KEY_WARMSTART, with BSHIFT set for the
	 * Shift+Reset power-cycle form, and closes the menu through the
	 * reset/power-cycle exits.
	 *
	 * \return TRUE if the transition was used by the menu.
	 */
	boolean HandleKeyEvent (int nKey, boolean bPressed, boolean bShift,
				boolean bControl, char c = 0);

	/*
	 * Advances auto-repeat and checks the five-minute inactivity deadline.
	 * Called once per frame while the menu is open.
	 *
	 * \return TRUE if something in the menu changed.
	 */
	boolean Tick (void);

	/*
	 * Marks user interaction with the OSD.  Restarts the inactivity period
	 * while the menu is open; ignored while it is closed.
	 */
	void NoteActivity (void);

	/*
	 * Routes one Atari key press to the menu.
	 *
	 * NKey is an ATARI_KEY_* code, or ATARI_KEY_NONE.  Shift and Control are
	 * passed separately.  This is the press-only entry point; HandleKeyEvent()
	 * adds the release side needed for auto-repeat.
	 *
	 * \return TRUE if the key was used by the menu and must not reach the
	 *	   emulated machine.
	 */
	boolean HandleKey (int nKey, boolean bShift, boolean bControl);

	/*
	 * Draws the menu over whatever is currently in the framebuffer, and
	 * presents the result.  Does nothing when the menu is closed.
	 */
	void Draw (void);

private:
	// What the menu is currently showing
	enum TMenuScreen
	{
		ScreenMain = 0,
		ScreenDisks,
		ScreenCartridge,
		ScreenCassette,
		ScreenJoysticks,
		ScreenMachine,
		ScreenVideo,
		ScreenSound,
		ScreenSnapshots,
		ScreenOther,
		ScreenBrowse,
		ScreenRuntimeLog,
		ScreenFileManager,
		ScreenKeyBindings,
		ScreenMonitor,
	};

	// A file browser that can be entered from any of the file settings.
	enum TBrowseTarget
	{
		BrowseNone = 0,
		BrowseDisk1,
		BrowseDisk2,
		BrowseDisk3,
		BrowseDisk4,
		BrowseCartridge,
		BrowseCassette,
		BrowseExecutable,
		BrowseSnapshotLoad,
		BrowseSnapshotSave,
		BrowseSnapshotErase,
	};

	void OpenScreen (TMenuScreen Screen);
	void MoveSelection (int nDelta);
	/*
	 * Positions the panel from the picture rectangle.  Called at start-up and
	 * again when the aspect ratio changes the picture's shape.
	 */
	void Layout (void);

	void AdjustSetting (int nDelta);
	void ActivateSelection (void);

	/*
	 * Saves the snapshot "Save snapshot" is currently pointed at.  With no
	 * current file, it creates one through SaveNewSnapshot().
	 *
	 * \return TRUE if a snapshot was written.
	 */
	boolean SaveCurrentSnapshot (void);

	/*
	 * Saves a snapshot under the first unused SNAPSHOTn.SAV.
	 *
	 * Needed because the file browser can only list files that already exist,
	 * so on a fresh card there is nothing for it to save to and the first
	 * snapshot could never be made.
	 *
	 * \return TRUE if a snapshot was written.
	 */
	boolean SaveNewSnapshot (void);

	/*
	 * Loads the current snapshot directly.  With no current snapshot -- or a
	 * current file that has disappeared -- opens the Load-snapshot browser.
	 *
	 * \return TRUE if a snapshot was loaded.
	 */
	boolean LoadLastSnapshot (void);

	/* The media part of a snapshot name; returns its length. */
	unsigned BuildSnapshotMedia (char *pBuffer, unsigned nSize) const;

	/*
	 * Removes the image loaded in whatever the current screen has selected.
	 *
	 * Ejecting clears the stored path as well as telling the host, so the two
	 * cannot disagree: a drive shown as loaded but with nothing mounted is a
	 * state the user has no way to understand or correct.
	 *
	 * Does nothing on screens that have nothing to eject.
	 */
	void EjectSelection (void);

	/*
	 * Cassette rewind prompt.  It owns the numeric input while it is open and
	 * keeps the OSD's text-input mode enabled so the keyboard can deliver
	 * digits as characters.
	 */
	void OpenCassetteRewind (void);
	void CloseCassetteRewind (void);
	boolean HandleCassetteRewindKey (int nKey, char c);
	void DrawCassetteRewind (void);

	void OpenBrowser (TBrowseTarget Target);

	/*
	 * Navigation stack.  Switching screens and returning from one are
	 * separate operations: forward navigation saves the parent, returning
	 * restores it instead of resetting the cursor to the top.
	 */
	void SwitchScreen (TMenuScreen Screen);
	void PushCurrentScreen (void);
	boolean ReturnToParent (void);
	boolean ReturnToParentOrOpen (TMenuScreen Fallback);

	/*
	 * Leaves the menu, resolving a pending cassette SIO-mode mismatch first.
	 *
	 * A tape that needs the other mode cannot be loaded until the machine is
	 * rebuilt, and every way out of the menu is a point where the user is about
	 * to use that tape: F12, Escape on the main screen, and the warm-reset,
	 * cold-reset, power-cycle, restart-Pi and close items.  So all of them come
	 * through here, and when a mismatch is pending the requested action is
	 * replaced by a power cycle -- a warm reset would keep the wrong mode, a
	 * cold reset cannot change it, and closing the menu would leave a tape that
	 * cannot load.  A Pi restart is exempt because booting the emulator again
	 * rebuilds the machine anyway.  The rebuild clears the mismatch, so this
	 * cannot loop.
	 *
	 * Every action has one failure path here as well: if the restart or the reset
	 * fails the menu stays open with the reason, rather than closing over a
	 * machine that did not do what was asked.
	 */
	enum TMenuExit
	{
		ExitClose,
		ExitColdReset,
		ExitWarmReset,
		ExitPowerCycle,
		ExitRestartPi
	};

	void ExitMenu (TMenuExit Action);

	/*
	 * The screen a browser belongs to.
	 *
	 * The browser is entered from several screens, so leaving it has to
	 * return where the user started rather than to a fixed one; otherwise a
	 * cartridge chosen from the main screen would drop the user into the
	 * disk screen afterwards.
	 */
	TMenuScreen BrowseOrigin (TBrowseTarget Target) const;

	/*
	 * Lists m_BrowseDirectory into the storage layer.
	 *
	 * The directory and its volume are passed to the storage layer separately,
	 * because that is how FatFs takes them; handing over the whole path as both
	 * builds "USB:USB:/disks" and lists nothing.
	 *
	 * The extension filter is the one the browser was opened with, kept in
	 * m_BrowseFilter, so that walking into a directory or deleting a file does
	 * not change what the browser shows.
	 */
	void ListBrowserDirectory (void);

	void BrowserEnterDirectory (void);

	/* \return TRUE if the listing now shows the parent directory */
	boolean BrowserGoUp (void);

	/* Up one directory, or leave the browser when already at its root. */
	void BrowserBack (void);
	void BrowserMovePage (int nDelta);

	/* Selects the first real entry, or ".." when the directory is empty. */
	void BrowserResetSelection (void);

	void BrowserChoose (void);

	/*
	 * Erases the highlighted snapshot, on the second press.
	 *
	 * Reached from the "Erase snapshot" screen only: the save and load
	 * browsers mount nothing and remove nothing, so that a file cannot be lost
	 * by a key pressed in a screen the user opened for another purpose.
	 *
	 * The first press only asks, and the question expires with the message: a
	 * confirmation that could be answered minutes later is not a safeguard,
	 * because a second press in the same place would then remove a file the
	 * user had forgotten choosing.  See m_nEraseFrames.
	 */
	void BrowserErase (void);

	/*
	 * Forgets a pending erasure.
	 *
	 * When BHIDEMESSAGE is TRUE the question goes with it.  The question is the
	 * only thing the message can be while an erasure is pending, and leaving it
	 * on screen after the key that cancelled it would say the opposite of what
	 * the menu is now waiting for.
	 */
	void ClearPendingErase (boolean bHideMessage);

	/*
	 * Browse filtering.  The storage listing is cached; these helpers build a
	 * smaller view of its indices without touching the card again.
	 */
	void BrowserRebuildView (void);
	const char *BrowserEntry (void) const;
	const char *BrowserEntryAt (unsigned nIndex) const;
	void BrowserAddFilterChar (char c);
	void BrowserRemoveFilterChar (void);
	void BrowserClearFilter (void);

	/* Activates a main-screen shortcut, or does nothing if it has no match. */
	void ActivateMainShortcut (char c);

	/*
	 * A kernel update waiting for its second press.  The scanned file list
	 * lives in m_Updater; m_nUpdateFrames expires the question so a much later
	 * Return cannot start an update the user has forgotten about.
	 */
	void CancelUpdate (void);

	void SaveSettings (void);

	/*
	 * USB key-binding editor.  It occupies the normal OSD body between the
	 * shared header, status line and footer.
	 */
	enum TKeyEditorRepeat
	{
		KeyEditorRepeatNone = 0,
		KeyEditorRepeatLeft,
		KeyEditorRepeatRight,
		KeyEditorRepeatUp,
		KeyEditorRepeatDown,
		KeyEditorRepeatLineStart,
		KeyEditorRepeatLineEnd,
		KeyEditorRepeatPageUp,
		KeyEditorRepeatPageDown,
		KeyEditorRepeatBackspace,
		KeyEditorRepeatDelete
	};

	enum TKeyEditorPromptChoice
	{
		KeyEditorPromptSave = 0,
		KeyEditorPromptDiscard,
		KeyEditorPromptContinue
	};

	void OpenKeyEditor (void);
	void DrawKeyEditor (void);
	void DrawMonitor (void);
	void OpenMonitor (void);
	void DrawKeyEditorPrompt (void);
	void KeyEditorRequestExit (void);
	boolean HandleKeyEditorEvent (int nKey, boolean bPressed, boolean bShift,
				      boolean bControl, char c);
	void KeyEditorApply (TKeyEditorRepeat Repeat);
	void KeyEditorArmRepeat (TKeyEditorRepeat Repeat);
	void KeyEditorEnsureCursorVisible (void);
	void KeyEditorResetColumn (void);
	void KeyEditorMoveVertical (int nDelta);
	void KeyEditorMovePage (int nDelta);
	void KeyEditorInsert (char c);
	void KeyEditorExecutePrompt (void);
	unsigned KeyEditorRows (void) const;
	unsigned KeyEditorColumns (void) const;

	/* Resolves the stored theme (including Random) to a concrete theme. */
	void SelectOsdTheme (int nTheme);
	int PickRandomOsdTheme (void);

	// Drawing helpers, all of them in terms of the video output's primitives
	void DrawMainScreen (void);
	void DrawBrowser (void);
	void DrawRuntimeLog (void);
	void OpenRuntimeLog (void);
	void CloseRuntimeLog (void);
	void ScrollRuntimeLog (int nDelta);
	void ScrollRuntimeLogHorizontal (int nDelta);
	boolean ReadRuntimeLogLine (unsigned nLine, char *pLine, unsigned nSize);
	boolean EnsureRuntimeLogCache (void);
	unsigned RuntimeLogRows (void) const;
	void DrawHeader (const char *pTitle);
	void DrawFooter (const char *pHint, char cShortcut1 = 0,
			 char cShortcut2 = 0, int nShortcutOffset1 = -1,
			 int nShortcutOffset2 = -1);
	void DrawItem (unsigned nY, boolean bSelected, const char *pLabel,
		       const char *pValue, char cShortcut = 0,
		       boolean bClear = FALSE);
#if RASPPI == 5
	void DrawRow (unsigned nRow, boolean bSelected);
#endif
	void DrawStatusLine (void);

	unsigned GetItemCount (void) const;
	const char *GetItemLabel (unsigned nIndex) const;
	const char *GetItemValue (unsigned nIndex) const;

	/*
	 * The fixed submenus carry a synthetic ".." row at index 0.  Native item
	 * indexes stay as they are; the display index is shifted by this helper.
	 * The main menu and the file browser have no such row.
	 */
	boolean HasBackItem (void) const;
	boolean IsItemSelected (unsigned nIndex) const;

	/*
	 * Is PATH inside the user volume's tree?
	 *
	 * The file browser is confined to it: with the SD card chosen the tree
	 * starts at SD:/USERDATA, and the rest of the card -- settings, snapshots,
	 * ROMs -- belongs to the emulator, not to the user's collection.  A path
	 * left in the settings from the other volume is outside it.
	 */
	boolean IsWithinUserBase (const char *pPath) const;

	/* Is the browser already at the root it is allowed to leave from? */
	boolean AtBrowserRoot (void) const;

	/* Case-insensitive comparison of two paths. */
	static boolean SamePath (const char *pA, const char *pB);

	// Names shown for enumerated settings
	static const char *MachineName (int nMachine);
	static const char *RamName (int nRamKB);
	static const char *VideoName (int nStandard);
	static const char *ArtifactName (int nArtifact);
	static const char *KeyboardName (int nMode);
	static const char *ResolutionName (int nResolution);
	static const char *JoystickInterfaceName (int nInterface);
	static const char *AspectName (int nAspect);
	static const char *PictureAspectName (int nAspect, int nCropping);
	static const char *CroppingName (int nCropping);
	static const char *ScanlineFactorName (int nPercent);
	static const char *BaseName (const char *pPath);
	boolean FitsAspect (int nAspect) const;

private:
	CAtariVideoOut *m_pVideo;
	CAtariStorage *m_pStorage;
	CAtariMenuHost *m_pHost;
	TAtariSettings *m_pSettings;

	char m_SettingsPath[SETTINGS_PATH_MAX];
	char m_SnapshotPath[SETTINGS_PATH_MAX];

	boolean m_bOpen;
	boolean m_bTrapUI;
	boolean m_bSuppressOsdLog;	/* trap Monitor and run transitions are not OSD sessions */
	boolean m_bShortcutSession;	/* Escape from the target closes the OSD too */
	boolean m_bTransparentBackgroundPrepared;
	int m_nActiveOsdTheme;
	unsigned m_nRandomState;
	TMenuScreen m_Screen;
	unsigned m_nSelected;
	boolean m_bBackSelected;

#if RASPPI == 5
	boolean m_bSelectionMoved;
	boolean m_bDrawnValid;
	unsigned m_nDrawnScreen;
	unsigned m_nDrawnRow;
	unsigned m_nDrawnCount;
	int m_nDrawnTheme;
#endif

	// Auto-repeat: the held navigation key, and when it next fires.
	int m_nRepeatKey;
	unsigned m_nRepeatAtTicks;
	unsigned m_nRepeatIntervalMs;
	boolean m_bRepeatDispatch;
	boolean m_bSavePending;

	// Automatic close after five minutes without user interaction.
	unsigned m_nIdleDeadlineSeconds;

	// File browser state
	TBrowseTarget m_BrowseTarget;
	char m_BrowseDirectory[SETTINGS_PATH_MAX];
	char m_BrowseFilter[STORAGE_MAX_FILTER];
	char m_BrowseSearch[32];	// typed filter, empty when unused
	unsigned m_nBrowseSearchLength;
	unsigned *m_pBrowserView;		// indices into the listing
	unsigned m_nBrowserViewCapacity;
	unsigned m_nBrowserViewCount;
	unsigned m_nBrowseTop;		// first visible entry
	unsigned m_nBrowserSelected;
	boolean m_bBrowserBackSelected;

	/*
	 * An erasure waiting for its second press: the file, and how many drawn
	 * frames the question is still open for.  Empty when nothing is pending.
	 */
	char m_ErasePath[SETTINGS_PATH_MAX];
	unsigned m_nEraseFrames;

	// Transient message shown at the bottom, and how many frames are left
	char m_Message[80];
	unsigned m_nMessageFrames;

	// usbkeys.cfg editor state.  The text itself lives in the shared buffer
	// owned by usb_keymap_file.cpp; only cursor and view state live here.
	boolean m_bKeyEditorPrompt;
	boolean m_bKeyEditorDirty;
	unsigned m_nKeyEditorPromptChoice;
	unsigned m_nKeyEditorLength;
	unsigned m_nKeyEditorCursor;
	unsigned m_nKeyEditorTopLine;
	unsigned m_nKeyEditorLeftColumn;
	unsigned m_nKeyEditorDesiredColumn;
	TKeyEditorRepeat m_nKeyEditorRepeat;

	// Cassette rewind prompt: the target number, and whether the default has
	// not yet been replaced by the first typed digit.
	boolean m_bRewindPrompt;
	boolean m_bRewindFresh;
	char m_RewindInput[12];
	char m_RewindError[48];

	/*
	 * Screen navigation history.  Each entry is a parent screen and the
	 * cursor position to restore when the user comes back to it.
	 */
	struct TMenuNavEntry
	{
		TMenuScreen	Screen;
		unsigned	nSelected;
		boolean		bBackSelected;
	};

	static const unsigned MenuNavMax = 16;
	TMenuNavEntry	m_NavStack[MenuNavMax];
	unsigned	m_nNavDepth;

	// Kernel update: scanned files, and how long the confirmation stays open.
	CAtariUpdater m_Updater;
	unsigned m_nUpdateFrames;

	// Runtime-log viewer state.  Allocated only while the viewer is open.
	FILE *m_pLogFile;
	unsigned *m_pLogOffsets;
	char *m_pLogCache;
	u8 *m_pLogCacheValid;
	unsigned m_nLogCacheRows;
	unsigned m_nLogCacheTop;
	boolean m_bLogCacheFilled;
	unsigned m_nLogLineCount;
	unsigned m_nLogFirst;
	unsigned m_nLogTotalLines;
	unsigned m_nLogTopLine;
	unsigned m_nLogLeft;
	unsigned m_nLogMaxLength;
	boolean m_bLogTruncated;

	CFileManager m_FileManager;
	CMonitor	*m_pMonitor;

	/*
	 * Vertical layout, derived from the font in Initialize().
	 *
	 * These used to be pixel literals chosen for the 16 pixel font -- a 40 pixel
	 * header, rows 26 apart, bands anchored 34 and 60 pixels above the bottom.
	 * With a smaller font those numbers leave the panel looking empty and the
	 * text crowding its bands, so they are computed from the line height
	 * instead: the OSD follows whatever font it is given.
	 */
	TOsdLayout m_Layout;
	unsigned m_nLabelColumn;	// x offset of the value column
	unsigned m_nItemTop;		// first item row, below the header
	unsigned m_nStatusOffset;	// status line, above the bottom edge
	unsigned m_nMessageOffset;	// message line, above the status line
	unsigned m_nVisibleRows;	// list rows between the header and the status
};

#endif
