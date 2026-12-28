/* Headless host test frontend for the c2c static port.
 *
 *   c2c-host <disc.bin> <frames> [outdir] [pad script]
 *
 * Runs the game for <frames> vblanks as fast as possible, writes every
 * C2C_SHOT_EVERY-th frame (default 100) as outdir/fNNNNN.ppm, the audio as
 * outdir/audio.wav, and prints timing. Pad script: "frame+len:buttons,..."
 * with buttons as hex C2C_PAD_* bits, e.g. "300+10:8,600+10:4000".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "c2c_port.h"
#include "c2c_hwgpu.h"

void c2c_debug_line(char *buf, int n);
void c2c_debug_dump_ram(const char *path);
static const char *outdir = ".";
static long max_frames;
static long frame_no;
static int shot_every = 100;
/* the frame as the E7 frontend keeps it: RGBA5551, same conversion code */
static uint16_t fb[640 * 512];
static int last_w, last_h;
static FILE *wav;
static long wav_frames;
static double t_start;
/* C2C_HW=1|2: hardware renderer (scale); drawn with GLES2 in x86 builds */
static int hw_scale, hw_gpu_frame;
#ifdef C2C_HOST_GL
int host_gl_init(int scale);
int host_gl_frame(void);
unsigned char *host_gl_read(int *w, int *h);
void host_gl_cache_stats(unsigned *decoded, unsigned *resets, unsigned *fallback);
void host_gl_timing(char *buf, int size);
#endif

struct pad_ev { long frame, len; unsigned buttons; };
static struct pad_ev pad_evs[64];
static int n_pad_evs;

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

void c2c_port_log(int level, const char *level_name, int category, const char *msg)
{
	fprintf(stderr, "[%s/%d] %s\n", level_name, category, msg);
}

/* keep in sync with e7/qt/main.cpp */
static void conv15(uint16_t *d, const uint16_t *s, int n)
{
	int i = 0;
	if (!((uintptr_t)s & 2) && !((uintptr_t)d & 2)) {
		const uint32_t *s2 = (const uint32_t *)s;
		uint32_t *d2 = (uint32_t *)d;
		for (; i + 2 <= n; i += 2) {
			const uint32_t x = *s2++;
			*d2++ = ((x & 0x001f001f) << 11) | ((x & 0x03e003e0) << 1) | ((x >> 9) & 0x003e003e) | 0x00010001;
		}
	}
	for (; i < n; i++) {
		const uint32_t p = s[i];
		d[i] = (uint16_t)(((p & 0x1f) << 11) | ((p & 0x3e0) << 1) | ((p >> 9) & 0x3e) | 1);
	}
}

static void conv24(uint16_t *d, const uint8_t *s, int n)
{
	int i;
	for (i = 0; i < n; i++, s += 3)
		d[i] = (uint16_t)(((s[0] >> 3) << 11) | ((s[1] >> 3) << 6) | ((s[2] >> 3) << 1) | 1);
}

void c2c_port_frame(const uint16_t *vram, int w, int h, int bgr24)
{
	int y;
	if (w > 640) w = 640;
	if (h > 512) h = 512;
	last_w = w, last_h = h;
	if (!vram) {
		memset(fb, 0, sizeof(fb));
		return;
	}
	for (y = 0; y < h; y++) {
		const uint16_t *s = vram + y * 1024;
		if (bgr24)
			conv24(fb + y * w, (const uint8_t *)s, w);
		else
			conv15(fb + y * w, s, w);
	}
}

/* C2C_HWSTAT=<first frame>: the GL thread's workload per frame instead of
   drawing: vertices, draw calls, filled pixels (PSX resolution), uploads */
static long hwstat_from = -1;
static double hs_n, hs_tri, hs_calls, hs_px, hs_semipx, hs_up, hs_ops;
static double hs_max_calls, hs_max_px, hs_max_tri;

static double tri_area(const c2c_hwvert *v)
{
	double a = ((double)(v[1].x - v[0].x) * (v[2].y - v[0].y) - (double)(v[2].x - v[0].x) * (v[1].y - v[0].y)) / 2;
	return a < 0 ? -a : a;
}

/* textures per frame: distinct (page, CLUT, depth) keys and their texel bounding boxes */
#define TS_MAX 512
static double ts_keys, ts_max_keys, ts_texels, ts_max_texels, ts_dirty_tex;
static unsigned ts_all[4096];
static int ts_nall;

