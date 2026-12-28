/*
 * Host test for the Monitor command-line splitter.
 *
 * From the repository root, in the MSYS2 shell:
 *
 *   g++ -std=c++17 -O2 -I src/monitor src/monitor/command_line.cpp \
 *       scripts/monitor_command_test.cpp -o build/monitor_command_test
 *   ./build/monitor_command_test
 */

#include "command_line.h"

#include <cstdio>
#include <cstring>

static int checks;
static int failures;

static void CheckSplit (const char *pInput, const char *pName,
			const char *pArgs)
{
	char Name[16];
	const char *pRest = 0;
	MonitorSplitCommand (pInput, Name, sizeof Name, &pRest);

	checks++;
	if (Name[0] != '\0'
	    && std::strcmp (Name, pName) == 0
	    && pRest != 0
	    && std::strcmp (pRest, pArgs) == 0)
	{
		return;
	}

	failures++;
	std::printf ("FAIL '%s': got name '%s', args '%s'; expected '%s', '%s'\n",
		     pInput, Name, pRest != 0 ? pRest : "(null)", pName, pArgs);
}

int main ()
{
	/* The command/argument separator is optional for single letters. */
	CheckSplit ("g 5000", "G", "5000");
	CheckSplit ("g5000", "G", "5000");
	CheckSplit ("G5000", "G", "5000");
	CheckSplit ("  g5000", "G", "5000");
	CheckSplit ("G A000", "G", "A000");

	CheckSplit ("e5000 5010", "E", "5000 5010");
	CheckSplit ("e5000,5010", "E", "5000,5010");
	CheckSplit ("l5000 4", "L", "5000 4");
	CheckSplit ("u5000", "U", "5000");
	CheckSplit ("d01aab", "D", "01aab");
	CheckSplit ("D5000, 01 02", "D", "5000, 01 02");
	CheckSplit ("d5000,0102", "D", "5000,0102");
	CheckSplit ("i3", "I", "3");
	CheckSplit ("t2", "T", "2");
	CheckSplit ("*5000", "*", "5000");
	CheckSplit ("s0102", "S", "0102");
	CheckSplit ("b1,5000", "B", "1,5000");
	CheckSplit ("b1,", "B", "1,");
	CheckSplit ("rpc 5000", "R", "pc 5000");
	CheckSplit ("ra 12", "R", "a 12");
	CheckSplit ("r a 12", "R", "a 12");

	/* Multi-letter commands keep their names. */
	CheckSplit ("ASM 2000", "ASM", "2000");
	CheckSplit ("ASM", "ASM", "");
	CheckSplit ("EDIT", "EDIT", "");
	CheckSplit ("CLS", "CLS", "");
	CheckSplit ("QUIT", "QUIT", "");
	CheckSplit ("A", "A", "");
	CheckSplit ("H", "H", "");
	CheckSplit ("?", "?", "");

	std::printf ("%s: %d checks, %d failures\n",
		     failures ? "FAILED" : "PASSED", checks, failures);
	return failures ? 1 : 0;
}
