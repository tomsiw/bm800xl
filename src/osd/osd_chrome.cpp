/*
 * osd_chrome.cpp -- shared OSD drawing primitives.  See osd_chrome.h.
 */

#include "osd_chrome.h"

#include <string.h>

unsigned OsdTextColumns (CAtariVideoOut *pVideo, unsigned nPixels)
{
	unsigned nCharWidth = pVideo != 0 ? pVideo->GetTextWidth () : 8;
	if (nCharWidth == 0)
	{
		nCharWidth = 8;
	}

	return nPixels / nCharWidth;
}

void OsdTruncateToWidth (CAtariVideoOut *pVideo, char *pText,
			 unsigned nPixels)
{
	if (pText == 0)
	{
		return;
	}

	unsigned nMax = OsdTextColumns (pVideo, nPixels);
	if (strlen (pText) > nMax)
	{
		pText[nMax] = '\0';
	}
}

void OsdTruncate (char *pText, unsigned nMaxChars)
{
	if (pText != 0 && strlen (pText) > nMaxChars)
	{
		pText[nMaxChars] = '\0';
	}
}

unsigned OsdScalePixels (unsigned nPixels, unsigned nLineHeight)
{
	if (nLineHeight == 0)
	{
		return nPixels;
	}

	return nPixels * nLineHeight / 16;
}

unsigned OsdDrawBand (CAtariVideoOut *pVideo, const TOsdBand &Band,
		      const char *const *ppLines, unsigned nLines)
{
	if (pVideo == 0 || Band.Rect.Width == 0 || Band.Rect.Height == 0)
	{
		return Band.Rect.Y;
	}

	pVideo->DrawRect (Band.Rect.X, Band.Rect.Y, Band.Rect.Width,
			  Band.Rect.Height, Band.Background);

	unsigned nLineHeight = pVideo->GetTextHeight ();
	unsigned nBlockHeight = nLines * nLineHeight;
	unsigned nY = Band.Rect.Y
		    + (Band.Rect.Height > nBlockHeight
		       ? (Band.Rect.Height - nBlockHeight) / 2 : 0);

	for (unsigned i = 0; i < nLines; i++)
	{
		if (ppLines[i] != 0)
		{
			pVideo->DrawText (Band.Rect.X + Band.Inset, nY,
					  Band.Text, ppLines[i]);
		}
		nY += nLineHeight;
	}

	return Band.Rect.Y
	     + (Band.Rect.Height > nBlockHeight
		? (Band.Rect.Height - nBlockHeight) / 2 : 0);
}

void OsdDrawRow (CAtariVideoOut *pVideo, const TOsdRow &Row)
{
	if (pVideo == 0 || Row.pLabel == 0)
	{
		return;
	}

	unsigned nBarX = Row.Row.X + Row.BarMargin;
	unsigned nBarY = Row.Row.Y - Row.BarMargin / 2;
	unsigned nBarWidth = Row.Row.Width > Row.BarMargin * 2
			   ? Row.Row.Width - Row.BarMargin * 2 : 0;
	unsigned nBarHeight = Row.Row.Height > Row.BarMargin
			    ? Row.Row.Height - Row.BarMargin : 0;

	if (Row.bClear)
	{
		pVideo->DrawRect (nBarX, nBarY, nBarWidth, nBarHeight,
				  Row.RowBackground);
	}

	if (Row.bHighlight)
	{
		pVideo->DrawRect (nBarX, nBarY, nBarWidth, nBarHeight,
				  Row.Highlight);
	}

	unsigned nTextX = Row.Row.X + Row.TextInset;
	unsigned nShortcut = strlen (Row.pLabel);
	if (Row.Shortcut != 0)
	{
		for (unsigned i = 0; Row.pLabel[i] != '\0'; i++)
		{
			char a = Row.pLabel[i];
			char b = Row.Shortcut;

			if (a >= 'a' && a <= 'z') a = (char) (a - 'a' + 'A');
			if (b >= 'a' && b <= 'z') b = (char) (b - 'a' + 'A');

			if (a == b)
			{
				nShortcut = i;
				break;
			}
		}
	}

	unsigned nCharWidth = pVideo->GetTextWidth ();
	if (nCharWidth == 0)
	{
		nCharWidth = 8;
	}

	if (nShortcut < strlen (Row.pLabel))
	{
		if (nShortcut > 0)
		{
			char Prefix[256];
			unsigned nCopy = nShortcut < sizeof Prefix
				       ? nShortcut : sizeof Prefix - 1;
			memcpy (Prefix, Row.pLabel, nCopy);
			Prefix[nCopy] = '\0';
			pVideo->DrawText (nTextX, Row.Row.Y, Row.Text, Prefix);
		}

		unsigned nShortcutX = nTextX
				    + (unsigned) nShortcut * nCharWidth;
		pVideo->DrawInverseChar (nShortcutX, Row.Row.Y, Row.Text,
					 Row.ShortcutBackground,
					 Row.pLabel[nShortcut]);

		if (Row.pLabel[nShortcut + 1] != '\0')
		{
			pVideo->DrawText (nShortcutX + nCharWidth, Row.Row.Y,
					  Row.Text, Row.pLabel + nShortcut + 1);
		}
	}
	else
	{
		pVideo->DrawText (nTextX, Row.Row.Y, Row.Text, Row.pLabel);
	}

	if (Row.pValue != 0 && Row.pValue[0] != '\0')
	{
		pVideo->DrawText (Row.ValueX, Row.Row.Y, Row.Text, Row.pValue);
	}
}
