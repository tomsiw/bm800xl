/*
 * usb_keymap.cpp -- parses usbkeys.cfg and resolves USB strokes to Atari
 * functions.  See usb_keymap.h for the model and docs/usbkeys.md for the file.
 *
 * The tables below are the whole of the emulator's built-in keyboard mapping,
 * as far as the remapping file is concerned: the USB key names it may use, and
 * the Atari function names with the stroke each one is bound to by default.
 * The default stroke is what rule 4 removes when a function is moved, so it has
 * to be here even though the built-in resolution itself lives in the keyboard
 * driver.
 */

#include "usb_keymap.h"

#include "atari_port.h"

#include <circle/logger.h>

#include <stdio.h>
#include <string.h>

static const char FromKeymap[] = "usbkeys";

/* ---------------------------------------------------------------------------
 * Small string helpers
 *
 * The C library here is newlib with no locale, so case folding is done by hand
 * rather than with toupper(): the file is ASCII and that is all that matters.
 * ------------------------------------------------------------------------- */

static char Upper (char c)
{
	return (c >= 'a' && c <= 'z') ? (char) (c - 'a' + 'A') : c;
}

static boolean EqualsIgnoreCase (const char *pA, const char *pB)
{
	while (*pA != '\0' && *pB != '\0')
	{
		if (Upper (*pA) != Upper (*pB))
		{
			return FALSE;
		}
		pA++;
		pB++;
	}

	return *pA == '\0' && *pB == '\0';
}

static boolean StartsWithIgnoreCase (const char *pText, const char *pPrefix)
{
	while (*pPrefix != '\0')
	{
		if (Upper (*pText) != Upper (*pPrefix))
		{
			return FALSE;
		}
		pText++;
		pPrefix++;
	}

	return TRUE;
}

static const char *SkipSpace (const char *p)
{
	while (*p == ' ' || *p == '\t')
	{
		p++;
	}

	return p;
}

/* Trims spaces, tabs and a CR from both ends, in place. */
static void Trim (char *p)
{
	char *pStart = p;
	while (*pStart == ' ' || *pStart == '\t')
	{
		pStart++;
	}

	if (pStart != p)
	{
		memmove (p, pStart, strlen (pStart) + 1);
	}

	char *pEnd = p + strlen (p);
	while (pEnd > p && (pEnd[-1] == ' ' || pEnd[-1] == '\t' || pEnd[-1] == '\r'))
	{
		pEnd--;
		*pEnd = '\0';
	}
}

/* ---------------------------------------------------------------------------
 * USB key names
 * ------------------------------------------------------------------------- */

struct TUsbName
{
	const char	*pName;
	u8		Usage;
};

static const TUsbName s_UsbNames[] =
{
	{ "SPACE",	0x2c },
	{ "RETURN",	0x28 },
	{ "ESCAPE",	0x29 },
	{ "BACKSPACE",	0x2a },
	{ "TAB",	0x2b },
	{ "CAPSLOCK",	0x39 },
	{ "NUMLOCK",	0x53 },
	{ "SCROLLLOCK",	0x47 },
	{ "INSERT",	0x49 },
	{ "DELETE",	0x4c },
	{ "HOME",	0x4a },
	{ "END",	0x4d },
	{ "PAGEUP",	0x4b },
	{ "PAGEDOWN",	0x4e },
	{ "UP",		0x52 },
	{ "DOWN",	0x51 },
	{ "LEFT",	0x50 },
	{ "RIGHT",	0x4f },
	{ "PRINTSCREEN", 0x46 },
	{ "PAUSE",	0x48 },
	{ "MENU",	0x65 },

	/* The function keys: F1 is 0x3a and they run in order to F12. */
	{ "F1",		0x3a },
	{ "F2",		0x3b },
	{ "F3",		0x3c },
	{ "F4",		0x3d },
	{ "F5",		0x3e },
	{ "F6",		0x3f },
	{ "F7",		0x40 },
	{ "F8",		0x41 },
	{ "F9",		0x42 },
	{ "F10",	0x43 },
	{ "F11",	0x44 },
	{ "F12",	0x45 },

	/* The keys that arrive in the modifier byte, not in the key array. */
	{ "CTRL",	USB_KEYMAP_KEY_CTRL },
	{ "SHIFT",	USB_KEYMAP_KEY_SHIFT },
	{ "ALT",	USB_KEYMAP_KEY_ALT },
	{ "LWIN",	USB_KEYMAP_KEY_LWIN },
	{ "RWIN",	USB_KEYMAP_KEY_RWIN },
	{ "WIN",	USB_KEYMAP_KEY_WIN },

	/* The keypad. */
	{ "NUM_0",	0x62 },
	{ "NUM_1",	0x59 },
	{ "NUM_2",	0x5a },
	{ "NUM_3",	0x5b },
	{ "NUM_4",	0x5c },
	{ "NUM_5",	0x5d },
	{ "NUM_6",	0x5e },
	{ "NUM_7",	0x5f },
	{ "NUM_8",	0x60 },
	{ "NUM_9",	0x61 },
	{ "NUM_DOT",	0x63 },
	{ "NUM_ENTER",	0x58 },
	{ "NUM_SLASH",	0x54 },
	{ "NUM_STAR",	0x55 },
	{ "NUM_MINUS",	0x56 },
	{ "NUM_PLUS",	0x57 },
};

