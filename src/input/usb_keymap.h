/*
 * usb_keymap.h -- the USB keyboard remapping: usbkeys.cfg.
 *
 * The emulator's USB keyboard (Mode 1) is mapped by default from HID usage
 * codes onto the Atari keyboard.  This module lets a file on the SD card change
 * that mapping.
 *
 * The unit of a mapping is a **stroke**: one USB key plus the Shift and/or
 * Control state it is pressed with.  A stroke produces one **function** of the
 * Atari keyboard, which is a KBCODE with its own Shift/Control state -- the
 * `*` key produces `*`, `^` shifted and cursor right with Control, and each of
 * the three is a function that can be moved on its own.  docs/usbkeys.md is the
 * full description, and it is the contract this implementation follows.
 *
 * The map is written once, at start-up, and read from the USB interrupt
 * afterwards, so nothing here allocates or locks: the table is fixed size and
 * read-only once Load() returns.
 */

#ifndef ATARI_PI_USB_KEYMAP_H
#define ATARI_PI_USB_KEYMAP_H

#include <circle/types.h>

/* Most of the file that is read.  A mapping line is short; this is generous. */
#define USB_KEYMAP_MAX_FILE	4096

/* How many bindings and removed strokes the table holds. */
#define USB_KEYMAP_MAX_BINDINGS	64
#define USB_KEYMAP_MAX_REMOVED	64

/* The modifier bits of a stroke. */
#define USB_KEYMAP_SHIFT	0x01
#define USB_KEYMAP_CTRL		0x02
#define USB_KEYMAP_WIN		0x04

/*
 * Pseudo usage codes for the keys that arrive in the HID modifier byte rather
 * than in the six-key array.  They are above every real key-array usage, so
 * they can never collide, and the modifier strokes are resolved through the
 * same table as ordinary keys -- that is what lets U(Shift) = A(A) and
 * A(Shift) work.  WIN means either Windows key; LWIN and RWIN select one.
 */
#define USB_KEYMAP_KEY_CTRL	0xE0
#define USB_KEYMAP_KEY_SHIFT	0xE1
#define USB_KEYMAP_KEY_ALT	0xE2
#define USB_KEYMAP_KEY_LWIN	0xE3
#define USB_KEYMAP_KEY_RWIN	0xE4
#define USB_KEYMAP_KEY_WIN	0xE5

/* What a stroke produces. */
enum TUsbKeyAction
{
	UsbKeyActionNone = 0,		/* the stroke produces nothing */
	UsbKeyActionKey,		/* an Atari key code, in Code */
	UsbKeyActionStart,
	UsbKeyActionSelect,
	UsbKeyActionOption,
	UsbKeyActionShiftLine,
	UsbKeyActionCtrlLine,
	/*
	 * A joystick direction or its fire button.  Code carries
	 * (port << USB_KEYMAP_JOY_PORT_SHIFT) | USB_KEYMAP_JOY_*.
	 *
	 * The Atari keyboard driver deliberately does nothing with these: a stroke
	 * bound to one types nothing there, and they are read by the keyboard
	 * joystick driver instead, which listens to the same key reports for its
	 * own purposes.
	 */
	UsbKeyActionJoystick,
	/*
	 * Toggle between using the keyboard normally and using the Joy1/Joy2
	 * bindings.  This is a meta action: it produces no Atari key and is
	 * handled by the keyboard driver.
	 */
	UsbKeyActionJoyOnOff,
	/* Emulator actions, not Atari key codes.  See CAtariKeyboard. */
	UsbKeyActionQuickSave,
	UsbKeyActionQuickLoad,
	UsbKeyActionVolumeUp,
	UsbKeyActionVolumeDown,
	UsbKeyActionMonitor,
	UsbKeyActionFileManager,
	UsbKeyActionViewLog
};

/* One bit per direction, plus fire, and a byte for which port it belongs to. */
#define USB_KEYMAP_JOY_UP	ATARI_JOY_UP
#define USB_KEYMAP_JOY_DOWN	ATARI_JOY_DOWN
#define USB_KEYMAP_JOY_LEFT	ATARI_JOY_LEFT
#define USB_KEYMAP_JOY_RIGHT	ATARI_JOY_RIGHT
#define USB_KEYMAP_JOY_FIRE	0x10
#define USB_KEYMAP_JOY_MASK	0x1f
#define USB_KEYMAP_JOY_PORT_SHIFT 8

struct TUsbKeyResult
{
	u8	Action;			/* TUsbKeyAction */
	int	Code;			/* UsbKeyActionKey: KBCODE, modifiers included */
	/*
	 * TRUE when the binding names its stroke exactly, so the modifiers that
	 * selected it must not be added to Code again.  FALSE for a plain-key
	 * binding, where the held modifiers are still to be folded in.
	 */
	boolean	bExact;
};

class CUSBKeyMap
{
public:
	CUSBKeyMap (void);

	/*
	 * The map in force.
	 *
	 * It is loaded once at start-up and read afterwards by two drivers -- the
	 * keyboard and the keyboard joystick -- which is why it is reachable here
	 * rather than living inside the keyboard.  Reading it is safe from any
	 * context once Load() has returned: nothing writes it again.
	 */
	static CUSBKeyMap &Get (void);

