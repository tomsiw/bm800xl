/*
 * atari_port.h -- the interface between the emulator kernel and the Atari800
 *                 emulation core.
 *
 * This header is the *only* thing the rest of the kernel needs to know about
 * Atari800.  Everything below it -- which files exist in the core, which
 * compile-time features are enabled, how the core's globals are named -- stays
 * inside src/port/.
 *
 * All coordinates and machine descriptions in this interface are in terms of
 * the emulated Atari, not the Raspberry Pi.
 */

#ifndef ATARI_PI_ATARI_PORT_H
#define ATARI_PI_ATARI_PORT_H

#include <stddef.h>
#include <stdint.h>

#include "joystick_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------------------
 * Host services
 *
 * The emulation core needs a monotonic clock (for its own timing) and a way to
 * idle until the next frame is due.  Both are supplied by the kernel, because
 * only it owns the hardware timer.  If they are not installed the core still
 * runs, but frame pacing falls back to running as fast as possible.
 * ------------------------------------------------------------------------- */

/* Returns microseconds since start-up; must never go backwards. */
typedef uint64_t (*atari_clock_fn)(void *context);

/* Sleeps for up to MICROSECONDS, and may return early. */
typedef void (*atari_idle_fn)(void *context, uint32_t microseconds);

void ATARI_SetHostServices(atari_clock_fn clock_fn, atari_idle_fn idle_fn,
                           void *context);

/* ---------------------------------------------------------------------------
 * Emulated machine description
 * ------------------------------------------------------------------------- */

/*
 * Total emulated RAM in kilobytes.
 *
 * The Atari800 core accepts a fixed set of sizes; ATARI_RAM_KB_* names the ones
 * this project offers.  Note that there is deliberately no 256 kB entry: the
 * Atari800 core has no 256 kB RAM configuration (MEMORY_SizeValid() in the
 * core accepts 64, 128, 192, 320 RAMBO, 320 Compy Shop, 576 and 1088, but
 * not 256).
 * 320 kB RAMBO is the closest supported equivalent and is what a "256 kB
 * RAMBO XL" upgrade is normally expected to behave like once expanded.
 */
typedef enum {
	ATARI_RAM_KB_64   = 64,		/* stock 800XL / 65XE */
	ATARI_RAM_KB_128  = 128,	/* 130XE */
	ATARI_RAM_KB_192  = 192,	/* 192 kB expansion */
	ATARI_RAM_KB_320  = 320,	/* RAMBO XL 320 kB */
	ATARI_RAM_KB_320C = 321,	/* Compy Shop 320 kB */
	ATARI_RAM_KB_576  = 576,	/* XE 576 kB expansion */
	ATARI_RAM_KB_1088 = 1088	/* XE 1088 kB (1 MB) expansion */
} atari_ram_kb_t;

/* Which XL/XE personality to emulate.  Both are the same hardware family in
 * the core; the difference is the fitted RAM, the presence of the F1-F4 keys
 * and the keyboard LEDs of a 1200XL. */
typedef enum {
	ATARI_MACHINE_XL = 0,		/* 600XL / 800XL */
	ATARI_MACHINE_XE		/* 65XE / 130XE */
} atari_machine_t;

typedef enum {
	ATARI_VIDEO_PAL = 0,		/* 312 lines, 49.86 Hz */
	ATARI_VIDEO_NTSC		/* 262 lines, 59.92 Hz */
} atari_video_standard_t;

/* Emulated colour artifacting / PAL blending mode. */
typedef enum {
	ATARI_ARTIFACT_NONE = 0,
	ATARI_ARTIFACT_NTSC_OLD,
	ATARI_ARTIFACT_NTSC_NEW,
	ATARI_ARTIFACT_PAL_SIMPLE,	/* ANTIC-level PAL blending */
	ATARI_ARTIFACT_PAL_BLEND	/* per-pixel accurate PAL blending */
} atari_artifact_t;

/* ---------------------------------------------------------------------------
 * Start-up configuration
 * ------------------------------------------------------------------------- */

typedef struct {
	atari_machine_t machine;
	atari_video_standard_t video;
	atari_ram_kb_t ram_kb;
	atari_artifact_t artifact;

	/* POKEY output. */
	int sound_enabled;
	int sound_volume;		/* 0 .. 100 */
	int sound_stereo;		/* POKEY #2 present */
	unsigned sound_sample_rate;	/* Hz, 8000 .. 48000 */

	/*
	 * Where the emulator looks for the OS ROM images.  On the SD card these
	 * are expected in a "ROMS" directory next to the kernel image, so the
	 * value is normally "SD:/ROMS".
	 */
	const char *rom_directory;
} atari_config_t;

