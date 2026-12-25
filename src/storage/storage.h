/*
 * storage.h -- file system access for the emulator.
 *
 * The emulator keeps two kinds of file in two places:
 *
 *   * Its own settings and save states live on the SD card, in the directory
 *     the kernel image was booted from, so that they follow the card rather
 *     than the removable drive.
 *
 *   * Everything the emulated machine uses -- disk, cartridge and cassette
 *     images -- lives in SD:/USERDATA by default.  They can instead be kept
 *     on a USB drive, because those images are large, they change, and they
 *     are the user's own collection.
 *
 * Both are FAT file systems, both are reached through FatFs, and both are
 * addressed by a FatFs path with a volume: "SD:/ROMS/ATARIXL.ROM" and
 * "USB:/disks/BOUNTYBOB.ATR".  This module owns the volume names and the
 * "USER:" alias, so that nothing else in the kernel has to know that the
 * external drive is really called "USB1:".
 *
 * Volumes may be absent: the emulator has to start, and stay usable, with no
 * USB drive plugged in.  Every call therefore reports failure rather than
 * assuming a medium.
 */

#ifndef ATARI_PI_STORAGE_H
#define ATARI_PI_STORAGE_H

#include <circle/types.h>

#include "ff.h"

/*
 * The volume names the rest of the emulator uses.
 *
 * STORAGE_VOLUME_SYSTEM is where settings, snapshots and the ROM images live.
 * STORAGE_VOLUME_USER is the first USB mass storage device that has a usable
 * file system; user media live in SD:/USERDATA by default.
 */
#define STORAGE_VOLUME_SYSTEM	"SD:"
#define STORAGE_VOLUME_USER	"USB:"

/*
 * Where media images live by default, or when the SD card is chosen instead
 * of the USB drive.
 *
 * Only this directory and what is below it is offered to the OSD: the rest of
 * the card holds this emulator's own files, which are not the user's to browse.
 * Created on demand.
 */
#define STORAGE_SD_USER_DIR	"SD:/USERDATA"

/*
 * Longest volume prefix, including the colon and the terminating NUL.
 *
 * The longest string FatFs is configured with is "NVME", so "NVME:" is five
 * characters plus the terminator.  Sized here rather than derived, because the
 * volume list lives in the FatFs configuration and this must not grow with it
 * silently.
 */
#define STORAGE_VOLUME_MAX	16

/* Longest path this module handles, including the terminating NUL. */
#define STORAGE_PATH_MAX	256

/* Longest file name in a directory listing, including the terminating NUL. */
#define STORAGE_NAME_MAX	(FF_LFN_BUF + 1)

/* Directory listing size.  The list itself is heap-backed; these are safety
 * limits so a pathological directory cannot consume the whole heap. */
#define STORAGE_MAX_ENTRIES	4096
#define STORAGE_LIST_BUDGET	(512 * 1024)

/* Longest file extension filter, e.g. "ATR". */
#define STORAGE_MAX_FILTER	16

class CAtariStorage
{
public:
	CAtariStorage (void);
	~CAtariStorage (void);

	/*
	 * Prepares the file systems.
	 *
	 * The SD card is mounted and, if the ROMS directory is missing, created.
	 * The USB drive is optional: this returns TRUE even when none is
	 * attached, because the emulator must still run.
	 *
	 * \param pSystemDirectory Directory on the SD card for settings and save
	 *			   states; created if it does not exist.
	 * \return FALSE only if the SD card itself cannot be mounted.
	 */
	boolean Initialize (const char *pSystemDirectory = "/ATARI");

	/*
	 * Chooses where user media live: the USB drive (the default) or the SD
	 * card.
	 *
	 * With the SD card, GetUserBase() is STORAGE_SD_USER_DIR, and the OSD is
	 * kept inside it: the rest of the card belongs to the emulator, not to the
	 * user's collection.  The directory is created if it is missing.  Call this
	 * once, after the settings are known and before the menu is used.
	 */
	void SetUserVolume (boolean bOnSD);

	/// \return TRUE if user media live on the SD card rather than the USB drive
	boolean IsUserVolumeSD (void) const		{ return m_bUserOnSD; }

