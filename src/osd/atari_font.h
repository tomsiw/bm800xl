/*
 * atari_font.h -- the OSD's font.
 *
 * The Atari character set, 8x8 glyphs drawn at twice their size, compiled into
 * the kernel as data.  Nothing is read from a ROM at run time: the menu looks
 * the same whatever OS image is loaded and whatever state the machine is in.
 */

#ifndef ATARI_PI_ATARI_FONT_H
#define ATARI_PI_ATARI_FONT_H

#include <circle/font.h>

/// 16x16 glyphs for characters 0x1E..0x7F, for CAtariVideoOut::SetFont().
/// 0x1E and 0x1F are the up/down arrows used by the file browser.
extern const TFont AtariFont;

/*
 * Pick the largest integer glyph magnification (2, 3 or 4) whose fixed-grid
 * OSD panel (900x480 at scale 2) fits the Atari picture rectangle.  Scales 3
 * and 4 are generated from the 8x8 source shapes on first use.
 */
const TFont *SelectAtariFont (unsigned nPictureWidth, unsigned nPictureHeight);

#endif
