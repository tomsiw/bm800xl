/*
 * atr_create.h -- create empty cassette and disk images on the host volume.
 *
 * The disk formatters produce empty filesystems only.  They intentionally do
 * not write DOS system files or boot code.
 */
#ifndef ATARI_PI_ATR_CREATE_H
#define ATARI_PI_ATR_CREATE_H

#include <circle/types.h>

enum TAtrCreateFormat
{
	AtrCreateUnformatted = 0,
	AtrCreateMyDos,
	AtrCreateSparta
};

/* Creates an empty CAS image. */
boolean AtrCreateCassette (const char *pPath);

/*
 * Creates an ATR image of NSIZEKB (180 or 360) with the requested filesystem.
 * Returns FALSE if the file already exists or cannot be written.
 */
boolean AtrCreateDisk (const char *pPath, unsigned nSizeKB,
		       TAtrCreateFormat Format);

#endif
