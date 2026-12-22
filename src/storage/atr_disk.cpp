#include "atr_disk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ATR_HEADER_SIZE		16
#define ATR_MAX_IMAGE_SIZE	(32u * 1024 * 1024)
#define ATR_VTOC_SECTOR		360
#define ATR_DIR_FIRST		361
#define ATR_SPARTA_ENTRY_SIZE	23
#define ATR_DOS_ENTRY_SIZE	16

static unsigned Read16 (const u8 *p)
{
	return (unsigned) p[0] | ((unsigned) p[1] << 8);
}

static unsigned Read24 (const u8 *p)
{
	return (unsigned) p[0] | ((unsigned) p[1] << 8)
	       | ((unsigned) p[2] << 16);
}

static void CopyText (char *pDest, unsigned nSize, const char *pSource)
{
	if (nSize == 0)
	{
		return;
	}

	unsigned i = 0;
	while (pSource[i] != '\0' && i + 1 < nSize)
	{
		pDest[i] = pSource[i];
		i++;
	}
	pDest[i] = '\0';
}

static void FormatName (const u8 *pName, unsigned nNameSize, char *pOut,
			unsigned nOutSize)
{
	unsigned nBase = nNameSize >= 8 ? 8 : nNameSize;
	unsigned nExt = nNameSize > 8 ? nNameSize - 8 : 0;

	char Base[9];
	char Ext[4];
	unsigned b = 0;
	for (unsigned i = 0; i < nBase; i++)
	{
		char c = (char) pName[i];
		if (c != ' ' && c >= 32 && c < 127)
		{
			Base[b++] = c;
		}
	}
	Base[b] = '\0';

	unsigned e = 0;
	for (unsigned i = 0; i < nExt && i < 3; i++)
	{
		char c = (char) pName[nBase + i];
		if (c != ' ' && c >= 32 && c < 127)
		{
			Ext[e++] = c;
		}
	}
	Ext[e] = '\0';

	if (e != 0)
	{
		snprintf (pOut, nOutSize, "%s.%s", Base, Ext);
	}
	else
	{
		CopyText (pOut, nOutSize, Base);
	}
}

CAtrDisk::CAtrDisk (void)
:	m_pData (0),
	m_nDataSize (0),
	m_nSectorSize (0),
	m_nSectorCount (0),
	m_bSparta (FALSE),
	m_bDos25 (FALSE),
	m_bMyDos (FALSE),
	m_nRootMap (0),
	m_nTotalSectors (0),
	m_pEntries (0),
	m_nEntryCount (0),
	m_nEntryCapacity (0)
{
	m_Volume[0] = '\0';
}

CAtrDisk::~CAtrDisk (void)
{
	Close ();
}

void CAtrDisk::FreeData (void)
{
	delete[] m_pData;
	m_pData = 0;
	m_nDataSize = 0;
}

void CAtrDisk::FreeEntries (void)
{
	delete[] m_pEntries;
	m_pEntries = 0;
	m_nEntryCount = 0;
	m_nEntryCapacity = 0;
}

void CAtrDisk::Close (void)
{
	FreeEntries ();
	FreeData ();
	m_nSectorCount = 0;
	m_nSectorSize = 0;
	m_bSparta = FALSE;
	m_bMyDos = FALSE;
	m_bDos25 = FALSE;
	m_Volume[0] = '\0';
}

boolean CAtrDisk::ReadSector (unsigned nSector, u8 *pBuffer) const
{
	if (m_pData == 0 || nSector < 1 || nSector > m_nSectorCount)
	{
		return FALSE;
	}

	unsigned nOffset = (nSector - 1) * m_nSectorSize;
	memcpy (pBuffer, m_pData + nOffset, m_nSectorSize);
	return TRUE;
}

