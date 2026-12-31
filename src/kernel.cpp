//
// kernel.cpp
//
// The emulator's main application class.  See kernel.h.
//
// Start-up order matters and is worth stating once:
//
//   1. The screen and logger come up first, so that anything that goes wrong
//      afterwards can be seen.
//   2. The interrupt system, timer and USB follow.  USB needs the timer and the
//      interrupt system; the SD card needs the same.
//   3. The SD card is mounted, because the settings and the OS ROM images live
//      there.  A failure here is fatal: without the ROMs there is no machine.
//   4. Settings are read, then applied to the emulation core, which is started
//      with them.  The audio device is opened before the core because the core
//      negotiates the sample rate with it.
//   5. Finally the menu is given its pointers and the frame loop starts.
//
#include "kernel.h"

#include "led_activity.h"

#include <circle/logger.h>
#include <circle/memory.h>
#if RASPPI == 5
#include <circle/startup.h>
#endif
#include <circle/string.h>
#include <circle/util.h>

#include "host_services.h"
#include "audio_out.h"
#include "version.h"

#include <errno.h>
#include <stdarg.h>

/*
 * NOTE: routing newlib's reentrant allocator (_malloc_r and friends) directly
 * onto Circle's was tried here and REVERTED.  Circle's CHeapAllocator is not
 * reentrant, and newlib's internals allocate from contexts it never expected --
 * the scheduler's tasks and the USB driver task -- which produced 2-3 fps, a
 * 45-second USB timeout and a frozen OSD.
 *
 * The narrower approach below is used instead: newlib keeps its own allocator
 * and its own bookkeeping, but the memory it grows into is carved from Circle's
 * heap.  Only the occasional _sbrk call touches Circle's allocator, so the
 * reentrancy exposure is rare rather than on every allocation.
 */

/*
 * newlib's heap, carved from Circle's.
 *
 * Without this, _sbrk comes from libnosys and can never return memory, so every
 * allocation made inside newlib -- strdup, asprintf, setvbuf, the float
 * formatter for large conversions -- fails with NULL.  Code that does not check
 * writes through that NULL, and which address gets corrupted then depends only
 * on the link layout: the exact shape of the fault this port has been chasing.
 *
 * A single block is taken from Circle's heap on first use and handed to newlib
 * in the linear fashion _sbrk requires.  Once newlib owns it, its own allocator
 * manages all the small allocations, which is why the non-reentrant Circle heap
 * is touched at most a few times per boot.
 */
#define NEWLIB_HEAP_BYTES	(256 * 1024)

extern "C" void *malloc (size_t);

static u8 *s_pNewlibHeap = 0;
static size_t s_nNewlibHeapUsed = 0;

extern "C" void *_sbrk (ptrdiff_t nBytes)
{
	if (s_pNewlibHeap == 0) {
		s_pNewlibHeap = (u8 *) malloc (NEWLIB_HEAP_BYTES);
		if (s_pNewlibHeap == 0) {
			errno = ENOMEM;
			return (void *) -1;
		}
	}

	if (nBytes < 0 || s_nNewlibHeapUsed + (size_t) nBytes > NEWLIB_HEAP_BYTES) {
		errno = ENOMEM;
		return (void *) -1;
	}

	u8 *pResult = s_pNewlibHeap + s_nNewlibHeapUsed;
	s_nNewlibHeapUsed += (size_t) nBytes;

	return pResult;
}

#include "input/joystick.h"
#include "input/gpio_joystick.h"
#include "input/keyboard_joystick.h"
#include "input/usb_keymap.h"
#include "input/usb_keymap_file.h"
#include "osd/atari_font.h"

#include "vfs.h"

#include <string.h>

static const char FromKernel[] = "kernel";

// Where settings, snapshots and the ROM images live on the SD card.
static const char SystemDirectory[] = "/ATARI";

// Runs at 1 MHz, so this counts microseconds.  See GetHostClock().
static CAtariKernel *s_pKernelForClock = 0;

/* ---------------------------------------------------------------------------
 * CKernel -- the Circle boilerplate every application needs
 *
 * Circle has no base kernel class; each application brings its own, and this is
 * the standard shape: construct the devices, bring them up in dependency order,
 * and hand control to Run().
 * ------------------------------------------------------------------------- */

// The initializer order below matches the member declaration order in kernel.h,
// which is also the order Circle requires.
/*
 * Runtime log sink: the C++ side of the function pointer the platform layer
 * calls.  extern "C" so that its type matches atari_runtime_log_fn exactly
 * rather than relying on the two languages agreeing about linkage.
 */
extern "C" void RuntimeLogSink (const char *pMessage)
{
	CBootLog::Get ()->RecordRuntime (pMessage);
}

/*
 * Exception reporting.
 *
 * The screen dump is the only witness Circle normally leaves, and it is lost the
 * moment the machine is powered off.  These write the same thing to the runtime
 * log first, flushed line by line, and then hand over to the base handler so the
 * on-screen behaviour is exactly as it was.
 */
/*
 * A log target that writes Circle's own messages into our runtime log.
 *
 * Circle's drivers report through CLogger -- the HDMI sound device, for one,
 * explains exactly why it refused to start -- but the default target is the
 * framebuffer console, which paints text over the Atari picture and is lost as
 * soon as the machine is powered off.  Raising the screen threshold to silence
 * them also silenced the explanations.
 *
 * Installing this as the logger's target keeps the screen clean and puts those
 * messages in runtimelog.txt, where they can be read afterwards.  Lines are
 * forwarded as they arrive and prefixed so they are distinguishable from ours.
 */
class CRuntimeLogTarget : public CDevice
{
public:
	int Write (const void *pBuffer, size_t nCount) override
	{
		const char *pText = (const char *) pBuffer;
		size_t nStart = 0;

		for (size_t i = 0; i < nCount; i++)
		{
			if (pText[i] != '\n')
			{
				continue;
			}

			if (i > nStart)
			{
				Forward (pText + nStart, i - nStart);
			}

			nStart = i + 1;
		}

		// A final chunk without a newline still deserves to be recorded.
		if (nStart < nCount)
		{
			Forward (pText + nStart, nCount - nStart);
		}

		return (int) nCount;
	}

private:
	void Forward (const char *pText, size_t nLength)
	{
		// The runtime log writes whole lines of bounded length.
		static const size_t MaxLength = 160;
		char Line[MaxLength + 1];

		if (nLength > MaxLength)
		{
			nLength = MaxLength;
		}

		memcpy (Line, pText, nLength);
		Line[nLength] = '\0';

		if (!s_bRuntimeLogReady)
		{
			// Nothing to write to yet; the log file opens later than the first
			// messages, and those are boot noise we can afford to lose.
			return;
		}

		CBootLog::Get ()->RecordRuntimef ("circle: %s", Line);
	}

public:
	static void SetReady (boolean bReady) { s_bRuntimeLogReady = bReady; }

private:
	static boolean s_bRuntimeLogReady;
};

boolean CRuntimeLogTarget::s_bRuntimeLogReady = FALSE;

static CRuntimeLogTarget s_RuntimeLogTarget;

/*
 * Frame timing was measured here and reported every 300 frames as
 * "frame cost (us): emulate ..., fill ...".  It served its purpose: it is what
 * showed that the picture fill, not the emulation, was blowing the frame budget
 * on the slower boards.  Both the measurement and the line are gone now -- the
 * periodic stats line in the port carries the frame rate, and a per-frame cost
 * line is not something the log needs while the emulator is healthy.
 */

void CAtariExceptionHandler::Throw (unsigned nException, TAbortFrame *pFrame)
{
	CBootLog::Get ()->RecordRuntimef ("*** EXCEPTION %u -- the machine has "
					 "halted; this is the last line it wrote",
					 nException);

	/*
	 * Leave a note for the next boot.
	 *
	 * This is deliberately the first thing done: one byte written to a file
	 * beside the settings.  The next boot reads it, ejects all media, restores
	 * the machine defaults and saves them, so a disk image that crashes the
	 * emulator cannot trap the user in a crash loop -- the image is re-mounted
	 * from the settings before any menu can be reached.
	 *
	 * Nothing more is attempted here on purpose.  Writing settings would mean
	 * trusting the FAT layer while the CPU is in an unknown state; one byte is
	 * the smallest footprint that still carries the message.
	 */
	ATARI_MarkCrashed ();

	/*
	 * What the emulated machine was doing.  The host fault address says where
	 * our CPU jumped; this says where the Atari's CPU was, which is the thing
	 * that identifies the ROM routine the crash is hiding behind.
	 */
	ATARI_LogCrashState ();

	/*
	 * The faulting address, which is the only thing that identifies the culprit.
	 *
	 * An undefined instruction says the CPU jumped somewhere that is not code,
	 * but not where or why.  ELR_EL1 is the address of that instruction, and
	 * resolving it against the symbol table names the function outright -- a
	 * virtual dispatch through a corrupted object, or a return address that a
	 * buffer overran, both become obvious once the address is known.
	 *
	 * SP_EL1 is included because a stack pointer near the bottom of the kernel
	 * stack means the fault is a stack overrun rather than a stray pointer, and
	 * the two need looking for in completely different places.
	 */
	if (pFrame != 0)
	{
		CBootLog::Get ()->RecordRuntimef (
			"    fault PC 0x%08lx  ESR 0x%08lx  FAR 0x%08lx",
			(unsigned long) pFrame->elr_el1,
			(unsigned long) pFrame->esr_el1,
			(unsigned long) pFrame->far_el1);

		CBootLog::Get ()->RecordRuntimef (
			"    SP_EL1  0x%08lx  SP_EL0 0x%08lx  SPSR 0x%08lx",
			(unsigned long) pFrame->sp_el1,
			(unsigned long) pFrame->sp_el0,
			(unsigned long) pFrame->spsr_el1);
	}

	CExceptionHandler::Throw (nException, pFrame);
}

CKernel::CKernel (void)
:	m_Serial (&m_Interrupt, 0),
	m_Timer (&m_Interrupt),
	/*
	 * Errors and panics only.
	 *
	 * At the time this was written Circle's logger drew to the text console, so
	 * at its default level every notice and warning from the framework and from
	 * this kernel appeared over the emulated machine's picture -- including the
	 * version banner and the USB enumeration chatter.  The console has since been
	 * removed and the logger now targets the serial port, where the chatter costs
	 * nothing; the level is kept as it is because a real Atari shows its own
	 * screen and nothing else, and because it also governs how much the file log
	 * keeps.
	 *
	 * LogError is deliberately not LogNone: a failure that the user cannot see
	 * is worse than a line of text, and the whole boot sequence reported itself
	 * silently before the emulator reached the point of being able to say
	 * anything at all.  Everything below LogError still reaches the log file.
	 */
	/*
	 * The threshold is on what Circle is allowed to *generate*, not on where it
	 * goes: the check happens before any target is consulted, so a logger built
	 * with LogPanic silently discarded every error the drivers reported -- which
	 * is why the HDMI sound device's own explanation never appeared anywhere.
	 *
	 * The target is our runtime-log device, not the screen, so the picture stays
	 * clean regardless of this level.  Warnings are the useful floor: they
	 * include the reasons drivers refuse to start, without the per-frame noise
	 * that debug output would add.
	 */
	m_Logger (LogWarning, &m_Timer)
{
	/*
	 * Two blinks and then lit: the LED's resting state is on from here, and only
	 * file access or a failure changes it.  See src/led_activity.cpp.
	 */
	ATARI_LED_Start ();
}

CKernel::~CKernel (void)
{
}

boolean CKernel::Initialize (void)
{
	boolean bOK = TRUE;

	/*
	 * No text console is brought up.
	 *
	 * It used to be initialized here, which allocated a framebuffer of its own,
	 * cleared it and showed a few lines of start-up text -- all of which was
	 * then thrown away when the emulator's framebuffer replaced it.  Removing it
	 * saves that allocation and clear, removes the visible text flash, and
	 * leaves the display untouched until the emulated machine's own picture
	 * appears.
	 *
	 * The serial port stays: it costs almost nothing, works without a card or a
	 * display, and is the only output available if the SD card cannot be mounted.
	 */

	if (bOK)
	{
		// Only used for the log; a board with no serial cable attached must
		// still boot.
		m_Serial.Initialize (115200);
	}

	if (bOK)
	{
		/*
		 * The logger targets the serial port.
		 *
		 * It used to fall back to the screen when the configured log device was
		 * not found, which is no longer possible: with no console there is
		 * nothing to fall back to.  m_Serial is a CDevice and is always present
		 * (writes to an unconnected port are harmless), so the logger always has
		 * somewhere valid to go, and this project installs its own file target
		 * later anyway.
		 */
		CDevice *pTarget =
			CDeviceNameService::Get ()->GetDevice (m_Options.GetLogDevice (), FALSE);
		if (pTarget == 0)
		{
			pTarget = &m_Serial;
		}
		bOK = m_Logger.Initialize (pTarget);
	}

	if (bOK)
	{
		bOK = m_Interrupt.Initialize ();
	}

	if (bOK)
	{
		bOK = m_Timer.Initialize ();
	}

	return bOK;
}

// The Circle members are constructed by the CKernel base class, in its order.
CAtariKernel::CAtariKernel (void)
:	m_pBootLog (0),
	m_USBHCI (&m_Interrupt, &m_Timer, TRUE),
	/*
	 * No LED for the SD driver: it blinks around every block transfer, and the
	 * LED is driven by led_activity.cpp instead -- off while a file is being
	 * read, on when it is not.  Circle's constructor takes 0 for exactly this.
	 */
	m_EMMC (&m_Interrupt, &m_Timer, 0),
	m_pKeyboard (0),
	m_pAudioSink (0),
	m_bSettingsApplied (FALSE),
	m_pJoystickHandle{0, 0},
	m_bInitialized (FALSE),
	m_bRestartPi (FALSE),
	m_bAudioOpen (FALSE),
	m_bXexPending (FALSE),
	m_bUSBReady (FALSE),
	m_bFirstFrameDrawn (FALSE),
	m_bStaticOSDWasOpen (FALSE),
	m_bNotice (FALSE),
	m_nNoticeUntilTicks (0),
	m_nPendingOsdAction (AtariMetaNone),
	m_bFrameErrorReported (FALSE),
	m_bCrashHandled (FALSE),
	m_bCrashHalt (FALSE),
	m_bEmulationPaused (FALSE),
	m_bOpenOsdAfterTrap (FALSE),
	m_bFaultOsdPending (FALSE),
	m_bFaultOsdOpen (FALSE),
	m_bKeyboardSeen (FALSE),
	m_bKeyboardWarned (FALSE),
	m_nKeyboardFrames (0)
{
	m_SettingsPath[0] = '\0';
	m_XexPath[0] = '\0';
	m_LastFrameError[0] = '\0';
	m_NoticeText[0] = '\0';
	memset (&m_EmulatorConfig, 0, sizeof m_EmulatorConfig);

	s_pKernelForClock = this;
}

