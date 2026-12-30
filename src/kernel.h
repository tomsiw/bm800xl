//
// kernel.h
//
// The emulator's main application class.
//
// Circle calls Initialize() once and then Run(), which is where the machine
// spends the rest of its life.  Everything this class owns is either a Circle
// subsystem (timer, USB, SD card) or one of the emulator's own modules, and its
// job is to bring them up in the right order, translate settings into the
// emulation configuration, and drive the frame loop.
//
#ifndef _atari_kernel_h
#define _atari_kernel_h

#include <circle/actled.h>
#include <circle/devicenameservice.h>
#include <circle/exceptionhandler.h>
#include <circle/interrupt.h>
#include <circle/koptions.h>
#include <circle/logger.h>
#include <circle/screen.h>
#include <circle/serial.h>
#include <circle/timer.h>
#include <circle/types.h>
#include <circle/usb/usbhcidevice.h>

#include <SDCard/emmc.h>

#include <stdint.h>

#include "atari_port.h"
#include "audio_out.h"
#include "bootlog.h"
#include "config/settings.h"
#include "input/keyboard.h"
#include "input/joystick_menu.h"
#include "input/joystick_types.h"
#include "osd/osd_menu.h"
#include "storage/storage.h"
#include "video/video_out.h"

// Circle does not ship a kernel class: every application defines its own, which
// is why this one does too.
enum TShutdownMode
{
	ShutdownNone,
	ShutdownHalt,
	ShutdownReboot,
#if RASPPI == 5
	ShutdownPowerOff
#endif
};

/*
 * An exception handler that writes to the runtime log as well as the serial port.
 *
 * Circle's own handler dumps the exception to the text console and halts.  On a
 * machine with no serial console that dump exists only on the screen, so a fault
 * that leaves the picture frozen leaves no record of itself anywhere -- which is
 * exactly the situation this project kept hitting.  Overriding Throw() puts the
 * same information in RUNTIMELOG.TXT, where it survives the machine being turned
 * off.
 *
 * With the text console removed, the runtime log is the only place a fault can be
 * recorded at all: the base implementation's dump no longer has a screen to go to.
 */
class CAtariExceptionHandler : public CExceptionHandler
{
public:
	void Throw (unsigned nException, TAbortFrame *pFrame) override;
};

class CKernel
{
public:
	CKernel (void);
	~CKernel (void);

	boolean Initialize (void);

	TShutdownMode Run (void);

protected:
	// Do not change this order: each of these needs the ones before it.
	// Protected rather than private so that the emulator subclass can use them.
	CActLED			m_ActLED;
	CKernelOptions		m_Options;
	CDeviceNameService	m_DeviceNameService;
	/*
	 * No CScreenDevice here.  The text console allocated its own framebuffer,
	 * cleared it, displayed a few lines of start-up text, and was then replaced by
	 * the emulator's own framebuffer -- a visible text flash and a second display
	 * mode switch on the way to the picture.  Everything it was used for is now
	 * buffered in the boot log (which is written to the SD card as soon as one is
	 * mounted) and, if one is attached, sent to the serial port.
	 */
	CSerialDevice		m_Serial;
	CAtariExceptionHandler	m_ExceptionHandler;
	CInterruptSystem	m_Interrupt;
	CTimer			m_Timer;
	CLogger			m_Logger;
};

class CAtariKernel : public CKernel, public CAtariMenuHost
{
public:
	CAtariKernel (void);
	~CAtariKernel (void);

	/// \return Initialization successful?
	boolean Initialize (void);

	/// \return Reason for the emulator to stop, if it ever does
	TShutdownMode Run (void);

	// --- CAtariMenuHost ---------------------------------------------------
	boolean ApplySettings (const TAtariSettings &Settings);

	/*
	 * What the running machine is configured for.
	 *
	 * ApplySettings() compares against this and applies only what differs, so
	 * an unchanged setting costs one comparison instead of a call into the core
	 * -- and, for RAM and the machine type, instead of a restart of the emulated
	 * machine.
	 */
	/* One line about the last snapshot load, shown by the menu. */
	char		m_SnapshotNotice[96];

	/* Microseconds the last frame spent in the fill and in the OSD. */
	unsigned	m_nFillUs;
	unsigned	m_nOsdUs;

