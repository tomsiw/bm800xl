/*
 * command_line.cpp -- Monitor command-line splitting.
 */

#include "command_line.h"

#include <string.h>

static const char *SkipSpaces (const char *p)
{
	while (*p == ' ' || *p == '\t')
	{
		p++;
	}
	return p;
}

static char Upper (char c)
{
	return (c >= 'a' && c <= 'z') ? (char) (c - 'a' + 'A') : c;
}

static int IsMultiCharCommand (const char *pCommand)
{
	return strcmp (pCommand, "ASM") == 0
	    || strcmp (pCommand, "CLS") == 0
	    || strcmp (pCommand, "EDIT") == 0
	    || strcmp (pCommand, "QUIT") == 0;
}

static int OneCharCommandTakesArgs (char c)
{
	switch (Upper (c))
	{
	case 'B':
	case 'D':
	case 'E':
	case 'G':
	case 'I':
	case 'L':
	case 'R':
	case 'S':
	case 'T':
	case 'U':
	case '*':
		return 1;
	default:
		return 0;
	}
}

void MonitorSplitCommand (const char *pInput, char *pName,
			  unsigned nNameSize, const char **ppArgs)
{
	if (pInput == 0)
	{
		pInput = "";
	}
	if (pName == 0 || nNameSize == 0)
	{
		return;
	}

	const char *pStart = SkipSpaces (pInput);
	const char *p = pStart;
	unsigned n = 0;
	while (*p != '\0' && *p != ' ' && *p != '\t' && n + 1 < nNameSize)
	{
		pName[n++] = Upper (*p++);
	}
	pName[n] = '\0';
	const char *pArgs = SkipSpaces (p);

	if (n > 1 && !IsMultiCharCommand (pName))
	{
		if (OneCharCommandTakesArgs (pName[0]))
		{
			pName[1] = '\0';
			pArgs = SkipSpaces (pStart + 1);
		}
	}

	if (ppArgs != 0)
	{
		*ppArgs = pArgs;
	}
}
