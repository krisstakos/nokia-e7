/* The N64's OS for the recompiled game: threads, message queues, events, DMA with overlay tracking,
 * video/audio/RSP events and the function table.
 *
 * All game threads run as coroutines on one host thread, strictly by priority, like libultra does on
 * the N64's single CPU. Hardware events are delivered when every thread waits. */
#include <stdio.h>
#include <stdlib.h>
#include "os.h"
#include "sections.h"

u32 tz_ram[TZ_RAM_SIZE / 4 + 64] __attribute__((aligned(64)));
u32 tz_sp;
tz_fpr tz_f0, tz_f12, tz_f14;
u32 *tz_rom;
u32 tz_rom_size;
tz_stats_t tz_stats;
extern u32 z_main(void) __attribute__((weak));

/* ---- coroutines -------------------------------------------------------------------------- */

void tz_switch(void **save_sp, void *load_sp);

#if defined(__arm__)
__asm__(
	".text\n.arm\n.align 2\n.global tz_switch\n.type tz_switch, %function\ntz_switch:\n"
	"	stmfd sp!, {r3-r11, lr}\n"          /* r3 keeps the stack 8-aligned */
	"	fstmfdd sp!, {d8-d15}\n"
	"	str sp, [r0]\n"
	"	mov sp, r1\n"
	"	fldmfdd sp!, {d8-d15}\n"
	"	ldmfd sp!, {r3-r11, lr}\n"
	"	bx lr\n.size tz_switch, .-tz_switch\n");
#define FRAME_WORDS (16 + 10)
static void *first_frame(u8 *top, void (*entry)(void))
{
	u32 *sp = (u32 *)((uintptr_t)top & ~7u) - FRAME_WORDS;
	memset(sp, 0, FRAME_WORDS * 4);
	sp[FRAME_WORDS - 1] = (u32)entry;
	return sp;
}
#define STACK_BIG (96 * 1024)
#define STACK_SMALL (32 * 1024)
#elif defined(__x86_64__)
__asm__(
	".text\n.globl tz_switch\n.type tz_switch, @function\ntz_switch:\n"
	"	pushq %rbp\n	pushq %rbx\n	pushq %r12\n	pushq %r13\n	pushq %r14\n	pushq %r15\n"
	"	movq %rsp, (%rdi)\n	movq %rsi, %rsp\n"
	"	popq %r15\n	popq %r14\n	popq %r13\n	popq %r12\n	popq %rbx\n	popq %rbp\n	ret\n"
	".size tz_switch, .-tz_switch\n");
static void *first_frame(u8 *top, void (*entry)(void))
{
	u64 *sp = (u64 *)((uintptr_t)top & ~15ul) - 8;
	memset(sp, 0, 64);
	sp[6] = (u64)(uintptr_t)entry;
	return sp;
}
#define STACK_BIG (1024 * 1024)
#define STACK_SMALL (256 * 1024)
#else
#error "write tz_switch for this CPU"
#endif

enum { T_FREE, T_STOPPED, T_READY, T_RECV, T_SEND, T_DEAD };
typedef struct {
	int state, pri, id;
	u32 os, entry, arg, n64sp, mq, seq;
	u8 *stack;
	void *sp;
} Thread;
#define NTHREAD 16
static Thread thr[NTHREAD];
static Thread *cur;
static void *sched_sp;
static u32 seqno;

static Thread *by_os(u32 os)
{
	int i;
	if (os == 0) return cur;
	for (i = 0; i < NTHREAD; i++) if (thr[i].state != T_FREE && thr[i].os == os) return &thr[i];
	tzp_log("os: unknown thread %08x", os);
	return 0;
}

static void to_sched(void)
{
	Thread *t = cur;
	t->n64sp = tz_sp;
	tz_switch(&t->sp, sched_sp);
	tz_sp = t->n64sp;
}

static void thread_start(void)
{
	tz_sp = cur->n64sp;
	((u32 (*)(u32, u32, u32, u32))tz_fn(cur->entry))(cur->arg, 0, 0, 0);
	cur->state = T_DEAD;
	to_sched();
	abort();
}

static void ready(Thread *t) { t->state = T_READY; t->seq = ++seqno; }

static Thread *best(void)
{
	Thread *b = 0;
	int i;
	for (i = 0; i < NTHREAD; i++) {
		Thread *t = &thr[i];
		if (t->state == T_READY && (!b || t->pri > b->pri || (t->pri == b->pri && (s32)(t->seq - b->seq) < 0))) b = t;
	}
	return b;
}