	TAtariSettings	m_AppliedSettings;
	boolean		m_bSettingsApplied;
	boolean MountDisk (int nDrive, const char *pPath, boolean bReadOnly);
	boolean DiskIsReadOnly (int nDrive);
	boolean MountCartridge (const char *pPath);
	boolean MountCassette (const char *pPath, boolean bReadOnly);
	boolean LoadExecutable (const char *pPath);
	boolean SetCassetteWriteProtect (boolean bReadOnly);
	unsigned GetCassettePosition (void);
	unsigned GetCassetteSize (void);
	boolean RewindCassette (unsigned nPosition);
	boolean CassetteModeMismatch (void);
	const char *GetCassetteModeMessage (void);
	boolean SaveSnapshot (const char *pPath);
	boolean LoadSnapshot (const char *pPath);

	/*
	 * What the last snapshot load wants to say beyond "loaded" -- an image it
	 * needed that is no longer on the card, for instance.  Empty when there is
	 * nothing to say.
	 */
	const char *GetSnapshotNotice (void);

	/* Adds one item to that notice. */
	void AppendSnapshotNotice (const char *pFormat, ...);
	void ColdReset (void);
	void WarmReset (void);
	void RestartPi (void);
	void SetTextInputActive (boolean bActive);
	boolean PowerCycle (void);
	void SwapJoystickPorts (void);
	void ClearMediaFromSettings (void);
	const char *GetLastError (void);
	boolean GetResetShortcut (char *pName, unsigned nSize);
	boolean GetPowerCycleShortcut (char *pName, unsigned nSize);
	const char *GetCloseMenuHint (void);
	void MenuOpened (void);
	void MenuClosed (void);
	void RecoverUSBStorage (void) override;
	boolean ConsumeCancelRequest (void) override;

private:
	// Builds the configuration the emulation core needs from the settings.
	// Not const: it fills in m_EmulatorConfig, which the core holds a pointer
	// to for the duration of ATARI_Init().
	void MakeEmulatorConfig (const atari_config_t *&pConfig);

	// Mounts everything the settings say should be mounted.
	void MountMediaFromSettings (void);

	// Brings up the audio device and hands it to the emulation layer.
	boolean InitializeAudio (void);

	// Creates the keyboard the settings ask for.
	boolean InitializeKeyboard (void);

	/*
	 * Checks the cold-boot recovery shortcut after the keyboard exists.
	 * Returns TRUE when defaults were restored and the Pi must reboot.
	 */
	boolean CheckBootRecovery (void);

	/* Stops and restarts emulated time around an OSD pause. */
	void PauseEmulation (void);
	void ResumeEmulation (void);

	/*
	 * The debugger calls this from an instruction boundary inside the CPU
	 * loop.  It runs the OSD Monitor as a nested UI loop until the user
	 * resumes or leaves the debug session.
	 */
	static void DebugTrap (void *pContext, int reason, unsigned address);
	void EnterDebugMonitor (int reason, unsigned address);

	/*
	 * Releases the fault-trap hold set when Q leaves a fault Monitor for the
	 * ordinary OSD.  Reset and power cycle release it because they replace
	 * the stopped machine; closing that OSD releases it so the fault can
	 * enter the Monitor again if it is still there.
	 */
	void ReleaseFaultTrapHold (void);

	/*
	 * Reports a failed start-up on screen and holds it there.
	 *
	 * Anything that stops the emulator before it can run must go through this,
	 * so that the failure is visible without a serial cable.  Returns after a
	 * delay; the caller is expected to return FALSE so that main() halts.
	 */
	void ReportStartupFailure (const char *pWhat);

	/*
	 * Brings up the controllers: USB gamepads, and the two 9-pin ports on GPIO.
	 *
	 * Never fatal.  A machine with no controller is a normal thing to have, and
	 * one plugged in later is noticed by the drivers.
	 */
	void InitializeJoysticks (void);

	/*
	 * Binds the two controllers to the two Atari ports in the order the settings
	 * ask for, and is called again when the swap row changes -- that is the
	 * whole of a live swap, because only the handle in the slot changes.
	 */
	void BindJoysticks (void);

	// Reads usbkeys.cfg and hands it to the USB keyboard driver.
	void LoadKeyboardMap (void);

	// Runs one frame: keyboard, emulation, screen, sound, menu.
	void RunFrame (void);

	/*
	 * Executes emulator actions queued by the keyboard.  Quick save/load use
	 * the OSD's current snapshot when it still exists, otherwise the dedicated
	 * QuickSave.sav slot.  Screen actions are latched for the next frame
	 * boundary, where the OSD can be opened with the frame state in step.
	 */
	void HandleMetaActions (void);
	void ShowNotice (const char *pFormat, ...);
	void DrawNotice (void);
	void AdjustVolume (int nDelta);
	boolean ResolveQuickSnapshotPath (char *pPath, unsigned nSize);
	void QuickSave (void);
	void QuickLoad (void);

	// Reports keyboard presence once it is a fact rather than a guess about
	// enumeration timing.  Called at the top of every frame.
	void UpdateKeyboardStatus (void);

