/*
 * Host test for the Monitor's breakpoint, single-step and fault-trap state
 * machine.
 *
 * From the repository root, in the MSYS2 shell:
 *
 *   gcc -std=gnu99 -O2 -I src/port -I src/input src/port/debugger.c \
 *       scripts/monitor_debug_test.c -o build/monitor_debug_test
 *   ./build/monitor_debug_test
 */

#include "atari_port.h"
#include "cpu_debug.h"
#include <stdio.h>

static int trap_reason;
static int trap_count;

static void trap(void *ctx, int reason, unsigned addr)
{
	(void)ctx;
	(void)addr;
	trap_reason = reason;
	trap_count++;
}

static int fails;

static void ck(const char *n, int ok)
{
	printf("%s: %s\n", n, ok ? "PASS" : "FAIL");
	if (!ok) {
		fails++;
	}
}

int main(void)
{
	unsigned short a[8] = {0};
	unsigned char e[8] = {0};
	a[0] = 0x1000;
	e[0] = 1;

	ATARI_MonitorSetTrapCallback(trap, 0);
	ck("inactive initially", !ATARI_DebugActive());

	/* AArch64 B encoding used to redirect CPU_GO only while armed. */
	ck("branch forward encoding",
	   ATARI_DebugBranchEncoding(0x1000, 0x1010) == 0x14000004u);
	ck("branch backward encoding",
	   ATARI_DebugBranchEncoding(0x1010, 0x1000) == 0x17fffffcu);
	ck("branch to self encoding",
	   ATARI_DebugBranchEncoding(0x1000, 0x1000) == 0x14000000u);
	ck("branch rejects misalignment",
	   ATARI_DebugBranchEncoding(0x1000, 0x1002) == 0);
	ck("branch accepts range edges",
	   ATARI_DebugBranchEncoding(0, 0x07fffffcu) != 0
	   && ATARI_DebugBranchEncoding(0x08000000, 0) != 0);
	ck("branch rejects out of range",
	   ATARI_DebugBranchEncoding(0, 0x10000000u) == 0
	   && ATARI_DebugBranchEncoding(0x10000000u, 0) == 0);

	ATARI_MonitorSetBreakpoints(a, e, 8);
	ATARI_MonitorArmGo(0x1000);
	ck("breakpoint arms", ATARI_DebugActive());
	ck("skip first hit once", ATARI_DebugShouldStop(0x1000) == ATARI_DEBUG_STOP_NONE);
	ATARI_DebugInstructionDone();
	ck("breakpoint stops next time",
	   ATARI_DebugShouldStop(0x1000) == ATARI_DEBUG_STOP_BREAKPOINT);
	ATARI_DebugTrap(ATARI_DEBUG_STOP_BREAKPOINT, 0x1000);
	ck("trap callback",
	   trap_count == 1 && trap_reason == ATARI_DEBUG_STOP_BREAKPOINT);

	ATARI_MonitorArmGo(0x1000);
	ck("continue does not stop elsewhere",
	   ATARI_DebugShouldStop(0x2000) == ATARI_DEBUG_STOP_NONE);
	ATARI_DebugInstructionDone();
	ck("breakpoint at same PC after step",
	   ATARI_DebugShouldStop(0x1000) == ATARI_DEBUG_STOP_BREAKPOINT);

	ATARI_MonitorArmStep(0x3000, 2);
	ck("step first boundary", ATARI_DebugShouldStop(0x3000) == ATARI_DEBUG_STOP_NONE);
	ATARI_DebugInstructionDone();
	ck("step second boundary", ATARI_DebugShouldStop(0x3001) == ATARI_DEBUG_STOP_NONE);
	ATARI_DebugInstructionDone();
	ck("step third boundary",
	   ATARI_DebugShouldStop(0x3002) == ATARI_DEBUG_STOP_STEP);

	ATARI_MonitorDisarm();
	ck("disarmed",
	   !ATARI_DebugActive()
	   && ATARI_DebugShouldStop(0x3002) == ATARI_DEBUG_STOP_NONE);

	e[0] = 0;
	a[0] = 0;
	ATARI_MonitorSetBreakpoints(a, e, 8);
	ATARI_MonitorArmGo(0x4000);
	ck("go without breakpoints is inactive", !ATARI_DebugActive());

	{
		int before = trap_count;

		ATARI_MonitorSetFaultTrap(1);
		ck("fault trap enabled", ATARI_MonitorFaultTrapEnabled());

		trap_reason = -1;
		ATARI_DebugTrapBrk(0x1111);
		ck("BRK fault trap",
		   trap_count == before + 1
		   && trap_reason == ATARI_DEBUG_STOP_BRK);

		trap_reason = -1;
		ATARI_DebugTrapCpuFault(0x2222);
		ck("CPU fault trap",
		   trap_count == before + 2
		   && trap_reason == ATARI_DEBUG_STOP_FAULT);

		ATARI_MonitorHoldFaultTrap(1);
		before = trap_count;
		ATARI_DebugTrapBrk(0x1111);
		ATARI_DebugTrapCpuFault(0x2222);
		ck("held fault trap stays enabled without opening Monitor",
		   ATARI_MonitorFaultTrapEnabled() && trap_count == before);

		ATARI_MonitorHoldFaultTrap(0);
		ATARI_DebugTrapCpuFault(0x2222);
		ck("released fault trap opens Monitor",
		   trap_count == before + 1
		   && trap_reason == ATARI_DEBUG_STOP_FAULT);

		ATARI_MonitorSetFaultTrap(0);
		ck("fault trap disabled", !ATARI_MonitorFaultTrapEnabled());
	}

	printf(fails ? "FAILURES %d\n" : "ALL PASS\n", fails);
	return fails ? 1 : 0;
}