/* Fills CFG with the defaults this project ships with. */
void ATARI_DefaultConfig(atari_config_t *cfg);

/*
 * Brings the emulation core up.
 *
 * Loads the OS ROMs, allocates emulated memory for the requested RAM size and
 * resets the machine to its power-on state.  Returns 1 on success and 0 on
 * failure; on failure ATARI_LastError() describes what went wrong.
 */
int ATARI_Init(const atari_config_t *cfg);

/* Shuts the emulation core down and releases its buffers. */
void ATARI_Exit(void);

/* ---------------------------------------------------------------------------
 * Running
 * ------------------------------------------------------------------------- */

/*
 * Emulates exactly one Atari frame.
 *
 * On return the emulated screen is complete and can be read with
 * ATARI_ScreenIndices(); the audio produced during the frame is available
 * through ATARI_AudioBuffer()/ATARI_AudioBytes().
 *
 * Returns 1 normally, 0 if the emulated CPU hit a condition the core could not
 * continue from (see ATARI_LastError()).
 */
int ATARI_RunFrame(void);

/* Number of frames emulated since start-up. */
uint32_t ATARI_FrameNumber(void);

/* Frames per second of the current video standard, as a double. */
double ATARI_Fps(void);

/*
 * Did the frame that ATARI_RunFrame() last completed run past its deadline?
 *
 * The pacing wait happens at the end of that call, after the emulation, so this
 * covers the whole previous cycle -- emulation plus whatever the caller drew --
 * and not just the emulation.  A caller that owns the drawing can use it to leave
 * the picture alone on the next frame, which lets the emulated machine catch up.
 */
int ATARI_LastFrameOverran(void);

/*
 * Notes that the caller left a picture undrawn to catch up.
 *
 * Counted only for the periodic stats line, which reports it and then forgets it;
 * on a host that keeps up, nothing ever calls this.
 */
void ATARI_NoteFrameSkipped(void);

/* ---------------------------------------------------------------------------
 * Emulated screen
 * ------------------------------------------------------------------------- */

/*
 * The emulated screen, as one byte per pixel holding an Atari colour index
 * (0..255).  The layout is fixed: 384 bytes per row, 240 rows, and the part
 * that a real television would show is columns 24..359.
 *
 * The core buffers this internally; the pointer stays valid until ATARI_Exit().
 */
/*
 * What the host spent drawing the last frame: fill and OSD, in microseconds.
 *
 * Counted into the periodic stats line beside the emulation time, so a frame's
 * budget can be read from the log instead of guessed at.
 */
void ATARI_NoteDrawCost(unsigned fill_us, unsigned osd_us);

const uint8_t *ATARI_ScreenIndices(void);

#define ATARI_SCREEN_STRIDE   384
#define ATARI_SCREEN_HEIGHT   240
#define ATARI_SCREEN_X_ORIGIN 24
#define ATARI_SCREEN_VISIBLE_WIDTH 336

/* The current 256-entry palette, packed 0x00RRGGBB, in host byte order. */
const uint32_t *ATARI_Palette(void);

/* ---------------------------------------------------------------------------
 * Audio
 * ------------------------------------------------------------------------- */

/*
 * PCM produced during the last ATARI_RunFrame().
 *
 * The format is fixed by the core: 16-bit signed little-endian samples,
 * ATARI_GetSoundChannels() channels interleaved.  The buffer is refilled every
 * frame, so it must be consumed before the next ATARI_RunFrame() call.
 */
const uint8_t *ATARI_AudioBuffer(void);
unsigned ATARI_AudioBytes(void);

/* The sample rate actually in use, which may differ from the requested one. */
unsigned ATARI_SoundSampleRate(void);
unsigned ATARI_SoundChannels(void);

/* ---------------------------------------------------------------------------
 * Keyboard
 * ------------------------------------------------------------------------- */

