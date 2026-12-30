/*
 * debugger.c -- execution-control state for the 6502 Monitor.
 *
 * CPU_GO itself has no Monitor check.  On AArch64 Circle, arming execution
 * replaces the first instruction of CPU_GO with a branch to the separately
 * compiled CPU_GO_Debug loop and restores it when disarmed.  Ordinary
 * emulation therefore runs exactly the upstream instruction loop.
 */

#include "atari_port.h"
#include "cpu_debug.h"

static unsigned short s_break_address[8];
static unsigned char  s_break_enabled[8];
static unsigned       s_break_count;

static int            s_active;
static unsigned       s_step_remaining;
static int            s_step_done;
static unsigned       s_skip_pc;
static int            s_skip_once;

static atari_debug_trap_fn s_trap_fn;
static void                *s_trap_context;
static int                  s_fault_trap;
static int                  s_fault_hold;

unsigned ATARI_DebugBranchEncoding(unsigned from, unsigned to)
{
	long long delta = (long long) to - (long long) from;

	if ((delta & 3) != 0
	    || delta < -(1LL << 27)
	    || delta > (1LL << 27) - 4) {
		return 0;
	}
	return 0x14000000u
	     | (((unsigned) (delta >> 2)) & 0x03ffffffu);
}

#if defined(__aarch64__)
/* The CPU loops and this cache operation all live in the Circle kernel. */
extern void CPU_GO(int limit);
extern void CPU_GO_Debug(int limit);
extern void SyncDataAndInstructionCache(void);

static unsigned s_cpu_go_original;
static int      s_cpu_go_saved;
static int      s_cpu_go_patched;

/*
 * Circle maps the kernel's pages read/write and executable.  Patching the
 * first instruction of CPU_GO makes the switch happen once, when execution is
 * armed or disarmed, instead of testing a flag on every CPU slice.  The
 * current debug invocation, if any, is inside CPU_GO_Debug and finishes its
 * slice after the entry has been restored.
 */
static int SetDebugActive(int active)
{
	unsigned *pInstruction = (unsigned *) (unsigned long) &CPU_GO;

	if (!active) {
		if (s_cpu_go_patched) {
			*pInstruction = s_cpu_go_original;
			SyncDataAndInstructionCache();
			s_cpu_go_patched = 0;
		}
		s_active = 0;
		return 1;
	}

	if (!s_cpu_go_saved) {
		s_cpu_go_original = *pInstruction;
		s_cpu_go_saved = 1;
	}

	unsigned branch = ATARI_DebugBranchEncoding(
		(unsigned) (unsigned long) &CPU_GO,
		(unsigned) (unsigned long) &CPU_GO_Debug);
	if (branch == 0) {
		/*
		 * Not possible with both loops in the same image; leave the
		 * machine on the ordinary path rather than corrupt CPU_GO.
		 */
		s_active = 0;
		return 0;
	}

	if (!s_cpu_go_patched) {
		*pInstruction = branch;
		SyncDataAndInstructionCache();
		s_cpu_go_patched = 1;
	}
	s_active = 1;
	return 1;
}
#else
static int SetDebugActive(int active)
{
	/* The host test has no CPU loop; only the state machine is present. */
	s_active = active;
	return 1;
}
#endif

void ATARI_MonitorSetTrapCallback(atari_debug_trap_fn callback, void *context)
{
	s_trap_fn = callback;
	s_trap_context = context;
}

void ATARI_MonitorSetFaultTrap (int bEnable)
{
	s_fault_trap = bEnable ? 1 : 0;
	if (!s_fault_trap) {
		s_fault_hold = 0;
	}
}

void ATARI_MonitorHoldFaultTrap (int bHold)
{
	s_fault_hold = bHold ? 1 : 0;
}

int ATARI_MonitorFaultTrapEnabled (void)
{
	return s_fault_trap && s_trap_fn != 0;
}

void ATARI_DebugTrapBrk (unsigned pc)
{
	if (s_fault_trap && s_trap_fn != 0 && !s_fault_hold)
	{
		s_trap_fn (s_trap_context, ATARI_DEBUG_STOP_BRK, pc);
	}
}

void ATARI_DebugTrapCpuFault (unsigned pc)
{
	if (s_fault_trap && s_trap_fn != 0 && !s_fault_hold)
	{
		s_trap_fn (s_trap_context, ATARI_DEBUG_STOP_FAULT, pc);
	}
}

void ATARI_MonitorSetBreakpoints(const unsigned short *addresses,
				 const unsigned char *enabled, unsigned count)
{
	if (count > 8) {
		count = 8;
	}
	s_break_count = count;
	for (unsigned i = 0; i < 8; i++) {
		s_break_address[i] = 0;
		s_break_enabled[i] = 0;
		if (i < count && addresses != 0 && enabled != 0) {
			s_break_address[i] = addresses[i];
			s_break_enabled[i] = enabled[i] ? 1 : 0;
		}
	}
}

void ATARI_MonitorArmGo(unsigned pc)
{
	int bAny = 0;
	for (unsigned i = 0; i < s_break_count; i++) {
		if (s_break_enabled[i]) {
			bAny = 1;
			break;
		}
	}

	(void) SetDebugActive(bAny);
	s_step_remaining = 0;
	s_step_done = 0;
	s_skip_pc = pc & 0xffffu;
	s_skip_once = bAny;
}

void ATARI_MonitorArmStep(unsigned pc, unsigned count)
{
	if (count == 0) {
		count = 1;
	}
	(void) SetDebugActive(1);
	s_step_remaining = count;
	s_step_done = 0;
	s_skip_pc = pc & 0xffffu;
	s_skip_once = 1;
}

void ATARI_MonitorDisarm(void)
{
	(void) SetDebugActive(0);
	s_step_remaining = 0;
	s_step_done = 0;
	s_skip_once = 0;
}

int ATARI_DebugActive(void)
{
	return s_active;
}

int ATARI_DebugShouldStop(unsigned pc)
{
	if (!s_active) {
		return ATARI_DEBUG_STOP_NONE;
	}
	if (s_step_done) {
		s_step_done = 0;
		return ATARI_DEBUG_STOP_STEP;
	}
	if (s_skip_once && pc == s_skip_pc) {
		return ATARI_DEBUG_STOP_NONE;
	}
	for (unsigned i = 0; i < s_break_count; i++) {
		if (s_break_enabled[i]
		    && s_break_address[i] == (unsigned short) (pc & 0xffffu)) {
			return ATARI_DEBUG_STOP_BREAKPOINT;
		}
	}
	return ATARI_DEBUG_STOP_NONE;
}

void ATARI_DebugInstructionDone(void)
{
	if (s_skip_once) {
		s_skip_once = 0;
	}
	if (s_active && s_step_remaining > 0) {
		s_step_remaining--;
		if (s_step_remaining == 0) {
			s_step_done = 1;
		}
	}
}

void ATARI_DebugTrap(int reason, unsigned pc)
{
	if (s_trap_fn != 0) {
		s_trap_fn(s_trap_context, reason, pc);
	}
}
