/* gpulib renderer for the c2c E7 port: gpu_unai (software, compiled with its
 * renderer_* entry points renamed to unai_*) or hardware mode, which records
 * the drawing commands for the GLES2 replayer. See c2c_hwgpu.h. */
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include "../ext/rearmed/plugins/gpulib/gpu.h"
#include "../ext/rearmed/plugins/gpulib/gpu_timing.h"
#include "c2c_hwgpu.h"

/* gpu_unai (gpulib_if.cpp built with -Drenderer_xxx=unai_renderer_xxx) */
int  unai_renderer_do_cmd_list(uint32_t *list, int count, uint32_t *ex_regs,
		int *cycles_sum, int *cycles_last, int *last_cmd);
int  unai_renderer_init(void);
void unai_renderer_finish(void);
void unai_renderer_sync_ecmds(uint32_t *ecmds);
void unai_renderer_update_caches(int x, int y, int w, int h, int state_changed);
void unai_renderer_flush_queues(void);
void unai_renderer_set_interlace(int enable, int is_odd);
void unai_renderer_set_config(const struct rearmed_cbs *config);
void unai_renderer_notify_screen_change(const struct psx_gpu_screen *screen);

extern const unsigned char cmd_lengths[256];

/* ------------------------------------------------------------------ frames */

#define NFRAMES 3
enum { F_FREE, F_BUILD, F_READY, F_TAKEN };
static c2c_hwframe frames[NFRAMES];
static int fstate[NFRAMES];
static unsigned fseq;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static int hw_on;               /* game thread: hardware mode */
static c2c_hwframe *cur;        /* frame being built */

/* CPU-written VRAM rects for the mirror texture */
#define MAXDIRTY 64
static int dirty[MAXDIRTY][4];
static int ndirty;              /* -1: everything */

/* state of the recorder */
static int off_x, off_y;        /* E5 */
static int tp;                  /* texpage: E1 low bits, updated by textured polys */
static int run_first, run_semi, run_mode, run_semi_first;
static int overflow_logged;

static void sleep_ms(int ms)
{
	struct timespec ts = { 0, ms * 1000000L };
	nanosleep(&ts, NULL);
}

static void close_run(void)
{
	c2c_hwop *o;
	if (!cur || cur->nv == run_first)
		return;
	if (cur->nop < C2C_HW_MAXOPS) {
		o = &cur->op[cur->nop++];
		o->type = C2C_HWOP_DRAW;
		o->mode = run_semi ? run_mode : -1;
		o->a = run_first;
		o->b = cur->nv - run_first;
		o->color = run_semi ? run_semi_first : cur->nv;
	}
	run_first = cur->nv;
	run_semi = 0;
}

static void begin_frame(void);

static void add_op(int type, int x, int y, int w, int h, uint32_t color)
{
	c2c_hwop *o;
	if (!cur)
		begin_frame();
	close_run();
	if (cur->nop >= C2C_HW_MAXOPS)
		return;
	o = &cur->op[cur->nop++];
	o->type = type;
	o->mode = 0;
	o->a = x, o->b = y, o->c = w, o->d = h;
	o->color = color;
}

static void scissor_op(void)
{
	const uint32_t e3 = gpu.ex_regs[3], e4 = gpu.ex_regs[4];
	const int x1 = e3 & 0x3ff, y1 = (e3 >> 10) & 0x1ff;
	const int x2 = e4 & 0x3ff, y2 = (e4 >> 10) & 0x1ff;
	if (x2 < x1 || y2 < y1)
		add_op(C2C_HWOP_SCISSOR, 0, 0, 0, 0, 0);
	else
		add_op(C2C_HWOP_SCISSOR, x1, y1, x2 - x1 + 1, y2 - y1 + 1, 0);
}