/*
 * The Atari keyboard state is carried in three variables that the emulation
 * core reads once per frame:
 *
 *   INPUT_key_code    the 6-bit KBCODE of the key being pressed, or a special
 *                     code for the console keys; AKEY_NONE when no key is down
 *   INPUT_key_shift   non-zero while Shift (or Control) is held
 *   INPUT_key_consol  which of START / SELECT / OPTION are held, inverted:
 *                     a clear bit means pressed
 *
 * They are set through the callback below, which the platform layer invokes
 * once at the start of every frame, just before the core emulates it.  This
 * mirrors how upstream's own ports drive the core.
 */

/* Key codes, taken from the core's akey.h.  Letters are the Atari KBCODE
 * values, which are NOT sequential -- see ATARI_KEY_LETTER. */
#define ATARI_KEY_NONE             (-1)
#define ATARI_KEY_WARMSTART        (-2)	/* the Reset line; see usb_keyboard.h */
#define ATARI_KEY_BREAK            (-5)
#define ATARI_KEY_START            (-10)
#define ATARI_KEY_SELECT           (-11)
#define ATARI_KEY_OPTION           (-12)

/* Regular keys. */
#define ATARI_KEY_HELP             0x11	/* same physical key as START on XL/XE */
#define ATARI_KEY_DOWN             0x8f
#define ATARI_KEY_LEFT             0x86
#define ATARI_KEY_RIGHT            0x87
#define ATARI_KEY_UP               0x8e
#define ATARI_KEY_BACKSPACE        0x34
#define ATARI_KEY_DELETE_CHAR      0xb4
#define ATARI_KEY_DELETE_LINE      0x74
#define ATARI_KEY_INSERT_CHAR      0xb7
#define ATARI_KEY_INSERT_LINE      0x77
#define ATARI_KEY_ESCAPE           0x1c
#define ATARI_KEY_ATARI            0x27
#define ATARI_KEY_CAPSLOCK         0x7c
#define ATARI_KEY_CAPSTOGGLE       0x3c
#define ATARI_KEY_TAB              0x2c
#define ATARI_KEY_RETURN           0x0c
#define ATARI_KEY_SPACE            0x21
/*
 * '<' and '>' each have a matrix position of their own on the Atari, which is
 * why they are not "Shift + comma/fullstop" the way a PC keyboard spells them.
 * Their shifted forms are Clear and Insert line respectively, so setting
 * AKEY_SHFT on them does NOT give Clear -- Clear has to be its own code.
 * See ATARI_ApplyModifiers() in platform.c for how the PC keys reach them.
 */
#define ATARI_KEY_LESS             0x36	/* '<' ; shifted is Clear */
#define ATARI_KEY_GREATER          0x37	/* '>' ; shifted is Insert line */
#define ATARI_KEY_CLEAR            0x76	/* AKEY_SHFT | AKEY_LESS */
#define ATARI_KEY_MINUS            0x0e
#define ATARI_KEY_EQUAL            0x0f
#define ATARI_KEY_PLUS             0x06
#define ATARI_KEY_ASTERISK         0x07
#define ATARI_KEY_SLASH            0x26
#define ATARI_KEY_SEMICOLON        0x02
#define ATARI_KEY_COMMA            0x20
#define ATARI_KEY_FULLSTOP         0x22
#define ATARI_KEY_COLON            0x42
#define ATARI_KEY_AT               0x75
#define ATARI_KEY_BRACKETLEFT      0x60
#define ATARI_KEY_BRACKETRIGHT     0x62
#define ATARI_KEY_BACKSLASH        0x46
#define ATARI_KEY_BAR              0x4f
#define ATARI_KEY_UNDERSCORE       0x4e
#define ATARI_KEY_CIRCUMFLEX       0x47
/*
 * The shifted symbols that have no position of their own on the matrix.  Their
 * values come from akey.h; each is a base key with the Shift bit (0x40) already
 * set, which is what A(^) and friends name.
 */