CAtariKernel::~CAtariKernel (void)
{
	// The emulation core must be shut down before the modules it calls into
	// go away, and before the audio device it writes to.
	if (m_bInitialized)
	{
		ATARI_Exit ();
	}

	// It is the host's job to release the audio sink that was handed over.
	delete m_pAudioSink;
	m_pAudioSink = 0;

	delete m_pKeyboard;
	m_pKeyboard = 0;

	s_pKernelForClock = 0;
}

/*
 * Reading the ARM generic timer directly.
 *
 * Circle's CTimer is not available until CKernel::Initialize() has brought up the
 * interrupt system and the timer itself, and the whole point here is to measure
 * what happened *before* that -- the firmware's own start-up and Circle's system
 * init.  The generic counter is free-running from power-on and readable at any
 * time, so it can measure the interval that CTimer cannot.
 *
 * CNTFRQ_EL0 reports the frequency; on this SoC it is 54 MHz or 19.2 MHz
 * depending on the model, so it must be read rather than assumed.
 */
static u64 ReadBootCounter (void)
{
	u64 nValue;
	__asm volatile ("mrs %0, cntpct_el0" : "=r" (nValue));
	return nValue;
}

static u64 ReadBootCounterHz (void)
{
	u64 nValue;
	__asm volatile ("mrs %0, cntfrq_el0" : "=r" (nValue));
	return nValue != 0 ? nValue : 1;
}

boolean CAtariKernel::Initialize (void)
{
	/*
	 * Taken as early as this project has any control at all: the difference
	 * between this reading and the one after CKernel::Initialize() is the
	 * firmware plus Circle's system init, and it is the largest unexplained block
	 * in the boot.
	 */
	const u64 nEntryTicks = ReadBootCounter ();
	const u64 nEntryHz = ReadBootCounterHz ();
	/*
	 * The boot log is created here rather than in the constructor.
	 *
	 * It holds about 8 KB of buffers, and the kernel object is a local in
	 * main() -- on the stack -- so the log lives in .bss behind Get().  Get()
	 * must not be called until CKernel's members exist, because it may ask the
	 * timer for the time and CTimer::Get() asserts when there is no timer.
	 * Calling it from the initialiser list would run before the timer.
	 */
	m_pBootLog = CBootLog::Get ();

	/*
	 * From here to the first frame, every step is reported into the message
	 * buffer.  There is no text console any more, so nothing is shown until the
	 * emulator's own framebuffer is up.  If anything below fails, the buffered
	 * messages are painted on screen and written to a file on the SD card, so the
	 * machine explains itself instead of showing nothing.
	 */
	m_pBootLog->Stage (BootStagePowerOn);

	// Bring up the serial port, logger, interrupt system and timer first, so that
	// anything that goes wrong afterwards has somewhere to be reported.
	if (!CKernel::Initialize ())
	{
		// Not even Circle's own initialisation completed.  There is nowhere to
		// report to, but the caller still gets an honest FALSE.
		return FALSE;
	}

	/*
	 * Now that the timer exists, report how the first seconds were spent.
	 *
	 * "since power-on" is everything before this project ran: firmware, load of
	 * the kernel image, and Circle's system init.  "Circle init" is the text
	 * console, serial, logger, interrupt system and timer.  Both figures are in
	 * milliseconds from the free-running counter, so they do not depend on the
	 * boot log's own clock.
	 */
	{
		u64 nNow = ReadBootCounter ();
		u64 nSincePowerOnMs = (nNow * 1000) / nEntryHz;
		u64 nCircleMs = ((nNow - nEntryTicks) * 1000) / nEntryHz;

		m_pBootLog->Recordf ("boot timing: %lu ms since power-on, of which "
				     "%lu ms is Circle's own init",
				     (unsigned long) nSincePowerOnMs,
				     (unsigned long) nCircleMs);
	}

	/*
	 * Take over Circle's logging once the kernel has set it up.
	 *
	 * This must come after CKernel::Initialize(), not before: that call ends in
	 * CLogger::Initialize(), which assigns the target to the screen device.
	 * Installing ours earlier was simply overwritten -- which is why no driver
	 * message ever reached the log, not even the ones explaining why the audio
	 * device refused to start.
	 *
	 * With this target in place, nothing a driver reports can paint over the
	 * picture.  Messages are discarded until the runtime log file exists (see
	 * CRuntimeLogTarget::SetReady), then recorded.
	 */
	CLogger::Get ()->SetNewTarget (&s_RuntimeLogTarget);

	/*
	 * No logger is attached to the boot log in the released build.
	 *
	 * At the time this was written Circle's logger drew to the text console, so
	 * attaching it left the start-up messages displayed over the emulated
	 * machine's picture.  The console is gone and the logger now targets the
	 * serial port, but the rule stands: a real Atari shows its own screen and
	 * nothing else.  The boot log still records everything to BOOTLOG.TXT on the
	 * SD card, which is where it is actually useful.
	 *
	 * Pass &m_Logger here to also send the messages to the serial port when
	 * bringing this up on new hardware -- that is the only change needed.
	 */
	m_pBootLog->Attach (0, 0);	/* file only */
	m_pBootLog->Stage (BootStageScreen);

	/*
	 * Nothing is drawn yet: there is no text console any more and the framebuffer
	 * comes later.  Until then the screen shows whatever the firmware left, which
	 * is preferable to a text console appearing and being replaced.
	 */
	/* The fixed build identity; the OSD brand follows the selected machine. */
	m_pBootLog->Recordf ("%s emulator for Raspberry Pi", ATARI_OSD_TITLE_XL);
	m_pBootLog->Recordf ("Build: %s %s", __DATE__, __TIME__);

	boolean bOK = TRUE;

	// USB carries both the keyboard and the mass storage device, so a failure
	// here is only fatal if the settings ask for a USB keyboard; that is
	// checked below.
	boolean bUSBOK = FALSE;
	m_pBootLog->Stage (BootStageUsb);
	if (bOK)
	{
		bUSBOK = m_USBHCI.Initialize ();
		m_bUSBReady = bUSBOK;
		if (!bUSBOK)
		{
			m_pBootLog->Record ("USB could not be started; "
					  "the USB keyboard and drive will not work");
		}
		else
		{
			m_pBootLog->Record ("USB host controller started");
		}
	}

	m_pBootLog->Stage (BootStageSdCard);
	if (bOK)
	{
		bOK = m_EMMC.Initialize ();
		if (!bOK)
		{
			m_pBootLog->Record ("PANIC: cannot start the SD card interface");
			ReportStartupFailure ("The SD card interface could not be started");
		}
		else
		{
			m_pBootLog->Record ("SD card interface started");
		}
	}

	if (!bOK)
	{
		return FALSE;
	}

	// -----------------------------------------------------------------------
	// File systems
	// -----------------------------------------------------------------------
	m_pBootLog->Stage (BootStageFilesystems);

	if (!m_Storage.Initialize (SystemDirectory))
	{
		/*
		 * Recorded in the boot log and reported through the serial port, which is
		 * the only output left: there is no text console, the log file cannot be
		 * opened without a card, and the framebuffer does not exist yet so the
		 * stage colour cannot be painted either.
		 */
		m_pBootLog->Record ("PANIC: cannot mount the SD card");

		ReportStartupFailure ("The SD card could not be mounted");
		return FALSE;
	}
	m_pBootLog->Recordf ("SD card mounted, system directory is %s",
			   m_Storage.GetSystemDirectory ());

	/*
	 * The log file is opened here, before the framebuffer exists, because this
	 * is the earliest moment a file can be written -- and the messages between
	 * here and the display coming up are exactly the ones worth having if
	 * something in between fails.
	 *
	 * The previous session's log is read back at the same time, so that it can
	 * be shown on screen.  It matters when this session dies before writing
	 * anything: the screen would otherwise have no history at all.
	 */
	if (m_pBootLog->OpenLogFile (m_Storage))
	{
		m_pBootLog->Recordf ("Boot log open at %s", m_pBootLog->GetLogPath ());
		m_pBootLog->ReadPreviousLog (m_Storage);

		/*
		 * Install the runtime log sink now that the file exists.
		 *
		 * The platform layer is C and the log is a C++ class, so it reaches the
		 * file through this function pointer.  Until it is installed, runtime
		 * messages are dropped rather than buffered: there is nowhere useful to
		 * put them, and a failure during bring-up must not recurse.
		 */
		ATARI_SetRuntimeLog (RuntimeLogSink);

		if (m_pBootLog->GetPreviousLineCount () > 0)
		{
			m_pBootLog->Recordf ("Previous session's log read (%u lines kept)",
					   m_pBootLog->GetPreviousLineCount ());
		}
	}
	else
	{
		m_pBootLog->Record ("Could not open a boot log on the SD card; "
				  "progress is only kept in memory");
	}

	if (m_Storage.IsUserVolumeAvailable ())
	{
		m_pBootLog->Record ("USB drive mounted");
	}
	else
	{
		m_pBootLog->Record ("No USB drive found; disk, cartridge and cassette "
				  "images will not be available until one is plugged in");
	}

	m_Storage.MakeSystemPath (m_SettingsPath, sizeof m_SettingsPath, "settings.cfg");

	// -----------------------------------------------------------------------
	// Display
	// -----------------------------------------------------------------------
	m_pBootLog->Stage (BootStageSettings);

	if (!Settings_Load (m_Storage, m_SettingsPath, &m_Settings))
	{
		m_pBootLog->Record ("No usable settings file; using the defaults");
	}
	else
	{
		m_pBootLog->Recordf ("Settings loaded from %s", m_SettingsPath);
	}

	/*
	 * Where the user's media live is a setting, not a build option: the volume
	 * named by USER_DIR is the one the file browser shows.  The default is the
	 * SD card's SD:/USERDATA, matching the release settings; "USB:" switches
	 * the browser to the USB drive.  With SD chosen, the browser stays out of
	 * the rest of the card, which holds the emulator's own files.
	 */
	{
		boolean bUserOnSD = CAtariStorage::OnSystemVolume (m_Settings.UserDirectory);

		m_Storage.SetUserVolume (bUserOnSD);

		m_pBootLog->Recordf ("Media: user files on %s (%s)",
				     bUserOnSD ? "the SD card" : "the USB drive",
				     m_Storage.GetUserBase ());
	}

	/*
	 * Report the settings that are not otherwise visible at startup.
	 *
	 * The machine type, RAM size and video standard are logged by the platform
	 * once the core is up, because those are the ones that can be silently
	 * overridden.  Everything else only appears in the settings file, which is
	 * not on the machine when the log is being read -- so a wrong resolution or
	 * an unexpected keyboard mode costs an experiment to confirm.  These two
	 * lines make the whole configuration readable from the log alone.
	 */
	CBootLog::Get ()->RecordRuntimef (
		"display configured: %s",
		m_Settings.nResolution == AtariResolution1080p ? "1080p"
		: m_Settings.nResolution == AtariResolution1024x768 ? "1024x768"
		: m_Settings.nResolution == AtariResolution480p ? "480p"
		: m_Settings.nResolution == AtariResolution576p ? "576p"
		: "720p");

	CBootLog::Get ()->RecordRuntimef (
		"input configured: %s keyboard, numpad as cursor %s, "
		"joysticks %s (ports %s), cassette %s",
		m_Settings.nKeyboardMode == AtariKeyboardModeUSB ? "USB" : "Pico",
		m_Settings.bNumpadAsCursor ? "on" : "off",
		m_Settings.nJoystickInterface == AtariJoystickInterfaceGPIO
			? "9-pin GPIO" : "USB gamepads",
		m_Settings.bSwapJoystickPorts ? "swapped" : "normal",
		m_Settings.bCassetteReadOnly ? "read only" : "read/write");

	/*
	 * If the previous run died, start from a clean machine.
	 *
	 * A disk image that crashes the emulator would otherwise crash it again on
	 * every boot, with no way back into the menu, because the image is re-mounted
	 * from the settings before the user can act.  Ejecting everything and
	 * restoring the machine defaults once, and saving that, breaks the loop.
	 *
	 * The decision is taken here rather than in the exception handler: at crash
	 * time the disk layer must not be asked to do more than write one byte.
	 */
	if (ATARI_CrashMarkerConsume ())
	{
		m_pBootLog->Record ("Previous run crashed; ejecting all media and "
				    "restoring machine defaults");

		for (int i = 0; i < SETTINGS_MAX_DRIVES; i++)
		{
			m_Settings.DiskPath[i][0] = '\0';
		}
		m_Settings.CartridgePath[0] = '\0';
		m_Settings.CassettePath[0] = '\0';

		m_Settings.nMachine = ATARI_MACHINE_XL;
		m_Settings.nRamKB = ATARI_RAM_KB_64;
		m_Settings.nVideoStandard = ATARI_VIDEO_PAL;
		m_Settings.nArtifact = ATARI_ARTIFACT_NONE;

		Settings_Save (m_Storage, m_SettingsPath, m_Settings);
	}

	m_pBootLog->Stage (BootStageVideo);

	TAtariDisplayMode DisplayMode = AtariDisplayMode720p;
	switch (m_Settings.nResolution)
	{
	case AtariResolution1080p:	DisplayMode = AtariDisplayMode1080p; break;
	case AtariResolution1024x768:	DisplayMode = AtariDisplayMode1024x768; break;
	case AtariResolution480p:	DisplayMode = AtariDisplayMode480p; break;
	case AtariResolution576p:	DisplayMode = AtariDisplayMode576p; break;
	default:			break;
	}

	if (!m_Video.Initialize (DisplayMode))
	{
		m_pBootLog->Record ("PANIC: no framebuffer could be created");
		ReportStartupFailure ("No framebuffer, so there is no way to show a picture. "
				      "Is the HDMI display connected and switched on?");
		return FALSE;
	}

	/*
	 * The pixel scale, before anything is drawn: the display was created for a
	 * video mode, and how the picture is fitted into it is a separate choice that
	 * can be changed while the machine runs.
	 */
	m_Video.SetAspect (m_Settings.nAspect);
	m_Video.SetScanlines (m_Settings.bScanlines);
	m_Video.SetScanlineFactor (m_Settings.nScanlineFactor);

	if (m_Video.GetPixelScale () != (unsigned) m_Settings.nAspect)
	{
		CBootLog::Get ()->RecordRuntimef (
			"display: %d is too large for %ux%u, using %ux instead",
			m_Settings.nAspect, m_Video.GetWidth (), m_Video.GetHeight (),
			m_Video.GetPixelScale ());

		/*
		 * The menu and the settings file should say what is in use, not what was
		 * asked for: a factor the display cannot hold is reduced here, and a row
		 * that read 4x while the picture was 3x would be misleading.
		 */
		m_Settings.nAspect = (int) m_Video.GetPixelScale ();
	}

	/*
	 * Cropping is applied after the aspect fit, but the OSD font is chosen
	 * from the uncropped picture below.  That keeps Cropping from changing the
	 * OSD size: at 1080p the wider 24-line-cropped picture would otherwise let
	 * the 32x32 font fit and the menu would grow when cropping was enabled.
	 */
	const unsigned nOsdPictureWidth = m_Video.GetPictureWidth ();
	const unsigned nOsdPictureHeight = m_Video.GetPictureHeight ();
	m_Video.SetCropping (m_Settings.nCropping);

	/*
	 * The framebuffer now exists, so the boot log can be seen.  From here the
	 * stage colours are painted on the screen the emulator will use, which is
	 * what makes a hang identifiable.
	 */
	m_pBootLog->Attach (&m_Video, &m_Logger);

	m_pBootLog->Recordf ("Display: %ux%u, picture %ux%u%s",
			   m_Video.GetWidth (), m_Video.GetHeight (),
			   m_Video.GetPictureWidth (), m_Video.GetPictureHeight (),
			   m_Video.IsDoubleBuffered () ? "" : " (single buffered)");

	// -----------------------------------------------------------------------
	// Audio and the emulation core
	// -----------------------------------------------------------------------
	//
	// Audio does not depend on USB.  The PWM device needs the interrupt system
	// and the timer, both of which are up by now; gating it on USB success
	// would silently disable sound on a machine with no USB device attached,
	// which is exactly when the user is most likely to be looking for sound.
	m_pBootLog->Stage (BootStageAudio);

	/*
	 * The log file exists from here on, so Circle's messages can be recorded.
	 * The target was installed at power-on to keep the screen clean.
	 */
	CRuntimeLogTarget::SetReady (TRUE);

	if (!InitializeAudio ())
	{
		m_pBootLog->Record ("Audio could not be started; "
				  "the emulator will run silently");
	}
	else if (m_Settings.bSoundEnabled)
	{
		m_pBootLog->Record ("Sound device started");
	}
	else
	{
		/*
		 * The host sink is created even while sound is switched off.  The
		 * emulated machine still starts silently, but turning sound on in the
		 * menu then has a device to open; creating the sink only once sound was
		 * enabled left that path with nothing to open, so it stayed silent
		 * until the next restart.
		 */
		m_pBootLog->Record ("Sound is switched off in the settings");
	}

	ATARI_SetHostServices (GetHostClock, IdleUntil, this);

	m_pBootLog->Stage (BootStageCore);

	/*
	 * Build the core's configuration from the settings before handing it over.
	 *
	 * This was missing: ATARI_Init() was being given m_EmulatorConfig directly,
	 * which nothing had filled, so the core started with a zeroed configuration
	 * and ignored every saved setting -- machine type, RAM size and video
	 * standard alike.  The menu still showed what had been chosen, which made it
	 * look as though the setting was lost rather than never passed.
	 */
	const atari_config_t *pConfig = 0;
	MakeEmulatorConfig (pConfig);

	/*
	 * The tape in the settings decides the SIO mode, and it has to be known
	 * before the machine is built: the OS ROM is patched during the build.
	 * A turbo tape then boots with real timing from the first frame, instead of
	 * needing a power cycle to get there.
	 */
	ATARI_ClassifyCassette (m_Settings.CassettePath);

	if (!ATARI_Init (pConfig))
	{
		m_pBootLog->Recordf ("PANIC: the emulation core failed to start: %s",
				   ATARI_LastError ());
		ReportStartupFailure ("The emulation core could not be started");
		return FALSE;
	}
	m_pBootLog->Recordf ("Emulation core started: %s", ATARI_CoreVersion ());

	/*
	 * The OSD's font is the Atari character set, compiled into the kernel, not
	 * a PC console font and not read from a ROM at run time.  Pick the glyph
	 * magnification whose fixed-grid OSD panel best fits the Atari picture;
	 * the base variant stays 16x16, a 1080p picture gets the generated 24x24
	 * variant, and a framebuffer too narrow for the base panel gets 12x12 or
	 * 8x8.  These dimensions deliberately exclude Cropping, so changing it does
	 * not resize the OSD.  See src/osd/atari_font.cpp.
	 */
	const TFont *pOsdFont = SelectAtariFont (nOsdPictureWidth,
						  nOsdPictureHeight,
						  m_Video.GetWidth (),
						  m_Video.GetHeight ());
	m_Video.SetFont (*pOsdFont);
	m_pBootLog->Recordf ("OSD font: %ux%u", pOsdFont->width, pOsdFont->height);

	/*
	 * BRK follows the machine unless the settings file asks for the diagnostic.
	 * Applied here, after the core is up, and again whenever the menu applies
	 * settings -- so that "restore defaults" puts it back to following the
	 * machine.
	 */
	ATARI_SetContinueOnBrk (m_Settings.bContinueOnBrk);
	ATARI_MonitorSetFaultTrap (
		m_Settings.nCrashAction == AtariCrashActionMonitor ? 1 : 0);

	if (!m_Settings.bContinueOnBrk)
	{
		m_pBootLog->Record ("BRK: stopping on BRK (CONTINUE_ON_BRK=0)");
	}

	// -----------------------------------------------------------------------
	// Keyboard and controllers
	// -----------------------------------------------------------------------
	m_pBootLog->Stage (BootStageInput);

	/*
	 * Each of these is recorded separately.
	 *
	 * A Zero 2 W with no keyboard attached stopped inside this stage and wrote
	 * nothing further: the last marker was the stage itself, so the whole of
	 * input, media and menu set-up was one unexplained block.  One line per step
	 * makes the next stop name itself.
	 */
	m_pBootLog->Record ("input: creating the keyboard");

	if (!InitializeKeyboard ())
	{
		ReportStartupFailure ("No keyboard could be set up");
		return FALSE;
	}

	m_pBootLog->Record ("input: keyboard created");

	ATARI_MonitorSetTrapCallback (DebugTrap, this);

	/*
	 * Cold-boot recovery: Shift+Control restores defaults and reboots before
	 * any of the old media is mounted or the emulator starts.  This is a
	 * single immediate check; normal start-up does not wait for the keyboard.
	 */
	if (CheckBootRecovery ())
	{
		return TRUE;
	}

	// Controllers are not essential: a machine with none still runs, and one
	// plugged in later is picked up.  Failures are logged, never fatal.
	InitializeJoysticks ();

	m_pBootLog->Record ("input: joysticks created");

	MountMediaFromSettings ();

	m_pBootLog->Record ("input: media mounted");

	// -----------------------------------------------------------------------
	// Menu
	// -----------------------------------------------------------------------
	m_Menu.Initialize (&m_Video, &m_Storage, this, &m_Settings, m_SettingsPath);

	m_pBootLog->Record ("input: menu created");

	// Persist whatever was loaded, so that a first run leaves a settings file
	// the user can find and edit.
	Settings_Save (m_Storage, m_SettingsPath, m_Settings);

	m_pBootLog->Record ("input: settings saved");

	m_bInitialized = TRUE;

	return TRUE;
}

