/*
 * keyboard.c -- scan an Atari XL/XE keyboard matrix and turn it into a HID
 * keyboard report.
 *
 * The Pico sees the ribbon in physical order.  The two profiles below convert
 * that order back to the Atari OUT0..OUT7 / IN0..IN7 matrix lines; the key
 * tables then map a cell to the HID usage that the Pi's USB keyboard driver
 * expects.
 */
#include <hardware/gpio.h>
#include <pico/stdlib.h>
#include <pico/time.h>

#include <class/hid/hid.h>

#include <string.h>

#include "keyboard.h"

#define KEYBOARD_MODE_GPIO	20

typedef struct
{
	const char *name;
	uint8_t out_gpio[KEYBOARD_ROWS];
	uint8_t in_gpio[KEYBOARD_COLS];
	uint8_t console_gpio[KEYBOARD_CONSOLE_KEYS];
	uint8_t rsc_gpio;
	uint8_t shift_gpio;
	uint8_t control_gpio;
	uint8_t break_gpio;
	const key_def_t (*keymap)[KEYBOARD_COLS];
} keyboard_profile_t;

#define KEYBOARD_NO_PIN		0xFF

#define KEYBOARD_MODIFIER_SHIFT		0
#define KEYBOARD_MODIFIER_CONTROL	1
#define KEYBOARD_MODIFIER_BREAK		2

extern const key_def_t keymap_xl[KEYBOARD_ROWS][KEYBOARD_COLS];
extern const key_def_t keymap_xe[KEYBOARD_ROWS][KEYBOARD_COLS];

/*
 * Ribbon-order mapping.
 *
 * The keyboard's logical matrix runs opposite to the connector OUT/IN
 * numbering: logical ROW0 is physically OUT7 and logical COL0 is physically
 * IN7.  These arrays therefore map logical rows and columns back to the
 * ribbon-order GPIO pins.
 *
 * XL:
 *   GP0..GP7  = ribbon 1..8  (OUT1, OUT4, OUT6, OUT2, OUT7, OUT0, OUT3, OUT5)
 *   GP8..GP15 = ribbon 10..17 (IN4, IN6, IN2, IN7, IN5, IN1, IN0, IN3)
 *   GP16..19  = START, SELECT, OPTION, RESET
 *
 * XE:
 *   GP0..GP15 = ribbon 4..19 (IN6, OUT3, OUT5, OUT7, IN2, IN7, IN5, IN1,
 *                             OUT6, OUT1, OUT4, OUT2, IN3, IN0, OUT0, IN4)
 *   GP16..19  = START, SELECT, OPTION, RESET
 */
static const keyboard_profile_t s_ProfileXL =
{
	"XL",
	{ 4, 2, 7, 1, 6, 3, 0, 5 },
	{ 11, 9, 12, 8, 15, 10, 13, 14 },
	{ 16, 17, 18, 19 },
	21,	/* RSC: ribbon 9 */
	7,	/* SHIFT: OUT5, ribbon 8 */
	4,	/* CONTROL: OUT7, ribbon 5 */
	0,	/* BREAK: OUT1, ribbon 1 */
	keymap_xl
};

static const keyboard_profile_t s_ProfileXE =
{
	"XE",
	{ 3, 8, 2, 10, 1, 11, 9, 14 },
	{ 5, 0, 6, 15, 12, 4, 7, 13 },
	{ 16, 17, 18, 19 },
	21,	/* RSC: ribbon 20 */
	2,	/* SHIFT: OUT5, ribbon 6 (assumed) */
	3,	/* CONTROL: OUT7, ribbon 7 (assumed) */
	9,	/* BREAK: OUT1, ribbon 13 (assumed) */
	keymap_xe
};

static const keyboard_profile_t *s_pProfile;

static bool s_Raw[KEYBOARD_ROWS][KEYBOARD_COLS];
static bool s_Stable[KEYBOARD_ROWS][KEYBOARD_COLS];
static uint8_t s_Count[KEYBOARD_ROWS][KEYBOARD_COLS];

