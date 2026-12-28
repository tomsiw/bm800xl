/*
 * Host test for the Monitor console's command history.
 *
 * From the repository root, in the MSYS2 shell:
 *
 *   g++ -std=c++17 -O2 -I src/monitor src/monitor/command_history.cpp \
 *       scripts/monitor_history_test.cpp -o build/monitor_history_test
 *   ./build/monitor_history_test
 */

#include "command_history.h"

#include <cstdio>
#include <cstring>

static int checks;
static int failures;

static void Check (bool bOk, const char *pWhat)
{
	checks++;
	if (!bOk)
	{
		failures++;
		std::printf ("FAIL: %s\n", pWhat);
	}
}

static void CheckText (const char *pGot, const char *pWant, const char *pWhat)
{
	checks++;
	if (pGot == 0 || std::strcmp (pGot, pWant) != 0)
	{
		failures++;
		std::printf ("FAIL: %s: got '%s', expected '%s'\n",
			     pWhat, pGot != 0 ? pGot : "(null)", pWant);
	}
}

int main ()
{
	CMonitorHistory h;
	Check (h.Count () == 0, "empty history has no entries");
	Check (h.Up ("draft") == 0, "Up with no history changes nothing");
	Check (h.Down () == 0, "Down at the bottom changes nothing");

	h.Add ("E 5000");
	h.Add ("L 5000");
	h.Add ("D 5000, 01 02");
	Check (h.Count () == 3, "three commands stored");

	CheckText (h.Up ("typed line"), "D 5000, 01 02", "Up recalls newest");
	CheckText (h.Up ("ignored"), "L 5000", "Up walks backwards");
	CheckText (h.Up ("ignored"), "E 5000", "Up reaches oldest");
	CheckText (h.Up ("ignored"), "E 5000", "Up at oldest stays there");

	CheckText (h.Down (), "L 5000", "Down walks forwards");
	CheckText (h.Down (), "D 5000, 01 02", "Down reaches newest");
	CheckText (h.Down (), "typed line", "Down restores the saved draft");
	Check (h.Down () == 0, "Down at the bottom changes nothing");

	h.Add ("N");
	CheckText (h.Up (""), "N", "new command is newest");
	CheckText (h.Down (), "", "empty draft is restored");

	CMonitorHistory ring;
	char Line[32];
	for (int i = 1; i <= 130; i++)
	{
		std::snprintf (Line, sizeof Line, "cmd%03d", i);
		ring.Add (Line);
	}
	Check (ring.Count () == CMonitorHistory::MaxEntries,
	       "ring is capped at 128 entries");

	const char *pLine = 0;
	for (int i = 0; i < 128; i++)
	{
		pLine = ring.Up (i == 0 ? "tail" : "ignored");
	}
	CheckText (pLine, "cmd003", "oldest two commands were evicted");
	CheckText (ring.Up ("ignored"), "cmd003", "oldest entry stays put");

	for (int i = 0; i < 127; i++)
	{
		pLine = ring.Down ();
	}
	CheckText (pLine, "cmd130", "down reaches newest after the full ring");
	CheckText (ring.Down (), "tail", "down restores the tail draft");
	Check (ring.Down () == 0, "down is at the bottom again");

	char Long[200];
	std::memset (Long, 'A', sizeof Long - 1);
	Long[sizeof Long - 1] = '\0';
	ring.Add (Long);
	pLine = ring.Up ("");
	Check (pLine != 0
	       && std::strlen (pLine) == CMonitorHistory::MaxCommandLength,
	       "stored commands are capped at 127 characters");

	Check (ring.Up ("edit") != 0, "enter browsing before reset");
	ring.ResetBrowsing ();
	Check (ring.Down () == 0, "ResetBrowsing returns to the bottom");

	ring.Up ("edit");
	ring.Add ("Z");
	Check (ring.Down () == 0, "Add leaves browsing");
	CheckText (ring.Up (""), "Z", "added command is newest");

	CMonitorHistory empty;
	empty.Add ("");
	Check (empty.Count () == 0, "empty commands are ignored");

	std::printf ("%s: %d checks, %d failures\n",
		     failures ? "FAILED" : "PASSED", checks, failures);
	return failures ? 1 : 0;
}