#define ATARI_KEY_EXCLAMATION      0x5f	/* Shift+1 */
#define ATARI_KEY_DBLQUOTE         0x5e	/* Shift+2 */
#define ATARI_KEY_HASH             0x5a	/* Shift+3 */
#define ATARI_KEY_DOLLAR           0x58	/* Shift+4 */
#define ATARI_KEY_PERCENT          0x5d	/* Shift+5 */
#define ATARI_KEY_AMPERSAND        0x5b	/* Shift+6 */
#define ATARI_KEY_QUOTE            0x73	/* Shift+7 */
#define ATARI_KEY_PARENLEFT        0x70	/* Shift+9 */
#define ATARI_KEY_PARENRIGHT       0x72	/* Shift+0 */
#define ATARI_KEY_QUESTION         0x66	/* Shift+/ */
#define ATARI_KEY_SETTAB           0x6c	/* Shift+Tab */
#define ATARI_KEY_CLRTAB           0xac	/* Ctrl+Tab */
#define ATARI_KEY_F1               0x03
#define ATARI_KEY_F2               0x04
#define ATARI_KEY_F3               0x13
#define ATARI_KEY_F4               0x14
#define ATARI_KEY_0                0x32
#define ATARI_KEY_1                0x1f
#define ATARI_KEY_2                0x1e
#define ATARI_KEY_3                0x1a
#define ATARI_KEY_4                0x18
#define ATARI_KEY_5                0x1d
#define ATARI_KEY_6                0x1b
#define ATARI_KEY_7                0x33
#define ATARI_KEY_8                0x35
#define ATARI_KEY_9                0x30

/*
 * The keyboard state the callback has to fill in.
 */
typedef struct {
	int key_code;		/* an ATARI_KEY_* value, or a KBCODE */
	int shift;		/* Shift (and Control) held */
	int control;
	int start;		/* console keys, non-zero = pressed */
	int select;
	int option;
} atari_keyboard_state_t;

/* The callback fills STATE with the keys currently held down. */
typedef void (*atari_keyboard_fn)(void *context, atari_keyboard_state_t *state);

/*
 * Installs the keyboard source.  It is called once per frame; pass NULL to
 * release the keyboard (all keys up).
 */
void ATARI_SetKeyboardSource(atari_keyboard_fn callback, void *context);

/*
 * Releases all keys and detaches the keyboard source.
 *
 * Used while emulation is paused: the core must not keep a key held when it
 * resumes, and no new key state should be read until the source is installed
 * again.
 */
void ATARI_ReleaseKeyboard(void);

/* Resets the host-side frame deadline after a pause. */
void ATARI_ResetFramePacing(void);

/* Converts an upper-case letter 'A'..'Z' to its Atari KBCODE. */
unsigned ATARI_KeyCodeForLetter(char letter);

/* Applies the currently-held Shift/Control combination to a base key code. */
int ATARI_ApplyModifiers(int base_key_code, int shift, int control);

/* ---------------------------------------------------------------------------
 * Machine control
 * ------------------------------------------------------------------------- */

/*
 * Reboots the emulated machine.
 *
 * ATARI_ColdReset() is a cold start: the CPU's RESET line.  It resets PIA, ANTIC
 * and the CPU, but POKEY and GTIA have no reset pin on the real machine and keep
 * their registers.  ATARI_WarmReset() is the Reset key.
 */
void ATARI_ColdReset(void);
void ATARI_WarmReset(void);

/*
 * Consumes a pending Shift+F10 power-cycle request from the keyboard layer.
 *
 * Shift+F10 is a host shortcut, not an Atari key: it is latched while the
 * keyboard is read and consumed by the kernel before the next frame, because
 * the machine cannot be rebuilt from inside the core's frame.
 *
 * \return Non-zero if a request was pending.
 */
int ATARI_TakePowerCycleRequest(void);

/*
 * Power cycles the emulated machine: RAM zeroed, every chip at its power-up
 * state, the ROM images loaded again, and then a cold start.
 *
 * This is not what ATARI_ColdReset() does, and the difference is visible: GTIA
 * has no reset pin, so its console-key mask survives a cold start, and software
 * that masked a key out leaves the machine believing that key is held.  The OS
 * then boots as though Option were down -- no BASIC, and BOOT ERROR when there
 * is nothing to boot from.
 *
 * CFG is the configuration to build the machine with, as ATARI_Init() takes it;
 * NULL means the configuration already in use.  The caller must mount its media
 * again afterwards: the drives, the cartridge and the cassette are all empty on
 * the new machine.
 *
 * Returns 1 on success, 0 on failure, with ATARI_LastError() saying why.
 */
int ATARI_PowerCycle(const atari_config_t *cfg);

/* Changes that take effect immediately. */
void ATARI_SetVideoStandard(atari_video_standard_t video);
void ATARI_SetArtifact(atari_artifact_t artifact);
void ATARI_SetVolume(int volume_0_100);
void ATARI_SetStereo(int enabled);

/*
 * Turns the emulated sound on or off at the POKEY level.
 *
 * This is not amplifier muting: with sound off the core skips producing audio
 * entirely, so the emulation also gets back the time it would have spent on it.
 * It is separate from the volume, which scales what is produced.
 */