/*
 * Shown when start-up cannot continue.
 *
 * The point is that the machine says why, on screen, rather than leaving a black
 * display.  The messages the boot log has collected are the whole story of what
 * did work, so they are painted above the failure itself.
 *
 * It waits before returning, because main() halts immediately afterwards and a
 * message that flashes past is no better than no message.  The delay is
 * interruptible by nothing -- the emulator is not running yet -- so it is a plain
 * busy wait on the timer.
 */
void CAtariKernel::ReportStartupFailure (const char *pWhat)
{
	/*
	 * Every start-up PANIC comes through here, so this is the one place the LED
	 * has to learn that the machine will not be running.  The blink outlives the
	 * picture, which is the point: a black screen with a steady LED says nothing.
	 */
	ATARI_LED_Error ();
	m_pBootLog->Recordf ("FAILED: %s", pWhat);

	/*
	 * Close the log with the reason in it.  This is the line that makes the file
	 * worth having: the account ends with what went wrong rather than simply
	 * stopping, so a reader on a PC does not have to guess which of the last few
	 * lines was fatal.
	 */
	m_pBootLog->CloseLogFile (pWhat);

	m_pBootLog->PaintReport (pWhat);

	// Leave it on screen long enough to be read and photographed.  Not forever:
	// a watchdog reboot or a power cycle should still work.
	CTimer::Get ()->MsDelay (60000);
}

boolean CAtariKernel::InitializeAudio (void)
{
	m_pAudioSink = ATARI_CreateAudioSink (&m_Interrupt);
	if (m_pAudioSink == 0)
	{
		return FALSE;
	}

	ATARI_SetHostAudioSink (m_pAudioSink);
	ATARI_AudioSinkSetOutput (m_pAudioSink, m_Settings.nAudioOutput);

	/*
	 * The volume the settings asked for, handed over now: the device does not
	 * exist yet, and this is what SinkOpen() will give it.
	 */
	ATARI_AudioSinkSetVolume (m_pAudioSink, m_Settings.nSoundVolume);
	m_bAudioOpen = TRUE;

	return TRUE;
}

/*
 * Reads usbkeys.cfg into the keyboard driver.
 *
 * Small and read once, so it is read whole rather than streamed.  A missing
 * file is not an error: the driver is told there is none and keeps the built-in
 * mapping, which is also what happens on a machine whose card has no ATARI
 * directory yet.
 */
void CAtariKernel::LoadKeyboardMap (void)
{
	/*
	 * ATARI keyboard mode is the Pico adapter: the keyboard map is fixed in
	 * the Pico firmware, which presents a standard USB HID keyboard.  A
	 * usbkeys.cfg written for an ordinary USB keyboard would remap those
	 * standard strokes and break the Pico's layout, so it is deliberately
	 * ignored here.
	 */
	if (m_Settings.nKeyboardMode == AtariKeyboardModePico)
	{
		m_pKeyboard->SetKeyMap (0, 0);
		m_Logger.Write (FromKernel, LogNotice,
				"ATARI keyboard: using the Pico map; "
				"usbkeys.cfg is ignored");
		return;
	}

	char Path[SETTINGS_PATH_MAX];
	m_Storage.MakeSystemPath (Path, sizeof Path, "usbkeys.cfg");

	TUsbKeyMapFileInfo Info;
	unsigned nRead = CUSBKeyMapFile::Load (Path, &Info);
	if (!Info.bExists)
	{
		m_pKeyboard->SetKeyMap (Path, 0);

		return;
	}

	if (Info.bTooLarge)
	{
		m_Logger.Write (FromKernel, LogWarning,
				"%s is larger than %u bytes; the rest is ignored",
				Path, (unsigned) USB_KEYMAP_MAX_FILE);
	}

	if (Info.bReadError)
	{
		m_Logger.Write (FromKernel, LogWarning,
				"%s could not be read completely (%u bytes read)",
				Path, nRead);
	}

	m_pKeyboard->SetKeyMap (Path, CUSBKeyMapFile::Text ());
}

boolean CAtariKernel::InitializeKeyboard (void)
{
	/*
	 * Both keyboard modes now use the USB path.  KEYBOARD=0 is an ordinary USB
	 * keyboard; KEYBOARD=1 is the real Atari keyboard through the Pico USB
	 * adapter.  The direct-GPIO keyboard is no longer supported.
	 */
	m_pKeyboard = ATARI_CreateUSBKeyboard (&m_USBHCI);
	if (m_pKeyboard == 0)
	{
		m_Logger.Write (FromKernel, LogPanic,
				"The USB keyboard could not be created");
		return FALSE;
	}
	/*
	 * The remapping file, read here rather than in the driver: the system
	 * directory and the file system are the kernel's business.  It has to be
	 * installed before Initialize(), which is what registers the drivers that
	 * reports arrive through.
	 */
	LoadKeyboardMap ();

	if (!m_pKeyboard->Initialize ())
	{
		/*
		 * Deliberately silent.
		 *
		 * Start-up scans the USB bus before Circle has registered a
		 * keyboard, so anything said here would also appear on a machine
		 * whose keyboard works perfectly a frame later -- which is what the
		 * old message did, and why it was not worth reading.  The frame loop
		 * reports the real situation instead; see UpdateKeyboardStatus().
		 */
	}

	m_pKeyboard->SetNumpadAsCursor (m_Settings.bNumpadAsCursor);

	// The keyboard source is polled once per frame by the emulation core.
	ATARI_SetKeyboardSource (
		[](void *pContext, atari_keyboard_state_t *pState)
		{
			static_cast<CAtariKeyboard *> (pContext)->GetState (pState);
		},
		m_pKeyboard);

	return TRUE;
}

boolean CAtariKernel::CheckBootRecovery (void)
{
	char MarkerPath[STORAGE_PATH_MAX];
	m_Storage.MakeSystemPath (MarkerPath, sizeof MarkerPath, "bootreset.flag");

	/*
	 * The marker makes the reset a one-shot action.  It is written before the
	 * reboot and removed on the next boot, so holding the keys through the
	 * restart does not cause an endless reboot loop.
	 */
	if (CAtariStorage::FileExists (MarkerPath))
	{
		if (!CAtariStorage::Remove (MarkerPath))
		{
			CBootLog::Get ()->Record (
				"Boot recovery marker could not be removed");
		}

		CBootLog::Get ()->Record (
			"Boot recovery: previous reset already applied; skipping check");
		return FALSE;
	}

	if (m_pKeyboard == 0 || !m_pKeyboard->IsShiftControlDown ())
	{
		return FALSE;
	}

	CBootLog::Get ()->Record (
		"Boot recovery: Shift+Control held at power-on; resetting settings");

	Settings_SetDefaults (&m_Settings);

	if (!Settings_Save (m_Storage, m_SettingsPath, m_Settings))
	{
		CBootLog::Get ()->Record (
			"Boot recovery: defaults could not be saved");
	}

	/*
	 * Best effort: even when this fails the settings in memory are already the
	 * defaults, and the user can release the keys after the restart.
	 */
	FILE *pMarker = ATARI_VFS_Open (MarkerPath, "wb");
	if (pMarker != 0)
	{
		fputs ("1\n", pMarker);
		fclose (pMarker);
	}
	else
	{
		CBootLog::Get ()->Record (
			"Boot recovery: marker could not be created; rebooting anyway");
	}

	m_bRestartPi = TRUE;
	return TRUE;
}

void CAtariKernel::PauseEmulation (void)
{
	ATARI_ReleaseKeyboard ();
	m_bEmulationPaused = TRUE;
}

void CAtariKernel::ResumeEmulation (void)
{
	if (m_pKeyboard != 0)
	{
		ATARI_SetKeyboardSource (
			[](void *pContext, atari_keyboard_state_t *pState)
			{
				static_cast<CAtariKeyboard *> (pContext)->GetState (pState);
			},
			m_pKeyboard);
	}

	ATARI_ResetFramePacing ();
	ATARI_AudioReset ();
	m_bEmulationPaused = FALSE;
}

void CAtariKernel::DebugTrap (void *pContext, int reason, unsigned address)
{
	static_cast<CAtariKernel *> (pContext)->EnterDebugMonitor (reason, address);
}

/*
 * Runs the Monitor as a nested UI loop while the emulation core is stopped at
 * an instruction boundary.  The frame is already partly emulated, so the
 * normal frame loop cannot be re-entered here: the CPU is waiting in the
 * debugger callback and this loop services the OSD until the command that
 * resumes execution has been entered.
 */