/* a new frame to build; waits while all are queued for the GL thread */
static void begin_frame(void)
{
	int i, waited = 0;
	for (;;) {
		pthread_mutex_lock(&lock);
		for (i = 0; i < NFRAMES; i++)
			if (fstate[i] == F_FREE)
				break;
		if (i < NFRAMES) {
			fstate[i] = F_BUILD;
			pthread_mutex_unlock(&lock);
			break;
		}
		if (waited >= 1000) {
			/* the GL thread is gone (stalled): reuse the oldest queued
			   frame, keeping its non-drawing ops */
			int k, best = -1;
			for (k = 0; k < NFRAMES; k++)
				if (fstate[k] == F_READY && (best < 0 || frames[k].seq - frames[best].seq > 0x80000000u))
					best = k;
			if (best >= 0) {
				c2c_hwframe *f = &frames[best];
				int n = 0;
				for (k = 0; k < f->nop; k++)
					if (f->op[k].type != C2C_HWOP_DRAW)
						f->op[n++] = f->op[k];
				f->nop = n;
				f->nv = 0;
				fstate[best] = F_BUILD;
				pthread_mutex_unlock(&lock);
				cur = f;
				run_first = 0;
				run_semi = 0;
				return;
			}
		}
		pthread_mutex_unlock(&lock);
		sleep_ms(1);
		waited++;
	}
	cur = &frames[i];
	cur->nv = 0;
	cur->nop = 0;
	cur->full_upload = 0;
	run_first = 0;
	run_semi = 0;
	scissor_op();
}

void c2c_hw_end_frame(int vram_offset, int w, int h, int bgr24, int blank)
{
	if (!hw_on)
		return;
	if (!cur)
		begin_frame();
	close_run();
	cur->disp_x = (vram_offset / 2) & 1023;
	cur->disp_y = (vram_offset / 2) >> 10;
	cur->disp_w = w;
	cur->disp_h = h;
	cur->cpu_frame = bgr24 || blank;
	pthread_mutex_lock(&lock);
	cur->seq = fseq++;
	fstate[cur - frames] = F_READY;
	pthread_mutex_unlock(&lock);
	cur = NULL;
	c2c_port_hwframe();
}

c2c_hwframe *c2c_hw_next(void)
{
	int i, best = -1;
	pthread_mutex_lock(&lock);
	for (i = 0; i < NFRAMES; i++)
		if (fstate[i] == F_READY && (best < 0 || frames[i].seq - frames[best].seq > 0x80000000u))
			best = i;
	if (best >= 0)
		fstate[best] = F_TAKEN;
	pthread_mutex_unlock(&lock);
	return best >= 0 ? &frames[best] : NULL;
}

int c2c_hw_pending(void)
{
	int i, n = 0;
	pthread_mutex_lock(&lock);
	for (i = 0; i < NFRAMES; i++)
		n += fstate[i] == F_READY;
	pthread_mutex_unlock(&lock);
	return n;
}

void c2c_hw_release(c2c_hwframe *f)
{
	pthread_mutex_lock(&lock);
	fstate[f - frames] = F_FREE;
	pthread_mutex_unlock(&lock);
}

static void mark_dirty(int x, int y, int w, int h)
{
	int i;
	pthread_mutex_lock(&lock);
	if (ndirty >= 0) {
		for (i = 0; i < ndirty; i++)       /* same rect again (streaming): once */
			if (dirty[i][0] == x && dirty[i][1] == y && dirty[i][2] == w && dirty[i][3] == h)
				break;
		if (i == ndirty) {
			if (ndirty == MAXDIRTY)
				ndirty = -1;
			else {
				dirty[ndirty][0] = x, dirty[ndirty][1] = y;
				dirty[ndirty][2] = w, dirty[ndirty][3] = h;
				ndirty++;
			}
		}
	}
	pthread_mutex_unlock(&lock);
}

int c2c_hw_take_dirty(int (*rects)[4], int max)
{
	int n;
	pthread_mutex_lock(&lock);
	n = ndirty;
	if (n > max)
		n = -1;
	if (n > 0)
		memcpy(rects, dirty, n * sizeof(dirty[0]));
	ndirty = 0;
	pthread_mutex_unlock(&lock);
	return n;
}

const uint16_t *c2c_hw_vram(void)
{
	return gpu.vram;
}

int c2c_hw_active(void)
{
	return hw_on;
}

void c2c_hw_set_mode(int on)
{
	on = !!on;
	if (on == hw_on)
		return;
	hw_on = on;
	if (on) {
		off_x = (int32_t)(gpu.ex_regs[5] << 21) >> 21;
		off_y = (int32_t)(gpu.ex_regs[5] << 10) >> 21;
		tp = gpu.ex_regs[1] & 0x7ff;
		pthread_mutex_lock(&lock);
		ndirty = -1;
		pthread_mutex_unlock(&lock);
		begin_frame();
		cur->full_upload = 1;
		add_op(C2C_HWOP_BLIT, 0, 0, 1024, 512, 0);
		scissor_op();
	} else {
		if (cur) {                          /* drop the half-built frame */
			pthread_mutex_lock(&lock);
			fstate[cur - frames] = F_FREE;
			pthread_mutex_unlock(&lock);
			cur = NULL;
		}
		unai_renderer_sync_ecmds(gpu.ex_regs);
	}
}