static bool s_ConsoleRaw[KEYBOARD_CONSOLE_KEYS];
static bool s_ConsoleStable[KEYBOARD_CONSOLE_KEYS];
static uint8_t s_ConsoleCount[KEYBOARD_CONSOLE_KEYS];

static bool s_ModifierRaw[3];
static bool s_ModifierStable[3];
static uint8_t s_ModifierCount[3];

static bool s_bLineFault;

static void InitializePinInput (uint8_t nPin)
{
	gpio_init (nPin);
	gpio_set_dir (nPin, GPIO_IN);
	gpio_pull_up (nPin);
}

void keyboard_init (void)
{
	InitializePinInput (KEYBOARD_MODE_GPIO);
	sleep_us (100);

	/* The XE harness pulls GP20 low; an open XL harness reads high. */
	s_pProfile = gpio_get (KEYBOARD_MODE_GPIO) ? &s_ProfileXL : &s_ProfileXE;

	for (unsigned nRow = 0; nRow < KEYBOARD_ROWS; nRow++)
	{
		uint8_t nPin = s_pProfile->out_gpio[nRow];
		gpio_init (nPin);
		gpio_set_dir (nPin, GPIO_OUT);
		gpio_put (nPin, 1);
	}

	for (unsigned nCol = 0; nCol < KEYBOARD_COLS; nCol++)
	{
		InitializePinInput (s_pProfile->in_gpio[nCol]);
	}

	for (unsigned nKey = 0; nKey < KEYBOARD_CONSOLE_KEYS; nKey++)
	{
		InitializePinInput (s_pProfile->console_gpio[nKey]);
	}

	InitializePinInput (s_pProfile->rsc_gpio);

	memset (s_Raw, 0, sizeof s_Raw);
	memset (s_Stable, 0, sizeof s_Stable);
	memset (s_Count, 0, sizeof s_Count);
	memset (s_ConsoleRaw, 0, sizeof s_ConsoleRaw);
	memset (s_ConsoleStable, 0, sizeof s_ConsoleStable);
	memset (s_ConsoleCount, 0, sizeof s_ConsoleCount);
	memset (s_ModifierRaw, 0, sizeof s_ModifierRaw);
	memset (s_ModifierStable, 0, sizeof s_ModifierStable);
	memset (s_ModifierCount, 0, sizeof s_ModifierCount);
	s_bLineFault = false;
}