void CAtariKernel::EnterDebugMonitor (int reason, unsigned address)
{
	char Reason[64];
	switch (reason)
	{
	case ATARI_DEBUG_STOP_BREAKPOINT:
		snprintf (Reason, sizeof Reason, "breakpoint at %04X",
			  address & 0xffff);
		break;
	case ATARI_DEBUG_STOP_STEP:
		snprintf (Reason, sizeof Reason, "single step complete at %04X",
			  address & 0xffff);
		break;
	case ATARI_DEBUG_STOP_BRK:
		snprintf (Reason, sizeof Reason, "BRK at %04X", address & 0xffff);
		break;
	case ATARI_DEBUG_STOP_FAULT:
		snprintf (Reason, sizeof Reason, "CPU fault at %04X",
			  address & 0xffff);
		break;
	default:
		snprintf (Reason, sizeof Reason, "execution stopped at %04X",
			  address & 0xffff);
		break;
	}

	if (reason == ATARI_DEBUG_STOP_BRK || reason == ATARI_DEBUG_STOP_FAULT)
	{
		ATARI_RuntimeLog ("Monitor: %s", Reason);
	}

	m_Menu.OpenTrapMonitor (Reason, reason);
	if (!m_Menu.IsMonitorTrapSession () || m_pKeyboard == 0)
	{
		ATARI_MonitorDisarm ();
		return;
	}

	PauseEmulation ();
	if (m_pAudioSink != 0)
	{
		ATARI_AudioSinkSetMuted (m_pAudioSink, 1);
	}

	m_pKeyboard->SetMenuActive (TRUE);
	m_pKeyboard->SetTextInputActive (TRUE);

#if RASPPI == 5
	m_Video.SetCompositionMode (TRUE);
#endif
	m_Video.CopyFrontToBack ();
	m_Menu.Draw ();
	m_Video.Present ();

	boolean bResume = FALSE;
	boolean bQuit = FALSE;

	for (;;)
	{
		m_pKeyboard->Update ();
		boolean bChanged = FALSE;

		for (int nGuard = 0; nGuard < 16; nGuard++)
		{
			TMenuKeyEvent Event;
			if (!m_pKeyboard->ConsumeMenuKeyEvent (&Event))
			{
				break;
			}
			m_Menu.HandleKeyEvent (Event.nKey, Event.bPressed,
					       Event.bShift, Event.bControl,
					       Event.c);
			if (Event.bPressed)
			{
				m_Menu.NoteActivity ();
				bChanged = TRUE;
			}
		}

		if (m_pKeyboard->ConsumeMenuRequest ())
		{
			m_Menu.RequestTrapQuit ();
			bChanged = TRUE;
		}

		if (m_Menu.Tick ())
		{
			bChanged = TRUE;
		}

		if (m_Menu.ConsumeMonitorGo ())
		{
			bResume = TRUE;
			break;
		}
		if (m_Menu.ConsumeMonitorQuit ())
		{
			bQuit = TRUE;
			break;
		}

		if (bChanged)
		{
			m_Menu.Draw ();
			m_Video.Present ();
		}

		/* A short yield lets the USB interrupt task fill the key queue. */
		CTimer::Get ()->MsDelay (2);
	}

	m_Menu.CloseTrapMonitor ();
	m_pKeyboard->SetMenuActive (FALSE);
	m_pKeyboard->SetTextInputActive (FALSE);
#if RASPPI == 5
	m_Video.SetCompositionMode (FALSE);
#endif
	if (m_pAudioSink != 0)
	{
		ATARI_AudioSinkSetMuted (m_pAudioSink, 0);
	}

	/*
	 * Drain any releases left over from typing the command that resumed the
	 * machine, then restore emulated time.  This is the same reset a normal
	 * OSD pause performs.
	 */
	ResumeEmulation ();

	(void) bResume;
	if (bQuit)
	{
		/*
		 * The current frame is allowed to finish with debugging disarmed.
		 * RunFrame() opens the ordinary OSD at its first frame boundary.
		 */
		if (reason == ATARI_DEBUG_STOP_BRK || reason == ATARI_DEBUG_STOP_FAULT)
		{
			/*
			 * Leaving a fault stop with Q must not execute the illegal
			 * opcode again while the OSD opens.  Hold only the Monitor
			 * callback: the CPU loops still stop at the fault, so the
			 * machine stays frozen there until reset or the OSD closes.
			 */
			ATARI_MonitorHoldFaultTrap (1);
			m_bFaultOsdPending = TRUE;
		}
		m_bOpenOsdAfterTrap = TRUE;
	}
}

void CAtariKernel::ReleaseFaultTrapHold (void)
{
	m_bFaultOsdPending = FALSE;
	m_bFaultOsdOpen = FALSE;
	ATARI_MonitorHoldFaultTrap (0);
}

/*
 * Brings up the controllers.
 *
 * There are two kinds, and they are not alternatives to each other in the way
 * the two keyboards are: USB gamepads and the two 9-pin GPIO ports can be used
 * at the same time, because they share no hardware.  The Pico keyboard adapter
 * also uses no Pi GPIO and does not compete with the 9-pin ports.
 *
 * Nothing here is fatal.  A machine with no controller at all is a normal thing
 * to have, and one plugged in later is picked up by the drivers.
 */
void CAtariKernel::InitializeJoysticks (void)
{
	boolean bGPIO = m_Settings.nJoystickInterface == AtariJoystickInterfaceGPIO;
	boolean bKeyboard = m_Settings.nJoystickInterface == AtariJoystickInterfaceKeyboard;

	CKeyboardJoystickMode::SetAvailable (bKeyboard);
	m_bNotice = FALSE;

	/* No controllers are handed to the menu until the loop below has built them. */
	m_MenuJoystick.SetHandles (0, 0, FALSE);

	/*
	 * A start-up record of the controller configuration.  The driver's own log
	 * says nothing unless a controller is attached, so this line is what tells a
	 * log without controller lines apart from a log written by a build in which
	 * joysticks were never created.
	 */
	CBootLog::Get ()->RecordRuntimef ("joysticks: %s, ports %s",
					 bGPIO ? "9-pin GPIO"
					 : bKeyboard ? "USB keyboard keys"
					 : "USB gamepads",
					 m_Settings.bSwapJoystickPorts ? "swapped" : "normal");

	if (bKeyboard)
	{
		CBootLog::Get ()->RecordRuntime ("keyboard joystick: on");
	}

	for (unsigned n = 0; n < ATARI_JOYSTICK_COUNT; n++)
	{
		m_pJoystickHandle[n] = 0;
	}

	/*
	 * One interface or the other, never both: they would be competing for the
	 * same two Atari ports.  The Pico keyboard adapter uses USB and does not
	 * compete with the 9-pin ports.
	 */
	for (unsigned n = 1; n <= ATARI_JOYSTICK_COUNT; n++)
	{
		CAtariJoystick *pJoystick = bGPIO
			? ATARI_CreateGPIOJoystick (n)
			: bKeyboard
				? ATARI_CreateKeyboardJoystick (n)
				: ATARI_CreateUSBJoystick (&m_USBHCI, n);
		if (pJoystick == 0)
		{
			continue;
		}

		if (!pJoystick->Initialize ())
		{
			m_Logger.Write (FromKernel, LogWarning,
					"%s %u did not initialise",
					bGPIO ? "GPIO joystick port"
					       : bKeyboard ? "Keyboard joystick"
					       : "USB gamepad",
					n);
			continue;
		}

		/*
		 * A USB slot is filled even when no gamepad is attached: the driver's
		 * own IsPresent() then notices one plugged in later, without the kernel
		 * having to poll for new devices.
		 */
		m_pJoystickHandle[n - 1] = pJoystick->Handle ();
	}

	BindJoysticks ();

	/*
	 * The keyboard joystick is driven by the same reports the keyboard already
	 * turns into menu keys; feeding it in again would double every press.
	 */
	m_MenuJoystick.SetHandles (m_pJoystickHandle[0], m_pJoystickHandle[1],
				   bKeyboard ? FALSE : TRUE);

	if (!bGPIO && !bKeyboard)
	{
		unsigned nAttached = 0;

		for (unsigned n = 0; n < ATARI_JOYSTICK_COUNT; n++)
		{
			if (m_pJoystickHandle[n] != 0)
			{
				nAttached++;
			}
		}

		/*
		 * LogWarning, because this kernel's logger discards LogNotice.  The
		 * line says the driver is running, which is not the same thing as a
		 * controller being attached, so the two are reported separately.
		 */
		m_Logger.Write (FromKernel, LogWarning,
				"Watching %u USB gamepad input%s; plug one in at any time",
				nAttached, nAttached == 1 ? "" : "s");

		if (nAttached == 0)
		{
			m_Logger.Write (FromKernel, LogWarning,
					"No USB gamepad is attached yet; one plugged in later "
					"is noticed without restarting");
		}
	}
}

/*
 * Points the two Atari ports at the two controllers, in the order the setting
 * asks for.
 *
 * Separated from InitializeJoysticks() because swapping the ports is applied
 * while the machine runs: it is only a question of which handle the platform
 * layer finds in which slot, so no controller has to be created or destroyed.
 */
void CAtariKernel::BindJoysticks (void)
{
	for (unsigned n = 0; n < ATARI_JOYSTICK_COUNT; n++)
	{
		unsigned nPort = m_Settings.bSwapJoystickPorts
			? (ATARI_JOYSTICK_COUNT - 1) - n
			: n;

		ATARI_SetJoystick ((int) nPort, m_pJoystickHandle[n]);
	}
}

void CAtariKernel::SwapJoystickPorts (void)
{
	if (m_pJoystickHandle[0] == 0 && m_pJoystickHandle[1] == 0)
	{
		return;
	}

	BindJoysticks ();

	CBootLog::Get ()->RecordRuntimef ("joysticks: ports %s",
					 m_Settings.bSwapJoystickPorts
						? "swapped" : "normal");
}

void CAtariKernel::ClearMediaFromSettings (void)
{
	for (unsigned n = 0; n < SETTINGS_MAX_DRIVES; n++)
	{
		m_Settings.DiskPath[n][0] = '\0';
		m_Settings.DiskReadOnly[n] = FALSE;
	}

	m_Settings.CartridgePath[0] = '\0';
	m_Settings.CassettePath[0] = '\0';
	m_Settings.bCassetteReadOnly = FALSE;

	if (m_SettingsPath[0] != '\0')
	{
		Settings_Save (m_Storage, m_SettingsPath, m_Settings);
	}
}

void CAtariKernel::RecoverUSBStorage (void)
{
	CBootLog::Get ()->RecordRuntime ("USB: storage failure, re-enumerating");

	m_Storage.InvalidateUSBVolume ();

	if (!m_bUSBReady)
	{
		return;
	}

#if RASPPI <= 4
	m_USBHCI.ReScanDevices ();
#else
	m_USBHCI.UpdatePlugAndPlay ();
#endif

	m_Storage.RefreshUserVolume ();
}

boolean CAtariKernel::ConsumeCancelRequest (void)
{
	if (m_pKeyboard == 0)
	{
		return FALSE;
	}

	for (int nGuard = 0; nGuard < 16; nGuard++)
	{
		TMenuKeyEvent Event;
		if (!m_pKeyboard->ConsumeMenuKeyEvent (&Event))
		{
			break;
		}

		if (Event.bPressed && Event.nKey == ATARI_KEY_ESCAPE)
		{
			return TRUE;
		}
	}

	return FALSE;
}

void CAtariKernel::MenuOpened (void)
{
	m_MenuJoystick.SetActive (TRUE);
	ATARI_SetJoystickMenuActive (1);
}

void CAtariKernel::MenuClosed (void)
{
	m_MenuJoystick.SetActive (FALSE);
	ATARI_SetJoystickMenuActive (0);
}

void CAtariKernel::MountMediaFromSettings (void)
{
	/*
	 * Media is mounted from the saved paths at start-up.  A failure is reported
	 * and the machine carries on: the USB drive may simply not be plugged in
	 * yet, and the user can load the image from the menu once it is.
	 */
	for (int i = 0; i < SETTINGS_MAX_DRIVES; i++)
	{
		if (m_Settings.DiskPath[i][0] == '\0')
		{
			continue;
		}
		if (!ATARI_MountDisk (i + 1, m_Settings.DiskPath[i], m_Settings.DiskReadOnly[i]))
		{
			m_Logger.Write (FromKernel, LogWarning, "Cannot mount %s in drive %d: %s",
					m_Settings.DiskPath[i], i + 1, ATARI_LastError ());
		}
		else
		{
			m_Settings.DiskReadOnly[i] =
				ATARI_DiskIsReadOnly (i + 1) ? TRUE : FALSE;
		}
	}

	if (m_Settings.CartridgePath[0] != '\0')
	{
		if (!ATARI_MountCartridge (m_Settings.CartridgePath))
		{
			m_Logger.Write (FromKernel, LogWarning, "Cannot mount cartridge %s: %s",
					m_Settings.CartridgePath, ATARI_LastError ());
		}
	}

	if (m_Settings.CassettePath[0] != '\0')
	{
		if (!ATARI_MountCassette (m_Settings.CassettePath, m_Settings.bCassetteReadOnly))
		{
			m_Logger.Write (FromKernel, LogWarning, "Cannot mount cassette %s: %s",
					m_Settings.CassettePath, ATARI_LastError ());
		}
	}

	/*
	 * Mounting the saved cartridge above asked for a deferred cold start, and
	 * this is where that request has to be dropped.
	 *
	 * ATARI_MountCartridge() always defers the reset, which is right when a user
	 * inserts a cartridge from the menu -- the emulated CPU must not start running
	 * while the OSD owns the display.  During bring-up it is wrong: the machine
	 * has just been initialised and cold-started, and the cartridge is mapped by
	 * CARTRIDGE_Insert() as it is read.  Nothing clears the request otherwise, so
	 * it stayed pending until the first time the menu was closed, and the machine
	 * then reset itself -- boot with a cartridge in settings, open the OSD, close
	 * it, and the cartridge started over.
	 *
	 * Clearing it here rather than in ATARI_Init() is deliberate: this mounting
	 * runs *after* initialisation, so clearing it any earlier is undone by the
	 * mount that follows.
	 */
	ATARI_ClearPendingColdStart ();
}