void ATARI_SetSoundEnabled(int enabled);

/*
 * What happens when the emulated CPU executes BRK.
 *
 * BRK is a normal 6502 instruction: it pushes the return address, sets the I
 * flag and jumps through the IRQ vector at $FFFE.  A program that installs its
 * own vector there uses BRK deliberately -- MAC/65's DDT is the classic example,
 * where BRK is how the debugger gets control.
 *
 * The library the core can be built as treats BRK as the end of the program
 * instead, which is useful for automated runs but breaks those programs.  This
 * project follows the machine by default and lets the settings file ask for the
 * diagnostic behaviour.  See CONTINUE_ON_BRK in docs/using.md.
 */
void ATARI_SetContinueOnBrk(int bContinue);

/* ---------------------------------------------------------------------------
 * Controllers
 *
 * The emulation core has four controller inputs, which is what an Atari 800
 * had: each of its two ports carried a second controller's lines alongside the
 * first, for four-player games.  Index 0 is the first port's main controller,
 * 1 is that port's second, 2 and 3 are the second port's pair.
 *
 * A source is polled once per frame.  Registering NULL clears the slot, which
 * is how a source that failed to start is reported.  The count is
 * ATARI_JOYSTICK_COUNT, from joystick_types.h.
 * ------------------------------------------------------------------------- */

/*
 * Provides the controller that answers for INDEX, or clears the slot if
 * pJoystick is NULL.
 *
 * The handle is an atari_joystick_t, not a C++ object: this header is included
 * from C, and the drivers are C++.  A C++ driver hands over CAtariJoystick::
 * Handle().  The object must outlive every call, because the platform layer
 * holds the pointer and calls through it once per frame.
 */
void ATARI_SetJoystick(int index, atari_joystick_t *pJoystick);

/* \return The controller registered for INDEX, or NULL if there is none. */
atari_joystick_t *ATARI_GetJoystick(int index);

/*
 * While ACTIVE is non-zero the platform layer answers every controller port as
 * centred with its trigger open.  The OSD sets this while it owns the screen so
 * a gamepad used to navigate the menu does not also move the emulated machine.
 */
void ATARI_SetJoystickMenuActive(int active);

/* ---------------------------------------------------------------------------
 * Machine state snapshot, for diagnostics
 *
 * A machine that never produces a picture is either not running its OS at all
 * or running something broken, and the two look identical from outside -- a
 * black screen either way.  These are the values that tell them apart.
 *
 * It is a plain struct of integers so that this C header stays usable from both
 * languages, and it is filled once per machine start rather than continuously.
 * ------------------------------------------------------------------------- */

typedef struct {
	int	os_version;	/* SYSROM index of the chosen OS; -1 means none */
	int	machine_type;	/* Atari800_MACHINE_* */
	int	ram_kb;
	unsigned antic_dlist;	/* display list address; 0 means never programmed */
	unsigned antic_dmactl;	/* bit 0x20 enables display list DMA */
	unsigned antic_scan;	/* scan line ANTIC has reached, from ANTIC_xpos */
	unsigned antic_mode;	/* ANTIC_xpos within the line, in cycles */
	unsigned cpu_pc;	/* where the emulated 6502 is */
	unsigned cpu_a;		/* accumulator, for a quick sanity check */
	unsigned portb;		/* the OS/bank select register */
	unsigned frames;	/* frames emulated since power-on */
	unsigned rom_files;	/* ROM images this project loaded at start-up */
	unsigned char has_basic;/* false when the BASIC ROM is absent */
	unsigned char pending;	/* taken but not yet collected */
	unsigned char taken;	/* a snapshot exists */
} atari_state_snapshot_t;

/*
 * Collects the snapshot, if one is waiting, and clears the waiting flag.
 *
 * \return 1 if SNAPSHOT was filled, 0 if there was nothing to collect.
 */
int ATARI_TakeStateSnapshot(atari_state_snapshot_t *snapshot);

/* ---------------------------------------------------------------------------
 * Monitor access to the emulated machine
 *
 * These calls are for the 6502 Monitor and assembler.  Reads use the core's
 * side-effect-free CPU-visible mapping.  Writes use the ordinary CPU write
 * mapping, so RAM changes, read-only ROM/registers ignore the write, and
 * hardware registers receive the write with all of its usual consequences.
 * ------------------------------------------------------------------------- */

