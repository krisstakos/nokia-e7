/* F3DEX2 display lists -> GLES2 (gl.c). Vertices are transformed here, so draws with different matrices merge. */
#include <math.h>
#include <stdlib.h>
#include "os.h"
#include "gfx.h"

struct tz_gfx_opt tz_gfx_opt = { 640, 360, 0, 1, 1 };

typedef struct { float x, y, z, w; float s, t; u32 col, ep; u16 out; u8 clip, fog; } Vtx;   /* out: its number in the GL buffer while ep == epoch */
static u32 epoch = 1;
typedef struct { u8 fmt, siz, pal, cms, cmt, masks, maskt, shs, sht; u16 line, tmem; u16 uls, ult, lrs, lrt; } Tile;
typedef struct { u32 addr, stride; u16 tmem, words; u8 swap, siz; } Load;

static Vtx vtx[64 + 4];
static float mv[16][4][4], proj[4][4], mvp[4][4];
static int mvtop, mvpdirty, lightdirty;
static u32 seg[16], geom, omh, oml, cc0, cc1;
static u32 prim, env, fogc, blendc, fillc; static float primlod;
static int fogm, fogo, texs, text_, textile, texon;
static Tile tile[8];
static Load load[16]; static int nload;
static u32 timg, timgfmt, timgsiz, timgw, cimg, cimgw, cimgsiz, zimg;
static u32 tlut[16];
static int scx0, scy0, scx1, scy1;
static float vpsx, vpsy, vptx, vpty;
static struct { float dir[3]; u8 col[3]; } light[10]; static int nlight;
static float ldir[10][3];
static u32 half1, half2;
static int dirty;                      /* rebuild the draw state before the next triangle */
static u32 frame_no;

static float kx, ky, ox;               /* N64 pixel -> clip space */
static int seen3d;                     /* triangles drawn in this picture already */

static u32 phys(u32 a) { return 0x80000000u | ((seg[a >> 24 & 15] + (a & 0xffffff)) & (TZ_RAM_SIZE - 1)); }
static u32 rgba(u32 w) { return __builtin_bswap32(w); }       /* N64 RGBA word -> bytes r g b a in memory */

/* ---- matrices ---------------------------------------------------------------------------- */