/* lets a more important thread run first */
static void preempt(void)
{
	Thread *b;
	if (!cur) return;
	b = best();
	if (b && b != cur && b->pri > cur->pri) to_sched();
}

void tz_idle(void)
{
	cur->state = T_DEAD;              /* libultra's idle loops: nothing ever wakes them */
	for (;;) to_sched();
}

static u32 polls;
void tz_poll(void) { if ((++polls & 15) == 0) { ready(cur); to_sched(); } }

u32 hle_osCreateThread(u32 t, u32 id, u32 entry, u32 arg)
{
	u32 sp = ARG5; int pri = (int)ARG6, i;
	Thread *n = 0;
	for (i = 0; i < NTHREAD && !n; i++) if (thr[i].state != T_FREE && thr[i].os == t) n = &thr[i];
	for (i = 0; i < NTHREAD && !n; i++) if (thr[i].state == T_FREE) n = &thr[i];
	if (!n) tzp_fatal("too many threads");
	n->os = t; n->id = (int)id; n->entry = entry; n->arg = arg; n->pri = pri; n->state = T_STOPPED; n->n64sp = sp - 16;
	{
		u32 size = pri == 10 || id == 3 ? STACK_BIG : STACK_SMALL;
		if (!n->stack) n->stack = (u8 *)malloc(size);
		if (!n->stack) tzp_fatal("no memory for a thread stack");
		n->sp = first_frame(n->stack + size, thread_start);
	}
	SW(t + 4, pri); SW(t + 0x14, id); SH(t + 0x10, 1);
	tzp_log("os: thread %d entry %08x pri %d", id, entry, pri);
	return 0;
}

u32 hle_osStartThread(u32 t) { Thread *n = by_os(t); if (n && n->state == T_STOPPED) { ready(n); preempt(); } return 0; }
u32 hle_osDestroyThread(u32 t)
{
	Thread *n = by_os(t);
	if (!n) return 0;
	n->state = T_DEAD;
	if (n == cur) for (;;) to_sched();
	return 0;
}
u32 hle_osYieldThread(void) { ready(cur); to_sched(); return 0; }
u32 hle_osGetThreadPri(u32 t) { Thread *n = by_os(t); return n ? n->pri : 0; }
u32 hle_osSetThreadPri(u32 t, u32 pri) { Thread *n = by_os(t); if (n) { n->pri = pri; SW(n->os + 4, pri); preempt(); } return 0; }

/* ---- message queues (OSMesgQueue stays in N64 memory: the game looks at validCount) -------- */

#define MQ_VALID(q) LW((q) + 8)
#define MQ_FIRST(q) LW((q) + 12)
#define MQ_COUNT(q) LW((q) + 16)
#define MQ_MSG(q)   LW((q) + 20)

u32 hle_osCreateMesgQueue(u32 q, u32 msg, u32 n)
{
	SW(q, 0); SW(q + 4, 0); MQ_VALID(q) = 0; MQ_FIRST(q) = 0; MQ_COUNT(q) = n; MQ_MSG(q) = msg;
	return 0;
}

static void wake(u32 q, int state)
{
	Thread *b = 0; int i;
	for (i = 0; i < NTHREAD; i++) {
		Thread *t = &thr[i];
		if (t->state == state && t->mq == q && (!b || t->pri > b->pri || (t->pri == b->pri && (s32)(t->seq - b->seq) < 0))) b = t;
	}
	if (b) ready(b);
}

static u32 wrap(u32 i, u32 n) { while (i >= n) i -= n; return i; }

static int put(u32 q, u32 msg, int front)
{
	u32 n = MQ_COUNT(q), v = MQ_VALID(q);
	if (v >= n) return 0;
	if (front) { MQ_FIRST(q) = wrap(MQ_FIRST(q) + n - 1, n); SW(MQ_MSG(q) + MQ_FIRST(q) * 4, msg); }
	else SW(MQ_MSG(q) + wrap(MQ_FIRST(q) + v, n) * 4, msg);
	MQ_VALID(q) = v + 1;
	wake(q, T_RECV);
	return 1;
}

