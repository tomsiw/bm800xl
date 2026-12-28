/*
 * command_history.h -- the Monitor console's recallable command history.
 *
 * Kept free of Circle and Monitor UI dependencies so the ring and browsing
 * rules can be checked by a host test.
 */

#ifndef ATARI_PI_MONITOR_COMMAND_HISTORY_H
#define ATARI_PI_MONITOR_COMMAND_HISTORY_H

class CMonitorHistory
{
public:
	enum {
		MaxEntries = 128,
		MaxCommandLength = 127,
	};

	CMonitorHistory (void);
	~CMonitorHistory (void);

	/*
	 * Records one submitted command.  Empty commands are ignored.  The
	 * 16 KiB entry buffer is allocated on the first stored command; if that
	 * fails the console simply has no history.
	 */
	void Add (const char *pCommand);

	/*
	 * Up/Down browsing.  Up saves the line currently being edited as the
	 * draft the first time it leaves the bottom, then returns the previous
	 * command.  Down walks forward and returns the draft again when it
	 * returns to the bottom.  NULL means there is nothing to change to.
	 */
	const char *Up (const char *pCurrentInput);
	const char *Down (void);

	/// Leaves history browsing without discarding history entries.
	void ResetBrowsing (void);

	/// Number of stored commands, at most MaxEntries.
	unsigned Count (void) const;

private:
	const char *Entry (unsigned nBack) const;
	void CopyField (char *pDestination, const char *pSource);

	char		*m_pEntries;
	unsigned	 m_nFirst;
	unsigned	 m_nCount;
	unsigned	 m_nPos;		/* 0 = current input, 1 = newest */
	char		 m_Draft[MaxCommandLength + 1];

	CMonitorHistory (const CMonitorHistory &);
	CMonitorHistory &operator= (const CMonitorHistory &);
};

#endif
