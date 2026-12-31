/*
 * usb_keyboard.cpp -- Mode 1 keyboard: a USB keyboard mapped onto the Atari.
 *
 * The heart of this file is AtariKeyForUsage(): a USB HID usage code goes in,
 * the Atari key in the same place on the keyboard comes out.  The Atari side of
 * that table is the set of ATARI_KEY_* key codes -- the KBCODE the emulated
 * keyboard matrix would produce -- plus the console keys, which on an XL/XE are
 * not part of the matrix at all and have their own fields in the state.
 *
 * Two things are deliberately *not* done here:
 *
 *   * Shift and Control are not folded into the key code.  They are reported as
 *     the shift/control fields, exactly as a real keyboard does: the matrix
 *     reports one key and a separate shift line, and the OS looks the shifted
 *     character up.  A USB Shift therefore shifts every key the way the Atari's
 *     own Shift does.  Because the Atari's shifted number row is not the PC's,
 *     some shifted symbols come out on a different key than on a PC.
 *
 *   * Nothing that runs in interrupt context allocates, logs or blocks.  The
 *     raw report handler only touches a bit map and a small ring buffer, and
 *     everything it shares with the main thread is under one spin lock.
 *
 * Every attached keyboard is tracked separately.  A report can only add to or
 * clear its own keyboard's keys, so an idle second keyboard cannot make a key
 * held on the first one stick or vanish; the machine follows whichever keyboard
 * last sent a report, which is what a user expects when they pick up another
 * keyboard.
 */

#include "usb_keyboard.h"

#include "keyboard_joystick.h"
#include "usb_key_reports.h"

#include <circle/logger.h>
#include <circle/timer.h>
#include <circle/devicenameservice.h>
#include <circle/device.h>

#include <string.h>

/* How long Initialize() waits between two looks for a keyboard. */
#define USB_KEYBOARD_POLL_MS	10

/* How many "ukbd<N>" names to try.  Circle numbers keyboards from 1. */
#define USB_KEYBOARD_MAX_INDEX	16

/* Key codes in HID report: six of them, with the modifiers in a separate byte. */
#define USB_KEYBOARD_REPORT_KEYS	6

/*
 * HID usage codes this file refers to by name.
 *
 * The console keys are on F6/F7/F8, which is where an Atari XL/XE has them:
 *
 *   F5  Help
 *   F6  Start
 *   F7  Select
 *   F8  Option
 *   F10 Reset          (handled in platform.c, not as a console key)
 *
 * These positions are not a matter of preference.  Option decides whether a cold
 * boot reaches BASIC or the built-in diagnostic, and Start reaches SELF TEST, so
 * the keys that change what the machine does at power-on must not be adjacent to
 * a key that does something else.
 */
#define USB_HID_START		0x3f	/* F6; Start console key */
#define USB_HID_SELECT		0x40	/* F7; Select console key */
#define USB_HID_OPTION		0x41	/* F8; Option console key */
#define USB_HID_F12		0x45	/* the OSD menu key */

/*
 * The keypad digits that double as cursor keys, plus the console keys: three
 * of the few usages that are checked by number rather than through the table.
 */
#define USB_HID_KP_2		0x5a
#define USB_HID_KP_4		0x5c
#define USB_HID_KP_6		0x5e
#define USB_HID_KP_8		0x60

/*
 * The cursor key a keypad key stands for when Numpad-as-cursor is enabled, or
 * ATARI_KEY_NONE for any other key.
 */
static int NumpadCursorForUsage (unsigned nUsage)
{
	switch (nUsage)
	{
	case USB_HID_KP_2: return ATARI_KEY_DOWN;
	case USB_HID_KP_4: return ATARI_KEY_LEFT;
	case USB_HID_KP_6: return ATARI_KEY_RIGHT;
	case USB_HID_KP_8: return ATARI_KEY_UP;

	default:
		return ATARI_KEY_NONE;
	}
}

/*
 * Printable character for a HID usage, or 0 when the key is not text.
 * This is the US layout, matching the names in usbkeys.cfg.
 */
static char TextCharForUsage (unsigned nUsage, boolean bShift,
			      boolean bCapsLock)
{
	if (nUsage >= 0x04 && nUsage <= 0x1d)		/* A..Z */
	{
		char c = (char) ('a' + (nUsage - 0x04));
		boolean bUpper = bShift != bCapsLock;
		return bUpper ? (char) (c - 'a' + 'A') : c;
	}

	if (nUsage >= 0x1e && nUsage <= 0x26)		/* 1..9 */
	{
		static const char Shifted[] = "!@#$%^&*(";
		return bShift ? Shifted[nUsage - 0x1e]
			      : (char) ('1' + (nUsage - 0x1e));
	}

	if (nUsage == 0x27)				/* 0 */
	{
		return bShift ? ')' : '0';
	}

	if (nUsage == 0x2a)				/* Backspace */
	{
		return (char) 8;
	}

	switch (nUsage)
	{
	case 0x2c: return ' ';				/* Space */
	case 0x2d: return bShift ? '_' : '-';
	case 0x2e: return bShift ? '+' : '=';
	case 0x2f: return bShift ? '{' : '[';
	case 0x30: return bShift ? '}' : ']';
	case 0x31: return bShift ? '|' : '\\';
	case 0x64: return bShift ? '|' : '\\';
	case 0x33: return bShift ? ':' : ';';
	case 0x34: return bShift ? '"' : '\'';
	case 0x35: return bShift ? '~' : '`';
	case 0x36: return bShift ? '<' : ',';
	case 0x37: return bShift ? '>' : '.';
	case 0x38: return bShift ? '?' : '/';
	case 0x54: return '/';				/* keypad */
	case 0x55: return '*';
	case 0x56: return '-';
	case 0x57: return '+';
	case 0x63: return '.';
	default:   return 0;
	}
}

/* ---------------------------------------------------------------------------
 * State shared with the interrupt handler
 *
 * All of it is static because Circle's raw key handler is a plain function
 * pointer: a keyboard registers a callback that carries nothing but a pointer
 * to itself, so the handler has to reach the shared state without an object to
 * hang it on.
 * ------------------------------------------------------------------------- */

CSpinLock CUSBAtariKeyboard::s_SpinLock;

volatile unsigned CUSBAtariKeyboard::s_nLastEvent = (unsigned) -1;

CUSBAtariKeyboard::TEventState CUSBAtariKeyboard::s_Event[USB_KEYBOARD_MAX_DEVICES];

CUSBAtariKeyboard::TKeyTransition
	CUSBAtariKeyboard::s_Transition[CUSBAtariKeyboard::TransitionCount];
unsigned CUSBAtariKeyboard::s_nTransitionCount = 0;
unsigned CUSBAtariKeyboard::s_nPressPending = 0;

CUSBAtariKeyboard::TReport CUSBAtariKeyboard::s_Report[USB_KEYBOARD_MAX_DEVICES];

unsigned CUSBAtariKeyboard::s_nMetaPending = 0;

TMenuKeyEvent CUSBAtariKeyboard::s_MenuQueue[USB_KEYBOARD_MAX_DEVICES][CUSBAtariKeyboard::MenuQueueSize];

unsigned CUSBAtariKeyboard::s_nMenuHead[USB_KEYBOARD_MAX_DEVICES];

unsigned CUSBAtariKeyboard::s_nMenuTail[USB_KEYBOARD_MAX_DEVICES];

boolean CUSBAtariKeyboard::s_bMenuRequest = FALSE;

/*
 * The two OSD settings, mirrored here because the interrupt handler has no
 * object to read them from.  They are written only by the main thread.
 */
boolean CUSBAtariKeyboard::s_bNumpadAsCursor = FALSE;

boolean CUSBAtariKeyboard::s_bMenuActive = FALSE;

boolean CUSBAtariKeyboard::s_bTextInputActive = FALSE;

/*
 * Caps Lock for OSD text entry.  The Atari has no Caps Lock modifier: its Caps
 * key is the Inverse key.  That meaning is preserved when the OSD is closed;
 * while a text field is active the PC convention is useful.
 */
static boolean s_bTextCapsLock = FALSE;

/*
 * TRUE after the menu has taken the current Reset shortcut for its Warm reset
 * or Power cycle row.  The key is still physically down when the menu closes,
 * so GetState() must not hand the same press to the normal global shortcut.
 * The release of that usage clears it.
 */
static boolean s_bMenuWarmKeyHandled = FALSE;
static unsigned s_nMenuWarmUsage = 0;

/*
 * The remapping table.  Written once by SetKeyMap() before any keyboard is
 * registered, read-only afterwards, so the interrupt handler needs no lock.
 */
/*
 * Shared with the keyboard joystick driver, so the instance lives in
 * CUSBKeyMap and this is only a reference to it.
 */
CUSBKeyMap &CUSBAtariKeyboard::s_KeyMap = CUSBKeyMap::Get ();