/* \return The HID usage code for PNAME, or -1 if it is not a USB key name. */
static int UsbUsageForName (const char *pName)
{
	if (pName[0] == '\0')
	{
		return -1;
	}

	if (pName[1] == '\0')
	{
		char c = Upper (pName[0]);

		if (c >= 'A' && c <= 'Z')
		{
			return 0x04 + (c - 'A');
		}
		if (c >= '1' && c <= '9')
		{
			return 0x1e + (c - '1');
		}
		if (c == '0')
		{
			return 0x27;
		}

		/* The punctuation keys with an unshifted legend of their own. */
		switch (c)
		{
		case '\'':	return 0x34;
		case ',':	return 0x36;
		case '.':	return 0x37;
		case '/':	return 0x38;
		case ';':	return 0x33;
		case '[':	return 0x2f;
		case ']':	return 0x30;
		case '\\':	return 0x31;
		case '-':	return 0x2d;
		case '=':	return 0x2e;
		case '`':	return 0x35;

		default:	break;
		}

		return -1;
	}

	for (unsigned i = 0; i < sizeof s_UsbNames / sizeof s_UsbNames[0]; i++)
	{
		if (EqualsIgnoreCase (pName, s_UsbNames[i].pName))
		{
			return s_UsbNames[i].Usage;
		}
	}

	return -1;
}

/* ---------------------------------------------------------------------------
 * Atari function names
 * ------------------------------------------------------------------------- */

struct TFunction
{
	u8	Action;		/* TUsbKeyAction */
	int	Code;		/* UsbKeyActionKey */
	u8	DefUsage;	/* default stroke; 0 = none */
	u8	DefMods;
};

struct TFunctionName
{
	const char	*pName;
	u8		Action;
	int		Code;
	u8		DefUsage;
	u8		DefMods;
};

/*
 * Every named function.  Letters and digits are handled by code above, and the
 * Ctrl forms are derived, so they are not listed here.
 */