static u32 send(u32 q, u32 msg, u32 block, int front)
{
	while (!put(q, msg, front)) {
		if (!block) return (u32)-1;
		cur->state = T_SEND; cur->mq = q; cur->seq = ++seqno;
		to_sched();
	}
	preempt();
	return 0;
}
u32 hle_osSendMesg(u32 q, u32 msg, u32 block) { return send(q, msg, block, 0); }
u32 hle_osJamMesg(u32 q, u32 msg, u32 block) { return send(q, msg, block, 1); }
void tz_send(u32 q, u32 msg) { if (q) put(q, msg, 0); }

u32 hle_osRecvMesg(u32 q, u32 msg, u32 block)
{
	u32 v;
	while ((v = MQ_VALID(q)) == 0) {
		if (!block) return (u32)-1;
		cur->state = T_RECV; cur->mq = q; cur->seq = ++seqno;
		to_sched();
	}
	if (msg) SW(msg, LW(MQ_MSG(q) + MQ_FIRST(q) * 4));
	MQ_FIRST(q) = wrap(MQ_FIRST(q) + 1, MQ_COUNT(q));
	MQ_VALID(q) = v - 1;
	wake(q, T_SEND);
	preempt();
	return 0;
}

static struct { u32 mq, msg; } events[16];
u32 hle_osSetEventMesg(u32 ev, u32 q, u32 msg) { if (ev < 16) { events[ev].mq = q; events[ev].msg = msg; } return 0; }
void tz_event(int ev) { tz_send(events[ev].mq, events[ev].msg); }

/* ---- time and video ------------------------------------------------------------------------ */

static u64 next_vi, vi_base;
static struct { u32 mq, msg, every, left; } vi_ev;
static int picture;

/* never runs backwards, and follows virtual time in the host test */
u64 hle_osGetTime(void) { u64 t = tzp_time(); return (u64)(u32)t << 32 | (u32)(t >> 32); }   /* v0 = high word */
u32 hle_osGetCount(void) { return (u32)tzp_time(); }
u32 hle_osSetTimer(u32 t, u32 a, u32 b, u32 c) { (void)t; (void)a; (void)b; (void)c; tzp_log("os: osSetTimer is not implemented"); return 0; }

u32 hle_osViSetEvent(u32 q, u32 msg, u32 every) { vi_ev.mq = q; vi_ev.msg = msg; vi_ev.every = vi_ev.left = every ? every : 1; return 0; }
u32 hle_osCreateViManager(u32 p) { (void)p; return 0; }
u32 hle_osViSetMode(u32 m) { (void)m; return 0; }
int tz_vi_black = 1;
u32 hle_osViBlack(u32 on) { tz_vi_black = on & 0xff; return 0; }
u32 hle_osViSetSpecialFeatures(u32 f) { (void)f; return 0; }
u32 hle_osViSwapBuffer(u32 fb) { (void)fb; return 0; }
u32 hle_osViSwapContext(void) { return 0; }
u32 hle_viGetCurrentContext(void) { return 0; }

/* ---- RSP tasks ------------------------------------------------------------------------------ */

static u32 task;
static int ev_sp, ev_dp;                  /* completion events waiting to be delivered */
static u32 gfx_dl, last_dl;               /* a display list to draw; the last one drawn */
static void draw(void)
{
	u64 t0 = tzp_time();
	last_dl = gfx_dl; gfx_dl = 0;
	tz_gfx_task(last_dl);
	tz_stats.gfx_us += (u32)((tzp_time() - t0) * 64 / 3000);
	tz_stats.frames++;
	picture = 1; ev_dp = ev_sp = 1;
}
int tz_redraw(void) { if (!last_dl) return 0; tz_gfx_task(last_dl); return 1; }
u32 hle_osSpTaskLoad(u32 t) { task = t; return 0; }
u32 hle_osSpTaskStartGo(u32 t)
{
	u32 type = LW(t), data = LW(t + 0x30), size = LW(t + 0x34);
	u64 t0 = tzp_time();
	(void)task;
	if (type == 1) {
		/* drawn on the host's own stack: GL drivers want more than a game thread has */
		gfx_dl = data; ready(cur); cur->seq = 0; to_sched();
		return 0;
	} else {
		tz_audio_task(data, size, LW(t + 0x18));
		tz_stats.audio_us += (u32)((tzp_time() - t0) * 64 / 3000);
		tz_stats.audio_tasks++;
	}
	ev_sp = 1;
	return 0;
}
u32 hle_osSpTaskYielded(u32 t) { (void)t; return 0; }
u32 hle_setRspSignal0(u32 a) { (void)a; return 0; }
u32 hle_getRspStatus(void) { return 1; }
u32 hle___osSpGetStatus(void) { return 1; }
u32 hle___osSpSetStatus(u32 a) { (void)a; return 0; }

