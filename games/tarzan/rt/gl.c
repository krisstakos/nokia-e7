/* The GLES2 side of the renderer: shaders made from combiner modes, batching, textures. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <GLES2/gl2.h>
#include "gfx.h"
#include "tarzan.h"

/* Everything of a picture is recorded first, then sent as one vertex and one index buffer. Measured on
 * a real E7 in another port (35 draws, 635 triangles): the GL calls took 1.8 ms this way and 22 ms with
 * the vertices left in our own memory. A buffer per draw was slower still. */
#define MAXV 16000
#define MAXI 30000
#define MAXD 1200
static GVtx vb[MAXV]; static int nv;
static uint16_t ib[MAXI]; static int ni;

typedef struct { uint32_t c0, c1; int fl; GLuint p; GLint fog, misc; uint32_t vfog; float vmisc[2]; int attr; } Prog;
#define NPROG 128
static Prog progs[NPROG]; static int nprog;
enum { A_POS, A_UV0, A_UV1, A_SHADE, A_PRIM, A_ENV };

typedef struct { GLuint t; uint8_t lin, ws, wt; } Unit;
typedef struct {
	Prog *p; Unit u[2]; uint8_t bl, zt, zw, dec, clear; uint32_t fog, clearc; float lod, thresh; short sc[4];
	int first, n;
} Draw;
static Draw dr[MAXD], want, st; static int nd;
static int changed = 1;                   /* `want` differs from the last recorded draw */
static Unit unit[2];
static struct { GLuint t; signed char lin, ws, wt; } tp[1024];       /* parameters a texture has now */
static int attrs, active, first;
#define RING 4
static GLuint vbo[RING], ibo[RING]; static int ring;

/* ---- combiner -> GLSL -------------------------------------------------------------------------- */