static void texstat_frame(const c2c_hwframe *f, int (*rects)[4], int nd)
{
	static unsigned key[TS_MAX];
	static int box[TS_MAX][4];
	int n = 0, i, k;
	double texels = 0;
	for (i = 0; i < f->nv; i++) {
		const c2c_hwvert *v = &f->v[i];
		unsigned kk;
		if (!(v->f & C2C_HWF_TEX))
			continue;
		kk = (unsigned)(v->tx / 64) | (unsigned)(v->ty / 256) << 4 | (unsigned)(v->f & (C2C_HWF_D8 | C2C_HWF_D15)) << 5;
		if (!(v->f & C2C_HWF_D15))
			kk |= (unsigned)(v->cx / 16) << 10 | (unsigned)v->cy << 16;
		for (k = 0; k < n && key[k] != kk; k++);
		if (k == n) {
			if (n == TS_MAX)
				continue;
			key[n] = kk;
			box[n][0] = box[n][2] = v->u;
			box[n][1] = box[n][3] = v->v;
			n++;
		}
		if (v->u < box[k][0]) box[k][0] = v->u;
		if (v->u > box[k][2]) box[k][2] = v->u;
		if (v->v < box[k][1]) box[k][1] = v->v;
		if (v->v > box[k][3]) box[k][3] = v->v;
	}
	for (k = 0; k < n; k++) {
		int j;
		texels += (double)(box[k][2] - box[k][0] + 1) * (box[k][3] - box[k][1] + 1);
		for (j = 0; j < ts_nall && ts_all[j] != key[k]; j++);
		if (j == ts_nall && ts_nall < 4096)
			ts_all[ts_nall++] = key[k];
	}
	/* CPU writes outside the two framebuffers (y < 256 x 0..639? count all not in display areas) */
	for (i = 0; i < nd; i++)
		if (!(rects[i][0] + rects[i][2] <= 512 && rects[i][1] + rects[i][3] <= 512 && rects[i][2] >= 256))
			ts_dirty_tex++;
	ts_keys += n;
	ts_texels += texels;
	if (n > ts_max_keys) ts_max_keys = n;
	if (texels > ts_max_texels) ts_max_texels = texels;
}

static void hwstat_frame(const c2c_hwframe *f)
{
	int i, k, calls = 0;
	double px = 0, semipx = 0, up = 0;
	int rects[64][4];
	const int nd = c2c_hw_take_dirty(rects, 64);
	if (nd < 0)
		up = 1024 * 512 * 2;
	for (i = 0; i < nd; i++)
		up += rects[i][2] * rects[i][3] * 2;
	for (i = 0; i < f->nop; i++) {
		const c2c_hwop *o = &f->op[i];
		if (o->type == C2C_HWOP_DRAW) {
			calls++;
			for (k = o->a; k + 2 < o->a + o->b; k += 3)
				px += tri_area(&f->v[k]);
			if (o->mode >= 0 && (int)o->color < o->a + o->b) {
				calls++;
				for (k = o->color; k + 2 < o->a + o->b; k += 3)
					semipx += tri_area(&f->v[k]);
			}
		} else if (o->type == C2C_HWOP_FILL) {
			calls++;
			px += o->c * o->d;
		} else if (o->type == C2C_HWOP_BLIT) {
			calls++;
			px += o->c * o->d;
		}
	}
	if (frame_no < hwstat_from)
		return;
	texstat_frame(f, rects, nd < 0 ? 0 : nd);
	hs_n++;
	hs_tri += f->nv / 3;
	hs_calls += calls;
	hs_px += px;
	hs_semipx += semipx;
	hs_up += up;
	hs_ops += f->nop;
	if (calls > hs_max_calls) hs_max_calls = calls;
	if (px + semipx > hs_max_px) hs_max_px = px + semipx;
	if (f->nv / 3 > hs_max_tri) hs_max_tri = f->nv / 3;
}