TShutdownMode CAtariKernel::Run (void)
{
	// A cold-boot recovery reset finishes start-up with a reboot request so
	// that the new defaults are applied by the next boot.
	if (m_bRestartPi)
	{
		return ShutdownReboot;
	}

	if (!m_bInitialized)
	{
		return ShutdownHalt;
	}

	for (;;)
	{
		RunFrame ();

#if RASPPI == 5
		/*
		 * The Pi 5 and Pi 500 power button is on BCM2712 GIO20.  Circle
		 * already debounces it; this is the only place where the application
		 * has to decide what a short press means.
		 *
		 * A short press must not remove power.  Require the button to stay
		 * down continuously for one second, otherwise an accidental brush
		 * against the button shuts the machine down.
		 *
		 * The board-specific shutdown path is in main(): the SMC SYSTEM_OFF
		 * call is only available on RASPPI 5, and this code must not appear
		 * in the Pi 1-4 builds at all.
		 */
		static unsigned long long nPowerButtonDownSince = 0;

		if (is_power_button_pressed ())
		{
			unsigned long long nNow = CTimer::Get ()->GetClockTicks64 ();

			if (nPowerButtonDownSince == 0)
			{
				nPowerButtonDownSince = nNow;
			}
			else if (nNow - nPowerButtonDownSince >= CLOCKHZ)
			{
				CBootLog::Get ()->RecordRuntime ("Power button held: shutting down");

				/* Close media and stop audio before the supply is removed. */
				ATARI_Exit ();
				CBootLog::Get ()->CloseLogFile ("power button");

				return ShutdownPowerOff;
			}
		}
		else
		{
			nPowerButtonDownSince = 0;
		}
#endif

		/*
		 * Restart Pi is the only OSD action that leaves the loop.  It is
		 * requested from the menu's key handler; RunFrame() has already
		 * finished the frame and closed the menu when this is set.
		 */
		if (m_bRestartPi)
		{
			return ShutdownReboot;
		}

		if (m_bCrashHalt)
		{
			return ShutdownHalt;
		}
	}

	return ShutdownNone;
}

/*
 * Reports the keyboard's presence when that is a fact.
 *
 * Nothing is said at start-up because the answer there is meaningless: the scan
 * runs before Circle has registered a keyboard, so it reads "absent" on machines
 * where one works a frame later.
 *
 * Called once per frame.  A keyboard that turns up gets a notice, and one that
 * stays away for two seconds gets a warning -- two seconds being long enough that
 * its absence is a property of the machine rather than of enumeration timing.
 * Each is said once; the frame loop runs fifty times a second and the log is a
 * file on the SD card.
 */
void CAtariKernel::UpdateKeyboardStatus (void)
{
	if (m_pKeyboard == 0 || (m_bKeyboardSeen && m_bKeyboardWarned))
	{
		return;
	}

	if (m_pKeyboard->IsPresent ())
	{
		if (!m_bKeyboardSeen)
		{
			m_bKeyboardSeen = TRUE;

			if (m_nKeyboardFrames > 0)
			{
				// It was not there when the machine started, and now it is.
				m_Logger.Write (FromKernel, LogWarning, "Keyboard connected");
			}

			if (!m_bKeyboardWarned)
			{
				m_bKeyboardWarned = TRUE;	// nothing to warn about
			}
		}

		return;
	}

	m_nKeyboardFrames++;

	// Half a second at fifty frames: the frame count is only a fallback for a
	// machine where the pacer is not running yet.
	if (!m_bKeyboardWarned && m_nKeyboardFrames == 100)
	{
		m_bKeyboardWarned = TRUE;

		m_Logger.Write (FromKernel, LogWarning,
				"No keyboard has appeared; the machine runs but cannot "
				"be typed on until one is connected");
	}
}