static void mul(float r[4][4], float a[4][4], float b[4][4])
{
	float t[4][4]; int i, j;
	for (i = 0; i < 4; i++) for (j = 0; j < 4; j++) t[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + a[i][3] * b[3][j];
	memcpy(r, t, sizeof t);
}
static void getmtx(float m[4][4], u32 a)
{
	int i;
	for (i = 0; i < 8; i++) {
		u32 n = LW(a + i * 4), f = LW(a + 32 + i * 4);
		((float *)m)[i * 2] = (float)(s32)((n & 0xffff0000u) | f >> 16) * (1.0f / 65536.0f);
		((float *)m)[i * 2 + 1] = (float)(s32)(n << 16 | (f & 0xffff)) * (1.0f / 65536.0f);
	}
}

/* ---- textures ------------------------------------------------------------------------------ */

typedef struct { u32 addr, pal, key, sum, used; u16 w, h; unsigned tex, own, gen; u8 wraps, wrapt, changes; u16 ax, ay; float iw, ih; } Tex;
#define NTEX 512
#define HTEX 1024
static Tex texs_[NTEX]; static int ntex; static s16 htex[HTEX], hnext[NTEX];

void tz_ram_written(u32 a, u32 n) { (void)a; (void)n; }

static u32 sum(u32 a, u32 bytes)
{
	u32 n = bytes >> 2, step = n > 96 ? n / 96 : 1, s = n, i;
	const u32 *p = (const u32 *)TZ_P(a & ~3u, 4);
	for (i = 0; i < n; i += step) s = (s << 5 | s >> 27) + p[i];
	return s + p[n ? n - 1 : 0];
}

static u16 cvt16(u32 c) { return (u16)c; }    /* RGBA5551 is the same in GL */
static u32 wrapc(u32 x, int mask, int mirror) { u32 m = 1u << mask, r = x & (m - 1); return mirror && x & m ? m - 1 - r : r; }

static u32 pxbuf[256 * 256];

static const Load *find_load(int tmem)
{
	int i; const Load *b = 0;
	for (i = 0; i < nload; i++) if (tmem >= load[i].tmem && tmem < load[i].tmem + (load[i].words ? load[i].words : 1)) b = &load[i];
	return b;
}

/* Backgrounds and counters are rectangles with a small texture each. Those that hold still share a page, so
 * that a whole sky is one draw: [0] 16 bit colours, [1] the rest. A border of one pixel repeats the edge. */
static struct { int f, w, h; unsigned tex; int x, y, row; u32 reset; } page[2] = { { TF_5551, 1024, 512, 0, 0, 0, 0, 0 }, { TF_8888, 512, 512, 0, 0, 0, 0, 0 } };
static unsigned page_gen = 1;
static int page_put(Tex *e, int fmt)
{
	static u32 tmp[130 * 130]; int k = fmt != TF_5551, w = e->w + 2, h = e->h + 2, x, y;
	if (e->w > 128 || e->h > 128) return 0;
	if (page[k].x + w > page[k].w) { page[k].x = 0; page[k].y += page[k].row; page[k].row = 0; }
	if (page[k].y + h > page[k].h) {                          /* full: start over, at most once per picture */
		if (page[0].reset == frame_no) return 0;
		gl_flush(); tz_gl_epoch++; epoch++; page_gen++;
		for (x = 0; x < 2; x++) { page[x].x = page[x].y = page[x].row = 0; page[x].reset = frame_no; }
	}
	if (!page[k].tex) page[k].tex = gl_page(page[k].f, page[k].w, page[k].h);
	for (y = 0; y < h; y++) {
		int sy = y < 1 ? 0 : y > e->h ? e->h - 1 : y - 1;
		for (x = 0; x < w; x++) {
			int i = sy * e->w + (x < 1 ? 0 : x > e->w ? e->w - 1 : x - 1);
			if (!k) ((u16 *)tmp)[y * w + x] = ((u16 *)pxbuf)[i];
			else if (fmt == TF_8888) tmp[y * w + x] = pxbuf[i];
			else { u32 v = ((u16 *)pxbuf)[i], l = v & 255; tmp[y * w + x] = l | l << 8 | l << 16 | (v >> 8) << 24; }
		}
	}
	gl_subtexture(page[k].tex, page[k].f, page[k].x, page[k].y, w, h, tmp);
	e->tex = page[k].tex; e->gen = page_gen; e->ax = page[k].x + 1; e->ay = page[k].y + 1; e->iw = 1.0f / page[k].w; e->ih = 1.0f / page[k].h;
	page[k].x += w; if (h > page[k].row) page[k].row = h;
	return 1;
}

static Tex *get_tex(const Tile *t, int shared)
{
	const Load *l = find_load(t->tmem);
	int tw = ((t->lrs - t->uls) >> 2) + 1, th = ((t->lrt - t->ult) >> 2) + 1, mw, mh, w, h, x, y, fmt, i, srcw, srch;
	u32 addr, stride, pal = 0, key, rows; s16 *hp; Tex *e; int ws, wt, tl = omh >> 14 & 3;
	if (!l) return 0;
	mw = t->masks ? 1 << t->masks : tw; mh = t->maskt ? 1 << t->maskt : th;
	/* N64: bit 1 = clamp, bit 0 = mirror; without a mask the coordinate is clamped */
	ws = !t->masks || (t->cms & 2 && tw <= mw) ? 0 : 1; wt = !t->maskt || (t->cmt & 2 && th <= mh) ? 0 : 1;
	w = ws ? mw : tw; h = wt ? mh : th;
	if (ws && t->cms & 2) { w = tw; ws = 0; }                 /* repeats, then clamps: unrolled below */
	if (wt && t->cmt & 2) { h = th; wt = 0; }
	if (w > 256 || h > 256 || w < 1 || h < 1) { if (w > 256) w = 256; if (h > 256) h = 256; if (w < 1) w = 1; if (h < 1) h = 1; }
	if (ws && t->cms & 1) ws = 2;
	if (wt && t->cmt & 1) wt = 2;
	stride = l->stride ? l->stride : (u32)t->line * (t->siz == 3 ? 16 : 8);
	addr = l->addr + (l->stride ? 0 : (u32)(t->tmem - l->tmem) * 8);
	if (!stride) stride = ((w << t->siz) >> 1) + 7 & ~7u;
	if (t->fmt == 2 || (tl && t->siz < 2)) pal = tlut[t->siz == 0 ? t->pal : 0];
	shared = shared && !ws && !wt;
	key = t->fmt | t->siz << 3 | (shared ? 3 : ws) << 5 | wt << 7 | (t->cms & 3) << 9 | (t->cmt & 3) << 11 | tl << 13 | l->swap << 15 | stride << 16;
	srch = h < mh ? h : mh; srcw = w < mw ? w : mw;
	rows = stride * (u32)srch;
	if ((addr & (TZ_RAM_SIZE - 1)) + rows > TZ_RAM_SIZE) return 0;

	i = (addr >> 3 ^ addr >> 13 ^ key * 31 ^ pal >> 3 ^ w * 7 ^ h * 131) & (HTEX - 1);
	hp = &htex[i];
	for (i = *hp; i >= 0; i = hnext[i]) {
		e = &texs_[i];
		if (e->addr == addr && e->key == key && e->w == w && e->h == h && e->pal == pal) break;
	}
	if (i >= 0) {
		if (e->used == frame_no && (!e->gen || e->gen == page_gen)) return e;
		e->used = frame_no;
		if (e->sum == sum(addr, rows) + (pal ? sum(pal, t->siz ? 512 : 32) : 0)) { if (!e->gen || e->gen == page_gen) return e; }
		else if (e->changes < 255) e->changes++;
	} else {
		if (ntex < NTEX) i = ntex++;
		else {                                                /* replace the one unused for longest */
			u32 best = ~0u; int k, hh;
			for (k = 0; k < NTEX; k++) if (texs_[k].used < best) { best = texs_[k].used; i = k; }
			if (best == frame_no) gl_flush();
			for (hh = 0; hh < HTEX; hh++) { s16 *q = &htex[hh]; while (*q >= 0 && *q != i) q = &hnext[*q]; if (*q == i) { *q = hnext[i]; break; } }
		}
		e = &texs_[i];
		hnext[i] = *hp; *hp = (s16)i;
		e->addr = addr; e->key = key; e->pal = pal; e->w = w; e->h = h; e->used = frame_no; e->changes = 0;
	}
	e->sum = sum(addr, rows) + (pal ? sum(pal, t->siz ? 512 : 32) : 0);
	e->wraps = ws; e->wrapt = wt; e->iw = 1.0f / w; e->ih = 1.0f / h; e->ax = e->ay = 0; e->gen = 0;

	fmt = t->siz == 3 ? TF_8888 : pal ? (tl == 3 ? TF_LA : TF_5551) : t->fmt == 0 ? TF_5551 : TF_LA;
	(void)srcw;
	for (y = 0; y < h; y++) {
		u32 sy = t->maskt ? wrapc(y, t->maskt, t->cmt & 1) : y, row = addr + sy * stride, sw = l->swap && sy & 1 ? 4 : 0;
		u16 *o = (u16 *)pxbuf + y * w; u32 *o32 = pxbuf + y * w;
		const u8 *p8 = (const u8 *)tz_ram + (row - 0x80000000u); u32 sx, c, v;
		for (x = 0; x < w; x++) {
			sx = t->masks ? wrapc(x, t->masks, t->cms & 1) : x;
			switch (t->siz) {
			case 0: {
				c = p8[(sx >> 1) ^ 3 ^ sw]; c = sx & 1 ? c & 15 : c >> 4;
				if (pal) { o[x] = tl == 3 ? (v = LHU(pal + c * 2), v >> 8 | (v & 255) << 8) : cvt16(LHU(pal + c * 2)); break; }
				if (t->fmt == 3) { v = c >> 1; v = v << 5 | v << 2 | v >> 1; o[x] = v | (c & 1 ? 0xff00 : 0); }
				else { v = c * 17; o[x] = v | v << 8; }
				break; }
			case 1:
				c = p8[sx ^ 3 ^ sw];
				if (pal) { o[x] = tl == 3 ? (v = LHU(pal + c * 2), v >> 8 | (v & 255) << 8) : cvt16(LHU(pal + c * 2)); break; }
				if (t->fmt == 3) o[x] = (c >> 4) * 17 | ((c & 15) * 17) << 8; else o[x] = c | c << 8;
				break;
			case 2:
				c = *(const u16 *)(p8 + ((sx * 2) ^ 2 ^ sw));
				o[x] = t->fmt == 0 ? c : c >> 8 | (c & 255) << 8;
				break;
			default: o32[x] = rgba(*(const u32 *)(p8 + ((sx * 4) ^ (sw ? 8 : 0)))); break;
			}
		}
	}
	if (!shared || e->changes > 1 || !page_put(e, fmt)) e->tex = e->own = gl_texture(fmt, w, h, pxbuf, e->own);
	tz_stats.texloads++; tz_stats.texbytes += w * h * (fmt == TF_8888 ? 4 : 2);
	return e;
}

/* ---- draw state ------------------------------------------------------------------------------- */

static Tex *cur0, *cur1; static const Tile *til0, *til1;
static float us0, vs0, uo0, vo0, us1, vs1, uo1, vo1;        /* s,t -> texture coordinates */
static u32 vprim, venv; static int usefog;

static void uvmap(const Tile *t, const Tex *e, int lin, float *us, float *vs, float *uo, float *vo)
{
	float ss = t->shs == 0 ? 1.0f : t->shs <= 10 ? 1.0f / (1 << t->shs) : (float)(1 << (16 - t->shs));
	float st = t->sht == 0 ? 1.0f : t->sht <= 10 ? 1.0f / (1 << t->sht) : (float)(1 << (16 - t->sht));
	float h = lin ? 0.5f : 0.01f;                           /* not exactly between two rows at 1.5 times the size */
	*us = ss * e->iw; *vs = st * e->ih;
	*uo = (h - t->uls * 0.25f + e->ax) * e->iw; *vo = (h - t->ult * 0.25f + e->ay) * e->ih;
}

static int begin_draw(int rect)      /* 2: a rectangle that stays inside its texture */
{
	int two = (omh >> 20 & 3) == 1, cyc = omh >> 20 & 3, fl, bl, zt, zw, dec, lin = (omh >> 12 & 3) != 0 && tz_gfx_opt.filter;
	u32 c0 = cc0, c1 = cc1, b = oml >> 16, p, a, m, bb;
	if (cyc == 2) { c0 = 0xffffff; c1 = 0xfffffbffu; c0 = 0x00ffffff; lin = 0; }   /* copy: replaced below */
	fl = cyc == 2 ? PF_TEX0 : gl_prog_flags(c0, c1, two);
	if (two) fl |= PF_2CYC;
	til0 = &tile[rect ? textile : textile]; til1 = &tile[(textile + 1) & 7];
	cur0 = cur1 = 0;
	if (fl & PF_TEX0) { if (!(cur0 = get_tex(til0, rect == 2))) fl &= ~PF_TEX0; }
	if (fl & PF_TEX1) { if (!(cur1 = get_tex(til1, 0))) { cur1 = cur0; til1 = til0; } }
	/* blender, last cycle */
	if (two) { p = b >> 12 & 3; a = b >> 8 & 3; m = b >> 4 & 3; bb = b & 3; }
	else { p = b >> 14 & 3; a = b >> 10 & 3; m = b >> 6 & 3; bb = b >> 2 & 3; }
	bl = BL_NONE;
	if (cyc < 2 && oml & 0x4000) {
		if (m == 1 && a != 3) bl = bb == 0 ? BL_ALPHA : bb == 3 ? BL_NONE : BL_ADD;
		else if (p == 1 && a == 0 && m == 0) bl = BL_ALPHA;
	}
	usefog = (geom & 0x10000) && !rect && (b >> 14 & 3) == 3 && (b >> 10 & 3) == 2;
	if (usefog) fl |= PF_FOG;
	if (cyc == 2 ? (oml & 3) == 1 : 0) fl |= PF_EDGE;
	else if (cyc < 2 && (oml & 3) == 1) fl |= PF_THRESH;
	else if (cyc < 2 && oml & 0x1000 && bl == BL_NONE) fl |= PF_EDGE;
	if (bl == BL_NONE) fl |= PF_OPAQUE;
	zt = oml & 0x10 && (rect ? oml & 4 : geom & 1); zw = oml & 0x20 && (rect ? oml & 4 : geom & 1); dec = (oml & 0xc00) == 0xc00;
	if (cyc >= 2) zt = zw = dec = 0;
	gl_program(cyc == 2 ? 0xffffffffu : c0, cyc == 2 ? 0xffffffffu : c1, fl);
	gl_state(bl, zt, zw, dec);
	gl_fog(rgba(fogc), primlod, (blendc & 255) / 255.0f);
	if (cur0) { gl_bind(0, cur0->tex, lin, cur0->wraps, cur0->wrapt); uvmap(til0, cur0, lin, &us0, &vs0, &uo0, &vo0); }
	if (fl & PF_TEX1 && cur1) { gl_bind(1, cur1->tex, lin, cur1->wraps, cur1->wrapt); uvmap(til1, cur1, lin, &us1, &vs1, &uo1, &vo1); }
	else { us1 = us0; vs1 = vs0; uo1 = uo0; vo1 = vo0; }
	vprim = rgba(prim); venv = rgba(env);
	epoch++;
	return fl;
}

static void set_scissor(void)
{
	int W = tz_gfx_opt.w, H = tz_gfx_opt.h; float x0, x1, y0, y1;
	x0 = (scx0 * 0.25f * kx - 1.0f) * ox; x1 = (scx1 * 0.25f * kx - 1.0f) * ox;
	if (tz_gfx_opt.wide) { if (scx0 <= 32) x0 = -1; if (scx1 >= (int)(cimgw * 4) - 32) x1 = 1; }
	y0 = scy0 * 0.25f * ky; y1 = scy1 * 0.25f * ky;
	if (y1 > 2) y1 = 2;
	if (x1 <= x0 || y1 <= y0) { gl_scissor(0, 0, 0, 0); return; }
	{
		int a = (int)((x0 + 1) * 0.5f * W + 0.5f), b = (int)((x1 + 1) * 0.5f * W + 0.5f), c = (int)((2 - y1) * 0.5f * H + 0.5f), d = (int)((2 - y0) * 0.5f * H + 0.5f);
		gl_scissor(a, c, b - a, d - c);
	}
}

/* ---- vertices and triangles ---------------------------------------------------------------------- */

static void lights(void)
{
	int i, j; float (*m)[4] = mv[mvtop];
	for (i = 0; i < nlight; i++) {
		float d[3], n = 0;
		for (j = 0; j < 3; j++) { d[j] = light[i].dir[0] * m[j][0] + light[i].dir[1] * m[j][1] + light[i].dir[2] * m[j][2]; n += d[j] * d[j]; }
		n = n > 0 ? 1.0f / (sqrtf(n) * 127.0f) : 0;
		for (j = 0; j < 3; j++) ldir[i][j] = d[j] * n;
	}
	lightdirty = 0;
}

static void unknown_sub(u32 op, u32 w0)
{
	static u32 seen[16]; static int n; int i; u32 k = op << 24 | (op == 0xdc ? w0 & 255 : w0 >> 16 & 255);
	for (i = 0; i < n; i++) if (seen[i] == k) return;
	if (n < 16) { seen[n++] = k; tzp_log("gfx: command %08x is not handled", w0); }
}

static void load_vtx(u32 a, int n, int v0)
{
	float (*m)[4] = mvp; Vtx *v;
	float sx = texs * (1.0f / 65536.0f / 32.0f), sy = text_ * (1.0f / 65536.0f / 32.0f);
	if (v0 < 0 || v0 + n > 64) return;
	if (mvpdirty) { mul(mvp, mv[mvtop], proj); mvpdirty = 0; }
	if (geom & 0x20000 && lightdirty) lights();
	tz_stats.verts += n;
	for (v = &vtx[v0]; n--; v++, a += 16) {
		const u32 *p = (const u32 *)TZ_P(a, 4);
		float x = (float)((s32)p[0] >> 16), y = (float)(s16)p[0], z = (float)((s32)p[1] >> 16), cx, cy, cz, cw;
		v->ep = 0;
		cx = x * m[0][0] + y * m[1][0] + z * m[2][0] + m[3][0];
		cy = x * m[0][1] + y * m[1][1] + z * m[2][1] + m[3][1];
		cz = x * m[0][2] + y * m[1][2] + z * m[2][2] + m[3][2];
		cw = x * m[0][3] + y * m[1][3] + z * m[2][3] + m[3][3];
		v->clip = (cx < -cw * 1.34f) | (cx > cw * 1.34f) << 1 | (cy < -cw) << 2 | (cy > cw) << 3 | (cz > cw) << 4 | (cw < 0.0f) << 5;
		v->s = (float)((s32)p[2] >> 16) * sx; v->t = (float)(s16)p[2] * sy;
		v->col = rgba(p[3]);
		if (geom & 0x20000) {
			float nx = (s8)(p[3] >> 24), ny = (s8)(p[3] >> 16), nz = (s8)(p[3] >> 8);
			int i, r = light[nlight].col[0], g = light[nlight].col[1], b = light[nlight].col[2];
			for (i = 0; i < nlight; i++) {
				float d = nx * ldir[i][0] + ny * ldir[i][1] + nz * ldir[i][2];
				if (d > 0) { d *= 1.0f / 127.0f; r += (int)(light[i].col[0] * d); g += (int)(light[i].col[1] * d); b += (int)(light[i].col[2] * d); }
			}
			if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
			v->col = r | g << 8 | b << 16 | (p[3] & 255) << 24;
			if (geom & 0x40000) {                                /* reflection: normal in view space */
				float (*q)[4] = mv[mvtop];
				float ex = nx * q[0][0] + ny * q[1][0] + nz * q[2][0], ey = nx * q[0][1] + ny * q[1][1] + nz * q[2][1], ez = nx * q[0][2] + ny * q[1][2] + nz * q[2][2];
				float l = ex * ex + ey * ey + ez * ez; l = l > 0 ? 1.0f / sqrtf(l) : 0;
				v->s = (ex * l * 0.5f + 0.5f) * texs * (1.0f / 64.0f / 32.0f) * 0.03125f * 32.0f; v->t = (ey * l * 0.5f + 0.5f) * text_ * (1.0f / 64.0f / 32.0f) * 0.03125f * 32.0f;
			}
		}
		if (geom & 0x10000) {
			float f = cw > 0.001f ? cz / cw * fogm + fogo : 0;
			if (cz < -cw) f = fogo - fogm;
			v->col = (v->col & 0xffffffu) | (u32)(f < 0 ? 0 : f > 255 ? 255 : (int)f) << 24;
		}
		/* viewport, then the picture's own mapping */
		v->x = (cx * vpsx + cw * vptx) * ox; v->y = cy * vpsy + cw * vpty; v->z = cz; v->w = cw;
	}
}

static inline void emit(GVtx *o, const Vtx *v, u32 col)
{
	o->x = v->x; o->y = v->y; o->z = v->z; o->w = v->w;
	o->u0 = v->s * us0 + uo0; o->v0 = v->t * vs0 + vo0; o->u1 = v->s * us1 + uo1; o->v1 = v->t * vs1 + vo1;
	o->shade = col; o->prim = vprim; o->env = venv;
}

static void tri(int a, int b, int c)
{
	const Vtx *p = &vtx[a & 63], *q = &vtx[b & 63], *r = &vtx[c & 63]; GVtx *o;
	if (p->clip & q->clip & r->clip) return;
	if (geom & 0x600) {
		/* sign of the area in homogeneous coordinates: no divisions, right behind the eye too */
		float d = p->x * (q->y * r->w - r->y * q->w) - p->y * (q->x * r->w - r->x * q->w) + p->w * (q->x * r->y - r->x * q->y);
		if ((geom & 0x400 && d <= 0) || (geom & 0x200 && d >= 0)) return;
	}
	if (dirty) { begin_draw(0); dirty = 0; }
	{
		unsigned e = tz_gl_epoch; gl_room(3, 3); if (e != tz_gl_epoch) epoch++;
	}
	if (geom & 0x200000) {
		Vtx *v[3] = { &vtx[a & 63], &vtx[b & 63], &vtx[c & 63] }; int i;
		for (i = 0; i < 3; i++) if (v[i]->ep != epoch) { v[i]->ep = epoch; v[i]->out = (u16)gl_vert(&o); emit(o, v[i], v[i]->col); }
		gl_tri(v[0]->out, v[1]->out, v[2]->out);
	} else { int i = gl_vert(&o); emit(o, p, p->col); gl_vert(&o); emit(o, q, p->col); gl_vert(&o); emit(o, r, p->col); gl_tri(i, i + 1, i + 2); }
	tz_stats.tris++; seen3d = 1;
}

/* ---- rectangles ------------------------------------------------------------------------------------ */

static void quad(float x0, float y0, float x1, float y1, float s0, float t0, float s1, float t1, int flip, int fill, u32 col)
{
	GVtx *o; int i, n0;
	float X[2] = { (x0 * kx - 1.0f) * ox, (x1 * kx - 1.0f) * ox }, Y[2] = { 1.0f - y0 * ky, 1.0f - y1 * ky }, S[2] = { s0, s1 }, T[2] = { t0, t1 };
	n0 = gl_room(4, 6);
	/* the painted sky behind a level: over the whole width */
	if (!fill && tz_gfx_opt.wide && !seen3d && tz_in_level) { X[0] = x0 <= 8 ? -1.0f : x0 * kx - 1.0f; X[1] = x1 >= (float)cimgw - 8 ? 1.0f : x1 * kx - 1.0f; }
	/* fills and fades across the whole picture (a fade is one rectangle with a texture coordinate that stands still) */
	if (tz_gfx_opt.wide && x0 <= 8 && x1 >= (float)cimgw - 8 && (fill || y1 * ky - y0 * ky >= 1.97f)) { X[0] = -1; X[1] = 1; if (y1 * ky >= 1.97f) Y[1] = -1; }
	for (i = 0; i < 4; i++) {
		int a = i & 1, b = i >> 1; float s = S[flip ? b : a], t = T[flip ? a : b];
		gl_vert(&o);
		o->x = X[a]; o->y = Y[b]; o->z = 0; o->w = 1;
		o->u0 = s * us0 + uo0; o->v0 = t * vs0 + vo0; o->u1 = s * us1 + uo1; o->v1 = t * vs1 + vo1;
		o->shade = col; o->prim = vprim; o->env = venv;
	}
	gl_tri(n0, n0 + 1, n0 + 2); gl_tri(n0 + 2, n0 + 1, n0 + 3);
}

static void texrect(u32 w0, u32 w1, int flip)
{
	int cyc = omh >> 20 & 3, st = textile; float x1 = (w0 >> 12 & 0xfff) * 0.25f, y1 = (w0 & 0xfff) * 0.25f, x0 = (w1 >> 12 & 0xfff) * 0.25f, y0 = (w1 & 0xfff) * 0.25f;
	float s = (s16)(half1 >> 16) / 32.0f, t = (s16)half1 / 32.0f, ds = (s16)(half2 >> 16) / 1024.0f, dt = (s16)half2 / 1024.0f, w, h;
	if (cyc == 2) { ds *= 0.25f; x1 += 1; y1 += 1; }
	textile = w1 >> 24 & 7;
	w = flip ? y1 - y0 : x1 - x0; h = flip ? x1 - x0 : y1 - y0;
	{
		const Tile *q = &tile[textile]; float a = s - q->uls * 0.25f, b = a + ds * w, c = t - q->ult * 0.25f, d = c + dt * h, W = ((q->lrs - q->uls) >> 2) + 1.02f, H = ((q->lrt - q->ult) >> 2) + 1.02f;
		begin_draw(!q->shs && !q->sht && a > -0.02f && b > -0.02f && c > -0.02f && d > -0.02f && a < W && b < W && c < H && d < H ? 2 : 1);
	}
	quad(x0, y0, x1, y1, s, t, s + ds * w, t + dt * h, flip, 0, 0xffffffffu);
	textile = st; dirty = 1;
}

static void fillrect(u32 w0, u32 w1)
{
	int cyc = omh >> 20 & 3; float x1 = (w0 >> 12 & 0xfff) * 0.25f, y1 = (w0 & 0xfff) * 0.25f, x0 = (w1 >> 12 & 0xfff) * 0.25f, y0 = (w1 & 0xfff) * 0.25f;
	if (cyc >= 2) { x1 += 1; y1 += 1; }
	if (cimg == zimg) { gl_clear(0, 0, 1); return; }
	if (cyc == 3) {
		u32 c = fillc, r, g, b;
		if (cimgsiz == 3) c = rgba(c) | 0xff000000u;
		else { r = c >> 11 & 31; g = c >> 6 & 31; b = c >> 1 & 31; c = (r << 3 | r >> 2) | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2) << 16 | 0xff000000u; }
		if (x0 <= 0 && y0 <= 0 && x1 >= cimgw && y1 * ky >= 1.98f) { gl_clear(1, c, 0); return; }
		gl_program(0xfffffffeu, 0xffffffffu, PF_OPAQUE); gl_state(BL_NONE, 0, 0, 0);
		us0 = vs0 = uo0 = vo0 = us1 = vs1 = uo1 = vo1 = 0; vprim = venv = 0;
		quad(x0, y0, x1, y1, 0, 0, 0, 0, 0, 1, c);
	} else {
		begin_draw(1);
		quad(x0, y0, x1, y1, 0, 0, 0, 0, 0, 1, 0xffffffffu);
	}
	dirty = 1;
}