/* ---------------------------------------------------------------------------
 * Bit maps over HID usage codes
 *
 * The raw handler gets the six key codes of one report.  A bit map makes "is
 * this key down?" a single test, and comparing one report against the previous
 * one is how a press is told apart from a key that was already down -- which is
 * what makes the menu key edge triggered.
 * ------------------------------------------------------------------------- */

void CUSBAtariKeyboard::TBitmap::Clear (void)
{
	for (unsigned i = 0; i < BitmapWords; i++)
	{
		Words[i] = 0;
	}
}

void CUSBAtariKeyboard::TBitmap::Set (unsigned nUsage)
{
	Words[nUsage >> 6] |= (u64) 1 << (nUsage & 63);
}

boolean CUSBAtariKeyboard::TBitmap::IsSet (unsigned nUsage) const
{
	return (Words[nUsage >> 6] & ((u64) 1 << (nUsage & 63))) != 0 ? TRUE : FALSE;
}

/* ORs the non-empty slots of an 8-byte HID report into the bit map. */
void CUSBAtariKeyboard::TBitmap::AddReportKeys (const unsigned char RawKeys[6])
{
	for (unsigned i = 0; i < USB_KEYBOARD_REPORT_KEYS; i++)
	{
		/*
		 * Zero means "this slot is empty", so it must not set bit 0.
		 * The error and roll-over codes (0x01..0x03) do set bits, but
		 * they mean nothing to the Atari and the table drops them.
		 */
		if (RawKeys[i] != 0)
		{
			Set (RawKeys[i]);
		}
	}
}

int CUSBAtariKeyboard::FirstSetBit (const TBitmap &rBitmap)
{
	for (unsigned i = 0; i < BitmapWords; i++)
	{
		u64 ullWord = rBitmap.Words[i];
		if (ullWord == 0)
		{
			continue;
		}

		unsigned nBit = 0;
		while ((ullWord & 1) == 0)
		{
			ullWord >>= 1;
			nBit++;
		}

		return (int) (i * 64 + nBit);
	}

	return (int) ATARI_KEY_NONE;
}

boolean CUSBAtariKeyboard::RemoveOldestPress (void)
{
	for (unsigned i = 0; i < s_nTransitionCount; i++)
	{
		if (!s_Transition[i].bRelease)
		{
			for (unsigned j = i + 1; j < s_nTransitionCount; j++)
			{
				s_Transition[j - 1] = s_Transition[j];
			}
			s_nTransitionCount--;
			if (s_nPressPending > 0)
			{
				s_nPressPending--;
			}
			return TRUE;
		}
	}

	return FALSE;
}

void CUSBAtariKeyboard::QueueTransition (int nKeyCode, boolean bRelease,
					 boolean bShift, boolean bControl)
{
	if (!bRelease && s_nPressPending >= PendingPressLimit)
	{
		return;
	}

	if (s_nTransitionCount == TransitionCount)
	{
		if (!RemoveOldestPress ())
		{
			for (unsigned i = 1; i < s_nTransitionCount; i++)
			{
				s_Transition[i - 1] = s_Transition[i];
			}
			s_nTransitionCount--;
		}
	}

	TKeyTransition &rEvent = s_Transition[s_nTransitionCount++];
	rEvent.nKeyCode = nKeyCode;
	rEvent.bRelease = bRelease;
	rEvent.bShift = bShift;
	rEvent.bControl = bControl;
	rEvent.nFrames = 2;

	if (!bRelease)
	{
		s_nPressPending++;
	}
}

void CUSBAtariKeyboard::ClearTransitions (void)
{
	s_nTransitionCount = 0;
	s_nPressPending = 0;
}

/* ---------------------------------------------------------------------------
 * The key table
 * ------------------------------------------------------------------------- */

/*
 * Maps a HID usage code to the Atari key in the same keyboard position, or to
 * ATARI_KEY_NONE when the Atari has no key there.
 *
 * Where a USB key has an unshifted and a shifted legend, the *unshifted* key is
 * returned and the shift field does the rest.  Letters go through
 * ATARI_KeyCodeForLetter() so the 26-entry KBCODE table lives in one place, and
 * digits use ATARI_KEY_1 .. ATARI_KEY_0 so that the number row shifts the way
 * the Atari's does rather than the way a PC's does.
 *
 * A few keys are marked "keyed by character": they have no Atari matrix
 * position of their own, so they stand for the character printed on the key
 * cap.  On a machine whose keyboard layout cannot be changed that is the useful
 * behaviour.
 */