void CAtariKernel::RunFrame (void)
{
	/*
	 * The LED's only regular job: come back on once a burst of file access is
	 * over.  Cheap -- one tick comparison when nothing is happening.
	 */
	ATARI_LED_Poll ();

	/*
	 * Shift+F10 is a host shortcut for a power cycle.  The keyboard layer
	 * latches it while the previous frame read the keys; rebuilding here,
	 * before this frame starts, is the same safe point the menu's Power cycle
	 * uses.
	 */
	if (ATARI_TakePowerCycleRequest ())
	{
		CBootLog::Get ()->RecordRuntime ("keyboard: Shift+F10 power cycle");

		if (!PowerCycle ())
		{
			CBootLog::Get ()->RecordRuntimef (
				"keyboard power cycle failed: %s", GetLastError ());
		}
	}

	/*
	 * USB enumeration is driven here, from the frame loop, and nowhere else.
	 *
	 * This call is what makes a device plugged in after start-up appear at all:
	 * Circle queues a port-status event in its interrupt and enumerates the
	 * device only when the event is taken at task level.  Until this call
	 * existed, a controller plugged in later was never even seen, and -- worse
	 * -- a device whose first configuration attempt failed was never retried,
	 * because the same call is what runs the root port's recovery retry.  The
	 * Switch Pro controller is exactly that case: its driver exchanges a
	 * handshake with the pad while configuring, and a failed handshake at
	 * power-on left the port disabled for the whole session.
	 *
	 * It happens after the machine is running rather than during start-up, so a
	 * device being configured costs frames but never the boot -- the trade
	 * recorded in docs/progress.md.  When nothing has happened it takes the
	 * empty event queue and returns.
	 */
	if (m_bUSBReady)
	{
		if (m_USBHCI.UpdatePlugAndPlay ())
		{
			/*
			 * Worth one line: it means something was attached, removed, or
			 * that a failed enumeration is being retried.  Without it a
			 * controller that never appears leaves no trace at all, which is
			 * exactly how the Switch Pro failure stayed unexplained.
			 */
			m_Logger.Write (FromKernel, LogWarning,
					"USB device tree changed: something was attached, "
					"removed, or enumeration was retried");
			/*
			 * A mass-storage device that has just been enumerated has only
			 * then registered its FatFs disk.  The boot-time mount attempt
			 * ran before that on the Pi 5/500, so try again now.  Keep this
			 * Pi 5-only: on the other boards the existing enumeration path
			 * makes the extra mount attempt harmful.
			 */
#if RASPPI == 5
			if (m_Storage.RefreshUserVolume ())
			{
				m_Logger.Write (FromKernel, LogNotice,
						"USB drive mounted after enumeration");
			}
#endif
		}
	}

	/*
	 * The keyboard driver re-scans as well, so a keyboard plugged in later is
	 * picked up.  Scanning is its own job; enumeration above is not.
	 */
	if (m_pKeyboard != 0)
	{
		m_pKeyboard->Update ();
	}

	UpdateKeyboardStatus ();

	// Set when the menu acted on a key this frame.  The OSD is drawn on a
	// reduced cadence while it is open (see the draw section below), and an
	// interaction must be visible immediately rather than on the next tick.
	boolean bMenuKeyHandled = FALSE;
#if RASPPI == 5
	boolean bSelectionMove = FALSE;
#endif

	// The menu takes precedence over the emulated machine while it is open:
	// the same arrow keys move the selection rather than the Atari cursor.
	if (m_pKeyboard != 0 && m_pKeyboard->ConsumeMenuRequest ())
	{
		m_Menu.Toggle ();
		bMenuKeyHandled = TRUE;
	}

	/*
	 * A shortcut to a screen was queued while the OSD was closed.  Service it
	 * at this frame boundary, so the pause, keyboard and audio state below all
	 * see the OSD as open.  The first request wins if two arrived before the
	 * boundary.
	 */
	if (m_nPendingOsdAction != AtariMetaNone)
	{
		TAtariMetaAction Action = m_nPendingOsdAction;
		m_nPendingOsdAction = AtariMetaNone;

		switch (Action)
		{
		case AtariMetaMonitor:
			m_Menu.OpenMonitorFromShortcut ();
			break;

		case AtariMetaFileManager:
			m_Menu.OpenFileManagerFromShortcut ();
			break;

		case AtariMetaViewLog:
			m_Menu.OpenRuntimeLogFromShortcut ();
			break;

		default:
			break;
		}

		bMenuKeyHandled = TRUE;
	}

	if (m_Menu.IsOpen () && m_pKeyboard != 0)
	{
		// Drain the menu's own key queue.
		//
		// The USB keyboard driver withholds every key while the menu is active,
		// so that the arrows that move the selection do not also move the
		// emulated cursor.  The Pico adapter uses the same USB driver.
		for (int nGuard = 0; nGuard < 16; nGuard++)
		{
			TMenuKeyEvent Event;
			if (!m_pKeyboard->ConsumeMenuKeyEvent (&Event))
			{
				break;
			}
			m_Menu.HandleKeyEvent (Event.nKey, Event.bPressed, Event.bShift,
					       Event.bControl, Event.c);
			if (Event.bPressed)
			{
				m_Menu.NoteActivity ();
			}
			bMenuKeyHandled = TRUE;
		}
	}

	/*
	 * A gamepad or 9-pin joystick drives the same menu keys while the OSD is
	 * open: directions are the cursor keys and fire is Enter.  Poll here, in the
	 * frame loop, so no USB interrupt ever calls into the menu.
	 */
	if (m_Menu.IsOpen ())
	{
		m_MenuJoystick.Poll ();

		for (int nGuard = 0; nGuard < 8 && m_Menu.IsOpen (); nGuard++)
		{
			TMenuKeyEvent Event;
			if (!m_MenuJoystick.ConsumeEvent (&Event))
			{
				break;
			}
			m_Menu.HandleKeyEvent (Event.nKey, Event.bPressed, Event.bShift,
					       Event.bControl, Event.c);
			if (Event.bPressed)
			{
				m_Menu.NoteActivity ();
			}
			bMenuKeyHandled = TRUE;
		}
	}

	if (m_Menu.Tick ())
	{
		bMenuKeyHandled = TRUE;
	}

#if RASPPI == 5
	bSelectionMove = m_Menu.ConsumeSelectionMove ();
#endif

	/*
	 * Pause on OSD.  The machine is stopped at a frame boundary, after all
	 * menu input for this iteration has been handled -- a settings change made
	 * in this frame has already rebuilt the core if it needed to.  No emulated
	 * frame is run until the OSD closes (or the option is turned off).
	 *
	 * The file manager always pauses, even when Pause on OSD is off: it is a
	 * long-running storage screen and should not compete with the emulated
	 * machine for the card or USB bus.
	 */
	boolean bPaused = m_Menu.IsOpen ()
			  && (m_Settings.bPauseOnOSD
			      || m_Menu.IsFileManagerOpen ()
			      || m_Menu.IsMonitorOpen ());

	if (bPaused != m_bEmulationPaused)
	{
		if (bPaused)
		{
			PauseEmulation ();
		}
		else
		{
			ResumeEmulation ();
		}
	}

	/*
	 * Tell the keyboard where the menu ended up, and do it AFTER the keys have
	 * been handled.
	 *
	 * The menu can close itself while handling a key -- Escape, or an item that
	 * performs an action and then closes.  Synchronising before that, as this
	 * used to, missed exactly those closes: the driver was left believing the
	 * menu was still open, and its GetState() then withheld *every* key for the
	 * rest of the session, console keys included.  The machine looked frozen
	 * after nothing more than opening and closing the menu once.
	 *
	 * Checking the final state instead catches every route out of the menu,
	 * whether it was Toggle() or the menu closing itself.
	 */
	/*
	 * Apply a deferred cold start when the menu closes.
	 *
	 * Inserting a cartridge asks for a reset, but it cannot be performed from
	 * inside the menu: that ran the emulated machine while the OSD owned the
	 * display and another image was open on the same storage, which is where the
	 * machine hung after selecting a disk and then a cartridge.  This transition
	 * -- menu open last frame, closed this frame -- is the first safe moment, and
	 * it catches every route out, including the menu closing itself.
	 */
	{
		static boolean bMenuWasOpen = FALSE;
		boolean bMenuOpen = m_Menu.IsOpen ();

		if (bMenuWasOpen && !bMenuOpen)
		{
			/*
			 * The ordinary OSD opened after Q from a fault Monitor has
			 * been left.  Let a remaining fault open the Monitor again.
			 */
			if (m_bFaultOsdOpen)
			{
				ReleaseFaultTrapHold ();
			}

			ATARI_ApplyPendingColdStart ();

			/*
			 * An executable was selected from the Disk drives menu.  Load it
			 * here, after the OSD has released the display and input: BINLOAD
			 * performs a cold start of the emulated machine.
			 */
			if (m_bXexPending)
			{
				m_bXexPending = FALSE;

				if (!ATARI_LoadExecutable (m_XexPath))
				{
					m_Logger.Write (FromKernel, LogWarning,
							"Cannot load executable %s: %s",
							m_XexPath, ATARI_LastError ());
				}
			}

			/*
			 * The menu session may have contained a long blocking write --
			 * a settings save from an aspect or scanline change, or the
			 * thirty-second runtime log line.  The pacer drops its own debt
			 * when that happens; the core's audio sync buffer does not, so
			 * it is emptied here, on the one transition where the menu has
			 * let go of the machine.
			 */
			ATARI_AudioReset ();
		}

		bMenuWasOpen = bMenuOpen;
	}

	if (m_pKeyboard != 0)
	{
		m_pKeyboard->SetMenuActive (m_Menu.IsOpen ());
	}

	/*
	 * While the menu is open the output is silenced, but nothing else changes:
	 * the emulated machine keeps producing samples and the sink keeps accepting
	 * them, so the sound returns at the moment the menu closes rather than
	 * stuttering back to life from an empty queue.
	 */
	if (m_pAudioSink != 0)
	{
		ATARI_AudioSinkSetMuted (m_pAudioSink, m_Menu.IsOpen ());
	}

	/*
	 * Meta actions are emulator actions, not Atari keystrokes.  Consume them at
	 * this frame boundary, with the menu closed, so a snapshot or volume change
	 * never races the frame being emulated.  A screen request is latched here
	 * and serviced at the next frame boundary.
	 */
	if (!bPaused)
	{
		HandleMetaActions();

		// Emulate one frame.  The emulation core pulls the keyboard state itself,
		// through the callback installed in InitializeKeyboard().
		if (!ATARI_RunFrame ())
		{
			/*
			* The frame could not be completed.  The core has already described
			* why, in ATARI_LastError().
			*
			* This is reported once per distinct failure rather than acted on every
			* frame.  It used to warm-reset the machine here, which turned any
			* persistent fault into a loop: the machine restarted, hit the same
			* condition, and restarted again, so the screen flickered with an
			* unreadable repeat of the same message and the cause could never be
			* seen.  Worse, the reset cleared the boot log's buffer, so the evidence
			* was destroyed by the handling of it.
			*
			* A CPU crash still resets, because that genuinely leaves the machine in
			* a state it cannot continue from.  Everything else is left running and
			* reported, so that the machine has a chance to recover and the log
			* keeps a record either way.
			*/
			const char *pReason = ATARI_LastError ();

			if (!m_bFrameErrorReported || strcmp (pReason, m_LastFrameError) != 0)
			{
				m_bFrameErrorReported = TRUE;
				strncpy (m_LastFrameError, pReason, sizeof m_LastFrameError - 1);
				m_LastFrameError[sizeof m_LastFrameError - 1] = '\0';

				m_pBootLog->RecordRuntimef ("Frame error: %s", pReason);
			}

			if (ATARI_LastErrorIsCpuCrash ())
			{
				/*
				* A CPU crash cannot be recovered from inside the emulated machine.
				* Archive the evidence first, then apply the configured action.
				* Do not warm-reset: that would hit the same fault again and keep
				* appending the same error.
				*/
				if (!m_bCrashHandled)
				{
					m_bCrashHandled = TRUE;

					m_pBootLog->Record ("CPU crash: archiving the logs and "
								"applying the configured action");
					m_pBootLog->CloseLogFileAndArchive (m_Storage);

					switch (m_Settings.nCrashAction)
					{
					case AtariCrashActionRedHalt:
						/*
						* Halt without leaving the crashing image in the settings.
						* Otherwise a reset or power cycle re-mounts it and the
						* machine crashes again before the user can reach the menu.
						*/
						ClearMediaFromSettings ();
						m_Video.FillSolid (ATARI_COLOR_RGB (0xff, 0x00, 0x00));
						m_bCrashHalt = TRUE;
						break;

					case AtariCrashActionMonitor:
						/*
						* The CPU loops trap illegal opcodes and BRK
						* stops directly into the Monitor.  If one ever
						* reaches this handler -- for example with a
						* monitor callback that was not installed -- stop
						* on red rather than restarting, so the failure
						* remains visible.
						*/
						m_Video.FillSolid (ATARI_COLOR_RGB (0xff, 0x00, 0x00));
						m_bCrashHalt = TRUE;
						break;

					case AtariCrashActionRestart:
						ClearMediaFromSettings ();
						m_bRestartPi = TRUE;
						break;

					case AtariCrashActionColoursRestart:
					default:
						ClearMediaFromSettings ();

						m_Video.FillSolid (ATARI_COLOR_RGB (0xff, 0xff, 0xff));
						m_Timer.MsDelay (1000);
						m_Video.FillSolid (ATARI_COLOR_RGB (0xff, 0xff, 0x00));
						m_Timer.MsDelay (1000);
						m_Video.FillSolid (ATARI_COLOR_RGB (0xff, 0x00, 0x00));
						m_Timer.MsDelay (1000);

						m_bRestartPi = TRUE;
						break;
					}
				}

				return;
			}
		}
	}

	/*
	 * The user left an execution-stopped Monitor with Q.  Finish the frame
	 * with debugging disarmed, then put the normal menu back at this, the
	 * first frame boundary, exactly as the Monitor promised.
	 */
	if (m_bOpenOsdAfterTrap)
	{
		m_bOpenOsdAfterTrap = FALSE;
		if (!m_Menu.IsOpen ())
		{
			m_Menu.Toggle ();
		}
		if (m_bFaultOsdPending)
		{
			m_bFaultOsdPending = FALSE;
			if (m_Menu.IsOpen ())
			{
				m_bFaultOsdOpen = TRUE;
			}
			else
			{
				/* The OSD could not open, so do not leave the fault held. */
				ReleaseFaultTrapHold ();
			}
		}
	}

	/*
	 * Draw the frame, on a reduced cadence while the menu is open.
	 *
	 * The emulated machine keeps running at full speed either way -- audio
	 * depends on that, because the emulator must produce 44,100 samples per
	 * second regardless of what is being drawn.  Only the drawing is throttled.
	 *
	 * With the menu open, every frame used to redraw the whole Atari picture and
	 * then re-dim the whole menu panel: two full-screen passes, plus the text.
	 * That measured at 25-52 ms per frame and is what made the OSD flicker, since
	 * at that cost the frame misses its slot.  Redrawing a few times a second
	 * keeps the picture visible behind the panel at a fraction of the cost, and
	 * an interaction is drawn immediately so the menu still feels responsive.
	 */
	static const unsigned MenuRedrawInterval = 10;	// frames between redraws
	/*
	 * A key must be seen at once, but not on every frame: key repeat delivers a
	 * key each frame while an arrow is held, and each redraw costs far more than
	 * a frame's budget.  Redrawing every frame therefore overruns continuously,
	 * which is what the flicker was.  A short floor keeps the menu responsive
	 * while giving the frame pacer room to recover between redraws.
	 */
	static const unsigned MenuKeyRedrawFloor = 4;

	static unsigned nMenuCountdown = 0;
	static unsigned nSinceRedraw = MenuKeyRedrawFloor;
	static boolean bMenuWasOpenForRedraw = FALSE;
	static boolean bHadTransient = FALSE;
	static boolean bMenuKeyRedrawPending = FALSE;

	boolean bMenuOpen = m_Menu.IsOpen ();
	boolean bRedraw = TRUE;

#if RASPPI == 5
	/*
	 * The separate composition buffer is only needed while the OSD is open.
	 * With the menu closed, writing straight to the visible framebuffer avoids
	 * a full 4 MB copy on every frame, which is what previously made Present()
	 * cost about 10 ms at 1080p.
	 */
	m_Video.SetCompositionMode (bMenuOpen);
#endif

	if (bMenuOpen)
	{
		if (bMenuKeyHandled)
		{
			bMenuKeyRedrawPending = TRUE;
		}

		boolean bTimedRedraw = nMenuCountdown == 0;
		/*
		 * When the picture behind the OSD is static (STATIC_OSD or
		 * PAUSE_ON_OSD), repainting an unchanged OSD is wasted work on Pi 3
		 * and makes the OSD flicker on Pi 5.  Redraw only when it opens, a
		 * key changes it, or a transient prompt needs its timeout processed.
		 */
		boolean bMenuJustOpened = !bMenuWasOpenForRedraw;
		boolean bTransient = m_Menu.NeedsPeriodicRedraw ();
		boolean bTransientEnded = bHadTransient && !bTransient;
		boolean bStableBackground = m_Settings.bStaticOSD
					    || m_Settings.bPauseOnOSD;

		if (bStableBackground && !bTransient && !bTransientEnded)
		{
			bTimedRedraw = FALSE;
		}
		bTimedRedraw = bTimedRedraw || bMenuJustOpened
			       || bTransientEnded;
		bMenuWasOpenForRedraw = TRUE;
		bHadTransient = bTransient;
		bRedraw = bTimedRedraw
			  || (bMenuKeyRedrawPending
			      && nSinceRedraw >= MenuKeyRedrawFloor);
#if RASPPI == 5
		if (bSelectionMove)
		{
			bRedraw = TRUE;
		}
#endif
		if (bRedraw)
		{
			bMenuKeyRedrawPending = FALSE;
		}
		nMenuCountdown = bRedraw ? MenuRedrawInterval - 1
					 : (nMenuCountdown > 0
					    ? nMenuCountdown - 1 : 0);
	}
	else
	{
		nMenuCountdown = 0;
		bMenuWasOpenForRedraw = FALSE;
		bHadTransient = FALSE;
		bMenuKeyRedrawPending = FALSE;
	}

	nSinceRedraw = bRedraw ? 0 : nSinceRedraw + 1;

	if (bRedraw)
	{
		/*
		 * The picture is left alone for two reasons, and they are counted
		 * differently.
		 *
		 * With STATIC_OSD it is deliberate while the menu is up: the OSD is
		 * drawn over the frame already in the buffer, and the panel covers it.
		 * Repainting 960x720 pixels costs about 18 ms of a 20 ms frame on a
		 * Zero 2 W, so an OSD redraw cannot fit beside the emulation there.
		 *
		 * Otherwise it is adaptive, and only with the menu closed: if the last
		 * cycle ran past its deadline, skipping this picture lets the emulated
		 * machine catch up.  The emulation is never skipped -- audio depends on
		 * 50 frames of it a second -- and the skip is reported, because a
		 * picture that is quietly not drawn is otherwise indistinguishable from
		 * a machine that is keeping up.  With the menu open the OSD is what has
		 * to keep up, and STATIC_OSD is the answer there.
		 */
		/*
		 * A keyboard-joystick notice may be baked into the frozen picture.
		 * Cancel it when the menu opens and repaint the picture once so it
		 * cannot remain visible behind the OSD with STATIC_OSD enabled.
		 */
		boolean bEraseNotice = bMenuOpen && m_bNotice;
		if (bEraseNotice)
		{
			m_bNotice = FALSE;
		}

		boolean bStaticOSD = bMenuOpen && m_Settings.bStaticOSD
				     && !bEraseNotice;
		boolean bOverran = ATARI_LastFrameOverran () ? TRUE : FALSE;
		boolean bSkipped = !bMenuOpen && bOverran;

		if (bStaticOSD)
		{
			/*
			 * The picture stops being repainted from here on, so the half that
			 * is not on screen has to be brought up to date with the one that
			 * is -- otherwise every OSD redraw, which flips, would swap the
			 * background around the panel for a different frame.  Done once, on
			 * the frame the menu opens.
			 */
			if (!m_bStaticOSDWasOpen)
			{
				m_Video.CopyFrontToBack ();
			}
		}
		else if (!bSkipped)
		{
			const u8 *pScreen = ATARI_ScreenIndices ();
			if (pScreen != 0)
			{
				if (bMenuOpen)
				{
					m_Menu.PrepareTransparentBackground ();
				}

				unsigned long long nStart = CTimer::Get ()->GetClockTicks64 ();

				m_Video.FillScreen (pScreen, (const u32 *) ATARI_Palette ());

				m_nFillUs = (unsigned) (CTimer::Get ()->GetClockTicks64 ()
							- nStart);
			}
			else
			{
				m_nFillUs = 0;
			}
		}
		else
		{
			m_nFillUs = 0;
		}

		/*
		 * The transient notice (Joystick mode, volume) belongs to the picture,
		 * not the OSD.  Draw it after FillScreen and before Present; an
		 * inactive notice costs only this boolean check.
		 */
		if (!bMenuOpen && !bSkipped && m_bNotice)
		{
			unsigned long long nNoticeStart =
				CTimer::Get ()->GetClockTicks64 ();
			DrawNotice ();
			m_nFillUs += (unsigned) (CTimer::Get ()->GetClockTicks64 ()
						 - nNoticeStart);
		}

		m_bStaticOSDWasOpen = bStaticOSD;

		m_nOsdUs = 0;

		if (bMenuOpen)
		{
			unsigned long long nStart = CTimer::Get ()->GetClockTicks64 ();

#if RASPPI == 5
			boolean bIncremental = bSelectionMove
					       && m_Menu.DrawSelectionChange ();
			if (!bIncremental)
			{
				m_Menu.Draw ();
			}
#else
			m_Menu.Draw ();
#endif

			m_nOsdUs = (unsigned) (CTimer::Get ()->GetClockTicks64 () - nStart);
		}

		ATARI_NoteDrawCost (m_nFillUs, m_nOsdUs);

		if (bSkipped)
		{
			ATARI_NoteFrameSkipped ();
		}

		/*
		 * A skipped frame is not presented either.
		 *
		 * Presenting it would show the other half of the buffer, which holds the
		 * frame from before -- so the screen would alternate between two
		 * pictures and look almost static.  Leaving the buffer alone keeps the
		 * frame that is already on screen until a real one is ready.
		 */
		if (!bSkipped)
		{
			m_Video.Present ();
		}
	}

	/*
	 * The first completed frame is the end of start-up.
	 *
	 * Everything after this point is the emulator running normally, so the
	 * stage colours stop here -- painting over a working picture to say "the
	 * framebuffer works" would be self-defeating.  Recording that the frame
	 * happened also lets a later hang be told from a start-up failure.
	 */
	if (!m_bFirstFrameDrawn)
	{
		m_bFirstFrameDrawn = TRUE;
		m_pBootLog->Stage (BootStageRunning);
		m_pBootLog->StopPainting ();
	}

	/*
	 * The emulated machine reports its own state once, a second or so in, and
	 * it cannot reach the log file itself -- see ATARI_TakeStateSnapshot().
	 * Collected here, on a frame boundary, so that the record of a machine that
	 * never produces a picture says why rather than simply stopping.
	 */
	{
		atari_state_snapshot_t Snapshot;

		if (ATARI_TakeStateSnapshot (&Snapshot))
		{
			m_pBootLog->Record ("=== emulated machine state ===");
			m_pBootLog->Recordf ("  OS version     : %d  (-1 = no OS ROM chosen)",
					     Snapshot.os_version);
			m_pBootLog->Recordf ("  ROM images     : %u accepted",
					     Snapshot.rom_files);
			m_pBootLog->Recordf ("  BASIC ROM      : %s",
					     Snapshot.has_basic ? "present" : "absent");
			m_pBootLog->Recordf ("  machine type   : %d", Snapshot.machine_type);
			m_pBootLog->Recordf ("  RAM            : %d kB", Snapshot.ram_kb);
			m_pBootLog->Recordf ("  ANTIC dlist    : 0x%04x  (0 = never programmed)",
					     Snapshot.antic_dlist);
			m_pBootLog->Recordf ("  ANTIC DMACTL   : 0x%02x  (0x20 enables the list)",
					     Snapshot.antic_dmactl);
			m_pBootLog->Recordf ("  ANTIC scan/xpos: line %u, cycle %u",
					     Snapshot.antic_scan, Snapshot.antic_mode);
			m_pBootLog->Recordf ("  PIA PORTB      : 0x%02x  (OS/bank select)",
					     Snapshot.portb);
			m_pBootLog->Recordf ("  CPU PC         : 0x%04x  A=0x%02x",
					     Snapshot.cpu_pc, Snapshot.cpu_a);
			m_pBootLog->Recordf ("  frames emulated: %u", Snapshot.frames);
		}
	}

	/*
	 * No core frame means no frame pacer to sleep for us.  Keep the paused
	 * loop responsive without spinning at full speed.
	 */
	if (bPaused)
	{
		m_Timer.MsDelay (10);
	}
}

/* ---------------------------------------------------------------------------
 * Host services for the emulation core
 * ------------------------------------------------------------------------- */

u64 CAtariKernel::GetHostClock (void *pContext)
{
	(void) pContext;

	// Circle's timer counts at 1 MHz, so its ticks are microseconds, which is
	// exactly the unit the emulation core's platform layer expects.
	return CTimer::GetClockTicks64 ();
}

void CAtariKernel::IdleUntil (void *pContext, uint32_t nMicroseconds)
{
	(void) pContext;

	if (nMicroseconds == 0)
	{
		return;
	}

	// Do not sleep for a whole frame's worth of time in one go: the USB stack
	// and the audio queue are serviced by interrupts, but keeping the wait
	// short means the loop stays responsive to them and the emulation does not
	// overshoot its frame time.
	const uint32_t nSlice = 500;
	while (nMicroseconds > 0)
	{
		uint32_t nThis = nMicroseconds > nSlice ? nSlice : nMicroseconds;
		CTimer::SimpleusDelay (nThis);
		nMicroseconds -= nThis;
	}
}

/* ---------------------------------------------------------------------------
 * CAtariMenuHost
 * ------------------------------------------------------------------------- */