/* ---- audio output ---------------------------------------------------------------------------- */

static int ai_rate = 22050, ai_n;
static u64 ai_end[2], ai_last;
u32 hle_osAiSetFrequency(u32 f)
{
	u32 div = (u32)(48681812.0f / (float)f + 0.5f);      /* NTSC video clock */
	ai_rate = (int)(48681812u / div);
	tzp_log("audio: %d Hz", ai_rate);
	return ai_rate;
}
int tz_audio_rate(void) { return ai_rate; }
u32 hle_osAiSetNextBuffer(u32 a, u32 size)
{
	static int16_t buf[4096];
	u32 i, n = size / 4;
	u64 now = tzp_time(), start;
	if (ai_n >= 2) return (u32)-1;
	for (i = 0; i < n && i < 2048; i++) { u32 w = LW(a + i * 4); buf[i * 2] = (int16_t)(w >> 16); buf[i * 2 + 1] = (int16_t)w; }
	tzp_audio(buf, (int)i, ai_rate);
	/* Late only because a picture was being drawn: go on where the last one ended, or a little sound is lost each time. */
	start = ai_n ? ai_end[ai_n - 1] : ai_last && now - ai_last < TZ_HZ / 4 ? ai_last : now;
	ai_last = ai_end[ai_n++] = start + (u64)n * TZ_HZ / ai_rate; tz_stats.audio_frames += n;
	return 0;
}
u32 hle_isAiFifoFull(void) { return ai_n >= 2; }

/* ---- the clock that drives everything --------------------------------------------------------- */

static u64 next_event(void) { return ai_n && ai_end[0] < next_vi ? ai_end[0] : next_vi; }
uint64_t tz_next_event(void) { return next_event(); }

int tz_run(uint64_t now)
{
	for (;;) {
		Thread *t;
		while ((t = best()) != 0) {
			if (gfx_dl) draw();
			cur = t;
			tz_switch(&sched_sp, t->sp);
			cur = 0;
		}
		if (ev_sp) { ev_sp = 0; tz_event(4); continue; }
		if (ev_dp) { ev_dp = 0; tz_event(9); continue; }
		if (picture) { picture = 0; return 1; }
		if (!next_vi) next_vi = now + TZ_VI;
		if (next_event() > now) return 0;
		if (ai_n && ai_end[0] <= next_vi) { ai_end[0] = ai_end[1]; ai_n--; tz_event(6); continue; }
		next_vi += TZ_VI;
		if (now > next_vi + 8 * (u64)TZ_VI) next_vi = now;    /* after a pause: do not replay it */
		tz_stats.vis++;
		if (vi_ev.mq && --vi_ev.left == 0) { vi_ev.left = vi_ev.every; tz_send(vi_ev.mq, vi_ev.msg); }
	}
}

/* ---- cartridge DMA and overlays ------------------------------------------------------------- */

void *tz_main_fn[TZ_MAIN_SIZE / 4];
static struct { u32 base, size; void **fn; const tz_section *sec; } slot[] = {
	{ 0x8015C000, 0x34000, 0, 0 }, { 0x80232000, 0xE000, 0, 0 }, { 0x80240000, 0x10000, 0, 0 }
};
#define NSLOT 3

int tz_in_level;

static const tz_entry *entry_near(u32 a)
{
	const tz_entry *e = 0; int i, k;
	for (k = -1; k < NSLOT; k++) {
		const tz_section *s = k < 0 ? &tz_sections[0] : slot[k].sec;
		if (s && a >= s->vram && a < s->vram + s->size) for (i = 0; i < s->nfn && s->fn[i].addr <= a; i++) e = &s->fn[i];
	}
	return e;
}
const char *tz_name(u32 a) { const tz_entry *e = entry_near(a); return e ? e->name : "?"; }

