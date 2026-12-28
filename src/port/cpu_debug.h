/*
 * cpu_debug.h -- the tiny instruction-boundary interface used only by the
 * debug CPU execution variant.  The ordinary CPU loop does not include this.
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
 * AArch64 `B` encoding used by the debugger to redirect CPU_GO's entry while
 * execution debugging is armed.  Returns 0 when 'to' is misaligned or out of
 * the branch's range.  Exposed so the host test can check the encoding.
 */
unsigned ATARI_DebugBranchEncoding(unsigned from, unsigned to);

#ifdef __cplusplus
}
#endif

#endif