	// The host clock and idle functions the emulation core calls.  Their
	// signatures are fixed by src/port/atari_port.h.
	static uint64_t GetHostClock (void *pContext);
	static void IdleUntil (void *pContext, uint32_t nMicroseconds);

private:
	/*
	 * Start-up progress, and the report shown if start-up fails.
	 *
	 * A pointer, not a member: the log holds about 8 KB of buffers and this
	 * object is a local in main(), so a member would put them on the stack.  See
	 * CBootLog::Get().
	 *
	 * Declared first because it is initialised first, and because it is the
	 * thing that describes everything below it.  Set in Initialize(), not in the
	 * constructor, so that it cannot be created before Circle's timer exists.
	 */
	CBootLog	       *m_pBootLog;

	// The USB controller and the SD card interface need the interrupt system
	// and the timer, both of which come from CKernel.
	CUSBHCIDevice		m_USBHCI;
	CEMMCDevice		m_EMMC;

	// Emulator modules
	CAtariStorage		m_Storage;
	CAtariVideoOut		m_Video;
	CAtariMenu		m_Menu;
	CAtariMenuJoystick	m_MenuJoystick;
	CAtariKeyboard	       *m_pKeyboard;
	audio_sink_t	       *m_pAudioSink;

	/*
	 * The two controllers, in the order they were created: handle 0 is "gamepad
	 * 1" or GPIO port 1, whichever interface is selected.  Kept so that swapping
	 * the ports can re-bind them without recreating anything.
	 */
	atari_joystick_t       *m_pJoystickHandle[2];

	// Configuration in force
	TAtariSettings		m_Settings;
	atari_config_t		m_EmulatorConfig;

	char			m_SettingsPath[SETTINGS_PATH_MAX];

	boolean			m_bInitialized;
	boolean			m_bRestartPi;
	boolean			m_bAudioOpen;

	/*
	 * A .XEX selected from the OSD is loaded after the menu closes: BINLOAD
	 * performs a cold start, which must not happen inside the OSD key handler.
	 */
	boolean			m_bXexPending;
	char			m_XexPath[SETTINGS_PATH_MAX];

	/*
	 * Whether the USB host controller started.  Enumeration is driven from the
	 * frame loop, and asking a controller that failed to start would only
	 * assert.
	 */
	boolean			m_bUSBReady;

	// Set once the first frame has been drawn, so that a hang during start-up
	// can be told from a hang after the emulator was running.
	boolean			m_bFirstFrameDrawn;

	/*
	 * Whether the last drawn frame was a static OSD frame.
	 *
	 * With STATIC_OSD the picture stops being repainted when the menu opens, so
	 * that is the moment the two halves of the framebuffer have to be brought
	 * into agreement -- otherwise every OSD redraw swaps the background for a
	 * different frame.  See CopyFrontToBack().
	 */
	boolean			m_bStaticOSDWasOpen;

	/*
	 * Transient on-screen feedback, used by the Joystick mode and volume
	 * actions.  The deadline uses Circle's 100 Hz tick counter and is consulted
	 * only while the notice is active.
	 */
	boolean			m_bNotice;
	unsigned		m_nNoticeUntilTicks;
	char			m_NoticeText[32];

	/*
	 * A screen-open request is latched when its meta action is consumed and
	 * serviced at the next frame boundary.  At most one request is kept.
	 */
	TAtariMetaAction	m_nPendingOsdAction;

	/*
	 * Frame errors are reported once per distinct reason rather than every
	 * frame.  A CPU crash is handled once according to CRASH_ACTION: its logs
	 * are archived, then the configured restart, colour warning or red halt
	 * runs.  See RunFrame().
	 */
	boolean			m_bFrameErrorReported;
	boolean			m_bCrashHandled;
	boolean			m_bCrashHalt;
	boolean			m_bEmulationPaused;
	boolean			m_bOpenOsdAfterTrap;
	boolean			m_bFaultOsdPending;
	boolean			m_bFaultOsdOpen;
	char			m_LastFrameError[96];

	/*
	 * Keyboard presence, reported when it is a fact rather than a guess.
	 *
	 * Start-up scans the USB bus before Circle has registered a keyboard, so a
	 * message there would appear on a machine whose keyboard works -- which is
	 * what it used to do, and why it was worth ignoring.  The frame loop checks
	 * instead: a notice when a keyboard appears, and a warning only once enough
	 * frames have gone by that its absence is real.
	 */
	boolean			m_bKeyboardSeen;
	boolean			m_bKeyboardWarned;
	unsigned		m_nKeyboardFrames;
};

#endif