static void overlay_loaded(u32 rom, u32 vram)
{
	int i, k, j;
	for (k = 0; k < NSLOT; k++) {
		if (vram < slot[k].base || vram >= slot[k].base + slot[k].size) continue;
		for (i = 1; i < tz_nsections; i++) {
			const tz_section *s = &tz_sections[i];
			if (rom < s->rom || rom >= s->rom + s->size || vram - s->vram != rom - s->rom) continue;
			if (slot[k].sec == s) return;
			slot[k].sec = s;
			if (k == 0) tz_in_level = s->rom == 0x75510;
			memset(slot[k].fn, 0, slot[k].size);
			if (sizeof(void *) == 8) memset(slot[k].fn, 0, slot[k].size * 2);
			for (j = 0; j < s->nfn; j++) slot[k].fn[(s->fn[j].addr - slot[k].base) >> 2] = s->fn[j].fn;
			tzp_log("overlay %s at %08x", s->name, s->vram);
			return;
		}
	}
}

void *tz_fn_slow(u32 a)
{
	int k; char m[160];
	for (k = 0; k < NSLOT; k++)
		if (a - slot[k].base < slot[k].size && slot[k].fn[(a - slot[k].base) >> 2]) return slot[k].fn[(a - slot[k].base) >> 2];
	snprintf(m, sizeof m, "call to %08x (near %s), which is no known function; overlays %s %s %s", a, tz_name(a),
		slot[0].sec ? slot[0].sec->name : "-", slot[1].sec ? slot[1].sec->name : "-", slot[2].sec ? slot[2].sec->name : "-");
	tzp_fatal(m);
}
void tz_bad_jump(u32 a) { char m[80]; snprintf(m, sizeof m, "jump to %08x (%s)", a, tz_name(a)); tzp_fatal(m); }
void tz_break(u32 pc) { tzp_log("break at %08x (%s)", pc, tz_name(pc)); }
void tz_lowlevel(const char *n) { tzp_log("low-level OS function %s was called", n); }

u32 hle_osCreatePiManager(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 0; }
u32 hle_osPiGetCmdQueue(void) { return 0; }
u32 hle_saveCartBusTiming(void) { return 0; }
u32 hle_osPiStartDma(u32 mb, u32 pri, u32 dir, u32 rom)
{
	u32 ram = ARG5, n = ARG6, mq = ARG7, i;
	(void)pri;
	rom &= 0x0fffffff;
	if (dir == 0 && rom + n <= tz_rom_size) {
		if (!((rom | ram) & 3)) memcpy(TZ_P(ram, 4), tz_rom + rom / 4, (n + 3) & ~3u);
		else for (i = 0; i < n; i++) SB(ram + i, ((u8 *)tz_rom)[(rom + i) ^ 3]);
		overlay_loaded(rom, ram);
		tz_ram_written(ram, n);
	} else tzp_log("odd DMA: dir %d rom %08x ram %08x size %x", dir, rom, ram, n);
	tz_send(mq, mb);
	return 0;
}

/* ---- small things ---------------------------------------------------------------------------- */

u32 hle_osInitialize(void) { return 0; }
u32 hle_noopPostOsInitHook(void) { return 0; }
u32 hle_corrupted_init(void) { return 0; }
u32 hle_setFpuControlStatus(u32 a) { (void)a; return 0; }
u32 hle___osDisableInt(void) { return 0; }
u32 hle___osRestoreInt(u32 a) { (void)a; return 0; }
u32 hle_osWritebackDCacheAll(void) { return 0; }
u32 hle_osInvalDCache(u32 a, u32 n) { (void)a; (void)n; return 0; }
u32 hle_osInvalICache(u32 a, u32 n) { (void)a; (void)n; return 0; }
u32 hle_osWritebackDCache(u32 a, u32 n) { (void)a; (void)n; return 0; }
u32 hle_osVirtualToPhysical(u32 a) { return a & 0x1fffffff; }

/* code in the game's data section: dirties cache lines a..b in steps of 16, returns where it stopped */
u32 hle_cacheMakeDirty(u32 a, u32 b) { do a += 16; while (a < b); return a; }

void tz_read(void *dst, u32 a, u32 n) { u8 *d = (u8 *)dst; while (n--) *d++ = (u8)LBU(a), a++; }
void tz_write(u32 a, const void *src, u32 n) { const u8 *s = (const u8 *)src; while (n--) { SB(a, *s); a++; s++; } }