boolean CAtrDisk::LoadImage (const char *pPath)
{
	FIL File;
	if (f_open (&File, pPath, FA_READ) != FR_OK)
	{
		return FALSE;
	}

	FSIZE_t nFileSize = f_size (&File);
	if (nFileSize < 128 || nFileSize > ATR_MAX_IMAGE_SIZE)
	{
		f_close (&File);
		return FALSE;
	}

	u8 *pRaw = new u8[(unsigned) nFileSize];
	if (pRaw == 0)
	{
		f_close (&File);
		return FALSE;
	}

	UINT nRead = 0;
	boolean bOK = f_read (&File, pRaw, (UINT) nFileSize, &nRead) == FR_OK
		      && nRead == (UINT) nFileSize;
	f_close (&File);

	if (!bOK)
	{
		delete[] pRaw;
		return FALSE;
	}

	/*
	 * An ATR starts with its 16-byte header.  Everything else that is a
	 * plausible multiple of a sector size is treated as a raw XFD image.
	 * XFD has no header, so its geometry has to be inferred from the file
	 * size, exactly as Atari800 does.
	 */
	boolean bAtr = nFileSize >= ATR_HEADER_SIZE
		      && pRaw[0] == 0x96 && pRaw[1] == 0x02;

	unsigned nHeaderSize = 0;
	unsigned nImageData = 0;
	boolean bXfdLogicalBoot = FALSE;

	if (bAtr)
	{
		nHeaderSize = ATR_HEADER_SIZE;
		m_nSectorSize = Read16 (pRaw + 4);
		if (m_nSectorSize != 128 && m_nSectorSize != 256)
		{
			delete[] pRaw;
			return FALSE;
		}

		nImageData = (unsigned) pRaw[2] << 4
			   | (unsigned) pRaw[3] << 12
			   | (unsigned) pRaw[6] << 20;
		if (nImageData == 0)
		{
			delete[] pRaw;
			return FALSE;
		}

		if (m_nSectorSize == 256)
		{
			unsigned nRemainder = nImageData % 256;
			m_nSectorCount = nRemainder == 0
				       ? nImageData / 256
				       : (nImageData + 3 * 128) / 256;
		}
		else
		{
			m_nSectorCount = nImageData / 128;
		}
	}
	else
	{
		/*
		 * Single density XFD: 90 KB (720 sectors) or 130 KB (1040
		 * sectors), all sectors 128 bytes.  Anything larger is double
		 * density, where the first three sectors may be stored as 128-
		 * byte logical boot sectors or as 256-byte physical sectors.
		 */
		if (nFileSize <= 1040u * 128u)
		{
			if ((nFileSize & 0x7f) != 0)
			{
				delete[] pRaw;
				return FALSE;
			}
			m_nSectorSize = 128;
			m_nSectorCount = (unsigned) nFileSize / 128;
		}
		else
		{
			m_nSectorSize = 256;

			if (((unsigned) nFileSize & 0xff) == 0)
			{
				m_nSectorCount = (unsigned) nFileSize / 256;
			}
			else
			{
				bXfdLogicalBoot = TRUE;
				m_nSectorCount = ((unsigned) nFileSize + 3 * 128) / 256;

				/* Exactly three 128-byte boot sectors, then 256. */
				if ((unsigned) nFileSize
				    != 3 * 128 + (m_nSectorCount - 3) * 256)
				{
					delete[] pRaw;
					return FALSE;
				}
			}
		}
	}

	if (m_nSectorCount == 0 || m_nSectorCount > 65535)
	{
		delete[] pRaw;
		return FALSE;
	}

	m_nDataSize = m_nSectorCount * m_nSectorSize;
	m_pData = new u8[m_nDataSize];
	if (m_pData == 0)
	{
		delete[] pRaw;
		return FALSE;
	}
	memset (m_pData, 0, m_nDataSize);

	unsigned nFilePos = nHeaderSize;
	for (unsigned i = 0; i < m_nSectorCount; i++)
	{
		unsigned nChunk;
		unsigned nSource;

		if (bAtr)
		{
			nChunk = (m_nSectorSize == 256 && i < 3) ? 128
							       : m_nSectorSize;
			nSource = nFilePos;
			nFilePos += nChunk;
		}
		else if (m_nSectorSize == 128)
		{
			nChunk = 128;
			nSource = i * 128;
		}
		else if (!bXfdLogicalBoot)
		{
			nChunk = 256;
			nSource = i * 256;
		}
		else if (i < 3)
		{
			nChunk = 128;
			nSource = i * 128;
		}
		else
		{
			nChunk = 256;
			nSource = 3 * 128 + (i - 3) * 256;
		}

		if (nSource + nChunk > (unsigned) nFileSize)
		{
			break;
		}
		memcpy (m_pData + i * m_nSectorSize, pRaw + nSource, nChunk);
	}

	delete[] pRaw;
	return TRUE;
}

