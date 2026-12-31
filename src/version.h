/*
 * version.h -- the emulator's version.
 *
 * Change ATARI_VERSION for every new kernel image; the version is the build
 * identifier shown in the OSD and the boot log.  The OSD title adds the
 * leading "v".  The update compatibility code is separate: it lives in
 * src/update/updater.h.
 */

#ifndef ATARI_PI_VERSION_H
#define ATARI_PI_VERSION_H

#include "atari_port.h"

#define ATARI_OSD_NAME_XL	"BM800XL"
#define ATARI_OSD_NAME_XE	"BM130XE"
#define ATARI_VERSION		"1.3.29"

#define ATARI_OSD_TITLE_XL	ATARI_OSD_NAME_XL " v" ATARI_VERSION
#define ATARI_OSD_TITLE_XE	ATARI_OSD_NAME_XE " v" ATARI_VERSION

/*
 * The brand in every OSD header follows the emulated machine.  Both results
 * are string literals, so selecting one costs a single comparison when the
 * header is drawn; there is no formatting or allocation in the draw path.
 */
static inline const char *AtariOsdTitleForMachine (int nMachine)
{
	return nMachine == ATARI_MACHINE_XE
	     ? ATARI_OSD_TITLE_XE : ATARI_OSD_TITLE_XL;
}

#endif
