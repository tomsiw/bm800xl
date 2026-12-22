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

#define ATARI_OSD_NAME		"BM800XL"
#define ATARI_VERSION		"1.1.18"

#define ATARI_OSD_TITLE		ATARI_OSD_NAME " v" ATARI_VERSION

#endif