typedef struct {
	unsigned	pc;
	unsigned char	a;
	unsigned char	x;
	unsigned char	y;
	unsigned char	s;
	unsigned char	p;
	unsigned char	irq;
} atari_cpu_state_t;

/* Current 6502 state at the pause/stop boundary. */
void ATARI_MonitorGetCPU(atari_cpu_state_t *state);

/*
 * Replaces the whole CPU register set.  The caller must be stopped at a frame
 * or instruction boundary.  PC is masked to sixteen bits and the status byte
 * is synchronised with the core's internal flags.
 */
void ATARI_MonitorSetCPU(const atari_cpu_state_t *state);

/* A side-effect-free read through the current Atari memory map. */
unsigned char ATARI_MonitorPeek(unsigned address);

/* A CPU-equivalent write through the current Atari write map. */
void ATARI_MonitorPoke(unsigned address, unsigned char value);

/*
 * Execution control for the 6502 Monitor.  The breakpoint table is checked
 * only by the debugger execution path; arming and disarming are done while the
 * machine is stopped.  ArmGo disables the debug path again when no breakpoint
 * is enabled, so an ordinary run pays nothing for the Monitor.
 */
typedef enum {
	ATARI_DEBUG_STOP_NONE = 0,
	ATARI_DEBUG_STOP_BREAKPOINT = 1,
	ATARI_DEBUG_STOP_STEP = 2,
	ATARI_DEBUG_STOP_BRK = 3,
	ATARI_DEBUG_STOP_FAULT = 4
} atari_debug_stop_t;

typedef void (*atari_debug_trap_fn)(void *context, int reason, unsigned address);

void ATARI_MonitorSetTrapCallback(atari_debug_trap_fn callback, void *context);
void ATARI_MonitorSetBreakpoints(const unsigned short *addresses,
				 const unsigned char *enabled, unsigned count);
void ATARI_MonitorArmGo(unsigned pc);
void ATARI_MonitorArmStep(unsigned pc, unsigned count);
void ATARI_MonitorDisarm(void);

/*
 * When enabled, an illegal opcode or a BRK diagnostic stop raises the
 * debugger trap (ATARI_DEBUG_STOP_FAULT or ATARI_DEBUG_STOP_BRK) and opens
 * the Monitor at that instruction instead of longjmping out of the frame.
 * This is the CRASH_ACTION=MONITOR mode.  The flag is read only at those two
 * rare fault sites, so normal emulation has no per-instruction check.
 */
void ATARI_MonitorSetFaultTrap(int bEnable);

/*
 * Holds off only the fault callback while still letting the CPU loops stop at
 * the faulting instruction.  Q from a fault Monitor sets this so the ordinary
 * OSD can open without the same defect immediately re-entering the Monitor;
 * the machine stays stopped at the fault until reset or the OSD is left.  It
 * does not affect ordinary breakpoint or step traps.
 */
void ATARI_MonitorHoldFaultTrap(int bHold);

/*
 * Whether the last frame error was a CPU crash.
 *
 * A crash leaves the emulated machine somewhere it cannot continue from, so it
 * is worth restarting.  The other frame errors -- a missing display list, an
 * invalid one -- describe a machine that is running but not drawing, and
 * restarting it on every frame only produces a flicker that hides the cause.
 * The caller uses this to tell the two apart.
 */
int ATARI_LastErrorIsCpuCrash(void);

/* ---------------------------------------------------------------------------
 * Runtime log
 * ------------------------------------------------------------------------- */

/*
 * Receives one line of text for the runtime log.
 *
 * This header is C and the runtime log is a C++ class, so the sink is installed
 * as a plain function pointer rather than being called directly.  That is what
 * lets the platform layer -- and through it the emulation core's disk handling
 * -- record what it is doing into RUNTIMELOG.TXT.
 *
 * Every line is written and flushed by the sink, so the last line in the file
 * is the last thing that happened before a hang.  For a fault that nothing else
 * can report, surviving is the whole value of the log.
 */
typedef void (*atari_runtime_log_fn)(const char *message);

void ATARI_SetRuntimeLog(atari_runtime_log_fn fn);

/*
 * Writes a line to the runtime log, if a sink was installed.
 *
 * Safe to call at any time, including before one is installed, in which case it
 * does nothing.
 */
