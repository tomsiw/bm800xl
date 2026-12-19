/*
 * osd_chrome.h -- shared drawing primitives for the OSD screens.
 *
 * The menu and the file manager have different content and input models, but
 * they paint the same kind of interface: coloured bands with centred text,
 * rows with a selection bar, and left-aligned labels.  These helpers keep that
 * painting in one place while leaving all content, geometry and selection
 * decisions with the caller.
 */

#ifndef ATARI_PI_OSD_CHROME_H
#define ATARI_PI_OSD_CHROME_H

#include <circle/types.h>

#include "video_out.h"

struct TOsdTheme
{
	TAtariColor	Light;
	TAtariColor	Dark;
};

struct TOsdRect
{
	unsigned	X;
	unsigned	Y;
	unsigned	Width;
	unsigned	Height;
};

/*
 * The area an OSD screen owns.  For the current panel this is the centred
 * 900x480 rectangle; a different screen can replace it with the Atari picture
 * rectangle without changing the drawing helpers below.
 */
struct TOsdLayout
{
	TOsdRect	Viewport;
	unsigned	nLineHeight;
	unsigned	nRowPitch;
	unsigned	nHeaderHeight;
	unsigned	nFooterHeight;
	unsigned	nInset;
	unsigned	nHeaderInset;
};

struct TOsdBand
{
	TOsdRect	Rect;
	unsigned	Inset;
	TAtariColor	Background;
	TAtariColor	Text;
};

/*
 * A single list row.  Row.Height is the row pitch, not the height of the text:
 * the selection bar is inset from the cell in the same way as the menu's
 * existing rows.  The caller supplies the final colours because the menu's
 * current-row colours and the file manager's cursor/selection colours are
 * different by design.
 */
struct TOsdRow
{
	TOsdRect	Row;
	unsigned	TextInset;
	unsigned	BarMargin;
	const char     *pLabel;
	const char     *pValue;		/* optional second column */
	unsigned	ValueX;
	char		Shortcut;		/* optional inverse character, 0 = none */
	TAtariColor	Text;
	TAtariColor	ShortcutBackground;
	TAtariColor	RowBackground;		/* used when bClear is TRUE */
	TAtariColor	Highlight;
	boolean		bClear;
	boolean		bHighlight;
};

/*
 * Fills a band, vertically centres one or more text lines in it, and returns
 * the Y of the first line.  The caller can use that for menu shortcut
 * overlays.
 */
unsigned OsdDrawBand (CAtariVideoOut *pVideo, const TOsdBand &Band,
		      const char *const *ppLines, unsigned nLines);

/* Paints an optional clear/highlight area and the row's label/value text. */
void OsdDrawRow (CAtariVideoOut *pVideo, const TOsdRow &Row);

/* Font-width helpers shared by both screens. */
unsigned OsdTextColumns (CAtariVideoOut *pVideo, unsigned nPixels);
void OsdTruncateToWidth (CAtariVideoOut *pVideo, char *pText,
			 unsigned nPixels);
void OsdTruncate (char *pText, unsigned nMaxChars);

/* Scale a base-16px-font layout dimension for the active font variant. */
unsigned OsdScalePixels (unsigned nPixels, unsigned nLineHeight);

#endif