static const TFunctionName s_AtariNames[] =
{
	{ "SPACE",	UsbKeyActionKey, ATARI_KEY_SPACE,		0x2c, 0 },
	{ "RETURN",	UsbKeyActionKey, ATARI_KEY_RETURN,		0x28, 0 },
	{ "ESCAPE",	UsbKeyActionKey, ATARI_KEY_ESCAPE,		0x29, 0 },
	{ "BACKSPACE",	UsbKeyActionKey, ATARI_KEY_BACKSPACE,		0x2a, 0 },
	{ "TAB",	UsbKeyActionKey, ATARI_KEY_TAB,			0x2b, 0 },
	{ "HELP",	UsbKeyActionKey, ATARI_KEY_HELP,		0x3e, 0 },
	{ "START",	UsbKeyActionStart, 0,				0x3f, 0 },
	{ "SELECT",	UsbKeyActionSelect, 0,				0x40, 0 },
	{ "OPTION",	UsbKeyActionOption, 0,				0x41, 0 },
	{ "RESET",	UsbKeyActionKey, ATARI_KEY_WARMSTART,		0x43, 0 },
	{ "BREAK",	UsbKeyActionKey, ATARI_KEY_BREAK,		0x42, 0 },
	{ "INVERSE",	UsbKeyActionKey, ATARI_KEY_ATARI,		0x53, 0 },
	{ "CAPS",	UsbKeyActionKey, ATARI_KEY_CAPSTOGGLE,		0x39, 0 },
	/* Old name for the same base Caps key; kept for existing configs. */
	{ "CAPSTOGGLE",	UsbKeyActionKey, ATARI_KEY_CAPSTOGGLE,		0,    0 },
	/* Named for explicit bindings; F1..F4 have no default stroke. */
	{ "F1",		UsbKeyActionKey, ATARI_KEY_F1,			0,    0 },
	{ "F2",		UsbKeyActionKey, ATARI_KEY_F2,			0,    0 },
	{ "F3",		UsbKeyActionKey, ATARI_KEY_F3,			0,    0 },
	{ "F4",		UsbKeyActionKey, ATARI_KEY_F4,			0,    0 },
	{ "UP",		UsbKeyActionKey, ATARI_KEY_UP,			0x52, 0 },
	{ "DOWN",	UsbKeyActionKey, ATARI_KEY_DOWN,		0x51, 0 },
	{ "LEFT",	UsbKeyActionKey, ATARI_KEY_LEFT,		0x50, 0 },
	{ "RIGHT",	UsbKeyActionKey, ATARI_KEY_RIGHT,		0x4f, 0 },
	{ "INSERT",	UsbKeyActionKey, ATARI_KEY_INSERT_CHAR,		0x49, 0 },
	{ "INSERTLINE",	UsbKeyActionKey, ATARI_KEY_INSERT_LINE,		0x49, USB_KEYMAP_SHIFT },
	{ "DELETE",	UsbKeyActionKey, ATARI_KEY_DELETE_CHAR,		0x4c, 0 },
	{ "DELETELINE",	UsbKeyActionKey, ATARI_KEY_DELETE_LINE,		0x4c, USB_KEYMAP_SHIFT },
	{ "CLEAR",	UsbKeyActionKey, ATARI_KEY_CLEAR,		0x29, USB_KEYMAP_SHIFT },
	{ "SETTAB",	UsbKeyActionKey, ATARI_KEY_SETTAB,		0x2b, USB_KEYMAP_SHIFT },
	{ "CLEARTAB",	UsbKeyActionKey, ATARI_KEY_CLRTAB,		0x2b, USB_KEYMAP_CTRL },
	{ "SHIFT",	UsbKeyActionShiftLine, 0,			USB_KEYMAP_KEY_SHIFT, 0 },
	{ "CTRL",	UsbKeyActionCtrlLine, 0,			USB_KEYMAP_KEY_CTRL, 0 },
	{ "NONE",	UsbKeyActionNone, 0,				0,    0 },

	/*
	 * Emulator meta actions.  They have no default stroke, and F1..F4 are
	 * also unassigned by default; usbkeys.cfg can bind any of them.
	 */
	{ "META_QUICKSAVE", UsbKeyActionQuickSave, 0,		0,    0 },
	{ "META_QUICKLOAD", UsbKeyActionQuickLoad, 0,		0,    0 },
	{ "META_VOLUMEUP", UsbKeyActionVolumeUp, 0,		0,    0 },
	{ "META_VOLUMEDOWN", UsbKeyActionVolumeDown, 0,		0,    0 },
	{ "META_MONITOR", UsbKeyActionMonitor, 0,		0,    0 },
	{ "META_FILEMANAGER", UsbKeyActionFileManager, 0,	0,    0 },
	{ "META_VIEWLOG", UsbKeyActionViewLog, 0,		0,    0 },

	/*
	 * The joystick actions.
	 *
	 * Nothing is bound to these by default and nothing can be: a direction works
	 * only when usbkeys.cfg names it, which is the point -- a keyboard that is
	 * also a joystick should not start steering the moment the interface is
	 * selected.  The keyboard driver ignores them, so a stroke bound to one
	 * types nothing; the keyboard joystick driver reads them from the same
	 * reports.  Code is (port << 8) | bit.
	 */
	{ "JOY1_UP",	UsbKeyActionJoystick, USB_KEYMAP_JOY_UP,			0, 0 },
	{ "JOY1_DOWN",	UsbKeyActionJoystick, USB_KEYMAP_JOY_DOWN,		0, 0 },
	{ "JOY1_LEFT",	UsbKeyActionJoystick, USB_KEYMAP_JOY_LEFT,		0, 0 },
	{ "JOY1_RIGHT",	UsbKeyActionJoystick, USB_KEYMAP_JOY_RIGHT,		0, 0 },
	{ "JOY1_FIRE",	UsbKeyActionJoystick, USB_KEYMAP_JOY_FIRE,		0, 0 },
	{ "JOY2_UP",	UsbKeyActionJoystick, (1 << USB_KEYMAP_JOY_PORT_SHIFT) | USB_KEYMAP_JOY_UP,	0, 0 },
	{ "JOY2_DOWN",	UsbKeyActionJoystick, (1 << USB_KEYMAP_JOY_PORT_SHIFT) | USB_KEYMAP_JOY_DOWN,	0, 0 },
	{ "JOY2_LEFT",	UsbKeyActionJoystick, (1 << USB_KEYMAP_JOY_PORT_SHIFT) | USB_KEYMAP_JOY_LEFT,	0, 0 },
	{ "JOY2_RIGHT",	UsbKeyActionJoystick, (1 << USB_KEYMAP_JOY_PORT_SHIFT) | USB_KEYMAP_JOY_RIGHT,	0, 0 },
	{ "JOY2_FIRE",	UsbKeyActionJoystick, (1 << USB_KEYMAP_JOY_PORT_SHIFT) | USB_KEYMAP_JOY_FIRE,	0, 0 },
	{ "JOY_ONOFF",	UsbKeyActionJoyOnOff, 0,				0, 0 },

	/* Punctuation with a position of its own. */
	{ ",",		UsbKeyActionKey, ATARI_KEY_COMMA,		0x36, 0 },
	{ ".",		UsbKeyActionKey, ATARI_KEY_FULLSTOP,		0x37, 0 },
	{ "/",		UsbKeyActionKey, ATARI_KEY_SLASH,		0x38, 0 },
	{ ";",		UsbKeyActionKey, ATARI_KEY_SEMICOLON,		0x33, 0 },
	{ "-",		UsbKeyActionKey, ATARI_KEY_MINUS,		0x2d, 0 },
	{ "=",		UsbKeyActionKey, ATARI_KEY_EQUAL,		0x2e, 0 },
	{ "*",		UsbKeyActionKey, ATARI_KEY_ASTERISK,		0x34, 0 },
	{ "+",		UsbKeyActionKey, ATARI_KEY_PLUS,		0x57, 0 },
	{ "<",		UsbKeyActionKey, ATARI_KEY_LESS,		0x36, USB_KEYMAP_SHIFT },
	{ ">",		UsbKeyActionKey, ATARI_KEY_GREATER,		0x37, USB_KEYMAP_SHIFT },
	{ "[",		UsbKeyActionKey, ATARI_KEY_BRACKETLEFT,		0x2f, 0 },
	{ "]",		UsbKeyActionKey, ATARI_KEY_BRACKETRIGHT,	0x30, 0 },
	{ "\\",		UsbKeyActionKey, ATARI_KEY_BACKSLASH,		0x31, 0 },

	/* Shifted characters. */
	{ "!",		UsbKeyActionKey, ATARI_KEY_EXCLAMATION,		0x1e, USB_KEYMAP_SHIFT },
	{ "\"",		UsbKeyActionKey, ATARI_KEY_DBLQUOTE,		0x1f, USB_KEYMAP_SHIFT },
	{ "#",		UsbKeyActionKey, ATARI_KEY_HASH,		0x20, USB_KEYMAP_SHIFT },
	{ "$",		UsbKeyActionKey, ATARI_KEY_DOLLAR,		0x21, USB_KEYMAP_SHIFT },
	{ "%",		UsbKeyActionKey, ATARI_KEY_PERCENT,		0x22, USB_KEYMAP_SHIFT },
	{ "&",		UsbKeyActionKey, ATARI_KEY_AMPERSAND,		0x23, USB_KEYMAP_SHIFT },
	{ "'",		UsbKeyActionKey, ATARI_KEY_QUOTE,		0x24, USB_KEYMAP_SHIFT },
	{ "@",		UsbKeyActionKey, ATARI_KEY_AT,			0x25, USB_KEYMAP_SHIFT },
	{ "_",		UsbKeyActionKey, ATARI_KEY_UNDERSCORE,		0x2d, USB_KEYMAP_SHIFT },
	{ ":",		UsbKeyActionKey, ATARI_KEY_COLON,		0x33, USB_KEYMAP_SHIFT },
	{ "?",		UsbKeyActionKey, ATARI_KEY_QUESTION,		0x38, USB_KEYMAP_SHIFT },
	{ "^",		UsbKeyActionKey, ATARI_KEY_CIRCUMFLEX,		0x34, USB_KEYMAP_SHIFT },
	{ "|",		UsbKeyActionKey, ATARI_KEY_BAR,			0x2e, USB_KEYMAP_SHIFT },
	{ "LPAREN",	UsbKeyActionKey, ATARI_KEY_PARENLEFT,		0x26, USB_KEYMAP_SHIFT },
	{ "RPAREN",	UsbKeyActionKey, ATARI_KEY_PARENRIGHT,		0x27, USB_KEYMAP_SHIFT },
};