static const char *const CA[16] = { "c", "t0", "t1", "pr", "sh", "en", "1.0", "0.5", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0" };
static const char *const CB[16] = { "c", "t0", "t1", "pr", "sh", "en", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0" };
static const char *const CC[32] = { "c", "t0", "t1", "pr", "sh", "en", "1.0", "c.aaa", "t0.aaa", "t1.aaa", "pr.aaa", "sh.aaa", "en.aaa", "0.0", "vec3(m.x)", "0.0",
	"0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0", "0.0" };
static const char *const CD[8] = { "c", "t0", "t1", "pr", "sh", "en", "1.0", "0.0" };
static const char *const AD[8] = { "c.a", "t0.a", "t1.a", "pr.a", "sh.a", "en.a", "1.0", "0.0" };
static const char *const AC[8] = { "0.0", "t0.a", "t1.a", "pr.a", "sh.a", "en.a", "m.x", "0.0" };

typedef struct { int a, b, c, d, aa, ab, ac, ad; } Cyc;
static void split(uint32_t w0, uint32_t w1, Cyc *x, Cyc *y)
{
	x->a = w0 >> 20 & 15; x->c = w0 >> 15 & 31; x->aa = w0 >> 12 & 7; x->ac = w0 >> 9 & 7; y->a = w0 >> 5 & 15; y->c = w0 & 31;
	x->b = w1 >> 28 & 15; y->b = w1 >> 24 & 15; y->aa = w1 >> 21 & 7; y->ac = w1 >> 18 & 7; x->d = w1 >> 15 & 7; x->ab = w1 >> 12 & 7; x->ad = w1 >> 9 & 7;
	y->d = w1 >> 6 & 7; y->ab = w1 >> 3 & 7; y->ad = w1 & 7;
}
static int is0(const char *s) { return !strcmp(s, "0.0"); }
static void rgbx(char *o, const char *s) { if (strchr("0123456789v", s[0]) && s[0] != 'v') sprintf(o, "vec3(%s)", s); else if (strchr(s, '.') || s[0] == 'v') strcpy(o, s); else sprintf(o, "%s.rgb", s); }
/* (a - b) * c + d without the parts that are zero */
static void term(char *o, const char *a, const char *b, const char *c, const char *d, int rgb)
{
	char A[32], B[32], C[32], D[32];
	if (rgb) { rgbx(A, a); rgbx(B, b); rgbx(C, c); rgbx(D, d); } else { strcpy(A, a); strcpy(B, b); strcpy(C, c); strcpy(D, d); }
	if (is0(c) || !strcmp(a, b)) strcpy(o, D);
	else if (is0(b) && !strcmp(c, "1.0")) { if (is0(d)) strcpy(o, A); else sprintf(o, "%s + %s", A, D); }
	else if (is0(b)) { if (is0(d)) sprintf(o, "%s * %s", A, C); else sprintf(o, "%s * %s + %s", A, C, D); }
	else if (!strcmp(b, d)) sprintf(o, "mix(%s, %s, %s)", B, A, C);
	else if (is0(d)) sprintf(o, "(%s - %s) * %s", A, B, C);
	else sprintf(o, "(%s - %s) * %s + %s", A, B, C, D);
}
static void cycle(char *rgb, char *al, const Cyc *x)
{
	term(rgb, CA[x->a], CB[x->b], CC[x->c], CD[x->d], 1);
	term(al, AD[x->aa], AD[x->ab], AC[x->ac], AD[x->ad], 0);
}

/* memo of the last few modes: asked for before every draw */
int gl_prog_flags(uint32_t c0, uint32_t c1, int two)
{
	static struct { uint32_t c0, c1; int two, r; } memo[32];
	unsigned h = (c0 ^ c0 >> 9 ^ c1 ^ c1 >> 11 ^ c1 >> 23) & 31;
	Cyc x, y; char s[256], t[256]; int f = 0;
	if (memo[h].c0 == c0 && memo[h].c1 == c1 && memo[h].two == two && memo[h].r) return memo[h].r & 0xffff;
	split(c0, c1, &x, &y);
	cycle(s, s + 128, &x);
	if (two) cycle(t, t + 128, &y); else t[0] = t[128] = 0;
#define HAS(k) (strstr(s, k) || strstr(s + 128, k) || strstr(t, k) || strstr(t + 128, k))
	if (HAS("t0")) f |= PF_TEX0;
	if (HAS("t1")) f |= PF_TEX1;
	if (HAS("pr")) f |= PF_PRIM;
	if (HAS("en")) f |= PF_ENV;
	memo[h].c0 = c0; memo[h].c1 = c1; memo[h].two = two; memo[h].r = f | 0x10000;
	return f;
}

static GLuint compile(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type); GLint ok; char log[512];
	glShaderSource(s, 1, &src, 0); glCompileShader(s); glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) { glGetShaderInfoLog(s, sizeof log, 0, log); tzp_log("gl: shader: %s\n%s", log, src); }
	return s;
}