	/*
	 * The directory user media are browsed from, as a full path: "USB:" or
	 * STORAGE_SD_USER_DIR.
	 */
	const char *GetUserBase (void) const
	{
		return m_bUserOnSD ? STORAGE_SD_USER_DIR : STORAGE_VOLUME_USER;
	}

	/* \return TRUE if the chosen user volume is usable right now. */
	boolean IsUserVolumeAvailable (void) const
	{
		return m_bUserOnSD ? m_bSystemVolume : m_bUserVolume;
	}

	/*
	 * Whether the USB volume itself is mounted.
	 *
	 * This is deliberately independent of USER_DIR: the updater reads
	 * update.emu and the kernel images from the USB root, so checking the
	 * user-media volume gives the wrong answer whenever USER_DIR is SD:.
	 */
	boolean IsUSBVolumeAvailable (void) const	{ return m_bUserVolume; }

	/* \return TRUE if PATH names something on the SD card. */
	static boolean OnSystemVolume (const char *pPath);

	/* \return TRUE if the SD card is mounted. */
	boolean IsSystemVolumeAvailable (void) const	{ return m_bSystemVolume; }

	/*
	 * Tries to mount the USB drive, or to notice that it has been removed.
	 * Call this when the user asks for a file list, so that plugging the drive
	 * in after boot works.
	 *
	 * \return TRUE if the state changed.
	 */
	boolean RefreshUserVolume (void);

	/*
	 * Drops the USB volume after an unrecoverable transfer failure.
	 *
	 * Keeps the file manager from issuing close/unlink/relist operations at a
	 * drive whose controller has already reported a failed transfer.
	 */
	void InvalidateUSBVolume (void);

	/* The directory settings and save states are kept in, e.g. "SD:/ATARI". */
	const char *GetSystemDirectory (void) const	{ return m_SystemDirectory; }

	/*
	 * Builds a path in PATH.  NAME may be absolute (it already contains a
	 * volume) in which case it is copied unchanged, or a bare name which is
	 * resolved against the given directory.
	 */
	static void MakePath (char *pPath, unsigned nSize, const char *pDirectory,
			      const char *pName);

	/*
	 * Splits an absolute path into its volume prefix and the directory within
	 * that volume.
	 *
	 * The two are needed separately because FatFs wants them separately: a
	 * directory is opened by a path that already carries its volume, while the
	 * file browser starts from the volume on its own.  Passing a whole path in
	 * both places builds "USB:USB:/disks" and opens nothing at all.
	 *
	 * A path with no colon is treated as being on the system volume.
	 */
	static void SplitPath (const char *pPath, char *pVolume, unsigned nVolumeSize,
			       char *pDirectory, unsigned nDirectorySize);

	/* \return The last component of a path, or the path itself if it has none. */
	static const char *BaseName (const char *pPath);

	/*
	 * Removes the last component of PPATH in place, leaving the parent path.
	 *
	 * Cuts at the last '/' rather than using BaseName(), and tolerates a
	 * trailing slash so that both "USB:/disks" and "USB:/disks/" reduce to
	 * "USB:".
	 *
	 * \return FALSE if there is nowhere above PPATH -- that is, if PPATH is a
	 *	   volume root such as "USB:" or "USB:/", which has no parent.
	 */
	static boolean TruncateToParent (char *pPath);

	/* Builds a path on the system volume, e.g. "SD:/ATARI/settings.cfg". */
	void MakeSystemPath (char *pPath, unsigned nSize, const char *pName) const;

	/*
	 * Directory listing
	 *
	 * Extensions is a string of semicolon separated extensions without dots,
	 * e.g. "ATR;XFD".  A NULL or empty filter lists every regular file.
	 */

	/*
	 * Fills the internal listing from DIRECTORY in the given volume.
	 *
	 * \param pVolume   STORAGE_VOLUME_SYSTEM or STORAGE_VOLUME_USER
	 * \param pDirectory Directory to list, or NULL for the volume root
	 * \param pExtensions Extension filter as described above
	 * \return Number of entries found
	 */
	unsigned List (const char *pVolume, const char *pDirectory, const char *pExtensions);