void ATARI_RuntimeLog(const char *format, ...);
/*
 * Changes to the fitted RAM or the machine personality that require the
 * emulated machine to be rebuilt.  The machine is reset to power-on as a
 * side effect.  Returns 1 on success.
 */
int ATARI_SetRamSize(atari_ram_kb_t ram_kb);
int ATARI_SetMachine(atari_machine_t machine);

atari_ram_kb_t ATARI_GetRamSize(void);
atari_machine_t ATARI_GetMachine(void);
atari_video_standard_t ATARI_GetVideoStandard(void);

/* ---------------------------------------------------------------------------
 * Media
 * ------------------------------------------------------------------------- */

/*
 * Mounts a disk image into drive DRIVE (1..8).
 *
 * The image may be an ATR, XFD or ATX/VAPI file.  When READ_ONLY is zero the
 * image is opened for writing and any sector the emulated machine writes is
 * written back to it.  ATX/VAPI images are always read-only in this build.
 * Pass a NULL or empty PATH to eject whatever is in the drive.
 *
 * Returns 1 on success.
 */
/*
 * Snapshots carry the host's state as well as the machine's.
 *
 * The core serialises the emulated machine, including the SIO layer, so a
 * restored snapshot really does have the right disks in the drives.  What it
 * cannot carry is the host's record of that -- the paths the menu shows, their
 * write protection, and the machine settings the snapshot was taken with.  That
 * block is written by us, ahead of the core's state, and applied before the core
 * state is restored.
 *
 * Files written before this existed have no block and are refused: the version
 * in the magic makes that a clear message rather than a corrupt load.
 */
#define ATARI_SNAPSHOT_MAGIC		0x314D5342u	/* "BSM1" */
#define ATARI_SNAPSHOT_VERSION		1
#define ATARI_SNAPSHOT_DRIVES		4
#define ATARI_SNAPSHOT_PATH_MAX		256

typedef struct atari_snapshot_host {
	uint32_t magic;
	uint32_t version;

	/* The machine the snapshot was taken on. */
	int32_t machine;
	int32_t ram_kb;
	int32_t video;
	int32_t artifact;

	/* Sound, as the settings had it. */
	int32_t sound_enabled;
	int32_t sound_volume;
	int32_t sound_stereo;

	/* What was mounted, and how. */
	int32_t disk_read_only[ATARI_SNAPSHOT_DRIVES];
	char disk[ATARI_SNAPSHOT_DRIVES][ATARI_SNAPSHOT_PATH_MAX];
	int32_t cassette_read_only;
	char cartridge[ATARI_SNAPSHOT_PATH_MAX];
	char cassette[ATARI_SNAPSHOT_PATH_MAX];
	char user_dir[ATARI_SNAPSHOT_PATH_MAX];
} atari_snapshot_host_t;

/* Writes the block above, then the core's state. */
int ATARI_SaveSnapshot(const char *path, const atari_snapshot_host_t *host);

/*
 * Reads and validates the block.  Returns 0 if the file is not one of ours, or
 * was written by a different version.
 */
int ATARI_ReadSnapshotHost(const char *path, atari_snapshot_host_t *host);

/* Restores the machine, skipping the block that has already been read. */
int ATARI_LoadSnapshotCore(const char *path);

int ATARI_MountDisk(int drive, const char *path, int read_only);

/*
 * Returns 1 if DRIVE is currently mounted read-only, 0 otherwise.
 *
 * This is the state the core actually has open, not the setting requested at
 * mount time.  It catches ATX/VAPI images and images whose file attributes are
 * write-protected.
 */
int ATARI_DiskIsReadOnly(int drive);

/* Ejects the image in DRIVE.  Returns 1 on success. */
int ATARI_UnmountDisk(int drive);

/*
 * Performs a cold start that a cartridge insertion asked for, if one is pending.
 *
 * Inserting a cartridge cannot reset the machine on the spot: the call arrives
 * from inside the menu, and running the emulated machine there -- with another
 * image already open on the same storage -- is what hung the machine.  The
 * request is held until the menu closes, and the kernel calls this at that
 * transition.  Does nothing when nothing is pending.
 */
void ATARI_ApplyPendingColdStart(void);

/*
 * Drops a pending cold start without performing it.
 *
 * Needed once, at the end of bring-up.  Mounting the saved cartridge asks for a
 * deferred reset, which is the right behaviour from the menu but not while the
 * machine is being initialised: it has just been cold-started, and the cartridge
 * is mapped as it is read.  Without this the request stays pending and fires the
 * first time the menu closes, restarting the machine for no reason.
 */