boolean CAtrDisk::AddEntry (const char *pName, const char *pParent,
			    const char *pPath, uint32_t nSize,
			    boolean bDirectory)
{
	if (m_nEntryCount >= ATR_MAX_ENTRIES)
	{
		return FALSE;
	}

	if (m_nEntryCount >= m_nEntryCapacity)
	{
		unsigned nCapacity = m_nEntryCapacity == 0 ? 64
							  : m_nEntryCapacity * 2;
		TAtrFileEntry *pNew = new TAtrFileEntry[nCapacity];
		if (pNew == 0)
		{
			return FALSE;
		}
		if (m_pEntries != 0)
		{
			memcpy (pNew, m_pEntries,
				sizeof (TAtrFileEntry) * m_nEntryCount);
			delete[] m_pEntries;
		}
		m_pEntries = pNew;
		m_nEntryCapacity = nCapacity;
	}

	TAtrFileEntry &Entry = m_pEntries[m_nEntryCount++];
	CopyText (Entry.Name, sizeof Entry.Name, pName);
	CopyText (Entry.Path, sizeof Entry.Path, pPath);
	CopyText (Entry.Parent, sizeof Entry.Parent, pParent);
	Entry.Size = nSize;
	Entry.bDirectory = bDirectory;
	return TRUE;
}

u8 *CAtrDisk::ReadMapData (unsigned nMapSector, unsigned *pLength) const
{
	unsigned nCapacity = 4096;
	unsigned nLength = 0;
	u8 *pData = new u8[nCapacity];
	if (pData == 0)
	{
		return 0;
	}

	unsigned nVisited[256];
	unsigned nVisits = 0;
	unsigned nMap = nMapSector;

	while (nMap != 0)
	{
		if (nMap > m_nSectorCount || nVisits >= 256)
		{
			break;
		}

		boolean bSeen = FALSE;
		for (unsigned i = 0; i < nVisits; i++)
		{
			if (nVisited[i] == nMap)
			{
				bSeen = TRUE;
				break;
			}
		}
		if (bSeen)
		{
			break;
		}
		nVisited[nVisits++] = nMap;

		u8 Map[256];
		if (!ReadSector (nMap, Map))
		{
			break;
		}

		for (unsigned nOffset = 4; nOffset + 1 < m_nSectorSize;
		     nOffset += 2)
		{
			unsigned nData = Read16 (Map + nOffset);
			if (nData == 0)
			{
				break;
			}
			if (nData > m_nSectorCount)
			{
				continue;
			}

			if (nLength + m_nSectorSize > nCapacity)
			{
				unsigned nNewCapacity = nCapacity * 2;
				if (nNewCapacity > ATR_MAX_IMAGE_SIZE)
				{
					delete[] pData;
					return 0;
				}
				u8 *pNew = new u8[nNewCapacity];
				if (pNew == 0)
				{
					delete[] pData;
					return 0;
				}
				memcpy (pNew, pData, nLength);
				delete[] pData;
				pData = pNew;
				nCapacity = nNewCapacity;
			}

			u8 Sector[256];
			if (ReadSector (nData, Sector))
			{
				memcpy (pData + nLength, Sector, m_nSectorSize);
				nLength += m_nSectorSize;
			}
		}

		nMap = Read16 (Map);
	}

	*pLength = nLength;
	return pData;
}

void CAtrDisk::ParseSpartaDirectory (unsigned nMap, const char *pParent,
				     const char *pPrefix, unsigned nDepth)
{
	if (nDepth > 8 || nMap == 0)
	{
		return;
	}

	unsigned nLength = 0;
	u8 *pData = ReadMapData (nMap, &nLength);
	if (pData == 0)
	{
		return;
	}

	for (unsigned nOffset = ATR_SPARTA_ENTRY_SIZE;
	     nOffset + ATR_SPARTA_ENTRY_SIZE <= nLength;
	     nOffset += ATR_SPARTA_ENTRY_SIZE)
	{
		u8 Flags = pData[nOffset];
		if (Flags == 0)
		{
			break;
		}
		if ((Flags & 0x08) == 0 || (Flags & 0x10) != 0)
		{
			continue;
		}

		boolean bDirectory = (Flags & 0x20) != 0;
		unsigned nSubMap = Read16 (pData + nOffset + 1);
		unsigned nSize = Read24 (pData + nOffset + 3);
		char Name[ATR_NAME_MAX];
		FormatName (pData + nOffset + 6, 11, Name, sizeof Name);
		if (Name[0] == '\0')
		{
			continue;
		}

		char Path[ATR_PATH_MAX];
		if (pPrefix != 0 && pPrefix[0] != '\0')
		{
			snprintf (Path, sizeof Path, "%s/%s", pPrefix, Name);
		}
		else
		{
			CopyText (Path, sizeof Path, Name);
		}

		AddEntry (Name, pParent, Path, nSize, bDirectory);

		if (bDirectory)
		{
			char ChildParent[ATR_PATH_MAX];
			CopyText (ChildParent, sizeof ChildParent, Path);
			ParseSpartaDirectory (nSubMap, ChildParent, Path, nDepth + 1);
		}
	}

	delete[] pData;
}