/* The Atari KBCODE of the digit keys, which are not sequential either. */
static const u16 s_DigitCodes[10] =
{
	0x32, 0x1f, 0x1e, 0x1a, 0x18, 0x1d, 0x1b, 0x33, 0x35, 0x30
};

/*
 * Resolves one Atari function name.
 *
 * PB_LETTER is set when the name is a bare letter, because a letter owns both
 * of its cases: rule 4 then removes its shifted stroke as well.
 */
static boolean ResolveAtariName (const char *pName, TFunction *pFunction,
				 boolean *pbLetter)
{
	if (pbLetter != 0)
	{
		*pbLetter = FALSE;
	}

	if (pName[0] == '\0' || pFunction == 0)
	{
		return FALSE;
	}

	/* A(CTRL_x): the Control function of anything else that names a key. */
	if (StartsWithIgnoreCase (pName, "CTRL_") && pName[5] != '\0')
	{
		TFunction Base;

		if (!ResolveAtariName (pName + 5, &Base, 0)
		    || Base.Action != UsbKeyActionKey)
		{
			return FALSE;
		}

		pFunction->Action = UsbKeyActionKey;
		pFunction->Code = Base.Code | 0x80;
		pFunction->DefUsage = Base.DefUsage;
		pFunction->DefMods = Base.DefMods | USB_KEYMAP_CTRL;

		return TRUE;
	}

	if (pName[1] == '\0')
	{
		char c = Upper (pName[0]);

		if (c >= 'A' && c <= 'Z')
		{
			pFunction->Action = UsbKeyActionKey;
			pFunction->Code = (int) ATARI_KeyCodeForLetter (c);
			pFunction->DefUsage = (u8) (0x04 + (c - 'A'));
			pFunction->DefMods = 0;

			if (pbLetter != 0)
			{
				*pbLetter = TRUE;
			}

			return TRUE;
		}

		if (c >= '0' && c <= '9')
		{
			int nDigit = c - '0';

			pFunction->Action = UsbKeyActionKey;
			pFunction->Code = s_DigitCodes[nDigit];
			pFunction->DefUsage =
				(u8) (nDigit == 0 ? 0x27 : 0x1e + (nDigit - 1));
			pFunction->DefMods = 0;

			return TRUE;
		}
	}

	for (unsigned i = 0; i < sizeof s_AtariNames / sizeof s_AtariNames[0]; i++)
	{
		if (EqualsIgnoreCase (pName, s_AtariNames[i].pName))
		{
			pFunction->Action = s_AtariNames[i].Action;
			pFunction->Code = s_AtariNames[i].Code;
			pFunction->DefUsage = s_AtariNames[i].DefUsage;
			pFunction->DefMods = s_AtariNames[i].DefMods;

			return TRUE;
		}
	}

	return FALSE;
}

/* ---------------------------------------------------------------------------
 * The table
 * ------------------------------------------------------------------------- */

CUSBKeyMap::CUSBKeyMap (void)
{
	Reset ();
}

CUSBKeyMap &CUSBKeyMap::Get (void)
{
	/*
	 * One map, in static storage, constructed on first use.
	 *
	 * It has to be shared: usbkeys.cfg is one file describing strokes, and both
	 * the keyboard and the keyboard joystick resolve strokes through it.  It is
	 * written once by Load() at start-up and only read afterwards, so a
	 * function-local static costs nothing at run time.
	 */
	static CUSBKeyMap Instance;

	return Instance;
}

unsigned CUSBKeyMap::CountJoystickMappings (int nPort) const
{
	unsigned nCount = 0;
	const TMapView &View = m_Full;

	for (unsigned i = 0; i < View.nBindings; i++)
	{
		if (View.Binding[i].Action != UsbKeyActionJoystick)
		{
			continue;
		}

		if ((View.Binding[i].Code >> USB_KEYMAP_JOY_PORT_SHIFT) == nPort)
		{
			nCount++;
		}
	}

	return nCount;
}

void CUSBKeyMap::Reset (void)
{
	m_Full.nBindings = 0;
	m_Full.nRemoved = 0;
	m_Keyboard.nBindings = 0;
	m_Keyboard.nRemoved = 0;

	BuildLookup (m_Full);
	BuildLookup (m_Keyboard);
}

unsigned CUSBKeyMap::FindViewBinding (const TMapBase &rMap,
				      unsigned nUsage, unsigned nMods)
{
	for (unsigned i = 0; i < rMap.nBindings; i++)
	{
		if (   rMap.Binding[i].Usage == nUsage
		    && rMap.Binding[i].Mods == nMods)
		{
			return rMap.Binding[i].nLine;
		}
	}

	return 0;
}

boolean CUSBKeyMap::AddViewBinding (TMapBase &rView, unsigned nUsage,
				    unsigned nMods, u8 Action, int Code,
				    unsigned nLine)
{
	for (unsigned i = 0; i < rView.nBindings; i++)
	{
		if (   rView.Binding[i].Usage == nUsage
		    && rView.Binding[i].Mods == nMods)
		{
			rView.Binding[i].Action = Action;
			rView.Binding[i].Code = Code;
			rView.Binding[i].nLine = nLine;

			return TRUE;
		}
	}

	if (rView.nBindings >= USB_KEYMAP_MAX_BINDINGS)
	{
		return FALSE;
	}

	rView.Binding[rView.nBindings].Usage = (u8) nUsage;
	rView.Binding[rView.nBindings].Mods = (u8) nMods;
	rView.Binding[rView.nBindings].Action = Action;
	rView.Binding[rView.nBindings].Code = Code;
	rView.Binding[rView.nBindings].nLine = nLine;
	rView.nBindings++;

	return TRUE;
}

