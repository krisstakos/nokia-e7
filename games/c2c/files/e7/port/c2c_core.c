/* c2c static-port core glue: interrupt/event scheduling for the inline cycle
   check (see EMU_RunInterrupts in src/emu.h), logging, paths. */
#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "r3000a.h"
#include "psxcounters.h"
#include "psxhw.h"
#include "c2c_log.h"
#include "c2c_port.h"

/* src/emu.h addresses psxRegs as a flat u32 array */
typedef char c2c_check_gpr[(offsetof(psxRegisters, GPR) == 0) ? 1 : -1];
typedef char c2c_check_cycle[(offsetof(psxRegisters, cycle) == 132 * 4) ? 1 : -1];
typedef char c2c_check_code[(offsetof(psxRegisters, code) == 131 * 4) ? 1 : -1]; /* src/gte.c */
typedef char c2c_check_size[(sizeof(psxRegisters) == 198 * 4) ? 1 : -1]; /* C2C_PSXREGS_WORDS, src/emu.h asm I/O clobbers */
typedef char c2c_check_cp2c[(offsetof(psxRegisters, CP2C) == 98 * 4) ? 1 : -1]; /* src/gte.h */

u32 c2c_cycle_target;

/* PSX clock is 33868800 Hz; never run more than ~1/400 s without looking at
   the event state, so even a missed "force" only costs a little latency */
#define C2C_MAX_SLICE (33868800 / 400)

void c2c_update_cycle_target(void)
{
	u32 now = psxRegs.cycle;
	s32 best = C2C_MAX_SLICE;
	s32 d;
	u32 irq;
	int i;

	if ((psxHu32(0x1070) & psxHu32(0x1074)) && (psxRegs.CP0.n.Status & 0x401) == 0x401)
	{
		c2c_cycle_target = now;
		return;
	}
	d = (s32)(psxNextsCounter + psxNextCounter - now);
	if (d < best)
		best = d;
	irq = psxRegs.interrupt;
	for (i = 0; irq; i++, irq >>= 1)
	{
		if (!(irq & 1))
			continue;
		d = (s32)(psxRegs.intCycle[i].sCycle + psxRegs.intCycle[i].cycle - now);
		if (d < best)
			best = d;
	}
	if (best < 0)
		best = 0;
	c2c_cycle_target = now + (u32)best;
}

/* CORE_VSync busy-waits on the VSync counter the interrupt handler bumps:
   jump straight to the next event instead of spinning 20 cycles at a time */
void c2c_idle_skip(void)
{
	if ((s32)(c2c_cycle_target - psxRegs.cycle) > 0)
		psxRegs.cycle = c2c_cycle_target;
}

/* ---------------------------------------------------------------- logging */

int c2c_log_level = C2C_LOG_INFO;

void c2c_log(int level, int category, const char *fmt, ...)
{
	static const char *names[] = { "debug", "info", "error", "CRITICAL" };
	char buf[512];
	va_list ap;
	if (level < c2c_log_level)
		return;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	c2c_port_log(level, names[level & 3], category, buf);
}

/* ------------------------------------------------------------------ paths */

static char c2c_disc[512] = "c2c.bin";
static char c2c_mcd[512] = "memcard1";

void c2c_set_paths(const char *disc, const char *memcard)
{
	if (disc)
		snprintf(c2c_disc, sizeof(c2c_disc), "%s", disc);
	if (memcard)
		snprintf(c2c_mcd, sizeof(c2c_mcd), "%s", memcard);
}

const char *c2c_disc_path(void)
{
	return c2c_disc;
}

const char *c2c_memcard_path(void)
{
	return c2c_mcd;
}

/* debug: one line of machine state (host build, C2C_DEBUG) */
void c2c_debug_line(char *buf, int n)
{
	u32 h = 2166136261u, h2 = 2166136261u;
	int i;
	const u32 *ram = (const u32 *)psxM;
	for (i = 0; i < 0x200000 / 4; i++)
		h = (h ^ ram[i]) * 16777619u;
	for (i = 0; i < 0x10000 / 4; i++)
		h2 = (h2 ^ ram[i]) * 16777619u;
	snprintf(buf, n, "cyc %08x sp %08x ra %08x gpustat %08x istat %03x imask %03x ram %08x low %08x",
		psxRegs.cycle, psxRegs.GPR.n.sp, psxRegs.GPR.n.ra, GPU_readStatus(),
		psxHu32(0x1070) & 0x7ff, psxHu32(0x1074) & 0x7ff, h, h2);
}

void c2c_debug_dump_ram(const char *path)
{
	FILE *f = fopen(path, "wb");
	if (f) {
		fwrite(psxM, 1, 0x200000, f);
		fwrite(psxH, 1, 0x400, f);   /* scratchpad */
		fclose(f);
	}
}