boolean CAtrDisk::ParseSparta (void)
{
	u8 Boot[256];
	if (!ReadSector (1, Boot) || Boot[7] != 0x80)
	{
		return FALSE;
	}

	m_bSparta = TRUE;
	m_nRootMap = Read16 (Boot + 9);
	m_nTotalSectors = Read16 (Boot + 11);
	if (m_nRootMap < 2 || m_nRootMap > m_nSectorCount)
	{
		return FALSE;
	}

	char Volume[9];
	unsigned v = 0;
	for (unsigned i = 0; i < 8; i++)
	{
		u8 c = Boot[22 + i];
		if (c >= 32 && c < 127)
		{
			Volume[v++] = (char) c;
		}
	}
	Volume[v] = '\0';
	while (v > 0 && Volume[v - 1] == ' ')
	{
		Volume[--v] = '\0';
	}
	CopyText (m_Volume, sizeof m_Volume, Volume);

	ParseSpartaDirectory (m_nRootMap, "", "", 0);

	/* An empty root directory is a valid, freshly formatted disk. */
	return TRUE;
}

boolean CAtrDisk::ParseDos2 (void)
{
	u8 Vtoc[256];
	if (!ReadSector (ATR_VTOC_SECTOR, Vtoc))
	{
		return FALSE;
	}

	unsigned nSignature = Vtoc[0];
	if (nSignature < 1 || nSignature >= 0x80)
	{
		return FALSE;
	}

	m_bDos25 = m_nSectorCount > 943;
	m_bMyDos = nSignature > 2;

	for (unsigned nSector = ATR_DIR_FIRST;
	     nSector < ATR_DIR_FIRST + 8 && nSector <= m_nSectorCount;
	     nSector++)
	{
		u8 Dir[256];
		if (!ReadSector (nSector, Dir))
		{
			break;
		}

		for (unsigned nOffset = 0; nOffset + ATR_DOS_ENTRY_SIZE <= m_nSectorSize;
		     nOffset += ATR_DOS_ENTRY_SIZE)
		{
			u8 Flags = Dir[nOffset];
			if (Flags == 0)
			{
				return m_nEntryCount != 0;
			}
			if ((Flags & 0x40) == 0 || (Flags & 0x80) != 0)
			{
				continue;
			}

			char Name[ATR_NAME_MAX];
			FormatName (Dir + nOffset + 5, 11, Name, sizeof Name);
			if (Name[0] == '\0')
			{
				continue;
			}

			unsigned nSectors = Read16 (Dir + nOffset + 1);
			unsigned nStart = Read16 (Dir + nOffset + 3);
			boolean bDirectory = (Flags & 0x10) != 0;

			uint32_t nSize = 0;
			if (!bDirectory && nStart != 0 && nStart <= m_nSectorCount)
			{
				/* Follow the first sector's byte count is not the whole
				 * size; estimate from the sector count for display. */
				nSize = nSectors * (m_nSectorSize - 3);
			}

			AddEntry (Name, "", Name, nSize, bDirectory);
		}
	}

	/* An empty root directory is a valid, freshly formatted disk. */
	return TRUE;
}

boolean CAtrDisk::DetectFilesystem (void)
{
	u8 Boot[256];
	if (ReadSector (1, Boot) && Boot[7] == 0x80)
	{
		return ParseSparta ();
	}
	return ParseDos2 ();
}