void CUSBKeyMap::RemoveViewStroke (TMapBase &rView, unsigned nUsage,
				   unsigned nMods)
{
	for (unsigned i = 0; i < rView.nRemoved; i++)
	{
		if (   rView.Removed[i].Usage == nUsage
		    && rView.Removed[i].Mods == nMods)
		{
			return;
		}
	}

	if (rView.nRemoved >= USB_KEYMAP_MAX_REMOVED)
	{
		return;
	}

	rView.Removed[rView.nRemoved].Usage = (u8) nUsage;
	rView.Removed[rView.nRemoved].Mods = (u8) nMods;
	rView.nRemoved++;
}

boolean CUSBKeyMap::Resolve (unsigned nUsage, unsigned nMods,
			     TUsbKeyResult *pResult) const
{
	return ResolveTable (m_Full, nUsage, nMods, pResult);
}

boolean CUSBKeyMap::ResolveKeyboard (unsigned nUsage, unsigned nMods,
				     TUsbKeyResult *pResult) const
{
	return ResolveTable (m_Keyboard, nUsage, nMods, pResult);
}

void CUSBKeyMap::BuildLookup (TMapView &rView)
{
	for (unsigned nUsage = 0; nUsage < 256; nUsage++)
	{
		for (unsigned nMods = 0; nMods < 4; nMods++)
		{
			TLookup &Lookup = rView.Lookup[nUsage][nMods];

			Lookup.Code = 0;
			Lookup.Action = UsbKeyActionNone;
			Lookup.bFound = FALSE;
			Lookup.bExact = FALSE;

			/* Exact binding, then its plain-key fallback. */
			for (unsigned i = 0; i < rView.nBindings; i++)
			{
				if (   rView.Binding[i].Usage == nUsage
				    && rView.Binding[i].Mods == nMods)
				{
					Lookup.Code = rView.Binding[i].Code;
					Lookup.Action = rView.Binding[i].Action;
					Lookup.bFound = TRUE;
					Lookup.bExact = TRUE;
					break;
				}
			}

			if (!Lookup.bFound && nMods != 0)
			{
				for (unsigned i = 0; i < rView.nBindings; i++)
				{
					if (   rView.Binding[i].Usage == nUsage
					    && rView.Binding[i].Mods == 0)
					{
						Lookup.Code = rView.Binding[i].Code;
						Lookup.Action = rView.Binding[i].Action;
						Lookup.bFound = TRUE;
						Lookup.bExact = FALSE;
						break;
					}
				}
			}

			/*
			 * A stroke whose built-in binding rule 4 took away produces
			 * nothing.  A plain binding above still wins over this.
			 */
			if (!Lookup.bFound)
			{
				for (unsigned i = 0; i < rView.nRemoved; i++)
				{
					if (   rView.Removed[i].Usage == nUsage
					    && rView.Removed[i].Mods == nMods)
					{
						Lookup.Code = 0;
						Lookup.Action = UsbKeyActionNone;
						Lookup.bFound = TRUE;
						Lookup.bExact = TRUE;
						break;
					}
				}
			}
		}
	}
}

boolean CUSBKeyMap::ResolveTable (const TMapView &rView,
				  unsigned nUsage, unsigned nMods,
				  TUsbKeyResult *pResult)
{
	if (   pResult == 0 || nUsage > 255
	    || nMods > (USB_KEYMAP_SHIFT | USB_KEYMAP_CTRL | USB_KEYMAP_WIN))
	{
		return FALSE;
	}

	/*
	 * Windows combinations are not in the four-entry Shift/Ctrl lookup.
	 * They are rare, so scanning the small binding table while a Windows key
	 * is held avoids doubling the lookup tables.  The precedence matches
	 * BuildLookup: exact binding, plain-key fallback, removed stroke.
	 */
	if ((nMods & USB_KEYMAP_WIN) != 0)
	{
		if (nMods > (USB_KEYMAP_SHIFT | USB_KEYMAP_CTRL | USB_KEYMAP_WIN))
		{
			return FALSE;
		}
		for (unsigned i = 0; i < rView.nBindings; i++)
		{
			if (   rView.Binding[i].Usage == nUsage
			    && rView.Binding[i].Mods == nMods)
			{
				pResult->Action = rView.Binding[i].Action;
				pResult->Code = rView.Binding[i].Code;
				pResult->bExact = TRUE;
				return TRUE;
			}
		}
		for (unsigned i = 0; i < rView.nBindings; i++)
		{
			if (   rView.Binding[i].Usage == nUsage
			    && rView.Binding[i].Mods == 0)
			{
				pResult->Action = rView.Binding[i].Action;
				pResult->Code = rView.Binding[i].Code;
				pResult->bExact = FALSE;
				return TRUE;
			}
		}
		for (unsigned i = 0; i < rView.nRemoved; i++)
		{
			if (   rView.Removed[i].Usage == nUsage
			    && rView.Removed[i].Mods == nMods)
			{
				pResult->Action = UsbKeyActionNone;
				pResult->Code = 0;
				pResult->bExact = TRUE;
				return TRUE;
			}
		}
		return FALSE;
	}

	const TLookup &Lookup = rView.Lookup[nUsage][nMods];
	if (!Lookup.bFound)
	{
		return FALSE;
	}

	pResult->Action = Lookup.Action;
	pResult->Code = Lookup.Code;
	pResult->bExact = Lookup.bExact != 0;
	return TRUE;
}

/*
 * The display name for a HID usage, as usbkeys.cfg writes it.
 */
static const char *UsbNameForUsage (unsigned nUsage)
{
	for (unsigned i = 0; i < sizeof s_UsbNames / sizeof s_UsbNames[0]; i++)
	{
		if (s_UsbNames[i].Usage == nUsage)
		{
			return s_UsbNames[i].pName;
		}
	}

	return 0;
}

