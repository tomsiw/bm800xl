/*
 * keymap_xe.c -- Atari 65XE/130XE matrix-to-HID table.
 *
 * The XE keyboard uses the same logical 8x8 key matrix as the XL; only the
 * ribbon pin order differs, and that is handled by the profile in keyboard.c.
 * Keep this table separate so a real XE-specific difference can be added
 * without changing the XL table.
 */
#include <class/hid/hid.h>

#include "keyboard.h"

#define K(usage)		{ usage, 0, 0 }
#define KS(usage)		{ usage, 0, KEY_FLAG_FORCE_SHIFT }
#define KA(usage, arrow)	{ usage, arrow, 0 }
#define KAS(usage, arrow)	{ usage, arrow, KEY_FLAG_FORCE_SHIFT }
#define KH(usage)		{ usage, 0, KEY_FLAG_HELP }
#define NONE			{ 0, 0, 0 }

const key_def_t keymap_xe[KEYBOARD_ROWS][KEYBOARD_COLS] =
{
	/* ROW0: L J ; F1 F2 K + * */
	{
		K (HID_KEY_L), K (HID_KEY_J), K (HID_KEY_SEMICOLON),
		K (HID_KEY_F1), K (HID_KEY_F2), K (HID_KEY_K),
		KAS (HID_KEY_EQUAL, HID_KEY_ARROW_LEFT),
		KA (HID_KEY_APOSTROPHE, HID_KEY_ARROW_RIGHT)
	},
	/* ROW1: O - P U Return I - = */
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
	/* ROW3: 4 SHIFT 3 6 Esc 5 2 1 */
	{
		K (HID_KEY_4), NONE, K (HID_KEY_3), K (HID_KEY_6),
		K (HID_KEY_ESCAPE), K (HID_KEY_5), K (HID_KEY_2),
		K (HID_KEY_1)
	},
	/* ROW4: , Space . N CONTROL M / Atari */
	{
		K (HID_KEY_COMMA), K (HID_KEY_SPACE), K (HID_KEY_PERIOD),
		K (HID_KEY_N), NONE, K (HID_KEY_M), K (HID_KEY_SLASH),
		K (HID_KEY_NUM_LOCK)
	},
	/* ROW5: R - E Y Tab T W Q */
	{
		K (HID_KEY_R), NONE, K (HID_KEY_E), K (HID_KEY_Y),
		K (HID_KEY_TAB), K (HID_KEY_T), K (HID_KEY_W),
		K (HID_KEY_Q)
	},
	/* ROW6: 9 - 0 7 Backspace 8 < > */
	{
		K (HID_KEY_9), NONE, K (HID_KEY_0), K (HID_KEY_7),
		K (HID_KEY_BACKSPACE), K (HID_KEY_8),
		KS (HID_KEY_COMMA), KS (HID_KEY_PERIOD)
	},
	/* ROW7: F H D BREAK Caps G S A */
	{
		K (HID_KEY_F), K (HID_KEY_H), K (HID_KEY_D), NONE,
		K (HID_KEY_CAPS_LOCK), K (HID_KEY_G), K (HID_KEY_S),
		K (HID_KEY_A)
	}
};