static void hwstat_report(void)
{
	if (hs_n < 1)
		return;
	printf("hwstat: %.0f frames from #%ld\n", hs_n, hwstat_from);
	printf("  triangles/frame %.0f (max %.0f), vertex data %.1f KB\n", hs_tri / hs_n, hs_max_tri,
		hs_tri / hs_n * 3 * sizeof(c2c_hwvert) / 1024);
	printf("  GL calls (draw/fill/blit)/frame %.1f (max %.0f), ops %.1f\n", hs_calls / hs_n, hs_max_calls, hs_ops / hs_n);
	printf("  pixels filled/frame %.0f + %.0f blended pass (max %.0f) at 1x; x4 at 2x\n",
		hs_px / hs_n, hs_semipx / hs_n, hs_max_px);
	printf("  texture upload %.1f KB/frame\n", hs_up / hs_n / 1024);
	printf("  textures: %.1f (page,clut,depth) keys/frame (max %.0f), %d over the run; texel bbox %.0f/frame (max %.0f); CPU writes outside framebuffers %.2f/frame\n",
		ts_keys / hs_n, ts_max_keys, ts_nall, ts_texels / hs_n, ts_max_texels, ts_dirty_tex / hs_n);
}

void c2c_port_hwframe(void)
{
#ifdef C2C_HOST_GL
	if (hwstat_from < 0) {
		hw_gpu_frame = host_gl_frame();
		return;
	}
#endif
	{
		c2c_hwframe *f;
		while ((f = c2c_hw_next()) != NULL) {
			hw_gpu_frame = !f->cpu_frame;
			if (hwstat_from >= 0)
				hwstat_frame(f);
			c2c_hw_release(f);
		}
	}
}

void c2c_port_audio(const int16_t *samples, int frames)
{
	if (wav) {
		fwrite(samples, 4, frames, wav);
		wav_frames += frames;
	}
}

static void put32(FILE *f, unsigned v) { fputc(v, f); fputc(v >> 8, f); fputc(v >> 16, f); fputc(v >> 24, f); }
static void put16(FILE *f, unsigned v) { fputc(v, f); fputc(v >> 8, f); }

static void wav_header(void)
{
	fseek(wav, 0, SEEK_SET);
	fwrite("RIFF", 1, 4, wav); put32(wav, 36 + wav_frames * 4);
	fwrite("WAVEfmt ", 1, 8, wav); put32(wav, 16); put16(wav, 1); put16(wav, 2);
	put32(wav, 44100); put32(wav, 44100 * 4); put16(wav, 4); put16(wav, 16);
	fwrite("data", 1, 4, wav); put32(wav, wav_frames * 4);
	fseek(wav, 0, SEEK_END);
}

static void shot(void)
{
	char path[600];
	FILE *f;
	int i;
	snprintf(path, sizeof(path), "%s/f%05ld.ppm", outdir, frame_no);
	f = fopen(path, "wb");
	if (!f)
		return;
#ifdef C2C_HOST_GL
	if (hw_scale && hw_gpu_frame) {
		int w, h;
		unsigned char *rgb = host_gl_read(&w, &h);
		fprintf(f, "P6\n%d %d\n255\n", w, h);
		fwrite(rgb, 3, w * h, f);
		free(rgb);
		fclose(f);
		return;
	}
#endif
	fprintf(f, "P6\n%d %d\n255\n", last_w, last_h);
	for (i = 0; i < last_w * last_h; i++) {
		unsigned p = fb[i];
		fputc((p >> 11 & 31) << 3, f);
		fputc((p >> 6 & 31) << 3, f);
		fputc((p >> 1 & 31) << 3, f);
	}
	fclose(f);
}

#ifdef C2C_PROF
/* qemu plugin markers (e7/prof/run.sh): counters are snapshotted on entry */
static volatile unsigned mark_hits[5];
__attribute__((noinline, noipa)) void e7prof_mark_frame(void) { mark_hits[0]++; }
__attribute__((noinline, noipa)) void e7prof_mark_gpu_begin(void) { mark_hits[1]++; }
__attribute__((noinline, noipa)) void e7prof_mark_gpu_end(void) { mark_hits[2]++; }
__attribute__((noinline, noipa)) void e7prof_mark_spu_begin(void) { mark_hits[3]++; }
__attribute__((noinline, noipa)) void e7prof_mark_spu_end(void) { mark_hits[4]++; }
#endif