boolean CAtrDisk::Open (const char *pPath)
{
	Close ();

	if (!LoadImage (pPath))
	{
		Close ();
		return FALSE;
	}

	if (!DetectFilesystem ())
	{
		Close ();
		return FALSE;
	}

	return TRUE;
}

const TAtrFileEntry *CAtrDisk::GetEntry (unsigned nIndex) const
{
	if (nIndex >= m_nEntryCount)
	{
		return 0;
	}
	return &m_pEntries[nIndex];
}

const TAtrFileEntry *CAtrDisk::FindEntry (const char *pPath) const
{
	for (unsigned i = 0; i < m_nEntryCount; i++)
	{
		if (strcmp (m_pEntries[i].Path, pPath) == 0)
		{
			return &m_pEntries[i];
		}
	}
	return 0;
}

boolean CAtrDisk::List (const char *pDirectory, unsigned *pIndices,
			unsigned nMax, unsigned *pCount) const
{
	unsigned nCount = 0;
	for (unsigned i = 0; i < m_nEntryCount; i++)
	{
		if (strcmp (m_pEntries[i].Parent, pDirectory) != 0)
		{
			continue;
		}
		if (nCount < nMax)
		{
			pIndices[nCount] = i;
		}
		nCount++;
	}

	if (pCount != 0)
	{
		*pCount = nCount;
	}
	return TRUE;
}

boolean CAtrDisk::ExtractDos2 (const TAtrFileEntry *pEntry, u8 **ppData,
			       unsigned *pLength) const
{
	if (pEntry == 0 || pEntry->bDirectory)
	{
		return FALSE;
	}

	unsigned nCapacity = 4096;
	unsigned nLength = 0;
	u8 *pOut = new u8[nCapacity];
	if (pOut == 0)
	{
		return FALSE;
	}

	/* Locate the directory entry again to recover its start sector. */
	unsigned nStart = 0;
	unsigned nSector = 0;
	unsigned nVisits = 0;
	unsigned nVisited[1024];
	boolean bMyDosLarge = m_bMyDos && m_nSectorCount > 1023;

	for (unsigned nSector = ATR_DIR_FIRST;
	     nSector < ATR_DIR_FIRST + 8 && nSector <= m_nSectorCount;
	     nSector++)
	{
		u8 Dir[256];
		if (!ReadSector (nSector, Dir))
		{
			break;
		}
		for (unsigned nOffset = 0; nOffset + ATR_DOS_ENTRY_SIZE <= m_nSectorSize;
		     nOffset += ATR_DOS_ENTRY_SIZE)
		{
			u8 Flags = Dir[nOffset];
			if (Flags == 0)
			{
				goto done;
			}
			if ((Flags & 0x40) == 0 || (Flags & 0x80) != 0)
			{
				continue;
			}
			char Name[ATR_NAME_MAX];
			FormatName (Dir + nOffset + 5, 11, Name, sizeof Name);
			if (strcmp (Name, pEntry->Name) == 0)
			{
				nStart = Read16 (Dir + nOffset + 3);
				goto found;
			}
		}
	}

found:
	if (nStart == 0)
	{
		delete[] pOut;
		return FALSE;
	}

	nSector = nStart;
	while (nSector != 0)
	{
		if (nSector > m_nSectorCount || nVisits >= 1024)
		{
			break;
		}
		boolean bSeen = FALSE;
		for (unsigned i = 0; i < nVisits; i++)
		{
			if (nVisited[i] == nSector)
			{
				bSeen = TRUE;
				break;
			}
		}
		if (bSeen)
		{
			break;
		}
		nVisited[nVisits++] = nSector;

		u8 Sector[256];
		if (!ReadSector (nSector, Sector))
		{
			break;
		}

		unsigned nLinkOffset = m_nSectorSize - 3;
		unsigned nBytes = Sector[nLinkOffset + 2];
		if (nBytes > nLinkOffset)
		{
			nBytes = nLinkOffset;
		}

		if (nLength + nBytes > nCapacity)
		{
			unsigned nNewCapacity = nCapacity * 2;
			if (nNewCapacity > ATR_MAX_IMAGE_SIZE)
			{
				delete[] pOut;
				return FALSE;
			}
			u8 *pNew = new u8[nNewCapacity];
			if (pNew == 0)
			{
				delete[] pOut;
				return FALSE;
			}
			memcpy (pNew, pOut, nLength);
			delete[] pOut;
			pOut = pNew;
			nCapacity = nNewCapacity;
		}

		memcpy (pOut + nLength, Sector, nBytes);
		nLength += nBytes;

		unsigned nLink = ((unsigned) Sector[nLinkOffset] << 8)
			       | Sector[nLinkOffset + 1];
		nSector = bMyDosLarge ? nLink : (nLink & 0x3FF);
	}

done:
	*ppData = pOut;
	*pLength = nLength;
	return TRUE;
}