int CUSBAtariKeyboard::AtariKeyForUsage (unsigned nUsage)
{
	/* Letters: the base code; Shift is reported separately. */
	if (nUsage >= 0x04 && nUsage <= 0x1d)
	{
		return (int) ATARI_KeyCodeForLetter ((char) ('A' + (nUsage - 0x04)));
	}

	switch (nUsage)
	{
	/*
	 * The Atari's shifted number row is its own row rather than the PC's,
	 * so the digits are reported as digits and the Atari's OS decides what
	 * Shift makes of them.
	 */
	case 0x1e: return ATARI_KEY_1;
	case 0x1f: return ATARI_KEY_2;
	case 0x20: return ATARI_KEY_3;
	case 0x21: return ATARI_KEY_4;
	case 0x22: return ATARI_KEY_5;
	case 0x23: return ATARI_KEY_6;
	case 0x24: return ATARI_KEY_7;
	case 0x25: return ATARI_KEY_8;
	case 0x26: return ATARI_KEY_9;
	case 0x27: return ATARI_KEY_0;

	case 0x28: return ATARI_KEY_RETURN;

	case 0x29: return ATARI_KEY_ESCAPE;
	case 0x2a: return ATARI_KEY_BACKSPACE;
	case 0x2b: return ATARI_KEY_TAB;
	case 0x2c: return ATARI_KEY_SPACE;
	case 0x2d: return ATARI_KEY_MINUS;
	case 0x2e: return ATARI_KEY_EQUAL;
	case 0x2f: return ATARI_KEY_BRACKETLEFT;
	case 0x30: return ATARI_KEY_BRACKETRIGHT;
	case 0x31: return ATARI_KEY_BACKSLASH;

	/* Keyed by character: the PC has no key in the Atari's position. */
	case 0x33: return ATARI_KEY_SEMICOLON;

	/*
	 * The Atari key that carries '*' unshifted has '^' above it, so it is
	 * AKEY_ASTERISK (0x07) with Shift applied by the OS to reach AKEY_CIRCUMFLEX
	 * (0x47 = 0x07 | SHFT).
	 *
	 * Reporting CIRCUMFLEX here instead -- which is what this did -- set the
	 * shift bit in the key code itself, so the key typed '^' whatever the Shift
	 * key was doing, and '*' could not be typed from the main keyboard at all.
	 */
	case 0x34: return ATARI_KEY_ASTERISK;	/* '*' ; Shift gives '^' */

	case 0x36: return ATARI_KEY_COMMA;
	case 0x37: return ATARI_KEY_FULLSTOP;
	case 0x38: return ATARI_KEY_SLASH;

	/*
	 * Caps Lock is a matrix key on an Atari: Caps is the Caps key, and the
	 * Atari key is Inverse.  The base Caps code is 0x3c; 0x7c is Shift+Caps,
	 * which the OS does not treat as a caps toggle.
	 */
	case 0x39: return ATARI_KEY_CAPSTOGGLE;

	/*
	 * F1..F4 have no default action.  The Atari 800XL/XE family has no
	 * 1200XL-style function keys.  usbkeys.cfg can still assign these HID
	 * usages to A(F1)..A(F4) or to any other Atari function or action.
	 */

	/*
	 * The console keys, on the function keys:
	 *
	 *   F5  Help      (a matrix key, so it stays a key code)
	 *   F6  Start     \
	 *   F7  Select     |  console keys, reported through their own fields
	 *   F8  Option    /   (see ConsoleKeysForUsage())
	 *   F10 Reset
	 *
	 * Help and Start share a physical key on the real XL/XE, so F5 and F6 differ
	 * only in the Atari key they stand for.
	 *
	 * These positions are fixed by the hardware rather than chosen: Option
	 * decides whether a cold boot reaches BASIC or the built-in diagnostic, and
	 * Start reaches SELF TEST, so the two keys that change what the machine does
	 * at power-on have to be exactly where they are.
	 */
	case 0x3e: return ATARI_KEY_HELP;	/* F5 */
	case 0x3f: return ATARI_KEY_START;	/* F6 -- also a console key */

	/*
	 * F7 is Select, which on an XL/XE is a console key -- it shares the PIA
	 * port with Start and Option -- so it is reported through pbSelect rather
	 * than as a matrix key code, and returns nothing from here.  Consuming the
	 * key here as well would make it double as an unassigned Atari key.
	 */
	case 0x40: return ATARI_KEY_NONE;	/* F7 -- Select, see ConsoleKeysForUsage() */

	case 0x41: return ATARI_KEY_NONE;	/* F8 -- Option, see ConsoleKeysForUsage() */

	/* Reset is not a matrix key on the Atari; see usb_keyboard.h. */
	case 0x43: return ATARI_KEY_WARMSTART;	/* F10 */

	/*
	 * Break is not a matrix key either.
	 *
	 * On a real XL/XE, Break is a separate line that pulls the keyboard
	 * hardware into an NMI, which is why it has its own negative code rather
	 * than a KBCODE.  F9 is the obvious free function key for it: F1..F4 are
	 * unassigned on these machines, F5..F8 and F10 are the console keys, and
	 * F12 opens the menu.
	 */
	case 0x42: return ATARI_KEY_BREAK;	/* F9 */

	/* 0x44 F11 is unused. */
	/* 0x45 F12 is the menu key; see MenuKeyForUsage(). */

	case 0x49: return ATARI_KEY_INSERT_CHAR;
	case 0x4c: return ATARI_KEY_DELETE_CHAR;

	/* Cursor keys. */
	case 0x4f: return ATARI_KEY_RIGHT;
	case 0x50: return ATARI_KEY_LEFT;
	case 0x51: return ATARI_KEY_DOWN;
	case 0x52: return ATARI_KEY_UP;

	case 0x53: return ATARI_KEY_ATARI;	/* Num Lock -> Inverse */

	/*
	 * The keypad.  0x5a/0x5c/0x5e/0x60 also serve as the cursor keys.
	 *
	 * The digit assignments run 0x59..0x61 for 1..9, which is correct for the
	 * HID usage table.  Keypad Enter is 0x58, keypad 0 is 0x62 and keypad '.' is
	 * 0x63; this block previously treated 0x58 as "keypad 0", which made Enter
	 * type a zero and left the real 0 and '.' keys producing a full stop and
	 * nothing at all.
	 */
	case 0x54: return ATARI_KEY_SLASH;
	case 0x55: return ATARI_KEY_ASTERISK;
	case 0x56: return ATARI_KEY_MINUS;
	case 0x57: return ATARI_KEY_PLUS;
	case 0x58: return ATARI_KEY_RETURN;	/* Keypad Enter */
	case 0x59: return ATARI_KEY_1;
	case 0x5a: return ATARI_KEY_2;
	case 0x5b: return ATARI_KEY_3;
	case 0x5c: return ATARI_KEY_4;
	case 0x5d: return ATARI_KEY_5;
	case 0x5e: return ATARI_KEY_6;
	case 0x5f: return ATARI_KEY_7;
	case 0x60: return ATARI_KEY_8;
	case 0x61: return ATARI_KEY_9;
	case 0x62: return ATARI_KEY_0;		/* Keypad 0 */
	case 0x63: return ATARI_KEY_FULLSTOP;	/* Keypad . */
	case 0x64: return ATARI_KEY_BACKSLASH;

	default:
		break;
	}

	/*
	 * Keys with no Atari equivalent, reported as nothing at all:
	 *
	 *   0x46 Print Screen, 0x47 Scroll Lock, 0x48 Pause
	 *   0x4a Home, 0x4b Page Up, 0x4d End, 0x4e Page Down
	 *   0x63 Keypad =, 0x65 Applications, 0x66 Power
	 *   0x67 Keypad =, 0x68..0x73 the F13..F24 block
	 *   0x74 Execute, 0x75 Help (the PC one), 0x76 Menu
	 *   0x77 Select, 0x78 Stop, 0x79 Again, 0x7a Undo, 0x7b Cut
	 *   0x7c Copy, 0x7d Paste, 0x7e Find, 0x7f Mute
	 *   0x80 Volume Up, 0x81 Volume Down, 0x85..0xa4 international keys
	 *   0xe0..0xe7 the modifiers, which come from the modifier byte
	 *
	 * These Atari keys have no matrix position a PC key maps to directly.  Each
	 * is reached through a changed Shift combination applied in
	 * ATARI_ApplyModifiers() -- see platform.c for the reasoning:
	 *
	 *   ATARI_KEY_LESS               Shift+Comma       '<'
	 *   ATARI_KEY_GREATER            Shift+Fullstop    '>'
	 *   ATARI_KEY_BAR                Shift+Backslash   '|'
	 *   ATARI_KEY_CLEAR              Shift+Escape      Clear
	 *   ATARI_KEY_DELETE_LINE        Shift+Delete
	 *   ATARI_KEY_INSERT_LINE        Shift+Insert
	 *
	 * Everything else with a shifted legend is handled by the Atari OS from the
	 * unshifted key plus the shift line, and comes out as the Atari's own
	 * character rather than the PC's.  That is deliberate: it means the number
	 * row types the Atari's symbols, not the PC's.
	 */
	return (int) ATARI_KEY_NONE;
}

void CUSBAtariKeyboard::ConsoleKeysForUsage (unsigned nUsage, boolean *pbStart,
					     boolean *pbSelect, boolean *pbOption)
{
	/*
	 * Start, Select and Option are console keys on an XL/XE: they are not
	 * in the keyboard matrix and have their own fields in the state, which
	 * the platform layer inverts (a clear bit means pressed).
	 */
	switch (nUsage)
	{
	case USB_HID_START:  *pbStart = TRUE; break;
	case USB_HID_SELECT: *pbSelect = TRUE; break;
	case USB_HID_OPTION: *pbOption = TRUE; break;

	default:
		break;
	}

	/*
	 * Select is reachable through the OSD menu instead of a console key.
	 *
	 * The parameter exists so that it can be given a key in one place later
	 * without touching the rest of the path; until then it is deliberately left
	 * clear.  See the note on USB_HID_START for why it does not simply take F5.
	 */
	(void) pbSelect;
}

/*
 * The key menu handling gives this usage code, or ATARI_KEY_NONE if it does not
 * handle it.  Free of the object on purpose: the interrupt handler needs it and
 * has no object, so the two settings it depends on are passed in.
 */
int CUSBAtariKeyboard::MenuKeyForUsage (unsigned nUsage, boolean bNumpadAsCursor,
					boolean bMenuActive, boolean bControl)
{
	/*
	 * While the menu is open the keypad arrows are menu keys.  With the menu
	 * closed they are ordinary Atari cursor keys instead -- see the built-in
	 * key selection in HandleReport().
	 */
	if (bNumpadAsCursor && bMenuActive)
	{
		int nCursor = NumpadCursorForUsage (nUsage);
		if (nCursor != ATARI_KEY_NONE)
		{
			return nCursor;
		}
	}

	/*
	 * Only the keys the menu acts on are handed to it, and only while the
	 * menu is open.  Everything else -- and everything while the menu is
	 * closed -- is left for the emulated machine.  Reset is not in this
	 * switch because it follows usbkeys.cfg; the caller resolves it through
	 * IsResetShortcutUsage().
	 */
	if (!bMenuActive)
	{
		return (int) ATARI_KEY_NONE;
	}

	/*
	 * Option is a console key and AtariKeyForUsage() deliberately returns no
	 * matrix code for it.  The file manager needs F8 as Delete while the OSD is
	 * open, so hand the console key to the menu as its own action.
	 */
	if (nUsage == USB_HID_OPTION)
	{
		return ATARI_KEY_OPTION;
	}

	/*
	 * F7 is the Select console key during emulation.  While the OSD is open
	 * it is the File manager's create-directory key, so hand it to the menu
	 * as its own action instead of leaving it as a console flag.
	 */
	if (nUsage == USB_HID_SELECT)
	{
		return ATARI_KEY_SELECT;
	}

	int nKeyCode = AtariKeyForUsage (nUsage);

	/*
	 * S and L are the main-screen save/load shortcuts.  They are classified as
	 * menu keys so the USB driver hands them to the OSD instead of withholding
	 * them from the emulated machine.  HandleKey() decides whether the current
	 * screen uses them.  Ctrl+A/C/X/V are the Monitor editor's selection and
	 * clipboard shortcuts and need the same treatment when Control is held.
	 */
	if (   nKeyCode == (int) ATARI_KeyCodeForLetter ('S')
	    || nKeyCode == (int) ATARI_KeyCodeForLetter ('L')
	    || (   bControl
		&& (   nKeyCode == (int) ATARI_KeyCodeForLetter ('A')
		    || nKeyCode == (int) ATARI_KeyCodeForLetter ('C')
		    || nKeyCode == (int) ATARI_KeyCodeForLetter ('X')
		    || nKeyCode == (int) ATARI_KeyCodeForLetter ('V'))))
	{
		return nKeyCode;
	}

	switch (nKeyCode)
	{
	case ATARI_KEY_UP:
	case ATARI_KEY_DOWN:
	case ATARI_KEY_LEFT:
	case ATARI_KEY_RIGHT:
	case ATARI_KEY_RETURN:
	case ATARI_KEY_ESCAPE:
	case ATARI_KEY_SPACE:
	case ATARI_KEY_TAB:
	/*
	 * With text input active Backspace arrives as character 8, but its release
	 * has no character.  The release must still reach the OSD so it can stop
	 * the rename editor's auto-repeat.
	 */
	case ATARI_KEY_BACKSPACE:
	case ATARI_KEY_1:
	case ATARI_KEY_2:
	case ATARI_KEY_8:
	case ATARI_KEY_ASTERISK:
	case ATARI_KEY_HELP:
	case ATARI_KEY_START:
	case ATARI_KEY_OPTION:
	/*
	 * Delete is the menu's "remove": it ejects a mounted image, and removes a
	 * snapshot in the snapshot browser.  It was missing from this list, so the
	 * key never arrived and both actions were unreachable.
	 */
	case ATARI_KEY_DELETE_CHAR:
		return nKeyCode;

	default:
		break;
	}

	return (int) ATARI_KEY_NONE;
}