static boolean FormatShortcut (char *pName, unsigned nSize,
			       unsigned nUsage, unsigned nMods)
{
	const char *pKey = UsbNameForUsage (nUsage);
	if (pKey == 0 || pName == 0 || nSize == 0)
	{
		return FALSE;
	}

	snprintf (pName, nSize, "%s%s%s%s",
		  (nMods & USB_KEYMAP_SHIFT) != 0 ? "Shift+" : "",
		  (nMods & USB_KEYMAP_CTRL) != 0 ? "Ctrl+" : "",
		  (nMods & USB_KEYMAP_WIN) != 0 ? "Win+" : "",
		  pKey);

	return TRUE;
}

static boolean IsResetResult (const TUsbKeyResult &Result)
{
	return    Result.Action == UsbKeyActionKey
	       && Result.Code == ATARI_KEY_WARMSTART;
}

boolean CUSBKeyMap::GetResetShortcut (char *pName, unsigned nSize) const
{
	int nLast = -1;
	const TMapView &View = m_Full;

	for (unsigned i = 0; i < View.nBindings; i++)
	{
		if (   View.Binding[i].Action == UsbKeyActionKey
		    && View.Binding[i].Code == ATARI_KEY_WARMSTART)
		{
			nLast = (int) i;
		}
	}

	if (nLast >= 0)
	{
		/*
		 * A Shift+Reset binding is the power-cycle shortcut, not a warm
		 * reset.  The last assignment is the one the hint reports.
		 */
		if ((View.Binding[nLast].Mods & USB_KEYMAP_SHIFT) != 0)
		{
			return FALSE;
		}

		return FormatShortcut (pName, nSize, View.Binding[nLast].Usage,
				       View.Binding[nLast].Mods);
	}

	/* No remap: the built-in F10 still has to be the Reset key. */
	for (unsigned i = 0; i < sizeof s_AtariNames / sizeof s_AtariNames[0]; i++)
	{
		if (   s_AtariNames[i].Action != UsbKeyActionKey
		    || s_AtariNames[i].Code != ATARI_KEY_WARMSTART
		    || s_AtariNames[i].DefUsage == 0)
		{
			continue;
		}

		TUsbKeyResult Result;
		boolean bMapped = Resolve (s_AtariNames[i].DefUsage,
					   s_AtariNames[i].DefMods, &Result);
		if (   bMapped
		    && (   Result.Action != UsbKeyActionKey
			|| Result.Code != ATARI_KEY_WARMSTART))
		{
			return FALSE;
		}

		return FormatShortcut (pName, nSize, s_AtariNames[i].DefUsage,
				       s_AtariNames[i].DefMods);
	}

	return FALSE;
}

boolean CUSBKeyMap::GetPowerCycleShortcut (char *pName, unsigned nSize) const
{
	int nLast = -1;
	const TMapView &View = m_Full;

	for (unsigned i = 0; i < View.nBindings; i++)
	{
		if (   View.Binding[i].Action == UsbKeyActionKey
		    && View.Binding[i].Code == ATARI_KEY_WARMSTART)
		{
			nLast = (int) i;
		}
	}

	if (nLast >= 0)
	{
		unsigned nMods = View.Binding[nLast].Mods;
		if ((nMods & USB_KEYMAP_SHIFT) == 0)
		{
			nMods |= USB_KEYMAP_SHIFT;
		}

		/*
		 * A more specific binding on Shift+this stroke may take it away
		 * from Reset; the hint must not claim a power cycle that is now
		 * something else.
		 */
		TUsbKeyResult Result;
		boolean bMapped = Resolve (View.Binding[nLast].Usage, nMods, &Result);
		if (bMapped && !IsResetResult (Result))
		{
			return FALSE;
		}
		if (!bMapped)
		{
			return FALSE;
		}

		return FormatShortcut (pName, nSize, View.Binding[nLast].Usage, nMods);
	}

	for (unsigned i = 0; i < sizeof s_AtariNames / sizeof s_AtariNames[0]; i++)
	{
		if (   s_AtariNames[i].Action != UsbKeyActionKey
		    || s_AtariNames[i].Code != ATARI_KEY_WARMSTART
		    || s_AtariNames[i].DefUsage == 0)
		{
			continue;
		}

		TUsbKeyResult Result;
		boolean bMapped = Resolve (s_AtariNames[i].DefUsage,
					   s_AtariNames[i].DefMods | USB_KEYMAP_SHIFT,
					   &Result);
		if (bMapped && !IsResetResult (Result))
		{
			return FALSE;
		}

		return FormatShortcut (pName, nSize, s_AtariNames[i].DefUsage,
				       s_AtariNames[i].DefMods | USB_KEYMAP_SHIFT);
	}

	return FALSE;
}

/* ---------------------------------------------------------------------------
 * Parsing
 * ------------------------------------------------------------------------- */

/* Reads a name up to the closing ')' and trims it.  Advances *ppPast. */
static boolean ReadName (const char **ppPast, char *pName, unsigned nSize)
{
	const char *p = *ppPast;
	const char *pEnd = strchr (p, ')');
	unsigned nLength;

	if (pEnd == 0)
	{
		return FALSE;
	}

	nLength = (unsigned) (pEnd - p);
	if (nLength >= nSize)
	{
		nLength = nSize - 1;
	}

	memcpy (pName, p, nLength);
	pName[nLength] = '\0';
	Trim (pName);

	*ppPast = pEnd + 1;

	return TRUE;
}

/*
 * Parses one line.
 *
 * Grammar, with the spaces the format allows:
 *
 *     U ( [modifier + ...] key )  =  A ( function )
 *
 * A line that does not parse is reported with its number and skipped; the rest
 * of the file still applies.
 */
static void KeyMapError (CUSBKeyMap::TValidationError *pError,
			 unsigned nLine, const char *pMessage)
{
	if (pError != 0)
	{
		pError->nLine = nLine;
		snprintf (pError->Message, sizeof pError->Message, "%s",
			  pMessage);
	}
	else
	{
		CLogger::Get ()->Write (FromKeymap, LogWarning,
					"line %u: %s -- line ignored",
					nLine, pMessage);
	}
}

