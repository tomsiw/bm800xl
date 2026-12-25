/*
 * usb_keymap_file.h -- shared text storage for usbkeys.cfg.
 *
 * The same 4096-byte buffer is used at start-up and by the OSD editor.  The
 * configured mapping itself lives elsewhere; the keyboard interrupt never
 * reads this text after Load() has returned.
 */

#ifndef ATARI_PI_USB_KEYMAP_FILE_H
#define ATARI_PI_USB_KEYMAP_FILE_H

#include <circle/types.h>

#include "usb_keymap.h"

#define USB_KEYMAP_FILE_NAME	"usbkeys.cfg"

struct TUsbKeyMapFileInfo
{
	boolean	bExists;
	boolean	bTooLarge;
	boolean	bHasNul;
	boolean	bReadError;
};

class CUSBKeyMapFile
{
public:
	static char *Text (void);

	/*
	 * Reads at most USB_KEYMAP_MAX_FILE bytes and NUL-terminates them.
	 * \return Bytes read; 0 for a missing/unreadable/empty file.  PB_INFO, when
	 *	   supplied, distinguishes those cases and flags an oversized file.
	 */
	static unsigned Load (const char *pPath, TUsbKeyMapFileInfo *pInfo);

	/* Writes text through a sibling staging file, then replaces the file. */
	static boolean Save (const char *pPath, unsigned nLength);
};

#endif