static void ScanRaw (void)
{
	/*
	 * With every row HIGH, every column should be pulled HIGH too.  A column
	 * that is still LOW means a short to ground, a stuck input or a wrongly
	 * wired keyboard.  A row that cannot be driven HIGH means the same kind of
	 * fault on an output.
	 */
	s_bLineFault = false;

	for (unsigned nRow = 0; nRow < KEYBOARD_ROWS; nRow++)
	{
		gpio_put (s_pProfile->out_gpio[nRow], 1);
	}
	sleep_us (20);

	for (unsigned nRow = 0; nRow < KEYBOARD_ROWS; nRow++)
	{
		if (!gpio_get (s_pProfile->out_gpio[nRow]))
		{
			s_bLineFault = true;
		}
	}

	for (unsigned nCol = 0; nCol < KEYBOARD_COLS; nCol++)
	{
		if (!gpio_get (s_pProfile->in_gpio[nCol]))
		{
			s_bLineFault = true;
		}
	}

	for (unsigned nRow = 0; nRow < KEYBOARD_ROWS; nRow++)
	{
		gpio_put (s_pProfile->out_gpio[nRow], 0);
		sleep_us (5);

		for (unsigned nCol = 0; nCol < KEYBOARD_COLS; nCol++)
		{
			s_Raw[nRow][nCol] =
				!gpio_get (s_pProfile->in_gpio[nCol]);
		}

		gpio_put (s_pProfile->out_gpio[nRow], 1);

		/* Let the columns charge again before the next row is driven low. */
		sleep_us (5);
	}

	/*
	 * SHIFT, CONTROL and BREAK are separate switches whose common is RSC.
	 * The three signal pins are also matrix row outputs.  Stop driving those
	 * rows, pull them up, drive RSC LOW, read them, then restore the outputs.
	 */
	gpio_set_dir (s_pProfile->shift_gpio, GPIO_IN);
	gpio_pull_up (s_pProfile->shift_gpio);
	gpio_set_dir (s_pProfile->control_gpio, GPIO_IN);
	gpio_pull_up (s_pProfile->control_gpio);
	gpio_set_dir (s_pProfile->break_gpio, GPIO_IN);
	gpio_pull_up (s_pProfile->break_gpio);

	gpio_put (s_pProfile->rsc_gpio, 0);
	gpio_set_dir (s_pProfile->rsc_gpio, GPIO_OUT);
	sleep_us (20);

	s_ModifierRaw[KEYBOARD_MODIFIER_SHIFT] =
		!gpio_get (s_pProfile->shift_gpio);
	s_ModifierRaw[KEYBOARD_MODIFIER_CONTROL] =
		!gpio_get (s_pProfile->control_gpio);
	s_ModifierRaw[KEYBOARD_MODIFIER_BREAK] =
		!gpio_get (s_pProfile->break_gpio);

	gpio_set_dir (s_pProfile->rsc_gpio, GPIO_IN);
	gpio_pull_up (s_pProfile->rsc_gpio);

	gpio_set_dir (s_pProfile->shift_gpio, GPIO_OUT);
	gpio_put (s_pProfile->shift_gpio, 1);
	gpio_set_dir (s_pProfile->control_gpio, GPIO_OUT);
	gpio_put (s_pProfile->control_gpio, 1);
	gpio_set_dir (s_pProfile->break_gpio, GPIO_OUT);
	gpio_put (s_pProfile->break_gpio, 1);

	for (unsigned nKey = 0; nKey < KEYBOARD_CONSOLE_KEYS; nKey++)
	{
		s_ConsoleRaw[nKey] =
			!gpio_get (s_pProfile->console_gpio[nKey]);
	}
}

/*
 * Two consecutive scans must agree.  A change is reported on the second scan,
 * which is well beyond the bounce time of an Atari keyboard switch.
 */
static bool Debounce (bool bRaw, bool *pbStable, uint8_t *pCount)
{
	if (bRaw == *pbStable)
	{
		*pCount = 0;
		return false;
	}

	if (++*pCount < 2)
	{
		return false;
	}

	*pCount = 0;
	*pbStable = bRaw;
	return true;
}

bool keyboard_scan (void)
{
	bool bChanged = false;

	ScanRaw ();

	for (unsigned nRow = 0; nRow < KEYBOARD_ROWS; nRow++)
	{
		for (unsigned nCol = 0; nCol < KEYBOARD_COLS; nCol++)
		{
			if (Debounce (s_Raw[nRow][nCol], &s_Stable[nRow][nCol],
				      &s_Count[nRow][nCol]))
			{
				bChanged = true;
			}
		}
	}

	for (unsigned nKey = 0; nKey < 3; nKey++)
	{
		if (Debounce (s_ModifierRaw[nKey], &s_ModifierStable[nKey],
			      &s_ModifierCount[nKey]))
		{
			bChanged = true;
		}
	}

	for (unsigned nKey = 0; nKey < KEYBOARD_CONSOLE_KEYS; nKey++)
	{
		if (Debounce (s_ConsoleRaw[nKey], &s_ConsoleStable[nKey],
			      &s_ConsoleCount[nKey]))
		{
			bChanged = true;
		}
	}

	return bChanged;
}

static void AddKey (keyboard_report_t *pReport, uint8_t nUsage)
{
	if (nUsage == 0)
	{
		return;
	}

	for (unsigned i = 0; i < KEYBOARD_HID_KEYS; i++)
	{
		if (pReport->keycode[i] == nUsage)
		{
			return;
		}

		if (pReport->keycode[i] == 0)
		{
			pReport->keycode[i] = nUsage;
			return;
		}
	}
}