/*
 * Parses one line.
 *
 * Grammar, with the spaces the format allows:
 *
 *     U ( [modifier + ...] key )  =  A ( function )
 *
 * In runtime mode (P_ERROR == 0) a bad line is logged and skipped, leaving
 * the rest of the file in force.  In validation mode the first error is
 * returned without logging, and duplicates are rejected rather than resolved
 * by last-line-wins.
 */
boolean CUSBKeyMap::ParseLine (TMapBase &rMap, char *pLine, unsigned nLine,
			       TValidationError *pError)
{
	/* Drop a comment, but not a '#' inside U(...) or A(...). */
	int nDepth = 0;
	for (char *p = pLine; *p != '\0'; p++)
	{
		if (*p == '(')
		{
			nDepth++;
		}
		else if (*p == ')')
		{
			if (nDepth > 0)
			{
				nDepth--;
			}
		}
		else if (*p == '#' && nDepth == 0)
		{
			*p = '\0';
			break;
		}
	}

	Trim (pLine);

	if (pLine[0] == '\0')
	{
		return FALSE;
	}

	const char *p = SkipSpace (pLine);

	if (Upper (*p) != 'U')
	{
		KeyMapError (pError, nLine, "expected U(...) on the left");
		return FALSE;
	}

	p = SkipSpace (p + 1);
	if (*p != '(')
	{
		KeyMapError (pError, nLine, "expected U(...) on the left");
		return FALSE;
	}

	char Left[64];
	p++;					/* skip the '(' */
	if (!ReadName (&p, Left, sizeof Left) || Left[0] == '\0')
	{
		KeyMapError (pError, nLine, "U(...) is not closed");
		return FALSE;
	}

	p = SkipSpace (p);
	if (*p != '=')
	{
		KeyMapError (pError, nLine, "expected '=' after U(...)");
		return FALSE;
	}

	p = SkipSpace (p + 1);
	if (Upper (*p) != 'A')
	{
		KeyMapError (pError, nLine, "expected A(...) on the right");
		return FALSE;
	}

	p = SkipSpace (p + 1);
	if (*p != '(')
	{
		KeyMapError (pError, nLine, "expected A(...) on the right");
		return FALSE;
	}

	char Right[64];
	p++;					/* skip the '(' */
	if (!ReadName (&p, Right, sizeof Right) || Right[0] == '\0')
	{
		KeyMapError (pError, nLine, "A(...) is not closed");
		return FALSE;
	}

	p = SkipSpace (p);
	if (*p != '\0')
	{
		KeyMapError (pError, nLine, "text after the mapping");
		return FALSE;
	}

	/* Split the left side into modifiers and the key. */
	unsigned nMods = 0;
	char *pToken = Left;
	char *pPlus;

	while ((pPlus = strchr (pToken, '+')) != 0)
	{
		*pPlus = '\0';
		Trim (pToken);

		unsigned nBit = 0;
		if (EqualsIgnoreCase (pToken, "SHIFT"))
		{
			nBit = USB_KEYMAP_SHIFT;
		}
		else if (EqualsIgnoreCase (pToken, "CTRL"))
		{
			nBit = USB_KEYMAP_CTRL;
		}
		else if (   EqualsIgnoreCase (pToken, "ALT")
			 || EqualsIgnoreCase (pToken, "ALTGR"))
		{
			KeyMapError (pError, nLine,
				     "Alt is not a combination modifier");
			return FALSE;
		}
		else if (EqualsIgnoreCase (pToken, "WIN"))
		{
			nBit = USB_KEYMAP_WIN;
		}
		else if (   EqualsIgnoreCase (pToken, "LWIN")
			 || EqualsIgnoreCase (pToken, "RWIN"))
		{
			KeyMapError (pError, nLine,
				     "use Win for a Windows combination modifier");
			return FALSE;
		}
		else
		{
			char Reason[72];
			snprintf (Reason, sizeof Reason,
				  "unknown modifier \"%s\"", pToken);
			KeyMapError (pError, nLine, Reason);
			return FALSE;
		}

		if ((nMods & nBit) != 0)
		{
			KeyMapError (pError, nLine, "modifier used twice");
			return FALSE;
		}

		nMods |= nBit;
		pToken = pPlus + 1;
	}

	Trim (pToken);

	int nUsage = UsbUsageForName (pToken);
	if (nUsage < 0)
	{
		char Reason[72];
		snprintf (Reason, sizeof Reason,
			  "unknown USB key \"U(%s)\"", pToken);
		KeyMapError (pError, nLine, Reason);
		return FALSE;
	}

	if (nUsage == 0x45)			/* F12 */
	{
		KeyMapError (pError, nLine,
			     "U(F12) is the menu key and cannot be remapped");
		return FALSE;
	}

	/*
	 * Shift, Ctrl and Alt arrive in the modifier byte and are resolved as
	 * strokes of their own; a combination on one of them could never match.
	 */
	if (nUsage >= 0xE0 && nMods != 0)
	{
		KeyMapError (pError, nLine,
			     "a modifier key cannot be part of a combination");
		return FALSE;
	}

	TFunction Function;
	boolean bLetter = FALSE;

	if (!ResolveAtariName (Right, &Function, &bLetter))
	{
		char Reason[72];
		snprintf (Reason, sizeof Reason,
			  "unknown Atari function \"A(%s)\"", Right);
		KeyMapError (pError, nLine, Reason);
		return FALSE;
	}

	unsigned nPrevious = FindViewBinding (rMap, (unsigned) nUsage, nMods);
	if (nPrevious != 0)
	{
		if (pError != 0)
		{
			char Reason[72];
			snprintf (Reason, sizeof Reason,
				  "U(%s) is already assigned on line %u",
				  pToken, nPrevious);
			KeyMapError (pError, nLine, Reason);
			return FALSE;
		}

		CLogger::Get ()->Write (FromKeymap, LogWarning,
					"line %u: U(%s) was already bound on line %u "
					"-- the later line wins",
					nLine, pToken, nPrevious);
	}
	else if (rMap.nBindings >= USB_KEYMAP_MAX_BINDINGS)
	{
		char Reason[72];
		snprintf (Reason, sizeof Reason,
			  "no room for more than %u mappings",
			  USB_KEYMAP_MAX_BINDINGS);
		KeyMapError (pError, nLine, Reason);
		return FALSE;
	}

	/*
	 * Check removal capacity before adding the binding.  A validation pass
	 * must leave its draft unchanged when a line is rejected.
	 */
	if (Function.Action != UsbKeyActionNone && Function.DefUsage != 0)
	{
		unsigned nNeeded = bLetter ? 2 : 1;
		for (unsigned i = 0; i < nNeeded; i++)
		{
			unsigned nUsageToRemove = Function.DefUsage;
			unsigned nModsToRemove = Function.DefMods
						 | (i == 0 ? 0 : USB_KEYMAP_SHIFT);

			boolean bAlready = FALSE;
			for (unsigned j = 0; j < rMap.nRemoved; j++)
			{
				if (   rMap.Removed[j].Usage == nUsageToRemove
				    && rMap.Removed[j].Mods == nModsToRemove)
				{
					bAlready = TRUE;
					break;
				}
			}

			if (!bAlready
			    && rMap.nRemoved >= USB_KEYMAP_MAX_REMOVED)
			{
				char Reason[72];
				snprintf (Reason, sizeof Reason,
					  "no room for more than %u removed strokes",
					  USB_KEYMAP_MAX_REMOVED);
				KeyMapError (pError, nLine, Reason);
				return FALSE;
			}
		}
	}

	if (!AddViewBinding (rMap, (unsigned) nUsage, nMods,
			     Function.Action, Function.Code, nLine))
	{
		return FALSE;
	}

	/*
	 * Rule 4: the function has one home, and it has just moved.  A letter
	 * owns both of its cases; every other function has one stroke.
	 */
	if (Function.Action != UsbKeyActionNone && Function.DefUsage != 0)
	{
		RemoveViewStroke (rMap, Function.DefUsage, Function.DefMods);

		if (bLetter)
		{
			RemoveViewStroke (rMap, Function.DefUsage,
					  USB_KEYMAP_SHIFT);
		}
	}

	return TRUE;
}

