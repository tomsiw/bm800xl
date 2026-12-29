/*
 * keyboard.h -- the interface every keyboard source implements.
 *
 * The emulator supports two ways of attaching an Atari XL/XE keyboard:
 *
 *   Mode 1  a USB keyboard plugged into any Raspberry Pi USB port, with the
 *           Atari's console keys and cursor keys mapped onto it;
 *   Mode 2  a real Atari keyboard through the Pico USB adapter.  The adapter
 *           scans the matrix and presents a standard USB HID keyboard, so it
 *           uses the same USB keyboard backend.
 *
 * Both produce the same two things:
 *
 *   * the state of the Atari keyboard for the current frame, which goes
 *     straight to the emulation core, and
 *   * the key transitions the OSD menu consumes, which must not reach the
 *     emulated machine.
 *
 * Keeping both in one interface means the rest of the emulator never has to
 * know which keyboard is in use.
 *
 * Neither driver does any translation beyond identifying which Atari key is
 * down: deciding what Shift and Control do to a key is the emulation core's
 * job.
 */

#ifndef ATARI_PI_KEYBOARD_H
#define ATARI_PI_KEYBOARD_H

#include <circle/types.h>

#include "atari_port.h"

/*
 * One OSD-menu key transition, as reported by a keyboard source.
 *
 * The keyboard layer says only what happened to which key.  How long a held
 * arrow should wait before repeating, and how often it repeats, is the menu's
 * policy, not the keyboard's.
 */
struct TMenuKeyEvent
{
	TMenuKeyEvent (void)
	:	nKey (ATARI_KEY_NONE),
		bPressed (FALSE),
		bShift (FALSE),
		bControl (FALSE),
		c (0)
	{
	}

	int	nKey;
	boolean	bPressed;
	boolean	bShift;
	boolean	bControl;
	char	c;		// printable character, or 0
};

/*
 * An emulator action requested by a key binding.
 *
 * Unlike an Atari key code, these do not reach the emulated machine.  The
 * kernel consumes them at a frame boundary.
 */
enum TAtariMetaAction
{
	AtariMetaNone = 0,
	AtariMetaQuickSave,
	AtariMetaQuickLoad,
	AtariMetaVolumeUp,
	AtariMetaVolumeDown,
	AtariMetaMonitor,
	AtariMetaFileManager,
	AtariMetaViewLog
};

/*
 * A keyboard source.
 *
 * Implementations are polled once per emulated frame.  They must be safe to
 * call from the main thread, must not block, and must not allocate.
 */
class CAtariKeyboard
{
public:
	virtual ~CAtariKeyboard (void) { }

	/*
	 * Brings the keyboard up.
	 *
	 * For a USB keyboard (including the Pico adapter) this creates the device
	 * and waits, briefly, for one to be attached.  Returning FALSE is not fatal:
	 * the emulator still runs, it simply cannot be typed into, and the user is
	 * told so.
	 */
	virtual boolean Initialize (void) = 0;

	/*
	 * Fills STATE with the keys currently held down.
	 *
	 * STATE is zeroed by the caller before the call, so an implementation only
	 * has to set what is pressed.  In particular `key_code` starts at
	 * ATARI_KEY_NONE, and the console key fields start at "not pressed".
	 */
	virtual void GetState (atari_keyboard_state_t *pState) = 0;

	/*
	 * Reports whether the user has asked for the OSD menu.
	 *
	 * Returns TRUE when the menu was requested and marks the request as
	 * consumed, so a single key press opens the menu exactly once.  This is
	 * edge triggered on purpose: the menu is toggled by a press, not by a key
	 * being held down.
	 *
	 * The keys that do this are F12 on a USB keyboard, and Shift+Help on an
	 * Atari keyboard.
	 */
	virtual boolean ConsumeMenuRequest (void) = 0;

	/*
	 * Takes the next menu-key transition, or returns FALSE when there is
	 * nothing pending.
	 *
	 * Both presses and releases are reported, so the menu can decide how long
	 * a held arrow repeats.  Only keys the menu uses are described here --
	 * the cursor keys, Return, Escape, Space and Delete -- and while the menu
	 * is open those keys must not also reach GetState(), so that they move the
	 * menu selection instead of the emulated cursor.
	 */
	virtual boolean ConsumeMenuKeyEvent (TMenuKeyEvent *pEvent) = 0;

	/*
	 * Takes the next emulator action requested by a key binding.
	 *
	 * Returns FALSE when nothing is pending.  Sources that have no meta
	 * bindings keep the default, which never reports one.
	 */
	virtual boolean ConsumeMetaAction (TAtariMetaAction *pAction)
	{
		(void) pAction;
		return FALSE;
	}

	/*
	 * Polls for a keyboard that has appeared since the last call.
	 *
	 * Called once per frame from the kernel.  A source whose keyboards cannot
	 * be attached later has nothing to do.  This is not where USB enumeration
	 * is driven -- the kernel owns that -- it only notices what enumeration
	 * has produced.
	 */
	virtual void Update (void) { }

	/* \return Is this keyboard attached and able to produce input? */
	virtual boolean IsPresent (void) = 0;

	/*
	 * TRUE when Shift and Control are held together on this keyboard.
	 *
	 * Used only during cold start, before the emulator begins running, to
	 * offer a settings reset.  The default is FALSE for sources that cannot
	 * report modifier state.
	 */
	virtual boolean IsShiftControlDown (void) { return FALSE; }

	/*
	 * Settings applied from the OSD menu.
	 */

	/*
	 * Hands the driver its remapping file.
	 *
	 * P_PATH is where the file came from, for the log; P_TEXT is its
	 * contents, or 0 when there is no file and the built-in mapping applies.
	 * Called once, before Initialize(), so that nothing has to be locked
	 * afterwards: the map is read-only while reports are arriving.
	 */
	virtual void SetKeyMap (const char *pPath, const char *pText)
	{
		(void) pPath;
		(void) pText;
	}

	/* Makes the numeric keypad's arrows act as cursor keys. */
	virtual void SetNumpadAsCursor (boolean bEnabled)	{ (void) bEnabled; }

	/*
	 * Enables or disables reporting keys to the menu.
	 *
	 * The kernel turns this on while the menu is open, so that the cursor
	 * keys drive the menu rather than the emulated machine.  Transitions are
	 * accumulated either way; this only decides whether
	 * ConsumeMenuKeyEvent() hands them out.
	 */
	virtual void SetMenuActive (boolean bActive)		{ (void) bActive; }

	/*
	 * Enables printable-key reporting for the file browser.  While active, the
	 * source reports printable characters through TMenuKeyEvent::c and keeps
	 * those keys from reaching the emulated machine.
	 */
	virtual void SetTextInputActive (boolean bActive)	{ (void) bActive; }
};

/*
 * Factory for the USB keyboard, including the Pico adapter.
 *
 * It returns NULL if the object itself could not be created; whether the
 * keyboard is actually usable is reported by Initialize().  It has C linkage
 * so that the symbol name does not depend on which translation unit defines
 * it.
 *
 * This header is C++ only, so no __cplusplus guard is needed here, unlike
 * src/port/audio_out.h which the emulation layer also includes from C.
 */
class CUSBHCIDevice;

extern "C" {
CAtariKeyboard *ATARI_CreateUSBKeyboard (CUSBHCIDevice *pUSBHCI);
}

#endif
