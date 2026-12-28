/*
 * command_history.cpp -- the Monitor console's recallable command history.
 */

#include "command_history.h"

#include <stdlib.h>
#include <string.h>

CMonitorHistory::CMonitorHistory (void)
:	m_pEntries (0),
	m_nFirst (0),
	m_nCount (0),
	m_nPos (0)
{
	m_Draft[0] = '\0';
}

CMonitorHistory::~CMonitorHistory (void)
{
	free (m_pEntries);
}

void CMonitorHistory::CopyField (char *pDestination, const char *pSource)
{
	if (pSource == 0)
	{
		pSource = "";
	}

	unsigned n = 0;
	while (pSource[n] != '\0' && n < MaxCommandLength)
	{
		pDestination[n] = pSource[n];
		n++;
	}
	pDestination[n] = '\0';
}

const char *CMonitorHistory::Entry (unsigned nBack) const
{
	unsigned nSlot = (m_nFirst + m_nCount - nBack) % MaxEntries;
	return m_pEntries + nSlot * (MaxCommandLength + 1);
}

void CMonitorHistory::Add (const char *pCommand)
{
	if (pCommand == 0 || pCommand[0] == '\0')
	{
		return;
	}

	if (m_pEntries == 0)
	{
		m_pEntries = (char *) malloc (MaxEntries * (MaxCommandLength + 1));
		if (m_pEntries == 0)
		{
			return;
		}
		m_nFirst = 0;
		m_nCount = 0;
	}

	unsigned nSlot;
	if (m_nCount < MaxEntries)
	{
		nSlot = (m_nFirst + m_nCount) % MaxEntries;
		m_nCount++;
	}
	else
	{
		nSlot = m_nFirst;
		m_nFirst = (m_nFirst + 1) % MaxEntries;
	}

	CopyField (m_pEntries + nSlot * (MaxCommandLength + 1), pCommand);
	ResetBrowsing ();
}

const char *CMonitorHistory::Up (const char *pCurrentInput)
{
	if (m_pEntries == 0 || m_nCount == 0)
	{
		return 0;
	}

	if (m_nPos == 0)
	{
		CopyField (m_Draft, pCurrentInput);
	}
	if (m_nPos < m_nCount)
	{
		m_nPos++;
	}
	return Entry (m_nPos);
}

const char *CMonitorHistory::Down (void)
{
	if (m_nPos == 0)
	{
		return 0;
	}
	m_nPos--;
	if (m_nPos == 0)
	{
		return m_Draft;
	}
	return Entry (m_nPos);
}

void CMonitorHistory::ResetBrowsing (void)
{
	m_nPos = 0;
	m_Draft[0] = '\0';
}

unsigned CMonitorHistory::Count (void) const
{
	return m_nCount;
}