static void copy(u32 d, u32 s, u32 n)
{
	if (d == s || !n) return;
	if (!((d ^ s) & 3) && (d + n <= s || s + n <= d)) {
		while (n && d & 3) { SB(d, LBU(s)); d++; s++; n--; }
		if (n & ~3u) memcpy(TZ_P(d, 4), TZ_P(s, 4), n & ~3u);
		d += n & ~3u; s += n & ~3u; n &= 3;
		while (n--) { SB(d, LBU(s)); d++; s++; }
	} else if (d < s || d >= s + n) { while (n--) { SB(d, LBU(s)); d++; s++; } }
	else while (n--) SB(d + n, LBU(s + n));
}
u32 hle_memcpy(u32 d, u32 s, u32 n) { copy(d, s, n); return d; }
u32 hle_memmove(u32 d, u32 s, u32 n) { copy(d, s, n); return d; }
u32 hle_bcopy(u32 s, u32 d, u32 n) { copy(d, s, n); return 0; }
static void fill(u32 d, u32 v, u32 n)
{
	while (n && d & 3) { SB(d, v); d++; n--; }
	if (n & ~3u) memset(TZ_P(d, 4), v, n & ~3u);
	d += n & ~3u; n &= 3;
	while (n--) { SB(d, v); d++; }
}
u32 hle_memsetBytes(u32 d, u32 v, u32 n) { fill(d, v, n); return d; }
u32 hle_bzero(u32 d, u32 n) { fill(d, 0, n); return 0; }

#ifdef TZ_CHECK
u32 tz_check(u32 a, u32 n)
{
	if (a - 0x80000000u >= TZ_RAM_SIZE || a & (n - 1)) {
		char m[80]; snprintf(m, sizeof m, "bad %d-byte access at %08x", n, a); tzp_fatal(m);
	}
	return a - 0x80000000u;
}
#endif

/* ---- start ------------------------------------------------------------------------------------ */

const char *tz_pfs_open(const char *path);
const char *tz_init(const char *rom_path, const char *save_path)
{
	FILE *f = fopen(rom_path, "rb");
	u32 i, k;
	if (!f) return "the ROM can't be opened";
	tz_rom_size = 0x1000000;
	tz_rom = (u32 *)malloc(tz_rom_size);
	if (!tz_rom) { fclose(f); return "not enough memory for the ROM"; }
	for (i = 0; i < tz_rom_size; i += 0x40000)
		if (fread((u8 *)tz_rom + i, 1, 0x40000, f) != 0x40000) { fclose(f); return "the ROM must be 16 MB"; }
	fclose(f);
	k = *(u8 *)tz_rom;                         /* .z64 starts 80 37, .v64 37 80, .n64 40 12 */
	if (k != 0x80 && k != 0x37 && k != 0x40) return "this is not an N64 ROM";
	for (i = 0; i < tz_rom_size / 4; i++) {
		u32 w = tz_rom[i];
		if (k == 0x80) tz_rom[i] = __builtin_bswap32(w);
		else if (k == 0x37) tz_rom[i] = w << 16 | w >> 16;
	}
	if (tz_rom[0x10 / 4] != 0xcbfe69c7u) return "this is not Tarzan (USA) 1.0";

	for (i = 0; i < NSLOT; i++) slot[i].fn = (void **)calloc(slot[i].size / 4, sizeof(void *));
	for (i = 0; i < (u32)tz_sections[0].nfn; i++) if (tz_sections[0].fn[i].addr - TZ_MAIN_BASE < TZ_MAIN_SIZE) tz_main_fn[(tz_sections[0].fn[i].addr - TZ_MAIN_BASE) >> 2] = tz_sections[0].fn[i].fn;

	/* what the boot code leaves behind: 1 MB of the ROM at the entry point, then a cleared .bss */
	memcpy(TZ_P(0x80000400u, 4), tz_rom + 0x1000 / 4, 0x100000);
	memset(TZ_P(0x800652D0u, 4), 0, 627568);
	SW(0x80000300u, 1);                        /* osTvType = NTSC */
	SW(0x80000318u, TZ_RAM_SIZE);              /* osMemSize */
	tz_pfs_open(save_path);

	/* main() itself is the first thread */
	tz_sp = 0x800887E0u - 0x40;
	SW(tz_sp + 0x10, 0x800887E0u); SW(tz_sp + 0x14, 127);
	{
		const tz_section *s = &tz_sections[0]; u32 m = 0;
		for (i = 0; i < (u32)s->nfn; i++) if (!strcmp(s->fn[i].name, "main")) m = s->fn[i].addr;
		hle_osCreateThread(0x80000380u, 0, m, 0);
		ready(&thr[0]);
	}
	return 0;
}
