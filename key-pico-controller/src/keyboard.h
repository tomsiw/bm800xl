/*
 * keyboard.h -- Atari XL/XE keyboard matrix scanner and HID report builder.
 *
 * The Pico drives the eight matrix rows and reads the eight columns.  The
 * ribbon-order pin mapping is in keyboard.c; the key tables are in
 * keymap_xl.c and keymap_xe.c.
 */
#ifndef KEYBOARD_H
#define KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>

#define KEYBOARD_ROWS 8
#define KEYBOARD_COLS 8
#define KEYBOARD_CONSOLE_KEYS 4
#define KEYBOARD_HID_KEYS 6

/* One matrix cell.  A zero usage means "no key at this intersection". */
typedef struct
{
	uint8_t usage;
	uint8_t arrow_usage;
	uint8_t shift_usage;	/* used when the Atari SHIFT line is held */
	uint8_t control_usage;	/* used when the Atari CONTROL line is held */
	uint8_t flags;
	uint8_t control_flags;	/* flags for control_usage */
} key_def_t;

#define KEY_FLAG_FORCE_SHIFT	0x01
#define KEY_FLAG_HELP		0x02
#define KEY_FLAG_SHIFT_KEEP	0x04	/* shift_usage keeps the HID Shift line */

typedef struct
{
	uint8_t modifiers;
	uint8_t keycode[KEYBOARD_HID_KEYS];
} keyboard_report_t;

/* Select XL or XE from the GP20 strap and initialise the matrix pins. */
void keyboard_init (void);

/*
 * Scan and debounce once.  Call every few milliseconds.  Returns true when the
 * stable key state changed.
 */
bool keyboard_scan (void);

/*
 * Build a HID boot-keyboard report from the current stable state.  The caller
 * only sends it when the USB HID endpoint is ready.
 */
void keyboard_build_report (keyboard_report_t *pReport);

/*
 * True when the last scan found a matrix line stuck low with all rows high,
 * or a row that could not be driven high.  This is a wiring fault, not a key.
 */
bool keyboard_line_fault (void);

const char *keyboard_profile_name (void);

#endif
