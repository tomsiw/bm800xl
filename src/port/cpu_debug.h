/*
 * cpu_debug.h -- the small interface shared by the debug CPU loop and the
 * rare fault paths in the ordinary loop.
 *
 * The ordinary instruction loop has no per-instruction check.  It calls into
 * this interface only when it has already reached an illegal opcode or a BRK
 * diagnostic stop, and only when the Monitor crash action is selected.
 */

#ifndef ATARI_PI_CPU_DEBUG_H
#define ATARI_PI_CPU_DEBUG_H

#ifdef __cplusplus
extern "C" {
#endif

int ATARI_DebugActive(void);
int ATARI_DebugShouldStop(unsigned pc);
void ATARI_DebugInstructionDone(void);
void ATARI_DebugTrap(int reason, unsigned pc);

/*
 * Fault trapping for CRASH_ACTION=MONITOR.  The getter is false unless both
 * the setting and the debugger's trap callback are present.  The two reason
 * helpers are called only after that check succeeds.
 */
int ATARI_MonitorFaultTrapEnabled(void);
void ATARI_DebugTrapBrk(unsigned pc);
void ATARI_DebugTrapCpuFault(unsigned pc);

/*
 * AArch64 `B` encoding used by the debugger to redirect CPU_GO's entry while
 * execution debugging is armed.  Returns 0 when 'to' is misaligned or out of
 * the branch's range.  Exposed so the host test can check the encoding.
 */
unsigned ATARI_DebugBranchEncoding(unsigned from, unsigned to);

#ifdef __cplusplus
}
#endif

#endif