boolean CUSBKeyMap::Validate (const char *pText,
			      TValidationError *pError) const
{
	if (pError != 0)
	{
		pError->nLine = 0;
		pError->Message[0] = '\0';
	}

	if (pText == 0)
	{
		return TRUE;
	}

	/*
	 * Only the binding and removal arrays are needed for validation.  The
	 * live map's lookup tables are deliberately not copied or rebuilt here.
	 */
	TMapBase Draft;
	Draft.nBindings = 0;
	Draft.nRemoved = 0;

	const char *p = pText;
	unsigned nLines = 0;

	while (*p != '\0')
	{
		const char *pEnd = p;
		while (*pEnd != '\0' && *pEnd != '\n')
		{
			pEnd++;
		}

		char Line[128];
		unsigned nLength = (unsigned) (pEnd - p);
		nLines++;

		if (nLength >= sizeof Line)
		{
			if (pError != 0)
			{
				pError->nLine = nLines;
				snprintf (pError->Message, sizeof pError->Message,
					  "line is longer than %u bytes",
					  (unsigned) sizeof Line - 1);
			}
			return FALSE;
		}

		memcpy (Line, p, nLength);
		Line[nLength] = '\0';

		p = (*pEnd == '\n') ? pEnd + 1 : pEnd;

		TValidationError LineError;
		LineError.nLine = nLines;
		LineError.Message[0] = '\0';

		if (!ParseLine (Draft, Line, nLines, &LineError)
		    && LineError.Message[0] != '\0')
		{
			if (pError != 0)
			{
				*pError = LineError;
			}
			return FALSE;
		}
	}

	return TRUE;
}

unsigned CUSBKeyMap::Load (const char *pPath, const char *pText)
{
	Reset ();

	if (pText == 0)
	{
		return 0;
	}

	unsigned nLines = 0;
	unsigned nApplied = 0;

	const char *p = pText;

	while (*p != '\0')
	{
		const char *pEnd = p;
		while (*pEnd != '\0' && *pEnd != '\n')
		{
			pEnd++;
		}

		char Line[128];
		unsigned nLength = (unsigned) (pEnd - p);

		if (nLength >= sizeof Line)
		{
			nLength = sizeof Line - 1;
		}

		memcpy (Line, p, nLength);
		Line[nLength] = '\0';

		p = (*pEnd == '\n') ? pEnd + 1 : pEnd;

		nLines++;

		if (ParseLine (m_Full, Line, nLines, 0))
		{
			nApplied++;
		}
	}

	/*
	 * The keyboard-only view contains all non-joystick bindings from the
	 * full map, with the same removals.  Rebuilding it from the finished
	 * full draft keeps the common parser out of the dual-view bookkeeping.
	 */
	m_Keyboard.nBindings = 0;
	m_Keyboard.nRemoved = m_Full.nRemoved;
	memcpy (m_Keyboard.Removed, m_Full.Removed,
		m_Full.nRemoved * sizeof (TStroke));

	for (unsigned i = 0; i < m_Full.nBindings; i++)
	{
		const TBinding &Binding = m_Full.Binding[i];

		if (   Binding.Action != UsbKeyActionJoystick
		    && Binding.Action != UsbKeyActionJoyOnOff)
		{
			AddViewBinding (m_Keyboard, Binding.Usage, Binding.Mods,
					Binding.Action, Binding.Code,
					Binding.nLine);
		}
	}

	BuildLookup (m_Full);
	BuildLookup (m_Keyboard);

	CLogger::Get ()->Write (FromKeymap, LogWarning,
				"%s: %u lines, %u mappings",
				pPath != 0 ? pPath : "usbkeys.cfg",
				nLines, nApplied);

	return nApplied;
}