void ATARI_ClearPendingColdStart(void);

/*
 * Writes the emulated machine's state to the runtime log.
 *
 * Called from the exception handler, where the host has already failed.  The
 * question worth answering in that moment is what the *emulated* 6502 was
 * doing: its program counter names the ROM routine, and the ANTIC and SIO state
 * say whether it was in the serial handler or drawing.  All of it is read from
 * plain globals, so this is safe in a faulted context.
 */
void ATARI_LogCrashState(void);

/*
 * Crash marker.
 *
 * ATARI_MarkCrashed() records that the emulator died, in a small file beside
 * the settings.  ATARI_CrashMarkerConsume() returns 1 once if such a record
 * exists and clears it, so the next boot can start from a clean machine.
 *
 * This exists because doing a full settings rewrite inside the exception
 * handler would mean trusting the disk layer while the CPU is in an unknown
 * state.  Writing one byte is the smallest risk; the decisions are taken on the
 * next boot, where the machine is healthy again.
 */
void ATARI_MarkCrashed(void);
int ATARI_CrashMarkerConsume(void);

/* Mounts a cartridge image (CAR format) or removes the current one. */
int ATARI_MountCartridge(const char *path);

/* Mounts a cassette image (CAS format) or removes the current one. */
int ATARI_MountCassette(const char *path, int read_only);

/*
 * Classifies a cassette image without mounting it, and remembers the answer.
 *
 * The kernel calls this before the machine is built, with the tape named in the
 * settings, so that the first boot already has the SIO mode that tape needs.
 * ATARI_MountCassette() calls it as well, for a tape inserted at run time.
 *
 * Returns 0 for an unknown or unreadable image, 1 for a standard tape (fast
 * load, patched SIO) and 2 for a turbo tape (real timing, patched SIO off).
 */
int ATARI_ClassifyCassette(const char *path);

/*
 * Does the mounted tape need a different SIO mode than the running machine has?
 *
 * True only while a tape is mounted: with nothing in the drive there is nothing
 * to ask for.  When it is true the machine has to be rebuilt -- a power cycle --
 * because the OS ROM is patched when the machine is built and the patches cannot
 * be taken out of a running one.
 */
int ATARI_CassetteNeedsRebuild(void);

/*
 * The one-line notice to show for a pending mismatch, or 0 when there is none.
 * Plain ASCII: it is drawn in the Atari character set.
 */
const char *ATARI_CassetteModeMessage(void);

/*
 * Sets the write protection of the inserted cassette, without re-inserting it.
 *
 * Re-mounting a tape to change this would rewind it, so the tape position is
 * kept and only the protection state changes.  Returns 1 on success; 0 if no
 * cassette is inserted or it cannot be toggled.
 */
int ATARI_SetCassetteWriteProtect(int read_only);

/* Current cassette position and length, in 1-based blocks. */
unsigned ATARI_GetCassettePosition(void);
unsigned ATARI_GetCassetteSize(void);

/*
 * Moves the inserted cassette to a 1-based block position.  Clamps to the
 * tape's length; returns 0 when no cassette is inserted.
 */
int ATARI_RewindCassette(unsigned position);

/* Inserts a bootable executable (XEX) and reboots into it. */
int ATARI_BootFile(const char *path);

/*
 * Loads an Atari executable (.XEX) into the emulated machine.  The core's
 * BINLOAD performs the cold start; this must be called outside the OSD key
 * handler.
 */
int ATARI_LoadExecutable(const char *path);

/* ---------------------------------------------------------------------------
 * Snapshots
 * ------------------------------------------------------------------------- */

/*
 * Saves or restores a complete machine snapshot.
 *
 * A snapshot covers the emulated RAM, the chip state and the CPU registers --
 * everything needed to resume exactly where the machine was.  Mounted media is
 * not part of the snapshot and is re-mounted from the settings instead.
 *
 * Returns 1 on success.
 */

/* ---------------------------------------------------------------------------
 * Diagnostics
 * ------------------------------------------------------------------------- */

/* A human readable description of the last failure, or "" if none. */
const char *ATARI_LastError(void);

/* The core's banner (the project's custom title, not the upstream version). */
const char *ATARI_CoreVersion(void);

#ifdef __cplusplus
}
#endif

#endif /* ATARI_PI_ATARI_PORT_H */