/* --------------------------------------------------------------- primitives */

static inline int sext11(uint32_t v) { return (int32_t)(v << 21) >> 21; }

static c2c_hwvert *alloc_verts(int n, int semi, int mode)
{
	c2c_hwvert *v;
	if (!cur)
		begin_frame();
	/* a run = opaque prims followed by semi-transparent ones of one mode */
	if (semi) {
		if (run_semi && run_mode != mode)
			close_run();
		if (!run_semi)
			run_semi_first = cur->nv;
		run_semi = 1;
		run_mode = mode;
	} else if (run_semi)
		close_run();
	if (cur->nv + n > C2C_HW_MAXV) {
		if (!overflow_logged) {
			fprintf(stderr, "c2c_hwgpu: vertex buffer full\n");
			overflow_logged = 1;
		}
		return NULL;
	}
	v = &cur->v[cur->nv];
	cur->nv += n;
	return v;
}

/* PSX texpage word -> vertex fields */
static inline void set_tex(c2c_hwvert *v, int page, int clut, int flags)
{
	const int depth = (page >> 7) & 3;
	v->f = flags | (depth == 1 ? C2C_HWF_D8 : depth >= 2 ? C2C_HWF_D15 : 0);
	v->tx = (page & 15) * 64;
	v->ty = ((page >> 4) & 1) * 256;
	v->cx = (clut & 0x3f) * 16;
	v->cy = (clut >> 6) & 0x1ff;
}

static void poly(const uint32_t *w, int cmd)
{
	const int quad = cmd & 8, tex = cmd & 4, gour = cmd & 0x10, semi = cmd & 2;
	const int n = quad ? 4 : 3;
	int i, k, page = tp, clut = 0, flags, mode;
	c2c_hwvert pv[4], *out;
	const uint32_t *p = w + 1;
	uint32_t col = w[0];

	if (tex) {
		clut = w[2] >> 16;
		page = w[gour ? 5 : 4] >> 16;
		tp = (tp & ~0x1ff) | (page & 0x1ff);
	}
	mode = ((tex ? page : tp) >> 5) & 3;
	flags = (tex ? C2C_HWF_TEX : 0) | (tex && (cmd & 1) ? C2C_HWF_RAW : 0) | (semi ? C2C_HWF_SEMI : 0);
	for (i = 0; i < n; i++) {
		c2c_hwvert *v = &pv[i];
		if (gour && i > 0)
			col = *p++;
		v->r = col, v->g = col >> 8, v->b = col >> 16;
		v->x = sext11(*p) + off_x;
		v->y = sext11(*p >> 16) + off_y;
		p++;
		if (tex) {
			v->u = *p & 0xff;
			v->v = (*p >> 8) & 0xff;
			p++;
			set_tex(v, page, clut, flags);
		} else {
			v->u = v->v = 0;
			v->f = flags;
			v->tx = v->ty = v->cx = v->cy = 0;
		}
	}
	/* the PSX skips triangles wider than 1023 or taller than 511 */
	for (k = 0; k < (quad ? 2 : 1); k++) {
		const c2c_hwvert *a = &pv[k], *b = &pv[k + 1], *c = &pv[k + 2];
		int minx = a->x, maxx = a->x, miny = a->y, maxy = a->y;
		if (b->x < minx) minx = b->x; if (b->x > maxx) maxx = b->x;
		if (c->x < minx) minx = c->x; if (c->x > maxx) maxx = c->x;
		if (b->y < miny) miny = b->y; if (b->y > maxy) maxy = b->y;
		if (c->y < miny) miny = c->y; if (c->y > maxy) maxy = c->y;
		if (maxx - minx > 1023 || maxy - miny > 511)
			continue;
		out = alloc_verts(3, semi, mode);
		if (!out)
			return;
		out[0] = *a, out[1] = *b, out[2] = *c;
	}
}