boolean CUSBAtariKeyboard::IsResetShortcutUsage (unsigned nUsage,
						unsigned nMods)
{
	TUsbKeyResult Result;
	if (ResolveKey (nUsage, nMods, &Result))
	{
		return    Result.Action == UsbKeyActionKey
		       && Result.Code == ATARI_KEY_WARMSTART;
	}

	/*
	 * No mapping decided this stroke.  If a plain binding/removal exists for
	 * the key, it owns the key even with modifiers held; do not fall back to
	 * the built-in F10 reset in that case.
	 */
	if (nMods != 0)
	{
		TUsbKeyResult Base;
		if (ResolveKey (nUsage, 0, &Base))
		{
			return FALSE;
		}
	}

	return AtariKeyForUsage (nUsage) == ATARI_KEY_WARMSTART;
}

boolean CUSBAtariKeyboard::ResolveKey (unsigned nUsage, unsigned nMods,
				       TUsbKeyResult *pResult)
{
	if (pResult == 0)
	{
		return FALSE;
	}

	/*
	 * Windows and the Shift/Ctrl/Alt pseudo-keys are plain strokes, never
	 * the right-hand side of a Shift or Ctrl combination.  Ignore modifiers
	 * held beside them, as the modifier loop has always done for Alt.
	 */
	if (nUsage >= USB_KEYMAP_KEY_CTRL)
	{
		nMods = 0;
	}

	/*
	 * The full map is used while joystick mode is active, so Joy1/Joy2
	 * bindings are visible and the keyboard driver can ignore them.  Outside
	 * that mode the keyboard-only view omits both joystick and Joy_OnOff
	 * bindings, making the underlying keys behave as if those lines were
	 * absent.
	 */
	if (CKeyboardJoystickMode::IsAvailable ())
	{
		TUsbKeyResult Full;
		boolean bFull = s_KeyMap.Resolve (nUsage, nMods, &Full);

		if (bFull && Full.Action == UsbKeyActionJoyOnOff)
		{
			*pResult = Full;
			return TRUE;
		}

		if (CKeyboardJoystickMode::IsJoystickMode ())
		{
			if (bFull)
			{
				*pResult = Full;
				return TRUE;
			}

			return FALSE;
		}
	}

	return s_KeyMap.ResolveKeyboard (nUsage, nMods, pResult);
}

void CUSBAtariKeyboard::ApplyPendingJoystickToggle (void)
{
	if (!CKeyboardJoystickMode::IsTogglePending ())
	{
		return;
	}

	/*
	 * Do not change modes while any key or modifier is still held.  A held
	 * joystick direction must not turn into a typed character (or vice versa)
	 * halfway through the report.
	 */
	for (unsigned i = 0; i < USB_KEYBOARD_MAX_DEVICES; i++)
	{
		if (!s_Report[i].bActive)
		{
			continue;
		}

		if (   s_Report[i].bShift
		    || s_Report[i].bControl
		    || s_Report[i].bAlt
		    || FirstSetBit (s_Report[i].Held) != (int) ATARI_KEY_NONE)
		{
			return;
		}
	}

	CKeyboardJoystickMode::ApplyToggle ();
}

/* ---------------------------------------------------------------------------
 * Recording one report (interrupt context)
 * ------------------------------------------------------------------------- */

/*
 * Circle's raw handler carries no context of its own, and a member function
 * cannot be handed to it, so one adapter per keyboard is made here: it holds
 * the keyboard it belongs to and passes it on when the report arrives.  Each
 * keyboard then gets its own callback, which is what lets several of them be
 * told apart -- a single shared callback would misattribute every report.
 *
 * The adapters are named by slot, but the slot is only what the report is
 * looked up by, so a stale adapter (`s_bUsed` already cleared) is harmless: its
 * keyboard's slot is gone and the report is dropped.
 */
/*
 * The report source.
 *
 * Circle's keyboard device carries a single raw key handler, and two drivers here
 * need the reports, so neither of them owns the device: CUSBKeyReports does, and
 * this class is one of its listeners.  That is what lets the keyboard joystick
 * read the same reports without the two drivers knowing about each other.
 */
static void ReportListener (void *pContext, unsigned nSlot,
			    unsigned char ucModifiers,
			    const unsigned char RawKeys[6])
{
	(void) pContext;

	CUSBAtariKeyboard::DeviceReport (nSlot, ucModifiers, RawKeys);
}

static void DeviceListener (void *pContext, unsigned nSlot, boolean bPresent)
{
	(void) pContext;

	CUSBAtariKeyboard::DeviceChanged (nSlot, bPresent);
}

void CUSBAtariKeyboard::DeviceReport (unsigned nSlot,
				      unsigned char ucModifiers,
				      const unsigned char RawKeys[6])
{
	/*
	 * Interrupt context: no logging, no allocation, no blocking.  Everything
	 * shared with the main thread is behind the spin lock.
	 */
	s_SpinLock.Acquire ();

	/*
	 * The slot comes from the listener, so there is nothing to look up.  A
	 * report for a slot that is no longer ours -- the keyboard went away between
	 * the interrupt and this call -- is dropped.
	 */
	if (nSlot < USB_KEYBOARD_MAX_DEVICES && s_Report[nSlot].bActive)
	{
		HandleReport (nSlot, ucModifiers, RawKeys);
	}

	ApplyPendingJoystickToggle ();

	s_SpinLock.Release ();
}

/*
 * A keyboard has appeared in, or left, a slot.
 *
 * The empty report CUSBKeyReports sends for a departing keyboard releases the
 * keys; this forgets the slot itself, so that a different keyboard taking the
 * same slot starts from a clean state.
 */
void CUSBAtariKeyboard::DeviceChanged (unsigned nSlot, boolean bPresent)
{
	if (nSlot >= USB_KEYBOARD_MAX_DEVICES)
	{
		return;
	}

	s_SpinLock.Acquire ();

	s_Report[nSlot].bActive = bPresent;
	s_Report[nSlot].bF12Down = FALSE;
	s_Report[nSlot].bShift = FALSE;
	s_Report[nSlot].bControl = FALSE;
	s_Report[nSlot].bAlt = FALSE;
	s_Report[nSlot].Held.Clear ();

	if (!bPresent)
	{
		memset (&s_Event[nSlot], 0, sizeof s_Event[nSlot]);
		s_bMenuWarmKeyHandled = FALSE;
		s_nMenuWarmUsage = 0;
		ClearTransitions ();
	}

	ApplyPendingJoystickToggle ();

	s_SpinLock.Release ();
}

/*
 * Turns one report into Atari state and queues any menu press in it.  The
 * caller holds the spin lock.
 */