	/* Forgets everything, so that the built-in mapping applies again. */
	void Reset (void);

	/*
	 * Parses TEXT and installs it.  PATH names the file in the log only.
	 * \return Number of mappings applied; problems are logged line by line.
	 */
	unsigned Load (const char *pPath, const char *pText);

	/*
	 * Reports whether TEXT is a configuration the runtime parser would
	 * accept in full.  Unlike Load(), this neither touches the active map nor
	 * builds lookup tables.  pError receives the first invalid line and a
	 * short reason; duplicate left-hand strokes are errors here because the
	 * editor must not silently save an ambiguous file.
	 *
	 * \return TRUE when every line is valid.
	 */
	struct TValidationError
	{
		unsigned	nLine;
		char		Message[96];
	};
	boolean Validate (const char *pText, TValidationError *pError) const;

	/* \return TRUE if the map can decide anything at all. */
	boolean IsActive (void) const	{ return m_Full.nBindings > 0 || m_Full.nRemoved > 0; }

	/*
	 * Resolves one stroke.
	 *
	 * \param nUsage HID usage code, or one of the USB_KEYMAP_KEY_* pseudo
	 *		 codes for Shift, Control, Alt and the Windows keys.
	 * \param nMods  USB_KEYMAP_SHIFT / USB_KEYMAP_CTRL bits held.
	 * \param pResult Filled in when the answer is TRUE.
	 * \return TRUE if the map decided this stroke -- including "produces
	 *	   nothing"; FALSE when the built-in mapping applies.
	 */
	boolean Resolve (unsigned nUsage, unsigned nMods, TUsbKeyResult *pResult) const;

	/*
	 * Resolves a stroke against the keyboard-only view: Joy1/Joy2 and
	 * Joy_OnOff bindings are excluded, so the built-in/default key mapping
	 * applies.  Used when keyboard joystick mode is off, or when the selected
	 * joystick interface is not the keyboard.
	 */
	boolean ResolveKeyboard (unsigned nUsage, unsigned nMods,
				 TUsbKeyResult *pResult) const;

	/*
	 * The current Warm reset / Power cycle shortcut labels, without angle
	 * brackets, for the OSD hints.  The last A(Reset) binding wins; when none
	 * exists the default F10 is used only if it still resolves to Reset.
	 *
	 * \return FALSE when no usable shortcut exists, including when the last
	 *	   Reset binding is Shift-only (that is a power cycle, not a warm
	 *	   reset).
	 */
	boolean GetResetShortcut (char *pName, unsigned nSize) const;
	boolean GetPowerCycleShortcut (char *pName, unsigned nSize) const;

	/*
	 * How many strokes are bound to a direction or the fire button of PORT.
	 *
	 * Lets the keyboard joystick say in the log whether it has anything to
	 * work with, instead of looking alive and doing nothing.
	 */
	unsigned CountJoystickMappings (int nPort) const;

private:
	struct TBinding
	{
		u8		Usage;
		u8		Mods;
		u8		Action;
		int		Code;
		unsigned	nLine;		/* for the duplicate message */
	};

	struct TStroke
	{
		u8	Usage;
		u8	Mods;
	};

	struct TLookup
	{
		int	Code;
		u8	Action;
		u8	bFound;
		u8	bExact;
	};

	struct TMapBase
	{
		TBinding	Binding[USB_KEYMAP_MAX_BINDINGS];
		unsigned	nBindings;
		TStroke		Removed[USB_KEYMAP_MAX_REMOVED];
		unsigned	nRemoved;
	};

	struct TMapView : TMapBase
	{
		/* Indexed by HID usage and the four Shift/Control combinations. */
		TLookup		Lookup[256][4];
	};

	/* Helpers shared by the live views and validation's small draft map. */
	static unsigned FindViewBinding (const TMapBase &rMap, unsigned nUsage,
					 unsigned nMods);
	static boolean AddViewBinding (TMapBase &rView, unsigned nUsage,
				       unsigned nMods, u8 Action, int Code,
				       unsigned nLine);
	static boolean ResolveTable (const TMapView &rView,
				     unsigned nUsage, unsigned nMods,
				     TUsbKeyResult *pResult);
	static void RemoveViewStroke (TMapBase &rView, unsigned nUsage,
				      unsigned nMods);
	static void BuildLookup (TMapView &rView);

	/*
	 * Parses one line into MAP.  In runtime mode (P_ERROR == 0) errors are
	 * logged and duplicate strokes use the last-wins rule.  In validation
	 * mode no log is emitted, duplicates are errors, and capacity failures
	 * are reported before the draft is changed.
	 */
	static boolean ParseLine (TMapBase &rMap, char *pLine, unsigned nLine,
				  TValidationError *pError);

	TMapView	m_Full;

	/*
	 * The keyboard-only view: Joy1/Joy2 and Joy_OnOff lines are left out.
	 */
	TMapView	m_Keyboard;
};

#endif