/* ---- the interpreter --------------------------------------------------------------------------------- */

static u8 unknown[256];
static void run(u32 a, int depth)
{
	u32 w0, w1, op;
	while (depth < 20) {
		w0 = LW(a); w1 = LW(a + 4); a += 8; op = w0 >> 24;
		tz_stats.dlcmds++;
		switch (op) {
		case 0x00: case 0xe0: case 0xe6: case 0xe7: case 0xe8: case 0xe9: break;
		case 0x01: load_vtx(phys(w1), w0 >> 12 & 255, (int)(w0 >> 1 & 127) - (int)(w0 >> 12 & 255)); break;
		case 0x02: {
			Vtx *v = &vtx[(w0 & 0xffff) / 2 & 63];
			switch (w0 >> 16 & 255) {
			case 0x10: v->col = rgba(w1); v->ep = 0; break;
			case 0x14: v->s = (s16)(w1 >> 16) * (1 / 32.0f); v->t = (s16)w1 * (1 / 32.0f); v->ep = 0; break;
			case 0x18: {                                         /* screen x and y in quarter pixels: joints, pinned to the part before */
				float w = v->w;
				v->x = ((float)((s32)w1 >> 16) * 0.25f * kx - 1.0f) * ox * w; v->y = (1.0f - (float)(s16)w1 * 0.25f * ky) * w;
				v->clip &= 0x30; v->ep = 0; break; }
			default: unknown_sub(op, w0); break;
			} break; }
		case 0x03: {
			int i, n0 = (w0 & 0xffff) / 2, n1 = (w1 & 0xffff) / 2, c = 255;
			for (i = n0; i <= n1 && i < 64; i++) c &= vtx[i].clip;
			if (c) return;
			break; }
		case 0x05: tri(w0 >> 17 & 127, w0 >> 9 & 127, w0 >> 1 & 127); break;
		case 0x06: case 0x07: tri(w0 >> 17 & 127, w0 >> 9 & 127, w0 >> 1 & 127); tri(w1 >> 17 & 127, w1 >> 9 & 127, w1 >> 1 & 127); break;
		case 0xd7: texs = w1 >> 16; text_ = w1 & 0xffff; textile = w0 >> 8 & 7; texon = w0 >> 1 & 127; dirty = 1; break;
		case 0xd8: { int n = w1 / 64; while (n-- && mvtop > 0) mvtop--; mvpdirty = lightdirty = 1; break; }
		case 0xd9: { u32 o = geom; geom = (geom & w0 & 0xffffff) | w1; if ((o ^ geom) & 0x10001) dirty = 1; break; }
		case 0xda: {
			float m[4][4]; int f = (w0 & 255) ^ 1;
			getmtx(m, phys(w1));
			if (f & 4) { if (f & 2) memcpy(proj, m, sizeof m); else mul(proj, m, proj); }
			else {
				if (f & 1 && mvtop < 15) { memcpy(mv[mvtop + 1], mv[mvtop], sizeof m); mvtop++; }
				if (f & 2) memcpy(mv[mvtop], m, sizeof m); else mul(mv[mvtop], m, mv[mvtop]);
			}
			mvpdirty = lightdirty = 1; break; }
		case 0xdb: switch (w0 >> 16 & 255) {
			case 2: nlight = w1 / 24; if (nlight > 8) nlight = 8; lightdirty = 1; break;
			case 6: seg[(w0 & 0xffff) / 4 & 15] = w1 & 0xffffff; break;
			case 8: fogm = (s16)(w1 >> 16); fogo = (s16)w1; break;
			case 12: case 14: case 4: case 10: break;            /* force matrix: done with its movemem; perspective scale, clip ratio, light colours by number */
			default: unknown_sub(op, w0); break;
			} break;
		case 0xdc: {
			u32 p = phys(w1);
			if ((w0 & 255) == 8) {
				s32 sx = (s16)LHU(p), sy = (s16)LHU(p + 2), tx = (s16)LHU(p + 8), ty = (s16)LHU(p + 10);
				vpsx = sx * 0.25f * kx; vpsy = (sy < 0 ? -sy : sy) * 0.25f * ky; vptx = tx * 0.25f * kx - 1.0f; vpty = 1.0f - ty * 0.25f * ky;
			} else if ((w0 & 255) == 10) {
				int i = (int)((w0 >> 8 & 255) * 8 / 24) - 2;
				if (i >= 0 && i < 9) {
					u32 c = LW(p), d = LW(p + 8);
					light[i].col[0] = c >> 24; light[i].col[1] = c >> 16; light[i].col[2] = c >> 8;
					light[i].dir[0] = (s8)(d >> 24); light[i].dir[1] = (s8)(d >> 16); light[i].dir[2] = (s8)(d >> 8);
					lightdirty = 1;
				}
			} else if ((w0 & 255) == 14) {                          /* the whole model-to-screen matrix, ready made (most characters) */
				getmtx(mvp, p); mvpdirty = 0;
			} else unknown_sub(op, w0);
			break; }
		case 0xde: if (w0 >> 16 & 1) a = phys(w1); else run(phys(w1), depth + 1); break;
		case 0xdf: return;
		case 0xe1: half1 = w1; break;
		case 0xf1: half2 = w1; break;
		case 0xe2: case 0xe3: {
			int len = (w0 & 255) + 1, sh = 32 - (int)(w0 >> 8 & 255) - len; u32 m = (len >= 32 ? ~0u : (1u << len) - 1) << (sh & 31);
			u32 *r = op == 0xe2 ? &oml : &omh, n = (*r & ~m) | (w1 & m);
			if (n != *r) { *r = n; dirty = 1; }
			break; }
		case 0xef: omh = w0 & 0xffffff; oml = w1; dirty = 1; break;
		case 0xe4: case 0xe5: {
			/* the texture coordinates follow in two more commands */
			u32 x = LW(a) >> 24, y = LW(a + 8) >> 24;
			if (x == 0xe1 || x == 0xb4 || x == 0xf1) { half1 = LW(a + 4); a += 8; if (y == 0xf1 || y == 0xb3) { half2 = LW(a + 4); a += 8; } }
			texrect(w0, w1, op == 0xe5); break; }
		case 0xed: scx0 = w0 >> 12 & 0xfff; scy0 = w0 & 0xfff; scx1 = w1 >> 12 & 0xfff; scy1 = w1 & 0xfff; set_scissor(); break;
		case 0xee: break;
		case 0xf0: {
			int t = w1 >> 24 & 7, n = (w1 >> 14 & 0x3ff) + 1, i, p = tile[t].tmem - 256;
			for (i = 0; i < 16; i++) if (i * 16 >= p && i * 16 < p + n) tlut[i] = phys(timg) + (i * 16 - p) * 2;
			dirty = 1; break; }
		case 0xf2: { Tile *t = &tile[w1 >> 24 & 7]; t->uls = w0 >> 12 & 0xfff; t->ult = w0 & 0xfff; t->lrs = w1 >> 12 & 0xfff; t->lrt = w1 & 0xfff; dirty = 1; break; }
		case 0xf3: case 0xf4: {
			Tile *t = &tile[w1 >> 24 & 7]; Load n; int i, k;
			n.tmem = t->tmem; n.swap = 0; n.siz = timgsiz; n.stride = 0;
			if (op == 0xf3) {
				u32 tex = (w1 >> 12 & 0xfff) + 1, off = (w0 >> 12 & 0xfff);
				n.addr = phys(timg) + ((off << timgsiz) >> 1); n.words = ((tex << timgsiz >> 1) + 7) >> 3;
				n.swap = (w1 & 0xfff) == 0;
				if (timgsiz == 3) n.words = (n.words + 1) / 2;
			} else {
				u32 uls = w0 >> 14 & 0x3ff, ult = w0 >> 2 & 0x3ff, lrt = w1 >> 2 & 0x3ff;
				n.stride = (timgw << timgsiz) >> 1;
				n.addr = phys(timg) + ult * n.stride + ((uls << timgsiz) >> 1);
				n.words = (lrt - ult + 1) * t->line;
			}
			for (i = k = 0; i < nload; i++) if (load[i].tmem + load[i].words <= n.tmem || load[i].tmem >= n.tmem + n.words) load[k++] = load[i];
			nload = k < 15 ? k : 15;
			load[nload++] = n; dirty = 1; break; }
		case 0xf5: {
			Tile *t = &tile[w1 >> 24 & 7];
			t->fmt = w0 >> 21 & 7; t->siz = w0 >> 19 & 3; t->line = w0 >> 9 & 0x1ff; t->tmem = w0 & 0x1ff; t->pal = w1 >> 20 & 15;
			t->cmt = w1 >> 18 & 3; t->maskt = w1 >> 14 & 15; t->sht = w1 >> 10 & 15; t->cms = w1 >> 8 & 3; t->masks = w1 >> 4 & 15; t->shs = w1 & 15;
			dirty = 1; break; }
		case 0xf6: fillrect(w0, w1); break;
		case 0xf7: fillc = w1; break;
		case 0xf8: if (fogc != w1) { fogc = w1; dirty = 1; } break;
		case 0xf9: if (blendc != w1) { blendc = w1; dirty = 1; } break;
		case 0xfa: prim = w1; primlod = (w0 & 255) / 255.0f; dirty = 1; break;
		case 0xfb: env = w1; dirty = 1; break;
		case 0xfc: if (cc0 != (w0 & 0xffffff) || cc1 != w1) { cc0 = w0 & 0xffffff; cc1 = w1; dirty = 1; } break;
		case 0xfd: timg = w1; timgfmt = w0 >> 21 & 7; timgsiz = w0 >> 19 & 3; timgw = (w0 & 0xfff) + 1; break;
		case 0xfe: zimg = phys(w1); break;
		case 0xff:
			cimg = phys(w1); cimgw = (w0 & 0xfff) + 1; cimgsiz = w0 >> 19 & 3;
			kx = 2.0f / cimgw; ky = cimgw > 400 ? 2.0f / 480 : 2.0f / 240; set_scissor(); break;
		default: if (!unknown[op]) { unknown[op] = 1; tzp_log("gfx: command %02x is not handled", op); } break;
		}
	}
}

void tz_gfx_reset(void)
{
	int i;
	for (i = 0; i < HTEX; i++) htex[i] = -1;
	memset(texs_, 0, sizeof texs_); ntex = 0;
	for (i = 0; i < 2; i++) page[i].tex = page[i].x = page[i].y = page[i].row = 0;
}

void tz_gfx_task(u32 dl)
{
	static int init; float view = (float)tz_gfx_opt.w / tz_gfx_opt.h;
	if (!init) { tz_gfx_reset(); init = 1; }
	frame_no++; seen3d = 0;
	ox = (4.0f / 3.0f) / view; if (ox > 1) ox = 1;
	kx = 2.0f / 320; ky = 2.0f / 240; cimgw = 320;
	mvtop = 0; mvpdirty = lightdirty = 1; dirty = 1; nload = 0; nlight = 0; geom = 0;
	gl_begin();
	run(0x80000000u | (dl & 0x3fffff), 0);
	gl_end();
	tz_stats.draws = tz_stats.draws;
}