void CUSBAtariKeyboard::HandleReport (unsigned nEvent, unsigned char ucModifiers,
				      const unsigned char RawKeys[6])
{
	TReport &rReport = s_Report[nEvent];
	TEventState &rEvent = s_Event[nEvent];
	int nPreviousKey = rEvent.nKeyCode;

	/*
	 * The interrupt handler is free of the object, so the two settings the
	 * menu depends on are read here and passed down.  Both are written by
	 * the main thread as it opens and closes the menu, so either value is
	 * consistent with what GetState() will report for this frame.
	 */
	boolean bNumpadAsCursor = s_bNumpadAsCursor;
	boolean bMenuActive = s_bMenuActive;

	if (bMenuActive)
	{
		CKeyboardJoystickMode::CancelToggle ();
	}

	TBitmap Now;
	Now.Clear ();
	Now.AddReportKeys (RawKeys);

	/*
	 * The modifier bits.  They are both the state of the Atari's Shift and
	 * Control lines and the modifier mask of a stroke, which is what lets
	 * usbkeys.cfg name a combination.
	 */
	boolean bShiftDown = ((ucModifiers & (LSHIFT | RSHIFT)) != 0) ? TRUE : FALSE;
	boolean bCtrlDown = ((ucModifiers & (LCTRL | RCTRL)) != 0) ? TRUE : FALSE;
	boolean bAltDown = ((ucModifiers & (ALT | ALTGR)) != 0) ? TRUE : FALSE;
	boolean bLWinDown = (ucModifiers & LWIN) != 0 ? TRUE : FALSE;
	boolean bRWinDown = (ucModifiers & RWIN) != 0 ? TRUE : FALSE;

	/*
	 * The Windows keys also live in the modifier byte.  Put their pseudo
	 * usages into the same down set as ordinary HID keys so the normal
	 * mapping, edge and action paths handle them exactly like any other
	 * assignable stroke.
	 */
	if (bLWinDown) Now.Set (USB_KEYMAP_KEY_LWIN);
	if (bRWinDown) Now.Set (USB_KEYMAP_KEY_RWIN);
	if (bLWinDown || bRWinDown) Now.Set (USB_KEYMAP_KEY_WIN);

	/* Keys that are down now but were not in the previous report. */
	TBitmap Newly;
	Newly.Clear ();
	for (unsigned i = 0; i < BitmapWords; i++)
	{
		Newly.Words[i] = Now.Words[i] & ~rReport.Held.Words[i];
	}

	/* Keys that were down in the previous report and are now up. */
	TBitmap Gone;
	Gone.Clear ();
	for (unsigned i = 0; i < BitmapWords; i++)
	{
		Gone.Words[i] = rReport.Held.Words[i] & ~Now.Words[i];
	}

	/* Preserve the presses after the menu loop consumes Newly. */
	TBitmap Pressed = Newly;

	/*
	 * Remember the raw report before the key scan below consumes Now.  This is
	 * the previous state the next report compares against; storing the cleared
	 * map instead makes every key look newly pressed and no release visible.
	 */
	rReport.Held = Now;

	if (s_bTextInputActive && Newly.IsSet (0x39))		/* Caps Lock */
	{
		s_bTextCapsLock = !s_bTextCapsLock;
	}

	rReport.bShift = bShiftDown;
	rReport.bControl = bCtrlDown;
	rReport.bAlt = bAltDown;

	unsigned nMods = (bShiftDown ? USB_KEYMAP_SHIFT : 0)
		       | (bCtrlDown ? USB_KEYMAP_CTRL : 0)
		       | ((bLWinDown || bRWinDown) ? USB_KEYMAP_WIN : 0);

	/*
	 * F12 is edge triggered.  A keyboard repeats its whole report while a
	 * key is held, so only the report in which F12 first appears may ask
	 * for the menu.
	 */
	boolean bF12Down = Now.IsSet (USB_HID_F12) ? TRUE : FALSE;
	if (bF12Down && !rReport.bF12Down)
	{
		s_bMenuRequest = TRUE;
	}
	rReport.bF12Down = bF12Down;

	/*
	 * Queue a menu press for every key that just went down.
	 *
	 * With the menu closed, a stroke the file binds explicitly is not a
	 * menu key: that is what lets U(NUM_8) take the keypad 8 away from the
	 * cursor setting.  With the menu open its keys belong to it whatever the
	 * file says, as before.
	 */
	int nUsage;
	while ((nUsage = FirstSetBit (Newly)) != (int) ATARI_KEY_NONE)
	{
		/* Take this key out of the set so the loop makes progress. */
		Newly.Words[nUsage >> 6] &= ~((u64) 1 << (nUsage & 63));

		/*
		 * While the file browser asks for text, printable keys become filter
		 * characters and never reach the Atari key handling below.  Control
		 * combinations are not text: the File Manager uses Ctrl-1 and Ctrl-2
		 * to choose the source panel, and they have to remain menu keys even
		 * while text input is enabled.  Delete is deliberately not mapped
		 * here: it keeps its browser erase meaning.
		 */
		if (s_bTextInputActive && !bCtrlDown)
		{
			char c = TextCharForUsage ((unsigned) nUsage, bShiftDown,
						   s_bTextCapsLock);

			if (c != 0)
			{
				QueueMenuEvent (nEvent, ATARI_KEY_NONE, TRUE,
						bShiftDown, bCtrlDown, c);
				continue;
			}
		}

		TUsbKeyResult Bound;
		if (!bMenuActive && ResolveKey ((unsigned) nUsage, nMods, &Bound))
		{
			if (Bound.Action == UsbKeyActionJoyOnOff)
			{
				CKeyboardJoystickMode::RequestToggle ();
			}
			else if (Bound.Action == UsbKeyActionQuickSave)
			{
				QueueMetaAction (AtariMetaQuickSave);
			}
			else if (Bound.Action == UsbKeyActionQuickLoad)
			{
				QueueMetaAction (AtariMetaQuickLoad);
			}
			else if (Bound.Action == UsbKeyActionVolumeUp)
			{
				QueueMetaAction (AtariMetaVolumeUp);
			}
			else if (Bound.Action == UsbKeyActionVolumeDown)
			{
				QueueMetaAction (AtariMetaVolumeDown);
			}
			else if (Bound.Action == UsbKeyActionMonitor)
			{
				QueueMetaAction (AtariMetaMonitor);
			}
			else if (Bound.Action == UsbKeyActionFileManager)
			{
				QueueMetaAction (AtariMetaFileManager);
			}
			else if (Bound.Action == UsbKeyActionViewLog)
			{
				QueueMetaAction (AtariMetaViewLog);
			}

			continue;		/* bound: the file decides */
		}

		int nMenuKey = MenuKeyForUsage ((unsigned) nUsage, bNumpadAsCursor,
						bMenuActive, bCtrlDown);
		if (   nMenuKey == ATARI_KEY_NONE
		    && bMenuActive
		    && IsResetShortcutUsage ((unsigned) nUsage, nMods))
		{
			nMenuKey = ATARI_KEY_WARMSTART;
		}
		if (nMenuKey == ATARI_KEY_NONE)
		{
			continue;
		}

		unsigned &rnHead = s_nMenuHead[nEvent];
		unsigned &rnTail = s_nMenuTail[nEvent];

		/* One report can add several presses; drop any that overflow. */
		unsigned nNext = (rnTail + 1) % MenuQueueSize;
		if (nNext != rnHead)
		{
			s_MenuQueue[nEvent][rnTail].nKey = nMenuKey;
			s_MenuQueue[nEvent][rnTail].bPressed = TRUE;
			s_MenuQueue[nEvent][rnTail].bShift = bShiftDown;
			s_MenuQueue[nEvent][rnTail].bControl = bCtrlDown;
			s_MenuQueue[nEvent][rnTail].c = 0;
			rnTail = nNext;

			if (nMenuKey == ATARI_KEY_WARMSTART)
			{
				s_bMenuWarmKeyHandled = TRUE;
				s_nMenuWarmUsage = (unsigned) nUsage;
			}
		}
	}

	/*
	 * Queue the releases too.  The menu owns auto-repeat, so it needs to know
	 * when the arrow it is repeating has been let go.
	 */
	while ((nUsage = FirstSetBit (Gone)) != (int) ATARI_KEY_NONE)
	{
		Gone.Words[nUsage >> 6] &= ~((u64) 1 << (nUsage & 63));

		boolean bResetKey = IsResetShortcutUsage ((unsigned) nUsage, nMods);
		if (s_bMenuWarmKeyHandled && nUsage == s_nMenuWarmUsage)
		{
			s_bMenuWarmKeyHandled = FALSE;
			s_nMenuWarmUsage = 0;
		}

		int nMenuKey = MenuKeyForUsage ((unsigned) nUsage, bNumpadAsCursor,
						bMenuActive, bCtrlDown);
		if (nMenuKey == ATARI_KEY_NONE && bMenuActive && bResetKey)
		{
			nMenuKey = ATARI_KEY_WARMSTART;
		}
		if (nMenuKey == ATARI_KEY_NONE)
		{
			continue;
		}

		unsigned &rnHead = s_nMenuHead[nEvent];
		unsigned &rnTail = s_nMenuTail[nEvent];

		unsigned nNext = (rnTail + 1) % MenuQueueSize;
		if (nNext != rnHead)
		{
			s_MenuQueue[nEvent][rnTail].nKey = nMenuKey;
			s_MenuQueue[nEvent][rnTail].bPressed = FALSE;
			s_MenuQueue[nEvent][rnTail].bShift = bShiftDown;
			s_MenuQueue[nEvent][rnTail].bControl = bCtrlDown;
			s_MenuQueue[nEvent][rnTail].c = 0;
			rnTail = nNext;
		}
	}

	/*
	 * The Shift and Control lines.
	 *
	 * By default they follow the modifier byte, as a real keyboard's shift
	 * and control lines would.  A remapped modifier key replaces that -- so
	 * U(Shift) = A(A) makes the shift key type 'a' instead of shifting --
	 * and a key bound to A(Shift) or A(Ctrl) can hold a line down itself.
	 */
	boolean bShiftLine = bShiftDown;
	boolean bCtrlLine = bCtrlDown;

	/* A remapped Shift, Ctrl or Alt that produced a key code of its own. */
	TUsbKeyResult ModKey = { UsbKeyActionNone, ATARI_KEY_NONE, TRUE };
	boolean bHaveModKey = FALSE;

	struct TModifierStroke
	{
		unsigned	Usage;
		boolean		Down;
	};

	const TModifierStroke Modifier[] =
	{
		{ USB_KEYMAP_KEY_SHIFT,	bShiftDown },
		{ USB_KEYMAP_KEY_CTRL,	bCtrlDown  },
		{ USB_KEYMAP_KEY_ALT,	bAltDown   }
	};

	for (unsigned i = 0; i < sizeof Modifier / sizeof Modifier[0]; i++)
	{
		if (!Modifier[i].Down)
		{
			continue;
		}

		TUsbKeyResult R;
		boolean bHandled = ResolveKey (Modifier[i].Usage, 0, &R);

		if (Modifier[i].Usage == USB_KEYMAP_KEY_SHIFT)
		{
			bShiftLine = !bHandled;
		}
		else if (Modifier[i].Usage == USB_KEYMAP_KEY_CTRL)
		{
			bCtrlLine = !bHandled;
		}

		if (!bHandled)
		{
			continue;
		}

		switch (R.Action)
		{
		case UsbKeyActionShiftLine:
			bShiftLine = TRUE;
			break;

		case UsbKeyActionCtrlLine:
			bCtrlLine = TRUE;
			break;

		case UsbKeyActionKey:
			if (!bHaveModKey)
			{
				ModKey = R;
				bHaveModKey = TRUE;
			}
			break;

		default:
			break;
		}
	}

	/* The console keys have their own lines on an XL/XE as well. */
	boolean bStart = FALSE;
	boolean bSelect = FALSE;
	boolean bOption = FALSE;

	/*
	 * One key code at a time, like the real matrix.  Which key wins when
	 * several are down follows the usage code order because the bit map is
	 * scanned from bit 0 upwards, so it does not depend on the order in
	 * which the keyboard happened to list the six slots of its report.
	 *
	 * The scan runs to the end rather than stopping at the first code,
	 * because a console key or a line can be held down beside it.
	 */
	int nKeyCode = ATARI_KEY_NONE;
	boolean bKeyExact = FALSE;
	boolean bHaveKey = FALSE;

	int nScan = FirstSetBit (Now);
	while (nScan != (int) ATARI_KEY_NONE)
	{
		unsigned nScanUsage = (unsigned) nScan;

		/* Drop this key so the next iteration looks at the next one. */
		Now.Words[nScan >> 6] &= ~((u64) 1 << (nScan & 63));
		nScan = FirstSetBit (Now);

		TUsbKeyResult R;
		boolean bBound = ResolveKey (nScanUsage, nMods, &R);

		/*
		 * The menu's own keys.  While it is open they go to it whatever
		 * the file says.  With it closed nothing is taken here; the
		 * keypad-arrow setting is applied in the built-in fallback below,
		 * after an explicit binding has had its chance.
		 */
		boolean bMenuTakes = bMenuActive
				     && MenuKeyForUsage (nScanUsage, bNumpadAsCursor,
							 TRUE, bCtrlDown)
					!= ATARI_KEY_NONE;

		if (bMenuTakes)
		{
			continue;
		}

		if (bBound)
		{
			switch (R.Action)
			{
			case UsbKeyActionKey:
				if (!bHaveKey)
				{
					nKeyCode = R.Code;
					bKeyExact = R.bExact;
					bHaveKey = TRUE;
				}
				break;

			case UsbKeyActionStart:
				bStart = TRUE;
				break;

			case UsbKeyActionSelect:
				bSelect = TRUE;
				break;

			case UsbKeyActionOption:
				bOption = TRUE;
				break;

			case UsbKeyActionShiftLine:
				bShiftLine = TRUE;
				break;

			case UsbKeyActionCtrlLine:
				bCtrlLine = TRUE;
				break;

			default:			/* UsbKeyActionNone */
				break;
			}

			continue;
		}

		/*
		 * The built-in mapping.  Start, Select and Option are console
		 * keys rather than key codes: they are already in their own
		 * fields, and must not also be reported as the key that is down.
		 */
		if (   nScanUsage == USB_HID_START
		    || nScanUsage == USB_HID_SELECT
		    || nScanUsage == USB_HID_OPTION)
		{
			ConsoleKeysForUsage (nScanUsage, &bStart, &bSelect, &bOption);

			continue;
		}

		int nDefault = AtariKeyForUsage (nScanUsage);
		if (!bMenuActive && bNumpadAsCursor)
		{
			int nCursor = NumpadCursorForUsage (nScanUsage);
			if (nCursor != ATARI_KEY_NONE)
			{
				nDefault = nCursor;
			}
		}
		if (nDefault == ATARI_KEY_NONE)
		{
			continue;
		}

		if (!bHaveKey)
		{
			nKeyCode = nDefault;
			bKeyExact = FALSE;
			bHaveKey = TRUE;
		}
	}

	/* A remapped modifier key is a key of last resort. */
	if (!bHaveKey && bHaveModKey)
	{
		nKeyCode = ModKey.Code;
		bKeyExact = TRUE;
		bHaveKey = TRUE;
	}

	/* Prefer a key that went down in this report over one already held. */
	int nPriorityKey = ATARI_KEY_NONE;
	boolean bPriorityExact = FALSE;
	{
		TBitmap Scan = Pressed;
		int nScan = FirstSetBit (Scan);
		while (nScan != (int) ATARI_KEY_NONE)
		{
			unsigned nUsage = (unsigned) nScan;
			Scan.Words[nUsage >> 6] &= ~((u64) 1 << (nUsage & 63));
			nScan = FirstSetBit (Scan);

			if (   MenuKeyForUsage (nUsage, bNumpadAsCursor,
						bMenuActive, bCtrlDown)
			    != ATARI_KEY_NONE)
			{
				continue;
			}
			if (   nUsage == USB_HID_START
			    || nUsage == USB_HID_SELECT
			    || nUsage == USB_HID_OPTION)
			{
				continue;
			}

			TUsbKeyResult R;
			if (ResolveKey (nUsage, nMods, &R))
			{
				if (R.Action == UsbKeyActionKey)
				{
					nPriorityKey = R.Code;
					bPriorityExact = R.bExact;
					break;
				}
				continue;
			}

			int nDefault = AtariKeyForUsage (nUsage);
			if (!bMenuActive && bNumpadAsCursor)
			{
				int nCursor = NumpadCursorForUsage (nUsage);
				if (nCursor != ATARI_KEY_NONE)
				{
					nDefault = nCursor;
				}
			}
			if (nDefault != ATARI_KEY_NONE)
			{
				nPriorityKey = nDefault;
				bPriorityExact = FALSE;
				break;
			}
		}
	}

	if (nPriorityKey != ATARI_KEY_NONE)
	{
		nKeyCode = nPriorityKey;
		bKeyExact = bPriorityExact;
		bHaveKey = TRUE;
	}

	/*
	 * A binding that names its modifiers produces its function exactly:
	 * those modifiers chose the line, so they are not folded in again.  The
	 * lines are dropped for this report because the code already carries
	 * what it needs.
	 */
	if (bHaveKey && bKeyExact)
	{
		bShiftLine = FALSE;
		bCtrlLine = FALSE;
	}

	rEvent.bActive = TRUE;
	rEvent.bShift = bShiftLine;
	rEvent.bControl = bCtrlLine;
	rEvent.bStart = bStart;
	rEvent.bSelect = bSelect;
	rEvent.bOption = bOption;
	rEvent.nKeyCode = bHaveKey ? nKeyCode : ATARI_KEY_NONE;

	if (!bMenuActive)
	{
		if (nPreviousKey >= 0 && nKeyCode != nPreviousKey)
		{
			QueueTransition (nPreviousKey, TRUE, bShiftLine, bCtrlLine);
		}
		if (nKeyCode >= 0 && nKeyCode != nPreviousKey)
		{
			QueueTransition (nKeyCode, FALSE, bShiftLine, bCtrlLine);
		}
		else if (   nKeyCode >= 0
			 && nPriorityKey == nKeyCode
			 && nPreviousKey == nKeyCode)
		{
			QueueTransition (nKeyCode, TRUE, bShiftLine, bCtrlLine);
			QueueTransition (nKeyCode, FALSE, bShiftLine, bCtrlLine);
		}
	}

	/*
	 * The machine follows the keyboard that last sent a report.  This is a
	 * single word, written only from here, so reading it needs no lock.
	 */
	s_nLastEvent = nEvent;
}