static void make(Prog *p)
{
	char v[1400], f[2400], s[256], t[256]; int fl = p->fl, n = 0, m = 0; GLint ok; Cyc x, y;
#define V(...) n += sprintf(v + n, __VA_ARGS__)
#define F(...) m += sprintf(f + m, __VA_ARGS__)
	int copy = p->c0 == 0xffffffffu, flat = p->c0 == 0xfffffffeu, shade;
	s[0] = s[128] = t[0] = t[128] = 0;
	if (!copy && !flat) { split(p->c0, p->c1, &x, &y); cycle(s, s + 128, &x); if (fl & PF_2CYC) cycle(t, t + 128, &y); }
	shade = flat || fl & PF_FOG || HAS("sh");
	p->attr = 1 << A_POS | (fl & PF_TEX0 ? 1 << A_UV0 : 0) | (fl & PF_TEX1 ? 1 << A_UV1 : 0) | (shade ? 1 << A_SHADE : 0) | (fl & PF_PRIM ? 1 << A_PRIM : 0) | (fl & PF_ENV ? 1 << A_ENV : 0);
	F("precision mediump float;\n#ifdef GL_FRAGMENT_PRECISION_HIGH\n#define HP highp\n#else\n#define HP mediump\n#endif\n");
	V("attribute vec4 aPos;\n");
	if (fl & PF_TEX0) { V("attribute vec2 aUv0; varying vec2 uv0;\n"); F("varying HP vec2 uv0; uniform sampler2D tex0;\n"); }
	if (fl & PF_TEX1) { V("attribute vec2 aUv1; varying vec2 uv1;\n"); F("varying HP vec2 uv1; uniform sampler2D tex1;\n"); }
	if (shade) { V("attribute vec4 aSh; varying lowp vec4 sh;\n"); F("varying lowp vec4 sh;\n"); }
	if (fl & PF_PRIM) { V("attribute vec4 aPr; varying lowp vec4 pr;\n"); F("varying lowp vec4 pr;\n"); }
	if (fl & PF_ENV) { V("attribute vec4 aEn; varying lowp vec4 en;\n"); F("varying lowp vec4 en;\n"); }
	V("void main() { gl_Position = aPos;");
	if (fl & PF_TEX0) V(" uv0 = aUv0;");
	if (fl & PF_TEX1) V(" uv1 = aUv1;");
	if (shade) V(" sh = aSh;");
	if (fl & PF_PRIM) V(" pr = aPr;");
	if (fl & PF_ENV) V(" en = aEn;");
	V(" }\n");
	if (fl & PF_FOG) F("uniform lowp vec4 fog;\n");
	F("uniform lowp vec4 m;\nvoid main() {\n");
	if (fl & PF_TEX0) F("\tlowp vec4 t0 = texture2D(tex0, uv0);\n"); else if (strstr(s, "t0") || strstr(s + 128, "t0") || strstr(t, "t0") || strstr(t + 128, "t0")) F("\tlowp vec4 t0 = vec4(1.0);\n");
	if (fl & PF_TEX1) F("\tlowp vec4 t1 = texture2D(tex1, uv1);\n");
	F("\tlowp vec4 c = vec4(0.0);\n");
	if (copy) F("\tc = %s;\n", fl & PF_TEX0 ? "t0" : "vec4(0.0)");
	else if (flat) F("\tc = sh;\n");
	else {
		F("\tc = vec4(%s, %s);\n", s, s + 128);
		if (fl & PF_2CYC) F("\tc = vec4(%s, %s);\n", t, t + 128);
	}
	if (fl & PF_EDGE) F("\tif (c.a < 0.125) discard;\n");       /* coverage x alpha: under 1/8 nothing is left (birds' wings have 0.27) */
	if (fl & PF_THRESH) F("\tif (c.a < max(m.y, 0.004)) discard;\n");
	if (fl & PF_FOG) F("\tc.rgb = mix(c.rgb, fog.rgb, sh.a);\n");
	if (fl & PF_OPAQUE) F("\tgl_FragColor = vec4(c.rgb, 1.0);\n}\n"); else F("\tgl_FragColor = c;\n}\n");
	{
		GLuint a = compile(GL_VERTEX_SHADER, v), b = compile(GL_FRAGMENT_SHADER, f);
		p->p = glCreateProgram();
		glAttachShader(p->p, a); glAttachShader(p->p, b);
		glBindAttribLocation(p->p, A_POS, "aPos"); glBindAttribLocation(p->p, A_UV0, "aUv0"); glBindAttribLocation(p->p, A_UV1, "aUv1");
		glBindAttribLocation(p->p, A_SHADE, "aSh"); glBindAttribLocation(p->p, A_PRIM, "aPr"); glBindAttribLocation(p->p, A_ENV, "aEn");
		glLinkProgram(p->p); glGetProgramiv(p->p, GL_LINK_STATUS, &ok);
		if (!ok) { char l[400]; glGetProgramInfoLog(p->p, sizeof l, 0, l); tzp_log("gl: link: %s", l); }
		glDeleteShader(a); glDeleteShader(b);
	}
	glUseProgram(p->p);
	if (fl & PF_TEX0) glUniform1i(glGetUniformLocation(p->p, "tex0"), 0);
	if (fl & PF_TEX1) glUniform1i(glGetUniformLocation(p->p, "tex1"), 1);
	p->fog = glGetUniformLocation(p->p, "fog"); p->misc = glGetUniformLocation(p->p, "m");
	p->vfog = 0; p->vmisc[0] = -1;   /* no fog colour has alpha 0 here */
}