void keyboard_build_report (keyboard_report_t *pReport)
{
	memset (pReport, 0, sizeof *pReport);

	bool bShift = s_ModifierStable[KEYBOARD_MODIFIER_SHIFT];
	bool bControl = s_ModifierStable[KEYBOARD_MODIFIER_CONTROL];
	bool bHelp = s_Stable[2][1];
	bool bBreak = s_ModifierStable[KEYBOARD_MODIFIER_BREAK];

	/*
	 * SHIFT + HELP is the emulator's menu request.  Send F12 only, with no
	 * modifiers, so the Pi does not see a normal HELP press at the same time.
	 */
	if (bShift && bHelp)
	{
		pReport->keycode[0] = HID_KEY_F12;
		return;
	}

	uint8_t nModifiers = 0;
	if (bShift)
	{
		nModifiers |= KEYBOARD_MODIFIER_LEFTSHIFT;
	}
	if (bControl)
	{
		nModifiers |= KEYBOARD_MODIFIER_LEFTCTRL;
	}

	if (bBreak)
	{
		AddKey (pReport, HID_KEY_F9);
	}

	for (unsigned nRow = 0; nRow < KEYBOARD_ROWS; nRow++)
	{
		for (unsigned nCol = 0; nCol < KEYBOARD_COLS; nCol++)
		{
			if (!s_Stable[nRow][nCol])
			{
				continue;
			}

			const key_def_t *pKey = &s_pProfile->keymap[nRow][nCol];
			if (pKey->usage == 0)
			{
				continue;
			}

			/*
			 * The Atari cursor keys share the + * - = intersections and
			 * pull the CONTROL line low.  Send the HID arrow instead of the
			 * punctuation key, and drop CONTROL from the report.
			 */
			if (bControl && pKey->arrow_usage != 0)
			{
				AddKey (pReport, pKey->arrow_usage);
				nModifiers &= (uint8_t) ~KEYBOARD_MODIFIER_LEFTCTRL;
				continue;
			}

			/*
			 * A few matrix positions produce a different Atari function
			 * with SHIFT or CONTROL than the PC key would:
			 *
			 *   SHIFT+,  -> [        SHIFT+.  -> ]
			 *   SHIFT++  -> \        CONTROL+< -> Clear
			 *   CONTROL+> -> Insert
			 *
			 * The Pi's built-in USB map already has exact HID strokes for
			 * those functions, so send that stroke and remove the line
			 * modifier that would otherwise turn it into something else.
			 */
			uint8_t nUsage = pKey->usage;
			uint8_t nFlags = pKey->flags;

			if (bControl && pKey->control_usage != 0)
			{
				nUsage = pKey->control_usage;
				nFlags = pKey->control_flags;
				nModifiers &= (uint8_t) ~KEYBOARD_MODIFIER_LEFTCTRL;
				if (!(nFlags & KEY_FLAG_FORCE_SHIFT))
				{
					nModifiers &= (uint8_t) ~KEYBOARD_MODIFIER_LEFTSHIFT;
				}
			}
			else if (bShift && pKey->shift_usage != 0)
			{
				nUsage = pKey->shift_usage;
				if (!(pKey->flags & KEY_FLAG_SHIFT_KEEP))
				{
					nModifiers &= (uint8_t) ~KEYBOARD_MODIFIER_LEFTSHIFT;
				}
			}

			AddKey (pReport, nUsage);

			if (nFlags & KEY_FLAG_FORCE_SHIFT)
			{
				nModifiers |= KEYBOARD_MODIFIER_LEFTSHIFT;
			}
		}
	}

	if (s_ConsoleStable[0])
	{
		AddKey (pReport, HID_KEY_F6);	/* START */
	}
	if (s_ConsoleStable[1])
	{
		AddKey (pReport, HID_KEY_F7);	/* SELECT */
	}
	if (s_ConsoleStable[2])
	{
		AddKey (pReport, HID_KEY_F8);	/* OPTION */
	}
	if (s_ConsoleStable[3])
	{
		AddKey (pReport, HID_KEY_F10);	/* RESET */
	}

	pReport->modifiers = nModifiers;
}

const char *keyboard_profile_name (void)
{
	return s_pProfile != 0 ? s_pProfile->name : "?";
}

bool keyboard_line_fault (void)
{
	return s_bLineFault;
}