/* ---------------------------------------------------------------------------
 * Construction and start-up
 * ------------------------------------------------------------------------- */

CUSBAtariKeyboard::CUSBAtariKeyboard (CUSBHCIDevice *pUSBHCI, unsigned nTimeoutMs)
:	m_bRegistered (FALSE),
	m_bNumpadAsCursor (FALSE),
	m_bMenuActive (FALSE),
	m_pUSBHCI (pUSBHCI),
	m_nTimeoutMs (nTimeoutMs)
{
	for (unsigned i = 0; i < USB_KEYBOARD_MAX_DEVICES; i++)
	{
		s_Report[i].bActive = FALSE;
		s_Report[i].bF12Down = FALSE;
		s_Report[i].bShift = FALSE;
		s_Report[i].bControl = FALSE;
		s_Report[i].bAlt = FALSE;
		s_Report[i].Held.Clear ();

		s_Event[i].bActive = FALSE;
		s_Event[i].nKeyCode = ATARI_KEY_NONE;
		s_Event[i].bShift = FALSE;
		s_Event[i].bControl = FALSE;
		s_Event[i].bStart = FALSE;
		s_Event[i].bSelect = FALSE;
		s_Event[i].bOption = FALSE;

		s_nMenuHead[i] = 0;
		s_nMenuTail[i] = 0;
	}
}