/* ---- batch --------------------------------------------------------------------------------------- */

static void texparam(int u)
{
	GLuint t = want.u[u].t; int lin = want.u[u].lin, ws = want.u[u].ws, wt = want.u[u].wt, k = t & 1023;
	static const GLenum W[3] = { GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT };
	if (unit[u].t != t) { if (active != u) { glActiveTexture(GL_TEXTURE0 + u); active = u; } glBindTexture(GL_TEXTURE_2D, t); unit[u].t = t; }
	if (tp[k].t == t && tp[k].lin == lin && tp[k].ws == ws && tp[k].wt == wt) return;
	if (active != u) { glActiveTexture(GL_TEXTURE0 + u); active = u; }
	if (tp[k].t != t || tp[k].lin != lin) { glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, lin ? GL_LINEAR : GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, lin ? GL_LINEAR : GL_NEAREST); }
	if (tp[k].t != t || tp[k].ws != ws) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, W[ws]);
	if (tp[k].t != t || tp[k].wt != wt) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, W[wt]);
	tp[k].t = t; tp[k].lin = lin; tp[k].ws = ws; tp[k].wt = wt;
}

static int same(const Draw *l, const Draw *w)
{
	return l->p == w->p && !memcmp(l->u, w->u, w->p->fl & PF_TEX1 ? sizeof w->u : w->p->fl & PF_TEX0 ? sizeof w->u[0] : 0) && l->bl == w->bl && l->zt == w->zt && l->zw == w->zw
	    && l->dec == w->dec && (!(w->p->fl & PF_FOG) || l->fog == w->fog) && (w->p->misc < 0 || (l->lod == w->lod && l->thresh == w->thresh)) && !memcmp(l->sc, w->sc, sizeof w->sc);
}
/* Solid surfaces with a depth test look the same in any order, so those with the same state become one draw
 * and those with the same program follow each other. Everything else keeps its place. */
static int solid(const Draw *d) { return !d->clear && d->bl == BL_NONE && d->zt && d->zw && !d->dec && !(d->p->fl & PF_THRESH); }
static void regroup(void)
{
	static Draw o[MAXD]; static uint16_t oi[MAXI]; static uint8_t used[MAXD];
	int a, b, i, j, k, no = 0, n = 0, pass;
	for (a = 0; a < nd; a = b) {
		if (dr[a].clear || !dr[a].n) { o[no++] = dr[a]; b = a + 1; continue; }
		for (b = a; b < nd && (dr[b].clear ? 0 : solid(&dr[b])); b++) used[b] = 0;
		if (b == a) { b = a + 1; used[a] = 0; }
		for (i = a; i < b; i++) for (pass = 0, j = i; j < b; j++) {
			if (used[j] || (pass && dr[j].p != dr[i].p)) continue;
			pass = 1; o[no] = dr[j]; o[no].first = n; o[no].n = 0;
			for (k = j; k < b; k++) if (!used[k] && same(&dr[j], &dr[k])) { used[k] = 1; memcpy(oi + n, ib + dr[k].first, dr[k].n * 2); n += dr[k].n; o[no].n += dr[k].n; }
			no++;
		}
	}
	memcpy(dr, o, no * sizeof *o); memcpy(ib, oi, n * 2); nd = no; ni = n;
}