boolean CAtrDisk::ReadEntry (const char *pPath, u8 **ppData,
			     unsigned *pLength) const
{
	const TAtrFileEntry *pEntry = FindEntry (pPath);
	if (pEntry == 0 || pEntry->bDirectory)
	{
		return FALSE;
	}

	u8 *pData = 0;
	unsigned nLength = 0;

	if (m_bSparta)
	{
		/* Find the map sector by re-walking the directory name path. */
		unsigned nMap = 0;
		char Temp[ATR_PATH_MAX];
		CopyText (Temp, sizeof Temp, pPath);
		unsigned nLengthPath = strlen (Temp);
		unsigned nMapSector = m_nRootMap;

		/* Walk path components, reading directory maps. */
		unsigned nPos = 0;
		while (nPos < nLengthPath && nMapSector != 0)
		{
			unsigned nEnd = nPos;
			while (Temp[nEnd] != '\0' && Temp[nEnd] != '/')
			{
				nEnd++;
			}

			unsigned nPartLen = nEnd - nPos;
			char Part[ATR_NAME_MAX];
			if (nPartLen >= sizeof Part)
			{
				nPartLen = sizeof Part - 1;
			}
			memcpy (Part, Temp + nPos, nPartLen);
			Part[nPartLen] = '\0';

			unsigned nDataLen = 0;
			u8 *pDir = ReadMapData (nMapSector, &nDataLen);
			if (pDir == 0)
			{
				return FALSE;
			}

			unsigned nNext = 0;
			unsigned nFileMap = 0;
			unsigned nFileSize = 0;
			for (unsigned o = ATR_SPARTA_ENTRY_SIZE;
			     o + ATR_SPARTA_ENTRY_SIZE <= nDataLen;
			     o += ATR_SPARTA_ENTRY_SIZE)
			{
				u8 Flags = pDir[o];
				if (Flags == 0)
				{
					break;
				}
				if ((Flags & 0x08) == 0 || (Flags & 0x10) != 0)
				{
					continue;
				}
				char Name[ATR_NAME_MAX];
				FormatName (pDir + o + 6, 11, Name, sizeof Name);
				if (strcmp (Name, Part) != 0)
				{
					continue;
				}
				nFileMap = Read16 (pDir + o + 1);
				nFileSize = Read24 (pDir + o + 3);
				nNext = (Flags & 0x20) != 0 ? nFileMap : 0;
				break;
			}
			delete[] pDir;

			if (nEnd >= nLengthPath)
			{
				if (nFileMap == 0)
				{
					return FALSE;
				}
				unsigned nDataSize = 0;
				pData = ReadMapData (nFileMap, &nDataSize);
				nLength = nFileSize < nDataSize ? nFileSize : nDataSize;
				break;
			}
			nMapSector = nNext;
			nPos = nEnd + 1;
		}
		if (pData == 0)
		{
			return FALSE;
		}
	}
	else
	{
		if (!ExtractDos2 (pEntry, &pData, &nLength))
		{
			return FALSE;
		}
	}

	*ppData = pData;
	*pLength = nLength;
	return TRUE;
}

boolean CAtrDisk::ExtractToHost (const char *pPath, const char *pHostPath)
{
	u8 *pData = 0;
	unsigned nLength = 0;
	if (!ReadEntry (pPath, &pData, &nLength))
	{
		return FALSE;
	}

	FIL File;
	if (f_open (&File, pHostPath, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
	{
		delete[] pData;
		return FALSE;
	}

	UINT nWritten = 0;
	boolean bOK = f_write (&File, pData, nLength, &nWritten) == FR_OK
		      && nWritten == nLength;
	f_close (&File);
	delete[] pData;

	if (!bOK)
	{
		f_unlink (pHostPath);
	}
	return bOK;
}