	/*
	 * As List(), but also includes sub-directories so that the user can walk
	 * into them.  Names that are directories are prefixed with "/".  "." and
	 * ".." are not returned.
	 */
	unsigned ListWithDirectories (const char *pVolume, const char *pDirectory,
				      const char *pExtensions);

	/* \return Number of entries from the most recent List call. */
	unsigned GetEntryCount (void) const		{ return m_nEntryCount; }

	/*
	 * TRUE when the most recent listing stopped at the entry or memory budget.
	 * The entries returned are still valid; the rest of the directory was not
	 * read.
	 */
	boolean IsListingTruncated (void) const		{ return m_bListingTruncated; }

	/* \return Name of entry INDEX, including the "/" prefix for a directory,
	 *	    or NULL if INDEX is out of range. */
	const char *GetEntry (unsigned nIndex) const;

	/* \return Size in bytes of a listed file, or 0 for a directory. */
	uint32_t GetEntrySize (unsigned nIndex) const;

	/* \return FatFs attributes of a listed entry, or 0. */
	uint8_t GetEntryAttributes (unsigned nIndex) const;

	/* \return TRUE if entry INDEX is a sub-directory. */
	boolean IsEntryDirectory (unsigned nIndex) const;

	/* \return TRUE if PATH names an existing file. */
	static boolean FileExists (const char *pPath);

	/* \return Size of PATH in bytes, or -1 if it cannot be read. */
	static long FileSize (const char *pPath);

	/*
	 * \return Free bytes on PVolume, or -1 if it cannot be queried.
	 *
	 * The value is a rough figure (whole free clusters), which is enough to
	 * refuse an update that cannot fit.
	 */
	static long GetFreeSpace (const char *pVolume);

	/* Renames or moves a file.  Used only by the updater's staged replace. */
	static boolean Rename (const char *pOldPath, const char *pNewPath);

	/*
	 * Copies the source file's FAT timestamps to DESTINATION.
	 *
	 * FatFs creates a new file with the current clock, which is unset on this
	 * bare-metal board; copying the source FILINFO avoids leaving updated kernel
	 * files with zero dates.  Creation time needs FF_FS_CRTIME in ffconf.h.
	 */
	static boolean CopyTimestamps (const char *pSource, const char *pDestination);

	/*
	 * Deletes the file at PATH.
	 *
	 * Directories are refused: the one caller removes snapshots, and a
	 * directory in the listing must not be removed by a key meant for a file.
	 *
	 * \return TRUE if the file is gone afterwards.
	 */
	static boolean Remove (const char *pPath);

	/* Creates DIRECTORY (one level) if it does not already exist. */
	static boolean EnsureDirectory (const char *pDirectory);

private:
	void ResetListing (void);
	boolean EnsureEntryCapacity (unsigned nNeeded);
	static int CompareEntries (const void *pA, const void *pB);
	unsigned ListInternal (const char *pVolume, const char *pDirectory,
			       const char *pExtensions, boolean bIncludeDirectories);

private:
	/*
	 * The FatFs volume objects live on the heap, not inside this class.
	 *
	 * A FATFS contains the sector window FatFs uses for FAT and directory
	 * access, and that window is handed to disk_read() and then -- when it is
	 * cache-aligned -- straight to the USB mass storage driver as a DMA buffer.
	 * Circle asserts that such a buffer lies above MEM_KERNEL_END, and anything
	 * inside a statically allocated object is below it, so the buffers must come
	 * from the heap.
	 */
	FATFS *m_pSystemFileSystem;
	FATFS *m_pUserFileSystem;

	boolean m_bSystemVolume;
	boolean m_bUserVolume;

	/* Whether user media live on the SD card rather than the USB drive. */
	boolean m_bUserOnSD;

	char m_SystemDirectory[STORAGE_PATH_MAX];

	struct TStorageEntry
	{
		char	*pName;
		boolean	bDirectory;
		uint32_t	Size;
		uint8_t		Attributes;
	};

	TStorageEntry *m_pEntries;
	unsigned m_nEntryCapacity;
	unsigned m_nEntryBytes;
	boolean m_bListingTruncated;
	unsigned m_nEntryCount;
};

#endif