static void rect(const uint32_t *w, int cmd)
{
	const int tex = cmd & 4, semi = cmd & 2;
	int x, y, rw, rh, u = 0, v = 0, clut = 0, i, flags;
	const uint32_t *p = w + 2;
	c2c_hwvert *out, q;

	x = sext11(w[1]) + off_x;
	y = sext11(w[1] >> 16) + off_y;
	if (tex) {
		u = *p & 0xff;
		v = (*p >> 8) & 0xff;
		clut = *p >> 16;
		p++;
	}
	switch ((cmd >> 3) & 3) {
	case 0: rw = *p & 0x3ff; rh = (*p >> 16) & 0x1ff; break;
	case 1: rw = rh = 1; break;
	case 2: rw = rh = 8; break;
	default: rw = rh = 16; break;
	}
	if (!rw || !rh)
		return;
	flags = (tex ? C2C_HWF_TEX : 0) | (tex && (cmd & 1) ? C2C_HWF_RAW : 0) | (semi ? C2C_HWF_SEMI : 0);
	q.r = w[0], q.g = w[0] >> 8, q.b = w[0] >> 16;
	if (tex)
		set_tex(&q, tp, clut, flags);
	else {
		q.f = flags;
		q.tx = q.ty = q.cx = q.cy = 0;
	}
	out = alloc_verts(6, semi, (tp >> 5) & 3);
	if (!out)
		return;
	for (i = 0; i < 6; i++) {
		static const char cx[6] = { 0, 1, 0, 1, 0, 1 }, cy[6] = { 0, 0, 1, 0, 1, 1 };
		out[i] = q;
		out[i].x = x + cx[i] * rw;
		out[i].y = y + cy[i] * rh;
		out[i].u = u + cx[i] * rw;
		out[i].v = v + cy[i] * rh;
	}
}

/* a line as a one pixel wide quad (Crash 2 draws none; kept simple) */
static void line(int x0, int y0, uint32_t c0, int x1, int y1, uint32_t c1, int semi)
{
	c2c_hwvert *out = alloc_verts(6, semi, (tp >> 5) & 3);
	int i, dx = x1 - x0, dy = y1 - y0;
	float ox, oy;
	if (!out)
		return;
	if ((dx < 0 ? -dx : dx) >= (dy < 0 ? -dy : dy))
		ox = 0, oy = 1;
	else
		ox = 1, oy = 0;
	for (i = 0; i < 6; i++) {
		static const char e[6] = { 0, 1, 0, 1, 0, 1 }, s[6] = { 0, 0, 1, 0, 1, 1 };
		const uint32_t c = e[i] ? c1 : c0;
		c2c_hwvert *v = &out[i];
		v->x = (e[i] ? x1 : x0) + (int)(s[i] * ox);
		v->y = (e[i] ? y1 : y0) + (int)(s[i] * oy);
		v->r = c, v->g = c >> 8, v->b = c >> 16;
		v->u = v->v = 0;
		v->f = semi ? C2C_HWF_SEMI : 0;
		v->tx = v->ty = v->cx = v->cy = 0;
	}
}