uint16_t c2c_port_vsync(void)
{
	uint16_t pad = 0;
	int i;
#ifdef C2C_PROF
	e7prof_mark_frame();
#endif
	frame_no++;
	{
		extern FILE *c2c_trace_f;
		static long tr = -1;
		if (tr < 0) tr = getenv("C2C_TRACE") ? atol(getenv("C2C_TRACE")) : 0;
		if (tr && frame_no == tr) {
			char tp[600];
			snprintf(tp, sizeof(tp), "%s/trace.txt", outdir);
			c2c_trace_f = fopen(tp, "w");
		} else if (tr && frame_no == tr + 2 && c2c_trace_f) {
			fclose(c2c_trace_f);
			c2c_trace_f = NULL;
		}
	}
	if (frame_no % shot_every == 0) {
		double t = now_s() - t_start;
		shot();
		fprintf(stderr, "frame %ld  %dx%d  %.1f fps\n", frame_no, last_w, last_h, frame_no / t);
		if (getenv("C2C_DEBUG")) {
			char line[200];
			c2c_debug_line(line, sizeof(line));
			fprintf(stderr, "  %s\n", line);
			if (atoi(getenv("C2C_DEBUG")) > 1) {
				char rp[600];
				snprintf(rp, sizeof(rp), "%s/ram%05ld.bin", outdir, frame_no);
				c2c_debug_dump_ram(rp);
			}
		}
	}
	if (frame_no >= max_frames) {
		double t = now_s() - t_start;
		shot();
		if (wav) {
			wav_header();
			fclose(wav);
		}
		hwstat_report();
#ifdef C2C_HOST_GL
		if (hw_scale && hwstat_from < 0) {
			unsigned dec, res, fb;
			host_gl_cache_stats(&dec, &res, &fb);
			char tm[200];
			printf("texture cache: %u decodes, %u atlas restarts, %u frames without it\n", dec, res, fb);
			host_gl_timing(tm, sizeof(tm));
			printf("%s\n", tm);
		}
#endif
		printf("done: %ld frames in %.2f s = %.1f fps (%.2fx PAL)\n", frame_no, t, frame_no / t, frame_no / t / 50.0);
		exit(0);
	}
	for (i = 0; i < n_pad_evs; i++)
		if (frame_no >= pad_evs[i].frame && frame_no < pad_evs[i].frame + pad_evs[i].len)
			pad |= pad_evs[i].buttons;
	return pad;
}

int main(int argc, char **argv)
{
	char path[600];
	if (argc < 3) {
		fprintf(stderr, "usage: %s disc.bin frames [outdir] [pad script]\n", argv[0]);
		return 1;
	}
	{
		FILE *d = fopen(argv[1], "rb");
		if (!d) {
			fprintf(stderr, "%s: cannot open the disc image %s\n", argv[0], argv[1]);
			return 1;
		}
		fclose(d);
	}
	max_frames = atol(argv[2]);
	if (argc > 3)
		outdir = argv[3];
	if (argc > 4) {
		char *s = argv[4];
		while (*s && n_pad_evs < 64) {
			struct pad_ev *e = &pad_evs[n_pad_evs++];
			e->frame = strtol(s, &s, 10);
			e->len = 1;
			if (*s == '+')
				e->len = strtol(s + 1, &s, 10);
			if (*s == ':')
				e->buttons = strtoul(s + 1, &s, 16);
			if (*s == ',')
				s++;
		}
	}
	if (getenv("C2C_SHOT_EVERY"))
		shot_every = atoi(getenv("C2C_SHOT_EVERY"));
	if (getenv("C2C_NOSOUND"))
		c2c_options.sound = 0;
	if (getenv("C2C_WIDE"))
		c2c_options.widescreen = atoi(getenv("C2C_WIDE"));
	if (getenv("C2C_FRAMESKIP"))
		c2c_options.frameskip = atoi(getenv("C2C_FRAMESKIP"));
	if (getenv("C2C_HW") && atoi(getenv("C2C_HW")) > 0) {
		hw_scale = atoi(getenv("C2C_HW"));
		if (getenv("C2C_HWSTAT"))
			hwstat_from = atol(getenv("C2C_HWSTAT"));
#ifdef C2C_HOST_GL
		if (hwstat_from < 0 && !host_gl_init(hw_scale)) {
			fprintf(stderr, "C2C_HW: no GLES2\n");
			return 1;
		}
#endif
		c2c_options.renderer = 1;
	}
	snprintf(path, sizeof(path), "%s/audio.wav", outdir);
	if (c2c_options.sound) {
		wav = fopen(path, "wb");
		if (wav)
			wav_header();
	}
	snprintf(path, sizeof(path), "%s/memcard1", outdir);
	c2c_set_paths(argv[1], path);
	t_start = now_s();
	c2c_run();
	return 0;
}