void CAtariKernel::MakeEmulatorConfig (const atari_config_t *&pConfig)
{
	// The emulation core keeps its own copy of the strings it is given for the
	// duration of the call, so pointing at the settings text is safe here.
	m_EmulatorConfig.machine = (atari_machine_t) m_Settings.nMachine;
	m_EmulatorConfig.video = (atari_video_standard_t) m_Settings.nVideoStandard;
	m_EmulatorConfig.ram_kb = (atari_ram_kb_t) m_Settings.nRamKB;
	m_EmulatorConfig.artifact = (atari_artifact_t) m_Settings.nArtifact;
	m_EmulatorConfig.sound_enabled = m_Settings.bSoundEnabled && m_bAudioOpen;
	/*
	 * The core runs at full scale and the sink applies the volume: POKEY's mixer
	 * can only take a new gain by being re-initialised, and that disturbs the
	 * serial timing the cassette loads through.
	 */
	m_EmulatorConfig.sound_volume = 100;
	m_EmulatorConfig.sound_stereo = m_Settings.bSoundStereo;
	m_EmulatorConfig.sound_sample_rate = 44100;
	m_EmulatorConfig.rom_directory = "SD:/ROMS";

	/*
	 * The machine is now configured for these settings, so they are the baseline
	 * ApplySettings() compares against.
	 *
	 * Without this the snapshot would start zeroed, every field would look
	 * changed on the first menu key press, and the RAM and machine rows would
	 * restart the emulated machine for no reason.
	 */
	m_AppliedSettings = m_Settings;
	m_bSettingsApplied = TRUE;

	pConfig = &m_EmulatorConfig;
}

/*
 * Names for the log.
 *
 * The same words the menu uses, so a log line and a screen can be read together
 * without a translation table in the reader's head.
 */
static const char *VideoName (int nVideo)
{
	return nVideo == ATARI_VIDEO_NTSC ? "NTSC" : "PAL";
}

static const char *MachineName (int nMachine)
{
	switch (nMachine)
	{
	case ATARI_MACHINE_XE:	return "XE";
	default:		return "XL";
	}
}

static const char *ArtifactName (int nArtifact)
{
	switch (nArtifact)
	{
	case ATARI_ARTIFACT_NTSC_OLD:	return "NTSC old";
	case ATARI_ARTIFACT_NTSC_NEW:	return "NTSC new";
	case ATARI_ARTIFACT_PAL_SIMPLE:	return "PAL simple";
	case ATARI_ARTIFACT_PAL_BLEND:	return "PAL accurate";
	default:			return "off";
	}
}

static const char *ResolutionName (int nResolution)
{
	switch (nResolution)
	{
	case AtariResolution1080p:    return "1080p";
	case AtariResolution1024x768: return "1024x768";
	case AtariResolution480p:     return "480p";
	case AtariResolution576p:     return "576p";
	default:                      return "720p";
	}
}

static const char *AspectName (int nAspect)
{
	switch (nAspect)
	{
	case AtariAspect2x:	return "2x";
	case AtariAspect3x:	return "3x";
	case AtariAspect4x:	return "4x";
	default:		return "4:3";
	}
}

static const char *CroppingName (int nCropping)
{
	switch (nCropping)
	{
	case AtariCropping8:	return "8 lines";
	case AtariCropping16:	return "16 lines";
	case AtariCropping20:	return "20 lines";
	case AtariCropping24:	return "24 lines";
	default:		return "off";
	}
}

static const char *InterfaceName (int nInterface)
{
	switch (nInterface)
	{
	case AtariJoystickInterfaceGPIO:	return "9-pin GPIO ports";
	case AtariJoystickInterfaceKeyboard:	return "USB keyboard keys";
	default:				return "USB gamepads";
	}
}

static const char *OnOff (boolean bOn)
{
	return bOn ? "on" : "off";
}

boolean CAtariKernel::ApplySettings (const TAtariSettings &Settings)
{
	/*
	 * Only what changed is applied, and each change says so in the log.
	 *
	 * Two things follow.  The log reads as a list of what the user did, instead
	 * of a list of everything the emulator knows.  And a setting that has not
	 * changed is not applied again -- which matters most for RAM and the machine
	 * type, because applying those restarts the emulated machine: the menu used
	 * to reach here twice per key press, so a RAM change restarted it twice.
	 *
	 * The lines are written BEFORE the call they describe, so a hang names the
	 * step that hung: that is what this log was originally for.
	 */
	boolean bRunning = m_bSettingsApplied;

	if (bRunning
	    && memcmp (&m_AppliedSettings, &Settings, sizeof Settings) == 0)
	{
		return TRUE;
	}

	m_Settings = Settings;

	if (Settings.nVideoStandard != m_AppliedSettings.nVideoStandard)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef ("apply: video standard set to %s",
							  VideoName (Settings.nVideoStandard));
		}

		ATARI_SetVideoStandard ((atari_video_standard_t) Settings.nVideoStandard);
	}

	if (Settings.nArtifact != m_AppliedSettings.nArtifact)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef ("apply: artifacting set to %s",
							  ArtifactName (Settings.nArtifact));
		}

		ATARI_SetArtifact ((atari_artifact_t) Settings.nArtifact);
	}

	if (Settings.nAspect != m_AppliedSettings.nAspect)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef ("apply: aspect ratio set to %s",
							  AspectName (Settings.nAspect));
		}

		m_Video.SetAspect (Settings.nAspect);
	}

	if (Settings.nCropping != m_AppliedSettings.nCropping)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef (
				"apply: cropping set to %s",
				CroppingName (Settings.nCropping));
		}

		m_Video.SetCropping (Settings.nCropping);
	}

	if (Settings.bScanlines != m_AppliedSettings.bScanlines)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef ("apply: scanlines set to %s",
							  OnOff (Settings.bScanlines));
		}

		m_Video.SetScanlines (Settings.bScanlines);
	}

	if (Settings.nScanlineFactor != m_AppliedSettings.nScanlineFactor)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef (
				"apply: scanline factor set to %d%%",
				Settings.nScanlineFactor);
		}

		m_Video.SetScanlineFactor (Settings.nScanlineFactor);
	}

	if (Settings.nResolution != m_AppliedSettings.nResolution)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef (
				"apply: resolution set to %s (at next start)",
				ResolutionName (Settings.nResolution));
		}
	}

	if (Settings.bSoundEnabled != m_AppliedSettings.bSoundEnabled)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef ("apply: sound set to %s",
							  OnOff (Settings.bSoundEnabled));
		}

		ATARI_SetSoundEnabled (Settings.bSoundEnabled);
	}

	if (Settings.nSoundVolume != m_AppliedSettings.nSoundVolume)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef ("apply: volume set to %d%%",
							  Settings.nSoundVolume);
		}

		if (m_pAudioSink != 0)
		{
			ATARI_AudioSinkSetVolume (m_pAudioSink, Settings.nSoundVolume);
		}
	}

	if (Settings.nAudioOutput != m_AppliedSettings.nAudioOutput)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef (
				"apply: audio output set to %s (at next start)",
				Settings.nAudioOutput == AtariAudioOutputJack ? "jack"
				: Settings.nAudioOutput == AtariAudioOutputBoth
					? "HDMI + jack" : "HDMI");
		}
	}

	if (Settings.bSoundStereo != m_AppliedSettings.bSoundStereo)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef ("apply: stereo set to %s",
							  Settings.bSoundStereo
								? "stereo" : "mono");
		}

		ATARI_SetStereo (Settings.bSoundStereo);
	}

	if (Settings.nRamKB != m_AppliedSettings.nRamKB)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef ("apply: RAM set to %d kB",
							  Settings.nRamKB);
		}

		if (!ATARI_SetRamSize ((atari_ram_kb_t) Settings.nRamKB))
		{
			return FALSE;
		}
	}

	if (Settings.nMachine != m_AppliedSettings.nMachine)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef ("apply: machine set to %s",
							  MachineName (Settings.nMachine));
		}

		if (!ATARI_SetMachine ((atari_machine_t) Settings.nMachine))
		{
			return FALSE;
		}
	}

	if (Settings.bNumpadAsCursor != m_AppliedSettings.bNumpadAsCursor)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef ("apply: keypad as cursor set to %s",
							  OnOff (Settings.bNumpadAsCursor));
		}

		if (m_pKeyboard != 0)
		{
			m_pKeyboard->SetNumpadAsCursor (Settings.bNumpadAsCursor);
		}
	}

	/* A diagnostic, set in the file rather than in the menu. */
	if (Settings.bContinueOnBrk != m_AppliedSettings.bContinueOnBrk)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef ("apply: continue on BRK set to %s",
							  OnOff (Settings.bContinueOnBrk));
		}

		ATARI_SetContinueOnBrk (Settings.bContinueOnBrk);
	}

	if (Settings.nCrashAction != m_AppliedSettings.nCrashAction)
	{
		if (bRunning)
		{
			CBootLog::Get ()->RecordRuntimef (
				"apply: crash action set to %s",
				Settings.nCrashAction == AtariCrashActionMonitor
					? "Monitor"
				: Settings.nCrashAction == AtariCrashActionRestart
					? "Restart"
				: Settings.nCrashAction == AtariCrashActionRedHalt
					? "Red halt" : "Colours+Restart");
		}

		ATARI_MonitorSetFaultTrap (
			Settings.nCrashAction == AtariCrashActionMonitor ? 1 : 0);
	}

	/* Read at start-up only: recorded, not applied. */
	if (Settings.nJoystickInterface != m_AppliedSettings.nJoystickInterface
	    && bRunning)
	{
		CBootLog::Get ()->RecordRuntimef (
			"apply: joystick interface set to %s (at next start)",
			InterfaceName (Settings.nJoystickInterface));
	}

	m_AppliedSettings = Settings;
	m_bSettingsApplied = TRUE;

	return TRUE;
}

boolean CAtariKernel::MountDisk (int nDrive, const char *pPath, boolean bReadOnly)
{
	return ATARI_MountDisk (nDrive, pPath, bReadOnly) ? TRUE : FALSE;
}

boolean CAtariKernel::DiskIsReadOnly (int nDrive)
{
	return ATARI_DiskIsReadOnly (nDrive) ? TRUE : FALSE;
}

boolean CAtariKernel::MountCartridge (const char *pPath)
{
	return ATARI_MountCartridge (pPath) ? TRUE : FALSE;
}

boolean CAtariKernel::MountCassette (const char *pPath, boolean bReadOnly)
{
	return ATARI_MountCassette (pPath, bReadOnly) ? TRUE : FALSE;
}

boolean CAtariKernel::LoadExecutable (const char *pPath)
{
	if (!m_bInitialized || pPath == 0 || pPath[0] == '\0'
	    || !CAtariStorage::FileExists (pPath))
	{
		return FALSE;
	}

	/*
	 * Check the XEX marker before closing the menu, so an ordinary file
	 * selected from the browser is rejected while its name is still visible.
	 * AFILE can also load BASIC files, but this row is specifically for XEX.
	 */
	FILE *pFile = ATARI_VFS_Open (pPath, "rb");
	if (pFile == 0)
	{
		return FALSE;
	}

	u8 Marker[2];
	size_t nRead = ATARI_VFS_Read (Marker, 1, sizeof Marker, pFile);
	ATARI_VFS_Close (pFile);

	if (nRead != sizeof Marker || Marker[0] != 0xff || Marker[1] != 0xff)
	{
		return FALSE;
	}

	snprintf (m_XexPath, sizeof m_XexPath, "%s", pPath);
	m_bXexPending = TRUE;
	return TRUE;
}

boolean CAtariKernel::SetCassetteWriteProtect (boolean bReadOnly)
{
	return ATARI_SetCassetteWriteProtect (bReadOnly) ? TRUE : FALSE;
}

unsigned CAtariKernel::GetCassettePosition (void)
{
	return ATARI_GetCassettePosition ();
}

unsigned CAtariKernel::GetCassetteSize (void)
{
	return ATARI_GetCassetteSize ();
}

boolean CAtariKernel::RewindCassette (unsigned nPosition)
{
	return ATARI_RewindCassette (nPosition) ? TRUE : FALSE;
}

boolean CAtariKernel::CassetteModeMismatch (void)
{
	return ATARI_CassetteNeedsRebuild () ? TRUE : FALSE;
}

const char *CAtariKernel::GetCassetteModeMessage (void)
{
	return ATARI_CassetteModeMessage ();
}

/*
 * Snapshots: what the machine was, as well as what it contained.
 *
 * The core's state carries the emulated machine, including the SIO layer, so a
 * restored snapshot really does have the right disks in the drives.  What it
 * cannot carry is the host's record of that -- which paths the menu shows, their
 * write protection, and the machine settings the snapshot was taken with.  Those
 * go in a block of our own ahead of the core's state, and are applied before it.
 */

/* Appends one item to the snapshot notice, keeping it to a single line. */
void CAtariKernel::AppendSnapshotNotice (const char *pFormat, ...)
{
	unsigned nUsed = strlen (m_SnapshotNotice);

	if (nUsed >= sizeof m_SnapshotNotice - 4)
	{
		return;
	}

	if (nUsed > 0)
	{
		m_SnapshotNotice[nUsed++] = ';';
		m_SnapshotNotice[nUsed++] = ' ';
		m_SnapshotNotice[nUsed] = '\0';
	}

	va_list Args;
	va_start (Args, pFormat);
	vsnprintf (m_SnapshotNotice + nUsed, sizeof m_SnapshotNotice - nUsed,
		   pFormat, Args);
	va_end (Args);

	m_SnapshotNotice[sizeof m_SnapshotNotice - 1] = '\0';
}

const char *CAtariKernel::GetSnapshotNotice (void)
{
	return m_SnapshotNotice;
}

static void FillSnapshotHost (const TAtariSettings &Settings,
			      atari_snapshot_host_t *pHost)
{
	memset (pHost, 0, sizeof *pHost);

	pHost->magic = ATARI_SNAPSHOT_MAGIC;
	pHost->version = ATARI_SNAPSHOT_VERSION;

	pHost->machine = Settings.nMachine;
	pHost->ram_kb = Settings.nRamKB;
	pHost->video = Settings.nVideoStandard;
	pHost->artifact = Settings.nArtifact;

	pHost->sound_enabled = Settings.bSoundEnabled ? 1 : 0;
	pHost->sound_volume = Settings.nSoundVolume;
	pHost->sound_stereo = Settings.bSoundStereo ? 1 : 0;

	for (unsigned i = 0; i < ATARI_SNAPSHOT_DRIVES; i++)
	{
		pHost->disk_read_only[i] = Settings.DiskReadOnly[i] ? 1 : 0;

		strncpy (pHost->disk[i], Settings.DiskPath[i],
			 ATARI_SNAPSHOT_PATH_MAX - 1);
	}

	pHost->cassette_read_only = Settings.bCassetteReadOnly ? 1 : 0;

	strncpy (pHost->cartridge, Settings.CartridgePath,
		 ATARI_SNAPSHOT_PATH_MAX - 1);
	strncpy (pHost->cassette, Settings.CassettePath,
		 ATARI_SNAPSHOT_PATH_MAX - 1);
	strncpy (pHost->user_dir, Settings.UserDirectory,
		 ATARI_SNAPSHOT_PATH_MAX - 1);
}

boolean CAtariKernel::SaveSnapshot (const char *pPath)
{
	atari_snapshot_host_t Host;
	FillSnapshotHost (m_Settings, &Host);

	return ATARI_SaveSnapshot (pPath, &Host) ? TRUE : FALSE;
}

