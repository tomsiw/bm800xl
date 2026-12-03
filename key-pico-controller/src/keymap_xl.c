/*
 * keymap_xl.c -- Atari 600XL/800XL matrix-to-HID table.
 *
 * The matrix is the one documented in docs/keyboard-atari.md.  A cell holds the
 * HID usage that the Pi's existing USB keyboard driver maps back to the Atari
 * key at that position.  SHIFT, CONTROL and BREAK are not cells: they are the
 * reserved intersections R3C1, R4C4 and R7C3 and are handled by the scanner.
 */
#include <class/hid/hid.h>

#include "keyboard.h"

#define K(usage)		{ usage, 0, 0, 0, 0, 0 }
#define KS(usage)		{ usage, 0, 0, 0, KEY_FLAG_FORCE_SHIFT, 0 }
#define KA(usage, arrow)	{ usage, arrow, 0, 0, 0, 0 }
#define KAS(usage, arrow)	{ usage, arrow, 0, 0, KEY_FLAG_FORCE_SHIFT, 0 }
#define KSHIFT(usage, shifted)	{ usage, 0, shifted, 0, 0, 0 }
#define KASHIFT(usage, arrow, shifted) \
				{ usage, arrow, shifted, 0, 0, 0 }
#define KCTRL(usage, control, cflags) \
				{ usage, 0, 0, control, 0, cflags }
#define KCTRLS(usage, control) \
				{ usage, 0, 0, control, KEY_FLAG_FORCE_SHIFT, \
				  KEY_FLAG_FORCE_SHIFT }
#define KH(usage)		{ usage, 0, 0, 0, KEY_FLAG_HELP, 0 }
#define NONE			{ 0, 0, 0, 0, 0, 0 }

const key_def_t keymap_xl[KEYBOARD_ROWS][KEYBOARD_COLS] =
{
	/* ROW0: L J ; F1 F2 K + * */
	{
		K (HID_KEY_L), K (HID_KEY_J), K (HID_KEY_SEMICOLON),
		K (HID_KEY_F1), K (HID_KEY_F2), K (HID_KEY_K),
		KASHIFT (HID_KEY_KEYPAD_ADD, HID_KEY_ARROW_LEFT,
			 HID_KEY_BACKSLASH),
		KA (HID_KEY_APOSTROPHE, HID_KEY_ARROW_RIGHT)
	},
	/* ROW1: O - P U Return I - = (COL1 unused, COL6 is Atari "-") */
	{
		K (HID_KEY_O), NONE, K (HID_KEY_P), K (HID_KEY_U),
		K (HID_KEY_ENTER), K (HID_KEY_I),
		KA (HID_KEY_MINUS, HID_KEY_ARROW_UP),
		KA (HID_KEY_EQUAL, HID_KEY_ARROW_DOWN)
	},
	/* ROW2: V Help C F3 F4 B X Z */
	{
		K (HID_KEY_V), KH (HID_KEY_F5), K (HID_KEY_C),
		K (HID_KEY_F3), K (HID_KEY_F4), K (HID_KEY_B),
		K (HID_KEY_X), K (HID_KEY_Z)
	},
	/* ROW3: 4 SHIFT 3 6 Esc 5 2 1 (COL1 is reserved SHIFT) */
	{
		K (HID_KEY_4), NONE, K (HID_KEY_3), K (HID_KEY_6),
		K (HID_KEY_ESCAPE), K (HID_KEY_5), K (HID_KEY_2),
		K (HID_KEY_1)
	},
	/* ROW4: , Space . N CONTROL M / Atari (COL4 is reserved CONTROL) */
	{
		KSHIFT (HID_KEY_COMMA, HID_KEY_BRACKET_LEFT),
		K (HID_KEY_SPACE),
		KSHIFT (HID_KEY_PERIOD, HID_KEY_BRACKET_RIGHT),
		K (HID_KEY_N), NONE, K (HID_KEY_M), K (HID_KEY_SLASH),
		K (HID_KEY_NUM_LOCK)
	},
	/* ROW5: R - E Y Tab T W Q (COL1 unused) */
	{
		K (HID_KEY_R), NONE, K (HID_KEY_E), K (HID_KEY_Y),
		K (HID_KEY_TAB), K (HID_KEY_T), K (HID_KEY_W),
		K (HID_KEY_Q)
	},
	/* ROW6: 9 - 0 7 Backspace 8 < > (COL1 unused) */
	{
		K (HID_KEY_9), NONE, K (HID_KEY_0), K (HID_KEY_7),
		K (HID_KEY_BACKSPACE), K (HID_KEY_8),
		{ HID_KEY_COMMA, 0, HID_KEY_DELETE, HID_KEY_ESCAPE,
		  KEY_FLAG_FORCE_SHIFT | KEY_FLAG_SHIFT_KEEP,
		  KEY_FLAG_FORCE_SHIFT },
		{ HID_KEY_PERIOD, 0, HID_KEY_INSERT, HID_KEY_INSERT,
		  KEY_FLAG_FORCE_SHIFT | KEY_FLAG_SHIFT_KEEP, 0 }
	},
	/* ROW7: F H D BREAK Caps G S A (COL3 is reserved BREAK) */
	{
		K (HID_KEY_F), K (HID_KEY_H), K (HID_KEY_D), NONE,
		K (HID_KEY_CAPS_LOCK), K (HID_KEY_G), K (HID_KEY_S),
		K (HID_KEY_A)
	}
};