void (*tz_gl_before)(void);               /* the frontend's turn before the first GL call of a picture */
static int entered;
static void enter(void)
{
	int i;
	if (tz_gl_before) tz_gl_before();
	glBindFramebuffer(GL_FRAMEBUFFER, tz_gfx_opt.fbo);
	glViewport(0, 0, tz_gfx_opt.w, tz_gfx_opt.h);
	glDisable(GL_CULL_FACE); glDisable(GL_STENCIL_TEST); glDisable(GL_DITHER);
	glColorMask(1, 1, 1, 1);
	for (i = 0; i < 8; i++) glDisableVertexAttribArray(i);
	attrs = 0; active = -1; unit[0].t = unit[1].t = 0; first = 1; st.p = 0; entered = 1;
}

/* sends what was recorded */
void gl_flush(void)
{
	int k, i, d; Draw keep = want; uint64_t t0;
	if (!nd) { nv = ni = 0; return; }
	if (!entered) enter();
	t0 = tzp_time();
	regroup();
	if (ni) {
		if (!vbo[0]) { glGenBuffers(RING, vbo); glGenBuffers(RING, ibo); }
		ring = (ring + 1) % RING;                             /* not one the GPU may still read */
		glBindBuffer(GL_ARRAY_BUFFER, vbo[ring]); glBufferData(GL_ARRAY_BUFFER, nv * sizeof(GVtx), vb, GL_STREAM_DRAW);
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo[ring]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, ni * 2, ib, GL_STREAM_DRAW);
		glVertexAttribPointer(A_POS, 4, GL_FLOAT, 0, sizeof(GVtx), (void *)offsetof(GVtx, x));
		glVertexAttribPointer(A_UV0, 2, GL_FLOAT, 0, sizeof(GVtx), (void *)offsetof(GVtx, u0));
		glVertexAttribPointer(A_UV1, 2, GL_FLOAT, 0, sizeof(GVtx), (void *)offsetof(GVtx, u1));
		glVertexAttribPointer(A_SHADE, 4, GL_UNSIGNED_BYTE, 1, sizeof(GVtx), (void *)offsetof(GVtx, shade));
		glVertexAttribPointer(A_PRIM, 4, GL_UNSIGNED_BYTE, 1, sizeof(GVtx), (void *)offsetof(GVtx, prim));
		glVertexAttribPointer(A_ENV, 4, GL_UNSIGNED_BYTE, 1, sizeof(GVtx), (void *)offsetof(GVtx, env));
	}
	for (k = 0; k < nd; k++) {
		Prog *p; float v[4];
		want = dr[k]; p = want.p;
		if (want.clear) {
			if (want.clear & 1) glClearColor((want.clearc & 255) / 255.0f, (want.clearc >> 8 & 255) / 255.0f, (want.clearc >> 16 & 255) / 255.0f, 1);
			if (want.clear & 2 && (first || !st.zw)) { glDepthMask(GL_TRUE); st.zw = 1; if (!first && !st.zt) st.zt = 2; }
			glDisable(GL_SCISSOR_TEST);
			glClear((want.clear & 1 ? GL_COLOR_BUFFER_BIT : 0) | (want.clear & 2 ? GL_DEPTH_BUFFER_BIT : 0));
			glEnable(GL_SCISSOR_TEST);
			continue;
		}
		if (!want.n) continue;
		if (st.p != p) { glUseProgram(p->p); st.p = p; }
		if (p->fl & PF_TEX0) texparam(0);
		if (p->fl & PF_TEX1) texparam(1);
		if (p->fog >= 0 && p->vfog != want.fog) { v[0] = (want.fog & 255) / 255.0f; v[1] = (want.fog >> 8 & 255) / 255.0f; v[2] = (want.fog >> 16 & 255) / 255.0f; v[3] = 1; glUniform4fv(p->fog, 1, v); p->vfog = want.fog; }
		if (p->misc >= 0 && (p->vmisc[0] != want.lod || p->vmisc[1] != want.thresh)) { v[0] = p->vmisc[0] = want.lod; v[1] = p->vmisc[1] = want.thresh; v[2] = v[3] = 0; glUniform4fv(p->misc, 1, v); }
		if (first || st.bl != want.bl) {
			if (want.bl == BL_NONE) glDisable(GL_BLEND);
			else { if (first || st.bl == BL_NONE) glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, want.bl == BL_ADD ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA); }
			st.bl = want.bl;
		}
		if (first || st.zt != want.zt || st.zw != want.zw) {
			/* GL writes depth only while the test is on */
			if (want.zt || want.zw) { glEnable(GL_DEPTH_TEST); glDepthFunc(want.zt ? GL_LEQUAL : GL_ALWAYS); } else glDisable(GL_DEPTH_TEST);
			glDepthMask(want.zw ? GL_TRUE : GL_FALSE);
			st.zt = want.zt; st.zw = want.zw;
		}
		if (first || st.dec != want.dec) { if (want.dec) { glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(-2.0f, -2.0f); } else glDisable(GL_POLYGON_OFFSET_FILL); st.dec = want.dec; }
		if (first || memcmp(st.sc, want.sc, sizeof st.sc)) { glScissor(want.sc[0], want.sc[1], want.sc[2], want.sc[3]); memcpy(st.sc, want.sc, sizeof st.sc); }
		first = 0;
		d = attrs ^ p->attr;
		for (i = 0; d >> i; i++) if (d >> i & 1) { if (p->attr >> i & 1) glEnableVertexAttribArray(i); else glDisableVertexAttribArray(i); }
		attrs = p->attr;
		glDrawElements(GL_TRIANGLES, want.n, GL_UNSIGNED_SHORT, (void *)(uintptr_t)(want.first * 2));
		tz_stats.draws++;
	}
	nd = nv = ni = 0; want = keep; changed = 1;
	tz_stats.gl_us += (uint32_t)((tzp_time() - t0) * 64 / 3000);
}