boolean CAtariKernel::LoadSnapshot (const char *pPath)
{
	atari_snapshot_host_t Host;

	if (!ATARI_ReadSnapshotHost (pPath, &Host))
	{
		return FALSE;
	}

	/*
	 * The machine the snapshot was taken on comes first, because a different
	 * RAM size or machine type makes the core restart the emulated machine --
	 * and the state has to be restored into a machine of the right shape.
	 */
	TAtariSettings Target = m_Settings;

	Target.nMachine = Host.machine;
	Target.nRamKB = Host.ram_kb;
	Target.nVideoStandard = Host.video;
	Target.nArtifact = Host.artifact;
	Target.bSoundEnabled = Host.sound_enabled != 0;
	Target.nSoundVolume = Host.sound_volume;
	Target.bSoundStereo = Host.sound_stereo != 0;

	if (!ApplySettings (Target))
	{
		return FALSE;
	}

	if (!ATARI_LoadSnapshotCore (pPath))
	{
		return FALSE;
	}

	/*
	 * Now the media, which the core has already re-opened from its own state.
	 *
	 * Every recorded image is checked against the card first.  One that has gone
	 * is not claimed: the drive is emptied in the settings, so the menu shows it
	 * empty, and the notice says which file is missing.  The rest of the
	 * snapshot still loads -- half a restored machine is worth more than none.
	 */
	m_SnapshotNotice[0] = '\0';

	for (unsigned i = 0; i < ATARI_SNAPSHOT_DRIVES; i++)
	{
		const char *pDisk = Host.disk[i];

		if (pDisk[0] == '\0')
		{
			if (m_Settings.DiskPath[i][0] != '\0')
			{
				ATARI_UnmountDisk ((int) i + 1);
			}

			m_Settings.DiskPath[i][0] = '\0';
			m_Settings.DiskReadOnly[i] = FALSE;

			continue;
		}

		if (!CAtariStorage::FileExists (pDisk))
		{
			ATARI_UnmountDisk ((int) i + 1);

			m_Settings.DiskPath[i][0] = '\0';
			m_Settings.DiskReadOnly[i] = FALSE;

			AppendSnapshotNotice ("drive %u: %s is missing", i + 1,
					      CAtariStorage::BaseName (pDisk));

			CBootLog::Get ()->RecordRuntimef (
				"snapshot: drive %u wanted %s, which is not on the card",
				i + 1, pDisk);

			continue;
		}

		strncpy (m_Settings.DiskPath[i], pDisk, sizeof m_Settings.DiskPath[i] - 1);
		m_Settings.DiskPath[i][sizeof m_Settings.DiskPath[i] - 1] = '\0';
		m_Settings.DiskReadOnly[i] = Host.disk_read_only[i] != 0;
		if (ATARI_DiskIsReadOnly ((int) i + 1))
		{
			m_Settings.DiskReadOnly[i] = TRUE;
		}

		CBootLog::Get ()->RecordRuntimef ("snapshot: drive %u is %s",
						  i + 1, pDisk);
	}

	m_Settings.CartridgePath[0] = '\0';

	if (Host.cartridge[0] != '\0')
	{
		if (CAtariStorage::FileExists (Host.cartridge))
		{
			strncpy (m_Settings.CartridgePath, Host.cartridge,
				 sizeof m_Settings.CartridgePath - 1);
			m_Settings.CartridgePath[
				sizeof m_Settings.CartridgePath - 1] = '\0';

			CBootLog::Get ()->RecordRuntimef ("snapshot: cartridge is %s",
							  Host.cartridge);
		}
		else
		{
			AppendSnapshotNotice ("cartridge: %s is missing",
					      CAtariStorage::BaseName (Host.cartridge));

			CBootLog::Get ()->RecordRuntimef (
				"snapshot: cartridge wanted %s, which is not on the card",
				Host.cartridge);
		}
	}

	m_Settings.CassettePath[0] = '\0';
	m_Settings.bCassetteReadOnly = FALSE;

	if (Host.cassette[0] != '\0')
	{
		if (CAtariStorage::FileExists (Host.cassette))
		{
			strncpy (m_Settings.CassettePath, Host.cassette,
				 sizeof m_Settings.CassettePath - 1);
			m_Settings.CassettePath[
				sizeof m_Settings.CassettePath - 1] = '\0';
			m_Settings.bCassetteReadOnly = Host.cassette_read_only != 0;

			CBootLog::Get ()->RecordRuntimef ("snapshot: cassette is %s",
							  Host.cassette);
		}
		else
		{
			AppendSnapshotNotice ("cassette: %s is missing",
					      CAtariStorage::BaseName (Host.cassette));

			CBootLog::Get ()->RecordRuntimef (
				"snapshot: cassette wanted %s, which is not on the card",
				Host.cassette);
		}
	}

	/*
	 * The machine is now configured for what was restored, so this is the
	 * baseline ApplySettings() compares against -- otherwise the next menu key
	 * press would measure a change against a world that no longer exists.
	 */
	m_AppliedSettings = m_Settings;

	return TRUE;
}

boolean CAtariKernel::ResolveQuickSnapshotPath (char *pPath, unsigned nSize)
{
	if (pPath == 0 || nSize == 0)
	{
		return FALSE;
	}

	/*
	 * The OSD's current snapshot wins while it still exists.  A stale path --
	 * the file was erased or removed from a PC -- falls back to the dedicated
	 * quick slot rather than failing to save anywhere.
	 */
	const char *pCurrent = m_Menu.GetCurrentSnapshotPath ();

	if (   pCurrent != 0
	    && pCurrent[0] != '\0'
	    && CAtariStorage::FileExists (pCurrent))
	{
		snprintf (pPath, nSize, "%s", pCurrent);
		return TRUE;
	}

	m_Storage.MakeSystemPath (pPath, nSize, "QuickSave.sav");

	return pPath[0] != '\0';
}

void CAtariKernel::QuickSave (void)
{
	char Path[SETTINGS_PATH_MAX];

	if (!ResolveQuickSnapshotPath (Path, sizeof Path))
	{
		CBootLog::Get ()->RecordRuntime ("quick save: no usable path");
		return;
	}

	if (SaveSnapshot (Path))
	{
		CBootLog::Get ()->RecordRuntimef ("quick save: %s", Path);
	}
	else
	{
		CBootLog::Get ()->RecordRuntimef ("quick save failed: %s: %s",
						 Path, GetLastError ());
	}
}

void CAtariKernel::QuickLoad (void)
{
	char Path[SETTINGS_PATH_MAX];

	if (!ResolveQuickSnapshotPath (Path, sizeof Path))
	{
		CBootLog::Get ()->RecordRuntime ("quick load: no usable path");
		return;
	}

	if (!CAtariStorage::FileExists (Path))
	{
		CBootLog::Get ()->RecordRuntimef ("quick load: %s does not exist",
						 Path);
		return;
	}

	if (!LoadSnapshot (Path))
	{
		CBootLog::Get ()->RecordRuntimef ("quick load failed: %s: %s",
						 Path, GetLastError ());
		return;
	}

	ATARI_AudioReset ();

	CBootLog::Get ()->RecordRuntimef ("quick load: %s", Path);

	const char *pNotice = GetSnapshotNotice ();
	if (pNotice != 0 && pNotice[0] != '\0')
	{
		CBootLog::Get ()->RecordRuntimef ("quick load: %s", pNotice);
	}
}

void CAtariKernel::HandleMetaActions (void)
{
	if (m_pKeyboard == 0 || m_Menu.IsOpen ())
	{
		return;
	}

	for (int nGuard = 0; nGuard < 8; nGuard++)
	{
		TAtariMetaAction Action = AtariMetaNone;

		if (!m_pKeyboard->ConsumeMetaAction (&Action))
		{
			break;
		}

		switch (Action)
		{
		case AtariMetaQuickSave:
			QuickSave ();
			break;

		case AtariMetaQuickLoad:
			QuickLoad ();
			break;

		case AtariMetaVolumeUp:
			AdjustVolume (5);
			break;

		case AtariMetaVolumeDown:
			AdjustVolume (-5);
			break;

		case AtariMetaMonitor:
		case AtariMetaFileManager:
		case AtariMetaViewLog:
			/*
			 * The OSD may only be opened at a frame boundary.  Keep the
			 * first request if more than one arrived in the same frame.
			 */
			if (m_nPendingOsdAction == AtariMetaNone)
			{
				m_nPendingOsdAction = Action;
			}
			break;

		default:
			break;
		}
	}

	boolean bJoystickMode = FALSE;
	if (CKeyboardJoystickMode::ConsumeChanged (&bJoystickMode))
	{
		CBootLog::Get ()->RecordRuntimef ("keyboard joystick: %s",
						  bJoystickMode ? "on" : "off");
		ShowNotice ("Joystick mode %s", bJoystickMode ? "On" : "Off");
	}
}

void CAtariKernel::ShowNotice (const char *pFormat, ...)
{
	va_list Args;
	va_start (Args, pFormat);
	vsnprintf (m_NoticeText, sizeof m_NoticeText, pFormat, Args);
	va_end (Args);

	m_NoticeText[sizeof m_NoticeText - 1] = '\0';
	m_bNotice = TRUE;
	m_nNoticeUntilTicks = CTimer::Get ()->GetTicks () + HZ;
}

void CAtariKernel::AdjustVolume (int nDelta)
{
	int nVolume = m_Settings.nSoundVolume + nDelta;
	if (nVolume < 0)
	{
		nVolume = 0;
	}
	if (nVolume > 100)
	{
		nVolume = 100;
	}

	if (nVolume != m_Settings.nSoundVolume)
	{
		TAtariSettings Updated = m_Settings;
		Updated.nSoundVolume = nVolume;
		if (ApplySettings (Updated))
		{
			Settings_Save (m_Storage, m_SettingsPath, m_Settings);
		}
	}

	ShowNotice ("Volume %d%%", m_Settings.nSoundVolume);
}

void CAtariKernel::DrawNotice (void)
{
	if (!m_bNotice)
	{
		return;
	}

	if ((int) (CTimer::Get ()->GetTicks ()
		   - m_nNoticeUntilTicks) >= 0)
	{
		m_bNotice = FALSE;
		return;
	}

	static const char TextOff[] = "Joystick mode Off";
	const char *pText = m_NoticeText;

	unsigned nTextHeight = m_Video.GetTextHeight ();
	unsigned nTextWidth = m_Video.GetTextWidth (pText);
	unsigned nWidth = m_Video.GetTextWidth (TextOff) + 8;
	unsigned nHeight = nTextHeight + 8;
	unsigned nScreenWidth = m_Video.GetWidth ();
	unsigned nScreenHeight = m_Video.GetHeight ();

	if (nWidth > nScreenWidth)
	{
		nWidth = nScreenWidth;
	}
	if (nHeight > nScreenHeight)
	{
		nHeight = nScreenHeight;
	}

	unsigned nX = (nScreenWidth - nWidth) / 2;
	unsigned nBottom = nScreenHeight > 100 ? nScreenHeight - 100 : 0;
	unsigned nY = nBottom > nHeight ? nBottom - nHeight : 0;
	unsigned nTextX = nX + (nWidth > nTextWidth
			      ? (nWidth - nTextWidth) / 2 : 0);
	unsigned nTextY = nY + (nHeight > nTextHeight
			      ? (nHeight - nTextHeight) / 2 : 0);

	m_Video.DrawRectOutline (nX, nY, nWidth, nHeight,
				 ATARI_COLOR_TITLE);
	if (nWidth > 2 && nHeight > 2)
	{
		m_Video.DrawRect (nX + 1, nY + 1, nWidth - 2, nHeight - 2,
				  ATARI_COLOR_DARK);
	}
	m_Video.DrawText (nTextX, nTextY, ATARI_COLOR_WHITE, pText);
}

void CAtariKernel::ColdReset (void)
{
	ReleaseFaultTrapHold ();

	/*
	 * Logged on both sides of the call.
	 *
	 * A reset requested from the OSD runs this from inside the menu's key
	 * handler, and a fault in it leaves the machine apparently running but deaf
	 * -- no keys, no menu, and nothing further in the log.  "requested" without
	 * "returned" says the reset itself is the problem rather than what follows
	 * it.
	 */
	CBootLog::Get ()->RecordRuntime ("OSD: cold reset requested");
	ATARI_ColdReset ();
	CBootLog::Get ()->RecordRuntime ("OSD: cold reset returned");
}

void CAtariKernel::WarmReset (void)
{
	ReleaseFaultTrapHold ();

	CBootLog::Get ()->RecordRuntime ("OSD: warm reset requested");
	ATARI_WarmReset ();
	CBootLog::Get ()->RecordRuntime ("OSD: warm reset returned");
}

void CAtariKernel::RestartPi (void)
{
	/*
	 * Do not reboot here: this runs inside the menu's key handler, while the
	 * frame is still being drawn.  Setting the flag lets RunFrame() finish and
	 * Run() return ShutdownReboot, which main() turns into Circle's reboot().
	 */
	CBootLog::Get ()->RecordRuntime ("OSD: restart Pi requested");
	m_bRestartPi = TRUE;
}

void CAtariKernel::SetTextInputActive (boolean bActive)
{
	if (m_pKeyboard != 0)
	{
		m_pKeyboard->SetTextInputActive (bActive);
	}
}

boolean CAtariKernel::PowerCycle (void)
{
	ReleaseFaultTrapHold ();

	/*
	 * The configuration is rebuilt from the settings first: the core is about to
	 * be built again, so machine type, RAM, video standard and the sound settings
	 * all come from what the user has chosen, not from whatever the previous
	 * machine was told.
	 */
	const atari_config_t *pConfig = 0;
	MakeEmulatorConfig (pConfig);

	CBootLog::Get ()->RecordRuntime ("OSD: power cycle requested");

	if (!ATARI_PowerCycle (pConfig))
	{
		CBootLog::Get ()->RecordRuntime ("OSD: power cycle failed");

		return FALSE;
	}

	/*
	 * The new machine has no media in it: put back what the settings say was
	 * inserted.  A power cycle does not empty the drives -- the images are on the
	 * card -- so they are mounted again from the same paths.
	 */
	MountMediaFromSettings ();

	/* Not part of the core's configuration: it is a policy of this port. */
	ATARI_SetContinueOnBrk (m_Settings.bContinueOnBrk);

	CBootLog::Get ()->RecordRuntime ("OSD: power cycle returned");

	return TRUE;
}

const char *CAtariKernel::GetLastError (void)
{
	return ATARI_LastError ();
}

boolean CAtariKernel::GetResetShortcut (char *pName, unsigned nSize)
{
	return CUSBKeyMap::Get ().GetResetShortcut (pName, nSize);
}

boolean CAtariKernel::GetPowerCycleShortcut (char *pName, unsigned nSize)
{
	return CUSBKeyMap::Get ().GetPowerCycleShortcut (pName, nSize);
}

const char *CAtariKernel::GetCloseMenuHint (void)
{
	/* F12 is available on every USB keyboard, including the Pico adapter. */
	return "<F12> / <Esc>";
}
