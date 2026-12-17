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

/*
 * Pseudo usage codes for the keys that arrive in the HID modifier byte rather
 * than in the six-key array.  They are above every real HID usage, so they can
 * never collide, and the modifier strokes are resolved through the same table
 * as ordinary keys -- that is what lets U(Shift) = A(A) and A(Shift) work.
 */
#define USB_KEYMAP_KEY_CTRL	0xE0
#define USB_KEYMAP_KEY_SHIFT	0xE1
#define USB_KEYMAP_KEY_ALT	0xE2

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
	UsbKeyActionQuickLoad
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

	/* \return TRUE if the map can decide anything at all. */
	boolean IsActive (void) const	{ return m_nBindings > 0 || m_nRemoved > 0; }

	/*
	 * Resolves one stroke.
	 *
	 * \param nUsage HID usage code, or one of the USB_KEYMAP_KEY_* pseudo
	 *		 codes for Shift, Control and Alt.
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

	/* Adds a binding, replacing one for the same stroke. */
	void AddBinding (unsigned nUsage, unsigned nMods, u8 Action, int Code,
			 unsigned nLine);
	/* The line an existing binding for this stroke came from, or 0. */
	unsigned FindBinding (unsigned nUsage, unsigned nMods) const;

	/* Shared resolver for the full and keyboard-only views. */
	static boolean ResolveTable (const TBinding *pBinding, unsigned nBindings,
				     const TStroke *pRemoved, unsigned nRemoved,
				     unsigned nUsage, unsigned nMods,
				     TUsbKeyResult *pResult);

	/* Marks one of the built-in bindings as removed by rule 4. */
	void RemoveStroke (unsigned nUsage, unsigned nMods);

	/* Maintain the keyboard-only view, which excludes joystick actions. */
	void AddKeyboardBinding (unsigned nUsage, unsigned nMods, u8 Action,
				 int Code, unsigned nLine);
	void RemoveKeyboardStroke (unsigned nUsage, unsigned nMods);

	/* Parses one line.  \return TRUE when a binding was applied. */
	boolean ParseLine (char *pLine, unsigned nLine);

	TBinding	m_Binding[USB_KEYMAP_MAX_BINDINGS];
	unsigned	m_nBindings;

	TStroke		m_Removed[USB_KEYMAP_MAX_REMOVED];
	unsigned	m_nRemoved;

	/*
	 * The keyboard-only view.  Joy1/Joy2 and Joy_OnOff lines are left out
	 * here; the full view above still contains them.
	 */
	TBinding	m_KeyboardBinding[USB_KEYMAP_MAX_BINDINGS];
	unsigned	m_nKeyboardBindings;

	TStroke		m_KeyboardRemoved[USB_KEYMAP_MAX_REMOVED];
	unsigned	m_nKeyboardRemoved;
};

#endif