CUSBAtariKeyboard::~CUSBAtariKeyboard (void)
{
	/*
	 * The keyboard devices belong to the USB stack, not to us, so there is
	 * nothing to delete here: dropping our slots is all that is needed.
	 */
	s_SpinLock.Acquire ();

	for (unsigned i = 0; i < USB_KEYBOARD_MAX_DEVICES; i++)
	{
		s_Report[i].bActive = FALSE;
		s_Report[i].Held.Clear ();
		s_Event[i].bActive = FALSE;
	}

	s_SpinLock.Release ();
}

void CUSBAtariKeyboard::SetKeyMap (const char *pPath, const char *pText)
{
	/*
	 * Called before Initialize(), so no keyboard is registered yet and the
	 * table can be written without a lock.  The interrupt handler only ever
	 * reads it.
	 */
	if (pText == 0)
	{
		s_KeyMap.Reset ();

		if (pPath != 0)
		{
			CLogger::Get ()->Write ("usbkeys", LogWarning,
						"no %s; using the built-in mapping",
						pPath);
		}

		return;
	}

	s_KeyMap.Load (pPath, pText);		/* logs its own summary */
}

boolean CUSBAtariKeyboard::Initialize (void)
{
	if (m_pUSBHCI == 0)
	{
		return FALSE;
	}

	CTimer *pTimer = CTimer::Get ();

	/*
	 * CLOCKHZ ticks make one second, so the elapsed time in milliseconds is
	 * (ticks * 1000) / CLOCKHZ.
	 *
	 * This used to divide by "CTimer::GetClockTicks()", which is not a frequency
	 * at all but the free-running microsecond counter.  On a machine with a
	 * keyboard it never mattered, because the check below returns at once; on one
	 * without, the divisor grew with the machine's uptime and the elapsed time
	 * advanced a few milliseconds per second, so the wait never ended.  Booting a
	 * Zero 2 W with no keyboard attached therefore stopped here, after the
	 * "keyboard and controllers" stage and before the first frame -- a black
	 * screen with nothing logged, because nothing had failed.
	 */
	const unsigned nTicksPerSecond = CLOCKHZ;

	unsigned nStart = pTimer != 0 ? pTimer->GetTicks () : 0;
	unsigned nElapsed = 0;

	do
	{
		/*
		 * Scanned, not driven.
		 *
		 * Update() also calls CUSBHCIDevice::UpdatePlugAndPlay(), which drives
		 * enumeration.  During bring-up that is dangerous: on a Zero 2 W with a
		 * hub attached, Circle found a device it could not read a descriptor from
		 * ("usbdev0-1: Cannot get device descriptor (short)") and retried it
		 * without ever returning, so the machine stopped here -- after the
		 * "keyboard and controllers" stage and before the first frame, with
		 * nothing logged because nothing had failed.
		 *
		 * The USB stack has already enumerated what is attached by the time this
		 * runs, so scanning finds a keyboard without driving anything.  Driving
		 * plug-and-play is left to Update() from the frame loop, where a device
		 * that misbehaves can at worst cost frames rather than the boot.
		 */
		RegisterListeners ();

		if (IsPresent ())
		{
			return TRUE;
		}

		if (pTimer == 0 || nTicksPerSecond == 0 || m_nTimeoutMs == 0)
		{
			break;
		}

		CTimer::SimpleMsDelay (USB_KEYBOARD_POLL_MS);

		/*
		 * The tick count wraps like the clock it counts, so the difference is
		 * taken as an unsigned subtraction.
		 */
		nElapsed = (pTimer->GetTicks () - nStart) * 1000 / nTicksPerSecond;
	}
	while (nElapsed < m_nTimeoutMs);

	/*
	 * No keyboard.  This is not an error: the emulator runs without one, and
	 * Update() keeps looking, so one plugged in later is picked up.
	 */
	return FALSE;
}

void CUSBAtariKeyboard::Update (void)
{
	if (m_pUSBHCI == 0)
	{
		return;
	}

	/*
	 * The scan lives in CUSBKeyReports, because that is what owns the keyboard
	 * devices.  Enumeration has to be driven once per frame whether or not a USB
	 * keyboard is the selected keyboard, or one plugged in later would never be
	 * noticed; the kernel already calls this every frame.
	 */
	CUSBKeyReports::Get ()->Update ();
}

/*
 * Registers the two callbacks with the report source.  Idempotent, because
 * Initialize() may be called more than once.
 */
void CUSBAtariKeyboard::RegisterListeners (void)
{
	if (m_bRegistered)
	{
		return;
	}

	CUSBKeyReports *pReports = CUSBKeyReports::Get ();

	m_bRegistered = pReports->AddListener (ReportListener, 0, "keyboard");
	m_bRegistered = pReports->AddDeviceListener (DeviceListener, 0, "keyboard")
			&& m_bRegistered;

	pReports->Update ();
}





/* ---------------------------------------------------------------------------
 * The Atari keyboard state
 * ------------------------------------------------------------------------- */

void CUSBAtariKeyboard::GetState (atari_keyboard_state_t *pState)
{
	/*
	 * While the OSD menu is open, the cursor keys, Return, Escape and Space
	 * belong to the menu; reporting them here as well would move the
	 * emulated cursor at the same time as the menu selection.  With the
	 * menu open no key reaches the emulated machine at all, which also
	 * stops a stray press from being typed into the program running behind
	 * the menu.
	 */
	if (m_bMenuActive)
	{
		return;
	}

	int nKeyCode = ATARI_KEY_NONE;
	boolean bShift = FALSE;
	boolean bControl = FALSE;
	boolean bStart = FALSE;
	boolean bSelect = FALSE;
	boolean bOption = FALSE;

	s_SpinLock.Acquire ();

	unsigned nEvent = s_nLastEvent;
	boolean bFromTransition = FALSE;

	if (s_nTransitionCount > 0)
	{
		TKeyTransition &rTransition = s_Transition[0];
		nKeyCode = rTransition.bRelease
			 ? ATARI_KEY_NONE : rTransition.nKeyCode;
		bShift = rTransition.bShift;
		bControl = rTransition.bControl;
		bFromTransition = TRUE;

		if (--rTransition.nFrames == 0)
		{
			boolean bWasPress = !rTransition.bRelease;

			for (unsigned i = 1; i < s_nTransitionCount; i++)
			{
				s_Transition[i - 1] = s_Transition[i];
			}
			s_nTransitionCount--;

			if (bWasPress && s_nPressPending > 0)
			{
				s_nPressPending--;
			}
		}
	}

	if (nEvent < USB_KEYBOARD_MAX_DEVICES && s_Event[nEvent].bActive)
	{
		if (!bFromTransition)
		{
			nKeyCode = s_Event[nEvent].nKeyCode;
			bShift = s_Event[nEvent].bShift;
			bControl = s_Event[nEvent].bControl;

			if (s_bMenuWarmKeyHandled && nKeyCode == ATARI_KEY_WARMSTART)
			{
				nKeyCode = ATARI_KEY_NONE;
			}
		}

		bStart = s_Event[nEvent].bStart;
		bSelect = s_Event[nEvent].bSelect;
		bOption = s_Event[nEvent].bOption;
	}

	s_SpinLock.Release ();

	pState->key_code = nKeyCode;
	pState->shift = bShift ? 1 : 0;
	pState->control = bControl ? 1 : 0;
	pState->start = bStart ? 1 : 0;
	pState->select = bSelect ? 1 : 0;
	pState->option = bOption ? 1 : 0;
}

boolean CUSBAtariKeyboard::IsPresent (void)
{
	boolean bPresent = FALSE;

	s_SpinLock.Acquire ();

	unsigned nEvent = s_nLastEvent;
	if (nEvent < USB_KEYBOARD_MAX_DEVICES && s_Report[nEvent].bActive)
	{
		bPresent = TRUE;
	}

	s_SpinLock.Release ();

	return bPresent;
}

