/*
 * command_line.h -- Monitor command-line splitting.
 *
 * Kept separate from the console UI so the rules can be exercised by a host
 * test without the Circle, storage or emulator dependencies.
 */

#ifndef ATARI_PI_MONITOR_COMMAND_LINE_H
#define ATARI_PI_MONITOR_COMMAND_LINE_H

/*
 * Splits one input line into an upper-case command name and its argument
 * string.  The space after a single-letter command that takes arguments is
 * optional, so G5000 and G 5000 split the same way.  Multi-letter commands
 * keep their names and require a separator before an argument.
 *
 * pArgs always receives a pointer into pInput (or its terminating NUL).
 */
void MonitorSplitCommand (const char *pInput, char *pName,
			  unsigned nNameSize, const char **ppArgs);

#endif