/* room for v vertices and i indices in the running draw; returns the number of the first vertex */
int gl_room(int v, int i)
{
	if (nv + v > MAXV || ni + i > MAXI || nd >= MAXD - 1) { gl_flush(); tz_gl_epoch++; }
	if (changed) {
		Draw *l = nd ? &dr[nd - 1] : 0;
		if (!l || l->clear || !same(l, &want)) {
			want.first = ni; want.n = 0; dr[nd++] = want;
		}
		changed = 0;
	}
	return nv;
}
int gl_vert(GVtx **o) { *o = &vb[nv]; return nv++; }
void gl_tri(int a, int b, int c) { uint16_t *q = ib + ni; q[0] = a; q[1] = b; q[2] = c; ni += 3; dr[nd - 1].n += 3; }
unsigned tz_gl_epoch;

void gl_program(uint32_t c0, uint32_t c1, int fl)
{
	int i; Prog *cur = want.p;
	if (!(fl & PF_2CYC) && c0 < 0xfffffff0u) { c0 &= ~0x1ffu; c1 &= ~(0x0f000000u | 0xe00000u | 0x1c0000u | 0x1ffu); }    /* the second cycle's half doesn't matter */
	if (cur && cur->c0 == c0 && cur->c1 == c1 && cur->fl == fl) return;
	changed = 1;
	for (i = 0; i < nprog; i++) if (progs[i].c0 == c0 && progs[i].c1 == c1 && progs[i].fl == fl) { want.p = &progs[i]; return; }
	if (nprog == NPROG) { gl_flush(); for (i = 0; i < nprog; i++) glDeleteProgram(progs[i].p); nprog = 0; }
	cur = &progs[nprog++];
	memset(cur, 0, sizeof *cur);
	cur->c0 = c0; cur->c1 = c1; cur->fl = fl;
	make(cur); want.p = cur; st.p = cur;
}
void gl_state(int bl, int zt, int zw, int dec) { want.bl = bl; want.zt = !!zt; want.zw = !!zw; want.dec = !!dec; changed = 1; }
void gl_scissor(int x, int y, int w, int h) { want.sc[0] = x; want.sc[1] = y; want.sc[2] = w; want.sc[3] = h; changed = 1; }
void gl_fog(uint32_t c, float lod, float th) { want.fog = c; want.lod = lod; want.thresh = th; changed = 1; }
void gl_bind(int u, unsigned t, int lin, int ws, int wt) { Unit *q = &want.u[u]; q->t = t; q->lin = lin; q->ws = ws; q->wt = wt; changed = 1; }