boolean CUSBAtariKeyboard::IsShiftControlDown (void)
{
	boolean bDown = FALSE;

	s_SpinLock.Acquire ();

	for (unsigned i = 0; i < USB_KEYBOARD_MAX_DEVICES; i++)
	{
		if (s_Report[i].bActive
		    && s_Report[i].bShift
		    && s_Report[i].bControl)
		{
			bDown = TRUE;
			break;
		}
	}

	s_SpinLock.Release ();

	return bDown;
}

/* ---------------------------------------------------------------------------
 * The OSD menu
 * ------------------------------------------------------------------------- */

boolean CUSBAtariKeyboard::ConsumeMenuRequest (void)
{
	/*
	 * The request is a latch set by the interrupt handler, so taking it
	 * under the lock means a request arriving while this runs is either
	 * taken now or left for the next call -- never lost, and never handed
	 * out twice.
	 */
	boolean bRequested = FALSE;

	s_SpinLock.Acquire ();

	if (s_bMenuRequest)
	{
		s_bMenuRequest = FALSE;
		bRequested = TRUE;
	}

	s_SpinLock.Release ();

	return bRequested;
}

boolean CUSBAtariKeyboard::ConsumeMenuKeyEvent (TMenuKeyEvent *pEvent)
{
	if (pEvent == 0)
	{
		return FALSE;
	}

	boolean bHaveEvent = FALSE;

	s_SpinLock.Acquire ();

	/*
	 * The queue is per keyboard.  Start with the one that last reported, but
	 * do not stop there: a keyboard can expose more than one HID interface,
	 * and the release of a key pressed on one interface can be reported by
	 * another slot.
	 */
	unsigned nFirst = s_nLastEvent < USB_KEYBOARD_MAX_DEVICES
			? s_nLastEvent : 0;

	if (s_bMenuActive)
	{
		for (unsigned i = 0; i < USB_KEYBOARD_MAX_DEVICES; i++)
		{
			unsigned nEvent = (nFirst + i) % USB_KEYBOARD_MAX_DEVICES;

			unsigned &rnHead = s_nMenuHead[nEvent];
			unsigned nTail = s_nMenuTail[nEvent];

			if (rnHead != nTail)
			{
				*pEvent = s_MenuQueue[nEvent][rnHead];
				rnHead = (rnHead + 1) % MenuQueueSize;
				bHaveEvent = TRUE;
				break;
			}
		}
	}

	s_SpinLock.Release ();

	return bHaveEvent;
}

/*
 * Queues one menu transition, including an optional printable character.
 * Caller holds s_SpinLock.
 */
void CUSBAtariKeyboard::QueueMenuEvent (unsigned nEvent, int nKey,
					boolean bPressed, boolean bShift,
					boolean bControl, char c)
{
	if (nEvent >= USB_KEYBOARD_MAX_DEVICES)
	{
		return;
	}

	unsigned &rnHead = s_nMenuHead[nEvent];
	unsigned &rnTail = s_nMenuTail[nEvent];
	unsigned nNext = (rnTail + 1) % MenuQueueSize;

	if (nNext == rnHead)
	{
		return;			/* full; keep the older events */
	}

	s_MenuQueue[nEvent][rnTail].nKey = nKey;
	s_MenuQueue[nEvent][rnTail].bPressed = bPressed;
	s_MenuQueue[nEvent][rnTail].bShift = bShift;
	s_MenuQueue[nEvent][rnTail].bControl = bControl;
	s_MenuQueue[nEvent][rnTail].c = c;
	rnTail = nNext;
}

/*
 * Queues one meta action for the kernel.
 *
 * Called from HandleReport(), whose callers already hold s_SpinLock.
 */
void CUSBAtariKeyboard::QueueMetaAction (TAtariMetaAction Action)
{
	switch (Action)
	{
	case AtariMetaQuickSave:
		s_nMetaPending |= 0x01;
		break;

	case AtariMetaQuickLoad:
		s_nMetaPending |= 0x02;
		break;

	case AtariMetaVolumeUp:
		s_nMetaPending |= 0x04;
		break;

	case AtariMetaVolumeDown:
		s_nMetaPending |= 0x08;
		break;

	case AtariMetaMonitor:
		s_nMetaPending |= 0x10;
		break;

	case AtariMetaFileManager:
		s_nMetaPending |= 0x20;
		break;

	case AtariMetaViewLog:
		s_nMetaPending |= 0x40;
		break;

	default:
		break;
	}
}

boolean CUSBAtariKeyboard::ConsumeMetaAction (TAtariMetaAction *pAction)
{
	if (pAction == 0)
	{
		return FALSE;
	}

	s_SpinLock.Acquire ();

	boolean bHaveAction = FALSE;

	if ((s_nMetaPending & 0x01) != 0)
	{
		s_nMetaPending &= ~0x01u;
		*pAction = AtariMetaQuickSave;
		bHaveAction = TRUE;
	}
	else if ((s_nMetaPending & 0x02) != 0)
	{
		s_nMetaPending &= ~0x02u;
		*pAction = AtariMetaQuickLoad;
		bHaveAction = TRUE;
	}
	else if ((s_nMetaPending & 0x04) != 0)
	{
		s_nMetaPending &= ~0x04u;
		*pAction = AtariMetaVolumeUp;
		bHaveAction = TRUE;
	}
	else if ((s_nMetaPending & 0x08) != 0)
	{
		s_nMetaPending &= ~0x08u;
		*pAction = AtariMetaVolumeDown;
		bHaveAction = TRUE;
	}
	else if ((s_nMetaPending & 0x10) != 0)
	{
		s_nMetaPending &= ~0x10u;
		*pAction = AtariMetaMonitor;
		bHaveAction = TRUE;
	}
	else if ((s_nMetaPending & 0x20) != 0)
	{
		s_nMetaPending &= ~0x20u;
		*pAction = AtariMetaFileManager;
		bHaveAction = TRUE;
	}
	else if ((s_nMetaPending & 0x40) != 0)
	{
		s_nMetaPending &= ~0x40u;
		*pAction = AtariMetaViewLog;
		bHaveAction = TRUE;
	}

	s_SpinLock.Release ();

	return bHaveAction;
}

/* ---------------------------------------------------------------------------
 * Settings from the OSD
 * ------------------------------------------------------------------------- */

void CUSBAtariKeyboard::SetNumpadAsCursor (boolean bEnabled)
{
	/* Read while a report is being handled; either value is harmless. */
	m_bNumpadAsCursor = bEnabled;
	s_bNumpadAsCursor = bEnabled;
}

void CUSBAtariKeyboard::SetMenuActive (boolean bActive)
{
	/*
	 * The kernel calls this every frame.  The queue cleanup below is only
	 * needed at the open/close transition; repeating it while the menu keeps
	 * the same state takes the report spinlock for nothing.
	 */
	if (m_bMenuActive == bActive)
	{
		return;
	}

	m_bMenuActive = bActive;

	/*
	 * GetState() reads the member; the interrupt handler, which has no
	 * object, reads the static mirror of it.
	 */
	s_bMenuActive = bActive;

	s_SpinLock.Acquire ();

	if (bActive)
	{
		/*
		 * The OSD owns the keyboard now.  Drop any meta action queued at the
		 * transition, so it cannot fire after the menu closes.
		 */
		s_nMetaPending = 0;
		ClearTransitions ();
	}

	if (!bActive)
	{
		/*
		 * Anything the menu did not take is stale.  Dropping it means a
		 * key pressed just as the menu closed is not replayed into the
		 * emulated machine afterwards.
		 */
		for (unsigned i = 0; i < USB_KEYBOARD_MAX_DEVICES; i++)
		{
			s_nMenuHead[i] = 0;
			s_nMenuTail[i] = 0;
		}
	}

	s_SpinLock.Release ();
}

void CUSBAtariKeyboard::SetTextInputActive (boolean bActive)
{
	/*
	 * The interrupt handler reads only the static mirror.  Queued text events
	 * already in the menu queue are harmless: the OSD ignores them outside the
	 * browser.
	 */
	s_bTextInputActive = bActive;
}

/* ---------------------------------------------------------------------------
 * The factory the kernel calls
 * ------------------------------------------------------------------------- */

/*
 * The object lives in function-local static storage, so there is no
 * allocation that could fail and the pointer stays valid for the life of the
 * program -- which is what the kernel expects, since it never deletes a
 * keyboard.
 *
 * A keyboard that turns up later is not a reason to return NULL: the kernel
 * treats NULL as fatal but a FALSE from Initialize() as a warning, so an
 * unusable or absent controller still gets an object that simply reports that
 * no keyboard is attached.
 *
 * The definition is wrapped in extern "C" to match the declaration in
 * keyboard.h, which is what the kernel calls through: the name must not be
 * mangled, or the link fails.
 */
extern "C" CAtariKeyboard *ATARI_CreateUSBKeyboard (CUSBHCIDevice *pUSBHCI)
{
	static CUSBAtariKeyboard Keyboard (pUSBHCI);

	return &Keyboard;
}
