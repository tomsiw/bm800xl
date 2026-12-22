/*
 * atr_disk.h -- read-only ATR/XFD container and Atari filesystem browsing.
 *
 * Supports SpartaDOS/BW-DOS and DOS 2.0/2.5/MyDOS images.  Both the ATR
 * container and raw XFD sector images are accepted.  The parser is derived
 * from the on-disk layouts used by Altirra's Disk Explorer and atrfs.  Writes
 * are intentionally not exposed yet.
 */
#ifndef ATARI_PI_ATR_DISK_H
#define ATARI_PI_ATR_DISK_H

#include <circle/types.h>
#include <ff.h>

#define ATR_NAME_MAX		64
#define ATR_PATH_MAX		256
#define ATR_MAX_ENTRIES		512

struct TAtrFileEntry
{
	char	Name[ATR_NAME_MAX];
	char	Path[ATR_PATH_MAX];
	char	Parent[ATR_PATH_MAX];
	uint32_t	Size;
	boolean	bDirectory;
};

class CAtrDisk
{
public:
	CAtrDisk (void);
	~CAtrDisk (void);

	boolean Open (const char *pPath);
	void Close (void);
	boolean IsOpen (void) const		{ return m_pData != 0; }
	boolean IsSparta (void) const		{ return m_bSparta; }
	const char *GetVolumeName (void) const	{ return m_Volume; }

	unsigned GetEntryCount (void) const	{ return m_nEntryCount; }
	const TAtrFileEntry *GetEntry (unsigned nIndex) const;
	boolean List (const char *pDirectory, unsigned *pIndices,
		      unsigned nMax, unsigned *pCount) const;
	boolean ReadEntry (const char *pPath, u8 **ppData, unsigned *pLength) const;
	boolean ExtractToHost (const char *pPath, const char *pHostPath);

private:
	boolean LoadImage (const char *pPath);
	boolean DetectFilesystem (void);
	boolean ParseSparta (void);
	boolean ParseDos2 (void);

	void ParseSpartaDirectory (unsigned nMap, const char *pParent,
				   const char *pPrefix, unsigned nDepth);
	void ParseDos2Directory (void);

	boolean AddEntry (const char *pName, const char *pParent,
			  const char *pPath, uint32_t nSize, boolean bDirectory);
	boolean ReadSector (unsigned nSector, u8 *pBuffer) const;
	u8 *ReadMapData (unsigned nMapSector, unsigned *pLength) const;
	boolean ExtractDos2 (const TAtrFileEntry *pEntry, u8 **ppData,
			     unsigned *pLength) const;

	const TAtrFileEntry *FindEntry (const char *pPath) const;
	void FreeEntries (void);
	void FreeData (void);

private:
	u8	*m_pData;
	unsigned m_nDataSize;
	unsigned m_nSectorSize;
	unsigned m_nSectorCount;
	boolean	m_bSparta;

	char	m_Volume[16];
	boolean	m_bDos25;
	boolean	m_bMyDos;
	unsigned m_nRootMap;
	unsigned m_nTotalSectors;

	TAtrFileEntry *m_pEntries;
	unsigned m_nEntryCount;
	unsigned m_nEntryCapacity;
};

#endif