static const GLenum TF[3][2] = { { GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1 }, { GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE }, { GL_RGBA, GL_UNSIGNED_BYTE } };
unsigned gl_texture(int f, int w, int h, const void *px, unsigned t)
{
	GLuint n = t;
	if (!n) glGenTextures(1, &n);
	if (active != 0) { glActiveTexture(GL_TEXTURE0); active = 0; }
	glBindTexture(GL_TEXTURE_2D, n); unit[0].t = n;
	glPixelStorei(GL_UNPACK_ALIGNMENT, f == TF_8888 ? 4 : 2);
	glTexImage2D(GL_TEXTURE_2D, 0, TF[f][0], w, h, 0, TF[f][0], TF[f][1], px);
	return n;
}
/* a page that holds many small textures: f is TF_5551 or TF_8888 */
unsigned gl_page(int f, int w, int h)
{
	GLuint n; glGenTextures(1, &n);
	if (active != 0) { glActiveTexture(GL_TEXTURE0); active = 0; }
	glBindTexture(GL_TEXTURE_2D, n); unit[0].t = n;
	glTexImage2D(GL_TEXTURE_2D, 0, TF[f][0], w, h, 0, TF[f][0], TF[f][1], 0);
	return n;
}
void gl_subtexture(unsigned t, int f, int x, int y, int w, int h, const void *px)
{
	if (active != 0) { glActiveTexture(GL_TEXTURE0); active = 0; }
	if (unit[0].t != t) { glBindTexture(GL_TEXTURE_2D, t); unit[0].t = t; }
	glPixelStorei(GL_UNPACK_ALIGNMENT, f == TF_8888 ? 4 : 2);
	glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, TF[f][0], TF[f][1], px);
}
void gl_deltex(unsigned t) { GLuint n = t; glDeleteTextures(1, &n); }

void gl_clear(int color, uint32_t c, int depth)
{
	Draw *l = nd ? &dr[nd - 1] : 0;
	if (!l || !l->clear) { if (nd >= MAXD - 1) gl_flush(); l = &dr[nd++]; memset(l, 0, sizeof *l); }
	l->clear |= (color ? 1 : 0) | (depth ? 2 : 0);
	if (color) l->clearc = c;
	changed = 1;
}

int gl_init(void) { return 1; }
void gl_lost(void) { nprog = 0; memset(&want, 0, sizeof want); st.p = 0; memset(vbo, 0, sizeof vbo); memset(unit, 0, sizeof unit); memset(tp, 0, sizeof tp); nv = ni = nd = 0; }

/* The frontend may have changed any GL state between pictures. */
void gl_begin(void)
{
	entered = 0; active = -1; unit[0].t = unit[1].t = 0; st.p = 0; nv = ni = nd = 0; changed = 1;
	want.sc[0] = want.sc[1] = 0; want.sc[2] = tz_gfx_opt.w; want.sc[3] = tz_gfx_opt.h;
	gl_clear(1, 0xff000000u, 1);
}
void gl_end(void) { gl_flush(); glBindBuffer(GL_ARRAY_BUFFER, 0); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0); glDisable(GL_SCISSOR_TEST); glDisable(GL_POLYGON_OFFSET_FILL); glDepthMask(GL_TRUE); }