static int hw_do_cmd_list(uint32_t *list, int list_len, uint32_t *ex_regs,
	int *cycles_sum_out, int *cycles_last, int *last_cmd)
{
	int cpu_cycles_sum = 0, cpu_cycles = *cycles_last;
	uint32_t *start = list, *end = list + list_len;
	int cmd = 0, len = 0;

	for (; list < end; list += 1 + len) {
		cmd = list[0] >> 24;
		len = cmd_lengths[cmd];
		if (list + 1 + len > end) {
			cmd = -1;
			break;
		}
		switch (cmd) {
		case 0x02: {
			const int x = list[1] & 0x3f0, y = (list[1] >> 16) & 0x1ff;
			const int w = ((list[2] & 0x3ff) + 15) & ~15, h = (list[2] >> 16) & 0x1ff;
			add_op(C2C_HWOP_FILL, x, y, w, h, list[0] & 0xffffff);
			gput_sum(cpu_cycles_sum, cpu_cycles, gput_fill(w, h));
			break;
		}
		case 0x20 ... 0x3f:
			poly(list, cmd);
			gput_sum(cpu_cycles_sum, cpu_cycles,
				(cmd & 0x14) == 0x14 ? gput_poly_base_gt() : (cmd & 0x10) ? gput_poly_base_g() :
				(cmd & 4) ? gput_poly_base_t() : gput_poly_base());
			break;
		case 0x40 ... 0x47:
		case 0x50 ... 0x57: {
			const int g = cmd & 0x10;
			const uint32_t c0 = list[0], c1 = g ? list[2] : list[0], p1 = g ? list[3] : list[2];
			line(sext11(list[1]) + off_x, sext11(list[1] >> 16) + off_y, c0,
			     sext11(p1) + off_x, sext11(p1 >> 16) + off_y, c1, cmd & 2);
			gput_sum(cpu_cycles_sum, cpu_cycles, gput_line(0));
			break;
		}
		case 0x48 ... 0x4f:
		case 0x58 ... 0x5f: {
			/* poly-line: [c0 v0] [c1] v1 [c2] v2 ... 0x5xxx5xxx */
			const int g = cmd & 0x10, stride = g ? 2 : 1;
			uint32_t *p = list + 1, pc = list[0];
			int px = sext11(*p) + off_x, py = sext11(*p >> 16) + off_y, n = 0;
			p++;
			for (;;) {
				uint32_t c = pc, v;
				if (p + stride > end) {
					cmd = -1;
					goto breakloop;
				}
				if (n >= 1 && (*p & 0xf000f000) == 0x50005000)
					break;
				if (g)
					c = *p++;
				v = *p++;
				line(px, py, pc, sext11(v) + off_x, sext11(v >> 16) + off_y, c, cmd & 2);
				gput_sum(cpu_cycles_sum, cpu_cycles, gput_line(0));
				px = sext11(v) + off_x, py = sext11(v >> 16) + off_y, pc = c;
				n++;
			}
			len = p - list;             /* the terminator is consumed too */
			break;
		}
		case 0x60 ... 0x7f:
			rect(list, cmd);
			gput_sum(cpu_cycles_sum, cpu_cycles, gput_sprite(16, 16));
			break;
		case 0x1f:
		case 0x80 ... 0xdf:
			goto breakloop;     /* gpulib */
		case 0xe1:
			tp = list[0] & 0x7ff;
			ex_regs[1] = list[0];
			break;
		case 0xe3:
		case 0xe4:
			ex_regs[cmd & 7] = list[0];
			scissor_op();
			break;
		case 0xe5:
			ex_regs[5] = list[0];
			off_x = sext11(list[0]);
			off_y = sext11(list[0] >> 11);
			break;
		case 0xe2:
		case 0xe6:
			ex_regs[cmd & 7] = list[0];
			break;
		}
	}
breakloop:
	ex_regs[1] = (ex_regs[1] & ~0x1ff) | (tp & 0x1ff);
	*cycles_sum_out += cpu_cycles_sum;
	*cycles_last = cpu_cycles;
	*last_cmd = cmd;
	return list - start;
}

/* ------------------------------------------------------------ gpulib hooks */

int renderer_do_cmd_list(uint32_t *list, int count, uint32_t *ex_regs,
	int *cycles_sum, int *cycles_last, int *last_cmd)
{
	if (hw_on)
		return hw_do_cmd_list(list, count, ex_regs, cycles_sum, cycles_last, last_cmd);
	return unai_renderer_do_cmd_list(list, count, ex_regs, cycles_sum, cycles_last, last_cmd);
}

int renderer_init(void) { return unai_renderer_init(); }
void renderer_finish(void) { unai_renderer_finish(); }

void renderer_sync_ecmds(uint32_t *ecmds)
{
	unai_renderer_sync_ecmds(ecmds);
	if (hw_on) {
		int dummy;
		hw_do_cmd_list(&ecmds[1], 6, ecmds, &dummy, &dummy, &dummy);
	}
}

void renderer_update_caches(int x, int y, int w, int h, int state_changed)
{
	unai_renderer_update_caches(x, y, w, h, state_changed);
	if (hw_on && w > 0 && h > 0) {
		/* a CPU write or VRAM copy: mirror it, and show it if it is in the
		   framebuffers (wrapping writes are rare: take the whole width) */
		if (x + w > 1024) x = 0, w = 1024;
		if (y + h > 512) y = 0, h = 512;
		mark_dirty(x, y, w, h);
		add_op(C2C_HWOP_BLIT, x, y, w, h, 0);
	}
}

void renderer_flush_queues(void) { unai_renderer_flush_queues(); }
void renderer_set_interlace(int enable, int is_odd) { unai_renderer_set_interlace(enable, is_odd); }
void renderer_set_config(const struct rearmed_cbs *config) { unai_renderer_set_config(config); }
void renderer_notify_screen_change(const struct psx_gpu_screen *screen) { unai_renderer_notify_screen_change(screen); }
