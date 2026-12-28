/* GLES2 replay of the PSX GPU commands: see c2c_hwgl.h and e7/port/c2c_hwgpu.h */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <sys/time.h>
#include "c2c_hwgl.h"
#include "c2c_hwgpu.h"

/* Integer maths on whole-number floats. VideoCore III (the E7) divides
   through an inexact reciprocal: 48.0 / 16.0 comes out just under 3.0, so
   floor(x / n) and mod(x, n) were off by one on exact multiples (found by the
   self-test). idiv/imod round half a unit up first. */
#define INT_MATH \
	"float idiv(float x, float n) { return floor((x + 0.5) / n); }\n" \
	"vec2 idiv(vec2 x, vec2 n) { return floor((x + 0.5) / n); }\n" \
	"float imod(float x, float n) { return x - n * idiv(x, n); }\n" \
	"vec2 imod(vec2 x, vec2 n) { return x - n * idiv(x, n); }\n"

/* VRAM pixels -> clip space; the attributes are the c2c_hwvert fields */
static const char VS[] =
	"attribute vec2 a_pos;\n"
	"attribute vec2 a_uv;\n"
	"attribute vec4 a_col;\n"     /* r, g, b, flags (0..255, not normalised) */
	"attribute vec4 a_page;\n"    /* page x, y, clut x, y */
	"varying mediump vec2 v_uv;\n"
	"varying mediump vec3 v_col;\n"
	"varying mediump vec4 v_page;\n"
	"varying mediump vec4 v_fl;\n"        /* textured, raw, semi, depth (0 4-bit, 1 8-bit, 2 15-bit) */
	INT_MATH
	"void main() {\n"
	"  gl_Position = vec4(a_pos.x / 512.0 - 1.0, a_pos.y / 256.0 - 1.0, 0.0, 1.0);\n"
	"  v_uv = a_uv;\n"
	"  v_page = a_page;\n"
	"  float f = a_col.a;\n"
	"  float tex = imod(f, 2.0), raw = imod(idiv(f, 2.0), 2.0), semi = imod(idiv(f, 4.0), 2.0);\n"
	"  float d8 = imod(idiv(f, 8.0), 2.0), d15 = imod(idiv(f, 16.0), 2.0);\n"
	"  v_fl = vec4(tex, raw, semi, d15 > 0.5 ? 2.0 : d8);\n"
	/* untextured: the colour; textured: texel * colour / 128 */
	"  v_col = a_col.rgb / (tex > 0.5 ? 128.0 : 255.0);\n"
	"}\n";

/* The VRAM mirror holds gpulib's raw 16-bit words. Its texture format is
   picked at init by a self-test (c2c_hwgl_diag): on the real E7 the shader
   decode came out tinted (cyan with LUMINANCE_ALPHA, green with RGBA5551),
   so each candidate is drawn and read back before it is used.
   word_bytes() turns a texel back into (low byte, high byte). */
enum { MIR_5551, MIR_RGBA8, MIR_LA, MIR_N };
static const char *const MIR_NAME[MIR_N] = { "rgba5551", "rgba8888", "lum_alpha" };
static const char *const WORD_BYTES[MIR_N] = {
	/* R = bits 15-11, G = 10-6, B = 5-1, A = bit 0 */
	"vec2 word_bytes(vec4 t) {\n"
	"  vec4 c = floor(t * vec4(31.0, 31.0, 31.0, 1.0) + 0.5);\n"
	"  return vec2(c.a + c.b * 2.0 + imod(c.g, 4.0) * 64.0, idiv(c.g, 4.0) + c.r * 8.0);\n"
	"}\n",
	/* R = low byte, G = high byte */
	"vec2 word_bytes(vec4 t) { return floor(t.rg * 255.0 + 0.5); }\n",
	/* L = low byte, A = high byte */
	"vec2 word_bytes(vec4 t) { return floor(t.ra * 255.0 + 0.5); }\n",
};

#define FS_PRECISION \
	"#ifdef GL_FRAGMENT_PRECISION_HIGH\n" \
	"precision highp float;\n" \
	"#else\n" \
	"precision mediump float;\n" \
	"#endif\n" \
	INT_MATH

/* u_pass 0 draws the pixels that are not blended, 1 only the blended ones. */
static const char FS_HEAD[] =
	FS_PRECISION
	"uniform sampler2D vram;\n"
	"uniform float u_pass;\n"
	"varying mediump vec2 v_uv;\n"
	"varying mediump vec3 v_col;\n"
	"varying mediump vec4 v_page;\n"
	"varying mediump vec4 v_fl;\n";
static const char FS_MAIN[] =
	"vec2 fetch(vec2 p) {\n"
	"  return word_bytes(texture2D(vram, (imod(p, vec2(1024.0, 512.0)) + 0.5) * vec2(1.0 / 1024.0, 1.0 / 512.0)));\n"
	"}\n"
	"void main() {\n"
	"  vec3 c = v_col;\n"
	"  float blend = v_fl.z;\n"
	"  if (v_fl.x > 0.5) {\n"
	"    vec2 uv = imod(floor(v_uv), vec2(256.0));\n"
	"    vec2 page = floor(v_page.xy + 0.5), clut = floor(v_page.zw + 0.5);\n"
	"    vec2 w;\n"
	"    if (v_fl.w < 0.5) {\n"
	"      vec2 t = fetch(vec2(page.x + idiv(uv.x, 4.0), page.y + uv.y));\n"
	"      float n = imod(uv.x, 4.0);\n"
	"      float b = n < 1.5 ? t.x : t.y;\n"
	"      float i = imod(n, 2.0) < 0.5 ? imod(b, 16.0) : idiv(b, 16.0);\n"
	"      w = fetch(vec2(clut.x + i, clut.y));\n"
	"    } else if (v_fl.w < 1.5) {\n"
	"      vec2 t = fetch(vec2(page.x + idiv(uv.x, 2.0), page.y + uv.y));\n"
	"      w = fetch(vec2(clut.x + (imod(uv.x, 2.0) < 0.5 ? t.x : t.y), clut.y));\n"
	"    } else\n"
	"      w = fetch(page + uv);\n"
	"    if (w.x + w.y < 0.5) discard;\n"     /* word 0: transparent */
	"    vec3 t = vec3(imod(w.x, 32.0), idiv(w.x, 32.0) + imod(w.y, 4.0) * 8.0, imod(idiv(w.y, 4.0), 32.0)) / 31.0;\n"
	"    c = v_fl.y > 0.5 ? t : min(t * v_col, 1.0);\n"
	"    blend *= step(128.0, w.y);\n"         /* only texels with bit 15 */
	"  }\n"
	"  if ((u_pass < 0.5) == (blend > 0.5)) discard;\n"
	"  gl_FragColor = vec4(c, 1.0);\n"
	"}\n";

/* CPU-written VRAM into the framebuffer: the words as 15-bit colours */
static const char VS_BLIT[] =
	"attribute vec2 a_pos;\n"
	"void main() {\n"
	"  gl_Position = vec4(a_pos.x / 512.0 - 1.0, a_pos.y / 256.0 - 1.0, 0.0, 1.0);\n"
	"}\n";
static const char FS_BLIT_HEAD[] =
	FS_PRECISION
	"uniform sampler2D vram;\n"
	"uniform vec2 u_scale;\n";
static const char FS_BLIT_MAIN[] =
	"void main() {\n"
	"  vec2 p = floor(gl_FragCoord.xy / u_scale + 0.001);\n"
	"  vec2 w = word_bytes(texture2D(vram, (p + 0.5) * vec2(1.0 / 1024.0, 1.0 / 512.0)));\n"
	"  gl_FragColor = vec4(vec3(imod(w.x, 32.0), idiv(w.x, 32.0) + imod(w.y, 4.0) * 8.0, imod(idiv(w.y, 4.0), 32.0)) / 31.0, 1.0);\n"
	"}\n";

/* self-test: the mirror's words read back as nibbles (u_half 0: low byte and
   the high byte's low nibble, 1: the high byte's high nibble), 256x64 px */
static const char VS_TEST[] =
	"attribute vec2 a_pos;\n"
	"varying mediump vec2 v_t;\n"
	"void main() {\n"
	"  gl_Position = vec4(a_pos.x / 128.0 - 1.0, a_pos.y / 32.0 - 1.0, 0.0, 1.0);\n"
	"  v_t = a_pos;\n"
	"}\n";
static const char FS_TEST_HEAD[] =
	FS_PRECISION
	"uniform sampler2D vram;\n"
	"uniform float u_half;\n"
	"varying mediump vec2 v_t;\n";
static const char FS_TEST_MAIN[] =
	"void main() {\n"
	"  vec2 w = word_bytes(texture2D(vram, (floor(v_t) + 0.5) * vec2(1.0 / 1024.0, 1.0 / 512.0)));\n"
	"  vec3 n = u_half < 0.5 ? vec3(imod(w.x, 16.0), idiv(w.x, 16.0), imod(w.y, 16.0)) : vec3(idiv(w.y, 16.0), 0.0, 0.0);\n"
	"  gl_FragColor = vec4(n / 15.0, 1.0);\n"
	"}\n";

/* viewport probe: shows texels 1:1 on the window */
static const char VS_SHOW[] =
	"attribute vec2 a_pos;\n"
	"varying mediump vec2 v_t;\n"
	"void main() {\n"
	"  gl_Position = vec4(a_pos.x / 128.0 - 1.0, a_pos.y / 32.0 - 1.0, 0.0, 1.0);\n"
	"  v_t = a_pos / vec2(1024.0, 512.0);\n"
	"}\n";
static const char FS_SHOW[] =
	"precision mediump float;\n"
	"uniform sampler2D vram;\n"
	"varying mediump vec2 v_t;\n"
	"void main() { gl_FragColor = texture2D(vram, v_t); }\n";

static int g_scale;
static GLuint g_mirror, g_fbo, g_fbTex, g_vbo, g_prog, g_blit;
/* vertex buffers used in turn: an upload never waits for the GPU to finish
   drawing from the previous one */
static GLuint g_vbos[3];
static unsigned g_vboNext;
static GLint g_uPass, g_uBlitScale;
static int g_ready;
static int g_dispX, g_dispY, g_dispW = 320, g_dispH = 240;
static unsigned char *g_tmp;            /* dirty rect staging (ES2: no UNPACK_ROW_LENGTH) */
static int g_fmt = MIR_5551;            /* the mirror's texture format (MIR_*) */
static char g_diag[1024];               /* the self-test's report */
/* EKA2L1 multiplies glViewport/glScissor by its window upscale factor even
   for framebuffer objects; measured in init (1 on the phone) and divided out */
static float g_vpFix = 1;
static int g_probe;

static void diag(const char *fmt, ...)
{
	const size_t n = strlen(g_diag);
	va_list ap;
	if (n >= sizeof(g_diag) - 2)
		return;
	va_start(ap, fmt);
	vsnprintf(g_diag + n, sizeof(g_diag) - n, fmt, ap);
	va_end(ap);
}

static void fb_box(int scissor, int x, int y, int w, int h)
{
	const float f = g_vpFix;
	const int x0 = (int)(x / f + 0.5f), y0 = (int)(y / f + 0.5f);
	const int x1 = (int)((x + w) / f + 0.5f), y1 = (int)((y + h) / f + 0.5f);
	if (scissor)
		glScissor(x0, y0, x1 - x0, y1 - y0);
	else
		glViewport(x0, y0, x1 - x0, y1 - y0);
}

static GLuint compile(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok = 0;
	glShaderSource(s, 1, &src, 0);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[512] = "";
		glGetShaderInfoLog(s, sizeof(log), 0, log);
		fprintf(stderr, "c2c_hwgl: shader: %s\n", log);
		diag("shader error: %.120s; ", log);
	}
	return s;
}

static GLuint link(const char *vs, const char *fs)
{
	GLuint p = glCreateProgram();
	GLint ok = 0;
	glAttachShader(p, compile(GL_VERTEX_SHADER, vs));
	glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs));
	glBindAttribLocation(p, 0, "a_pos");
	glBindAttribLocation(p, 1, "a_uv");
	glBindAttribLocation(p, 2, "a_col");
	glBindAttribLocation(p, 3, "a_page");
	glLinkProgram(p);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[512] = "";
		glGetProgramInfoLog(p, sizeof(log), 0, log);
		fprintf(stderr, "c2c_hwgl: link: %s\n", log);
		diag("link error: %.120s; ", log);
		glDeleteProgram(p);
		return 0;
	}
	glUseProgram(p);
	glUniform1i(glGetUniformLocation(p, "vram"), 0);
	return p;
}

/* a fragment shader of head + word_bytes() for the format + main */
static GLuint link_fmt(const char *vs, const char *head, int fmt, const char *main_src)
{
	const size_t n = strlen(head) + strlen(WORD_BYTES[fmt]) + strlen(main_src) + 1;
	char *fs = (char *)malloc(n);
	GLuint p;
	if (!fs)
		return 0;
	strcpy(fs, head);
	strcat(fs, WORD_BYTES[fmt]);
	strcat(fs, main_src);
	p = link(vs, fs);
	free(fs);
	return p;
}

static void nearest(void)
{
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

/* words (rows of `stride`) -> the mirror at x, y (the mirror is bound) */
static void mirror_put(int x, int y, int w, int h, const uint16_t *src, int stride)
{
	int i, k;
	if (g_fmt == MIR_RGBA8) {
		/* in bands that fit g_tmp (1024x512x4 bytes: one band) */
		unsigned char *d = g_tmp;
		for (k = 0; k < h; k++) {
			const uint16_t *s = src + k * stride;
			for (i = 0; i < w; i++, d += 4) {
				d[0] = (unsigned char)s[i];
				d[1] = (unsigned char)(s[i] >> 8);
				d[2] = 0;
				d[3] = 255;
			}
		}
		glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
		glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, g_tmp);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
		return;
	}
	if (w != stride) {
		for (k = 0; k < h; k++)
			memcpy(g_tmp + k * w * 2, src + k * stride, w * 2);
		src = (const uint16_t *)g_tmp;
	}
	glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
	if (g_fmt == MIR_LA)
		glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, src);
	else
		glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, src);
}

static void mirror_create(void)
{
	glGenTextures(1, &g_mirror);
	glBindTexture(GL_TEXTURE_2D, g_mirror);
	nearest();
	if (g_fmt == MIR_RGBA8)
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1024, 512, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0);
	else if (g_fmt == MIR_LA)
		glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE_ALPHA, 1024, 512, 0, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, 0);
	else
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1024, 512, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, 0);
}

static void progs_delete(void)
{
	if (g_mirror) glDeleteTextures(1, &g_mirror);
	if (g_prog) glDeleteProgram(g_prog);
	if (g_blit) glDeleteProgram(g_blit);
	g_mirror = g_prog = g_blit = 0;
}

/* the programs and the mirror for g_fmt */
static int progs_create(int scale)
{
	g_prog = link_fmt(VS, FS_HEAD, g_fmt, FS_MAIN);
	g_blit = link_fmt(VS_BLIT, FS_BLIT_HEAD, g_fmt, FS_BLIT_MAIN);
	if (!g_prog || !g_blit) {
		progs_delete();
		return 0;
	}
	glUseProgram(g_prog);
	g_uPass = glGetUniformLocation(g_prog, "u_pass");
	glUseProgram(g_blit);
	g_uBlitScale = glGetUniformLocation(g_blit, "u_scale");
	glUniform2f(g_uBlitScale, (float)scale, (float)scale);
	glActiveTexture(GL_TEXTURE0);
	mirror_create();
	return 1;
}

static void fast_shutdown(void);
static int fast_init(void);

void c2c_hwgl_shutdown(void)
{
	if (g_fbo) glDeleteFramebuffers(1, &g_fbo);
	if (g_fbTex) glDeleteTextures(1, &g_fbTex);
	if (g_vbos[0]) glDeleteBuffers(3, g_vbos);
	g_vbos[0] = g_vbos[1] = g_vbos[2] = 0;
	progs_delete();
	fast_shutdown();
	g_fbo = g_fbTex = g_vbo = 0;
	g_ready = 0;
	g_scale = 0;
}

int c2c_hwgl_scale(void) { return g_ready ? g_scale : 0; }
float c2c_hwgl_viewport_fix(void) { return g_vpFix; }
int c2c_hwgl_probe(void) { return g_probe; }
const char *c2c_hwgl_diag(void) { return g_diag; }

/* ---- self-test: draws into the window's corner and reads it back ---- */

enum { TW = 256, TH = 64 };

static uint16_t test_word(int x, int y)
{
	return (uint16_t)((x & 0xff) | (((x * 7 + y * 37 + 13) & 0xff) << 8));
}

static void upload_pattern(void)
{
	static uint16_t pat[TW * TH];
	int x, y;
	for (y = 0; y < TH; y++)
		for (x = 0; x < TW; x++)
			pat[y * TW + x] = test_word(x, y);
	glBindTexture(GL_TEXTURE_2D, g_mirror);
	mirror_put(0, 0, TW, TH, pat, TW);
}

static void test_attribs(const c2c_hwvert *q)
{
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, sizeof(c2c_hwvert), &q[0].x);
	glVertexAttribPointer(1, 2, GL_SHORT, GL_FALSE, sizeof(c2c_hwvert), &q[0].u);
	glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(c2c_hwvert), &q[0].r);
	glVertexAttribPointer(3, 4, GL_SHORT, GL_FALSE, sizeof(c2c_hwvert), &q[0].tx);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glEnableVertexAttribArray(2);
	glEnableVertexAttribArray(3);
}

/* a quad of 0..TW x 0..TH (positions = texel coordinates) */
static void test_quad(c2c_hwvert *q, int flags)
{
	static const short px[6] = { 0, TW, 0, TW, 0, TW }, py[6] = { 0, 0, TH, 0, TH, TH };
	int i;
	memset(q, 0, sizeof(c2c_hwvert) * 6);
	for (i = 0; i < 6; i++) {
		q[i].x = q[i].u = px[i];
		q[i].y = q[i].v = py[i];
		q[i].r = q[i].g = q[i].b = 128;
		q[i].f = (uint8_t)flags;
	}
}

static int read5(unsigned char v) { return (v * 31 + 127) / 255; }

/* the window's TW x TH corner as RGBA */
static void test_read(unsigned char *px)
{
	glPixelStorei(GL_PACK_ALIGNMENT, 4);
	memset(px, 0, TW * TH * 4);
	glReadPixels(0, 0, TW, TH, GL_RGBA, GL_UNSIGNED_BYTE, px);
}

/* the expected texel word of the full shader at x, y for a depth (0 4-bit,
   1 8-bit, 2 15-bit); page and CLUT at 0, 0 */
static int expect_word(int depth, int x, int y)
{
	if (depth == 2)
		return test_word(x, y);
	if (depth == 1) {
		const int t = test_word(x / 2, y), b = (x & 1) ? t >> 8 : t & 0xff;
		return test_word(b, 0);
	} else {
		const int t = test_word(x / 4, y), n = x & 3, b = n < 2 ? t & 0xff : t >> 8;
		return test_word((n & 1) ? b >> 4 : b & 15, 0);
	}
}

/* counts the wrong pixels of the full shader's output in px (window or FBO) */
static int check_colours(const unsigned char *px, int depth, char *ex, size_t exn)
{
	int x, y, bad = 0;
	for (y = 0; y < TH; y++)
		for (x = 0; x < TW; x++) {
			const unsigned char *p = px + (y * TW + x) * 4;
			const int w = expect_word(depth, x, y);
			const int er = w ? w & 31 : 31, eg = w ? (w >> 5) & 31 : 0, eb = w ? (w >> 10) & 31 : 31;
			const int r = read5(p[0]), g = read5(p[1]), b = read5(p[2]);
			if (r != er || g != eg || b != eb) {
				if (!bad)
					snprintf(ex, exn, " (%d,%d: want %d/%d/%d got %d/%d/%d)", x, y, er, eg, eb, r, g, b);
				bad++;
			}
		}
	return bad;
}

/* runs the tests for g_fmt (programs made, mirror bound); returns the number
   of wrong pixels; the window is left cleared */
static int self_test(void)
{
	unsigned char *px = (unsigned char *)malloc(TW * TH * 4);
	char ex[96];
	c2c_hwvert q[6];
	GLuint tp;
	int x, y, d, bad = 0, total = 0;
	if (!px)
		return 1 << 30;
	upload_pattern();
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_DITHER);

	/* 1: the raw words through word_bytes() */
	tp = link_fmt(VS_TEST, FS_TEST_HEAD, g_fmt, FS_TEST_MAIN);
	if (tp) {
		static const GLshort sq[] = { 0, 0, TW, 0, 0, TH, TW, TH };
		unsigned char *px2 = (unsigned char *)malloc(TW * TH * 4);
		GLint uh = glGetUniformLocation(tp, "u_half");
		glViewport(0, 0, TW, TH);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
		glDisableVertexAttribArray(2);
		glDisableVertexAttribArray(3);
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, 0, sq);
		glUniform1f(uh, 0);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		test_read(px);
		glUniform1f(uh, 1);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		if (px2)
			test_read(px2);
		bad = 0;
		ex[0] = 0;
		for (y = 0; y < TH && px2; y++)
			for (x = 0; x < TW; x++) {
				const unsigned char *a = px + (y * TW + x) * 4, *b = px2 + (y * TW + x) * 4;
				const int lo = ((a[0] * 15 + 127) / 255) | (((a[1] * 15 + 127) / 255) << 4);
				const int hi = ((a[2] * 15 + 127) / 255) | (((b[0] * 15 + 127) / 255) << 4);
				const int want = test_word(x, y), got = lo | hi << 8;
				if (got != want) {
					if (!bad)
						snprintf(ex, sizeof(ex), " (%d,%d: want %04x got %04x)", x, y, want, got);
					bad++;
				}
			}
		free(px2);
		glDeleteProgram(tp);
		diag("%s words %d bad%s; ", MIR_NAME[g_fmt], bad, ex);
		total += bad;
	} else {
		diag("%s: no test program; ", MIR_NAME[g_fmt]);
		total += TW * TH;
	}

	/* 2: the drawing shader, raw texture, 4/8/15-bit, page and CLUT at 0,0 */
	glUseProgram(g_prog);
	glUniform1f(g_uPass, 0);
	glViewport(0, 0, 1024, 512);
	for (d = 0; d < 3; d++) {
		static const int fl[3] = { C2C_HWF_TEX | C2C_HWF_RAW, C2C_HWF_TEX | C2C_HWF_RAW | C2C_HWF_D8,
			C2C_HWF_TEX | C2C_HWF_RAW | C2C_HWF_D15 };
		glClearColor(1, 0, 1, 1);
		glClear(GL_COLOR_BUFFER_BIT);
		test_quad(q, fl[d]);
		test_attribs(q);
		glDrawArrays(GL_TRIANGLES, 0, 6);
		test_read(px);
		ex[0] = 0;
		bad = check_colours(px, d, ex, sizeof(ex));
		diag("draw %d-bit %d bad%s; ", d == 0 ? 4 : d == 1 ? 8 : 15, bad, ex);
		total += bad;
	}
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glDisableVertexAttribArray(2);
	glDisableVertexAttribArray(3);
	free(px);
	return total;
}

/* the 15-bit draw into the framebuffer object, shown 1:1 in the window:
   whether the RGB565 render target keeps the colours */
static void fbo_test(void)
{
	unsigned char *px = (unsigned char *)malloc(TW * TH * 4);
	char ex[96] = "";
	c2c_hwvert q[6];
	GLuint show;
	if (!px)
		return;
	upload_pattern();
	glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_DITHER);
	fb_box(0, 0, 0, 1024 * g_scale, 512 * g_scale);
	glClearColor(1, 0, 1, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glUseProgram(g_prog);
	glUniform1f(g_uPass, 0);
	glBindTexture(GL_TEXTURE_2D, g_mirror);
	test_quad(q, C2C_HWF_TEX | C2C_HWF_RAW | C2C_HWF_D15);
	test_attribs(q);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glDisableVertexAttribArray(2);
	glDisableVertexAttribArray(3);
	show = link(VS_SHOW, FS_SHOW);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	if (show) {
		static const GLshort sq[] = { 0, 0, TW, 0, 0, TH, TW, TH };
		glViewport(0, 0, TW, TH);
		glClear(GL_COLOR_BUFFER_BIT);
		glUseProgram(show);
		glBindTexture(GL_TEXTURE_2D, g_fbTex);
		glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, 0, sq);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		test_read(px);
		diag("fbo %d bad%s; ", check_colours(px, 2, ex, sizeof(ex)), ex);
		glDeleteProgram(show);
	}
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	free(px);
}

int c2c_hwgl_init(int scale)
{
	if (g_ready && scale == g_scale)
		return 1;
	c2c_hwgl_shutdown();
	g_diag[0] = 0;
	{
		GLint r[2] = { 0, 0 }, pm = 0, ph = 0;
		glGetShaderPrecisionFormat(GL_FRAGMENT_SHADER, GL_MEDIUM_FLOAT, r, &pm);
		glGetShaderPrecisionFormat(GL_FRAGMENT_SHADER, GL_HIGH_FLOAT, r, &ph);
		diag("%s; fs mediump %d bits, highp %d bits; ", (const char *)glGetString(GL_RENDERER), pm, ph);
	}
	if (!g_tmp)
		g_tmp = (unsigned char *)malloc(1024 * 512 * 4);
	if (!g_tmp)
		return 0;
	g_fmt = MIR_5551;
	if (!progs_create(scale)) {
		c2c_hwgl_shutdown();
		return 0;
	}

	glGenTextures(1, &g_fbTex);
	glBindTexture(GL_TEXTURE_2D, g_fbTex);
	nearest();
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1024 * scale, 512 * scale, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 0);
	glGenFramebuffers(1, &g_fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_fbTex, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		fprintf(stderr, "c2c_hwgl: framebuffer %dx%d incomplete\n", 1024 * scale, 512 * scale);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		c2c_hwgl_shutdown();
		return 0;
	}
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_BLEND);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	{
		/* probe: a quad filling a 64x64 viewport, then count its pixels */
		c2c_hwvert q[6];
		unsigned char row[256 * 4];
		int i, n = 0;
		static const short px[6] = { 0, 1024, 0, 1024, 0, 1024 }, py[6] = { 0, 0, 512, 0, 512, 512 };
		memset(q, 0, sizeof(q));
		for (i = 0; i < 6; i++) {
			q[i].x = px[i], q[i].y = py[i];
			q[i].r = q[i].g = q[i].b = 255;
		}
		glUseProgram(g_prog);
		glUniform1f(g_uPass, 0);
		test_attribs(q);
		glViewport(0, 0, 64, 64);
		glDrawArrays(GL_TRIANGLES, 0, 6);
		glDisableVertexAttribArray(2);
		glDisableVertexAttribArray(3);
		/* glReadPixels on the framebuffer object is scaled the same way
		   (EKA2L1), so look at it through the window: texels 0..255 x 0..63
		   drawn 1:1 into a 256x64 viewport, read back from the window */
		{
			static const GLshort sq[] = { 0, 0, 256, 0, 0, 64, 256, 64 };
			GLuint show = link(VS_SHOW, FS_SHOW);
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			glViewport(0, 0, 256, 64);
			glClear(GL_COLOR_BUFFER_BIT);
			if (show) {
				glUseProgram(show);
				glBindTexture(GL_TEXTURE_2D, g_fbTex);
				glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, 0, sq);
				glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
				memset(row, 0, sizeof(row));
				glPixelStorei(GL_PACK_ALIGNMENT, 4);
				glReadPixels(0, 8, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, row);
				for (i = 0; i < 256; i++)
					n += row[i * 4] > 128;
				glDeleteProgram(show);
			}
			glClear(GL_COLOR_BUFFER_BIT);
		}
		/* 64 viewport pixels are 64/scale texels of the 1:1 view */
		g_vpFix = (n * scale >= 16 && n * scale < 256) ? n * scale / 64.0f : 1;
		g_probe = n;
		fprintf(stderr, "c2c_hwgl: viewport probe %d/64 px, correction %.3f\n", n, g_vpFix);
	}
	g_scale = scale;
	/* pick the mirror format: the first one whose words and drawings read
	   back right; the fewest wrong pixels otherwise. Not under EKA2L1's
	   window scaling (its readback is scaled too). */
	if (g_vpFix == 1) {
		int f, best = -1, bestBad = 0;
		for (f = 0; f < MIR_N; f++) {
			int bad;
			if (f != g_fmt) {
				progs_delete();
				g_fmt = f;
				if (!progs_create(scale))
					continue;
			}
			bad = self_test();
			if (best < 0 || bad < bestBad)
				best = f, bestBad = bad;
			if (!bad)
				break;
		}
		if (best >= 0 && best != g_fmt) {
			progs_delete();
			g_fmt = best;
			if (!progs_create(scale)) {
				c2c_hwgl_shutdown();
				return 0;
			}
		}
		if (!g_prog) {
			c2c_hwgl_shutdown();
			return 0;
		}
		fbo_test();
		diag("using %s", MIR_NAME[g_fmt]);
	} else
		diag("self-test skipped (viewport scaled), using %s", MIR_NAME[g_fmt]);
	fprintf(stderr, "c2c_hwgl: %s\n", g_diag);
	glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
	fb_box(0, 0, 0, 1024 * scale, 512 * scale);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glGenBuffers(3, g_vbos);
	g_vbo = g_vbos[0];
	diag(fast_init() ? "; texture cache on" : "; texture cache off");
	glActiveTexture(GL_TEXTURE0);
	/* the mirror and the framebuffer start from VRAM as the CPU has it */
	glBindTexture(GL_TEXTURE_2D, g_mirror);
	if (c2c_hw_vram())          /* not before gpulib is up (the host test) */
		mirror_put(0, 0, 1024, 512, c2c_hw_vram(), 1024);
	g_ready = 1;
	{
		int dummy[1][4];
		c2c_hw_take_dirty(dummy, 0);
	}
	return 1;
}

/* ---- texture cache: the fast path ----
 *
 * The VideoCore III is too slow for the decoding shader above (two dependent
 * texture reads and integer maths per pixel: 40-100 ms of GPU time a frame).
 * Instead the CPU decodes each (texture page, CLUT, depth) once into an
 * RGBA5551 atlas, only the texel rectangle the game samples from it, and
 * the fragment shader is one texture read and a multiply.
 *
 * Atlas texels: R, G, B = the PSX colour, A = the PSX semi-transparency bit
 * (bit 15); PSX word 0 (transparent) becomes texel 0. Texel (0..7, 0..7) is
 * white with A = 1, for untextured primitives.
 *
 * An entry covers a rectangle of its page's texel space (cu0..cu1, cv0..cv1,
 * not wrapped: u, v beyond 255 wrap when decoding). A frame that needs more
 * of an entry gets a new, larger rectangle; a full atlas starts over. CPU
 * writes over an entry's texels or CLUT make it decode again. A frame that
 * does not fit even an empty atlas is drawn by the decoding shader. */
#define ATLAS 1024
#define TC_MAX 2048
#define TC_HASH 4096
#define TC_SHELVES 128

typedef struct {
	uint32_t key;               /* depth | page | clut, see tc_key */
	int has_rect, valid;
	int ax, ay;                 /* atlas position of (cu0, cv0) */
	int cu0, cv0, cu1, cv1;     /* covered texels (inclusive) */
	int fu0, fv0, fu1, fv1;     /* needed by the frame being prepared */
	unsigned stamp;             /* frame that needs it */
} tc_entry;

typedef struct {
	int16_t x, y;               /* VRAM position */
	int16_t u, v;               /* atlas texel */
	uint8_t r, g, b, f;         /* colour; f: 1 semi, 2 textured (colour / 128) */
} fast_vert;

static GLuint g_atlas, g_fast;
static GLint g_uFastPass, g_uFastSemi;
static float g_semiF = -1, g_semiA = -1;   /* u_semi as set */
static const tc_entry *g_triEntry[C2C_HW_MAXV / 3];   /* per triangle, from tc_prepare */
static tc_entry g_tc[TC_MAX];
static int g_ntc;
static short g_tcHash[TC_HASH];      /* entry index + 1; 0 empty */
static int g_shelfY[TC_SHELVES], g_shelfH[TC_SHELVES], g_shelfX[TC_SHELVES], g_nshelf, g_shelfTop;
static unsigned g_stamp;
static int g_frameList[TC_MAX], g_nframe;
static fast_vert *g_fv;
static uint16_t *g_dec;              /* decode staging, ATLAS * 512 texels */
static int g_fastOk;                 /* the fast path is set up */
static unsigned g_tcResets, g_tcDecoded, g_tcFallback;

static const char VS_FAST[] =
	"attribute vec2 a_pos;\n"
	"attribute vec2 a_uv;\n"
	"attribute vec4 a_col;\n"     /* r, g, b, flags (0..255, not normalised) */
	"varying mediump vec2 v_uv;\n"
	"varying mediump vec3 v_col;\n"
	"varying mediump float v_semi;\n"
	"void main() {\n"
	"  gl_Position = vec4(a_pos.x / 512.0 - 1.0, a_pos.y / 256.0 - 1.0, 0.0, 1.0);\n"
	"  v_uv = a_uv * (1.0 / 1024.0);\n"
	/* flags: 1 semi-transparent, 2 textured, 4 in a B - F draw */
	"  float sub = step(3.5, a_col.a);\n"
	"  float fl = a_col.a - 4.0 * sub;\n"
	"  float tex = step(1.5, fl);\n"
	"  v_semi = (fl - 2.0 * tex) * (1.0 + sub);\n"     /* 0 opaque, 1 blended, 2 subtracted */
	/* textured: texel * colour / 128; untextured: white texel * colour / 255 */
	"  v_col = tex > 0.5 ? a_col.rgb * 0.0078125 : a_col.rgb / 255.0;\n"
	"}\n";
static const char FS_FAST[] =
	FS_PRECISION
	"uniform sampler2D atlas;\n"
	"uniform float u_pass;\n"
	"uniform vec2 u_semi;\n"     /* blended pixels: colour factor, alpha */
	"varying mediump vec2 v_uv;\n"
	"varying mediump vec3 v_col;\n"
	"varying mediump float v_semi;\n"
	"void main() {\n"
	"  vec4 t = texture2D(atlas, v_uv);\n"
	"  if (t.r + t.g + t.b + t.a < 0.01) discard;\n"      /* PSX word 0 */
	"  float b = v_semi * t.a;\n"                          /* 1: blended, 2: subtracted */
	/* pass 0: opaque pixels, 1: blended ones (two-pass draws); 2: one pass,
	   subtracted pixels left for pass 3 */
	"  if (u_pass < 1.5 ? (u_pass < 0.5) == (b > 0.5) : (u_pass < 2.5) == (b > 1.5)) discard;\n"
	"  b = min(b, 1.0) * step(u_pass, 2.5);\n"
	"  gl_FragColor = vec4(min(t.rgb * v_col, 1.0) * mix(1.0, u_semi.x, b), mix(1.0, u_semi.y, b));\n"
	"}\n";

/* PSX word -> atlas texel */
static inline uint16_t tc_conv(uint16_t w)
{
	return (uint16_t)(((w & 31) << 11) | (((w >> 5) & 31) << 6) | (((w >> 10) & 31) << 1) | (w >> 15));
}

/* depth 0 4-bit, 1 8-bit, 2 15-bit; the CLUT only matters for 0 and 1 */
static inline uint32_t tc_key(const c2c_hwvert *v)
{
	const uint32_t depth = (v->f & C2C_HWF_D15) ? 2 : (v->f & C2C_HWF_D8) ? 1 : 0;
	uint32_t k = depth | (uint32_t)(v->tx / 64) << 2 | (uint32_t)(v->ty / 256) << 6;
	if (depth < 2)
		k |= (uint32_t)(v->cx / 16) << 7 | (uint32_t)(v->cy & 511) << 13;
	return k;
}

static void tc_reset(void)
{
	int i;
	for (i = 0; i < g_ntc; i++)
		g_tc[i].has_rect = g_tc[i].valid = 0;
	g_nshelf = 0;
	g_shelfTop = 8;             /* below the white block */
	g_tcResets++;
}

static tc_entry *tc_find(uint32_t key)
{
	unsigned h = (key * 2654435761u) >> 20 & (TC_HASH - 1);
	for (;;) {
		const int i = g_tcHash[h];
		if (!i) {
			tc_entry *e;
			if (g_ntc == TC_MAX)
				return 0;
			e = &g_tc[g_ntc];
			memset(e, 0, sizeof(*e));
			e->key = key;
			g_tcHash[h] = (short)++g_ntc;
			return e;
		}
		if (g_tc[i - 1].key == key)
			return &g_tc[i - 1];
		h = (h + 1) & (TC_HASH - 1);
	}
}

/* a w x h rectangle in the atlas (shelves of heights in steps of 8) */
static int tc_alloc(int w, int h, int *x, int *y)
{
	int i;
	w = (w + 7) & ~7;
	h = (h + 7) & ~7;
	if (w > ATLAS || h > ATLAS)
		return 0;
	for (i = 0; i < g_nshelf; i++)
		if (g_shelfH[i] >= h && g_shelfH[i] <= h + h / 2 + 8 && g_shelfX[i] + w <= ATLAS) {
			*x = g_shelfX[i], *y = g_shelfY[i];
			g_shelfX[i] += w;
			return 1;
		}
	if (g_nshelf == TC_SHELVES || g_shelfTop + h > ATLAS)
		return 0;
	i = g_nshelf++;
	g_shelfY[i] = g_shelfTop, g_shelfH[i] = h, g_shelfX[i] = w;
	g_shelfTop += h;
	*x = 0, *y = g_shelfY[i];
	return 1;
}

/* decodes the entry's covered texels from gpulib's VRAM into the atlas */
static void tc_decode(tc_entry *e, const uint16_t *vram)
{
	const int depth = e->key & 3, px = ((e->key >> 2) & 15) * 64, py = ((e->key >> 6) & 1) * 256;
	const int cx = ((e->key >> 7) & 63) * 16, cy = (e->key >> 13) & 511;
	const int w = e->cu1 - e->cu0 + 1, h = e->cv1 - e->cv0 + 1;
	uint16_t clut[256], *d = g_dec;
	int u, v, i;
	if (depth < 2)
		for (i = 0; i < (depth ? 256 : 16); i++)
			clut[i] = tc_conv(vram[cy * 1024 + ((cx + i) & 1023)]);
	for (v = 0; v < h; v++) {
		const uint16_t *row = vram + ((py + ((e->cv0 + v) & 255)) & 511) * 1024;
		for (u = 0; u < w; u++) {
			const int uu = (e->cu0 + u) & 255;
			if (depth == 0) {
				const uint16_t t = row[(px + (uu >> 2)) & 1023];
				*d++ = clut[(t >> ((uu & 3) * 4)) & 15];
			} else if (depth == 1) {
				const uint16_t t = row[(px + (uu >> 1)) & 1023];
				*d++ = clut[(t >> ((uu & 1) * 8)) & 255];
			} else
				*d++ = tc_conv(row[(px + uu) & 1023]);
		}
	}
	glTexSubImage2D(GL_TEXTURE_2D, 0, e->ax, e->ay, w, h, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, g_dec);
	e->valid = 1;
	g_tcDecoded++;
}

/* CPU write x, y, w, h (VRAM words): entries that read from it decode again */
static void tc_invalidate(int x, int y, int w, int h)
{
	int i;
	for (i = 0; i < g_ntc; i++) {
		tc_entry *e = &g_tc[i];
		const int depth = e->key & 3, px = ((e->key >> 2) & 15) * 64, py = ((e->key >> 6) & 1) * 256;
		int sx0, sx1, sy0, sy1;
		if (!e->valid)
			continue;
		if (depth < 2) {        /* the CLUT row */
			const int cx = ((e->key >> 7) & 63) * 16, cy = (e->key >> 13) & 511, n = depth ? 256 : 16;
			if (cy >= y && cy < y + h && cx < x + w && cx + n > x) {
				e->valid = 0;
				continue;
			}
		}
		/* the texels, in words (the whole page width/height when they wrap) */
		if (e->cu1 - e->cu0 >= 255 || ((e->cu0 & 255) > (e->cu1 & 255)))
			sx0 = px, sx1 = px + (depth == 0 ? 64 : depth == 1 ? 128 : 256) - 1;
		else {
			const int sh = depth == 0 ? 2 : depth == 1 ? 1 : 0;
			sx0 = px + ((e->cu0 & 255) >> sh), sx1 = px + ((e->cu1 & 255) >> sh);
		}
		if (e->cv1 - e->cv0 >= 255 || ((e->cv0 & 255) > (e->cv1 & 255)))
			sy0 = py, sy1 = py + 255;
		else
			sy0 = py + (e->cv0 & 255), sy1 = py + (e->cv1 & 255);
		if (sx0 < x + w && sx1 >= x && sy0 < y + h && sy1 >= y)
			e->valid = 0;
	}
}

/* makes every texture the frame uses resident; 0: it does not fit */
static int tc_prepare(const c2c_hwframe *f)
{
	const uint16_t *vram = c2c_hw_vram();
	int i, k, pass;
	uint32_t lastKey = 0xffffffffu;
	tc_entry *e = 0;
	if (g_ntc > TC_MAX - 256) {     /* many keys over time: forget them all */
		memset(g_tcHash, 0, sizeof(g_tcHash));
		g_ntc = 0;
		tc_reset();
	}
	g_stamp++;
	g_nframe = 0;
	/* the texel box per entry, one triangle at a time (its 3 vertices share the texture) */
	for (i = 0; i + 2 < f->nv; i += 3) {
		const c2c_hwvert *v = &f->v[i];
		if (!(v->f & C2C_HWF_TEX))
			continue;
		const uint32_t key = tc_key(v);
		if (key != lastKey) {
			e = tc_find(key);
			if (!e) {
				g_tcFallback++;
				return 0;
			}
			lastKey = key;
			if (e->stamp != g_stamp) {
				e->stamp = g_stamp;
				e->fu0 = e->fu1 = v->u;
				e->fv0 = e->fv1 = v->v;
				g_frameList[g_nframe++] = (int)(e - g_tc);
			}
		}
		g_triEntry[i / 3] = e;
		for (k = 0; k < 3; k++) {
			const int u = v[k].u, vv = v[k].v;
			if (u < e->fu0) e->fu0 = u;
			if (u > e->fu1) e->fu1 = u;
			if (vv < e->fv0) e->fv0 = vv;
			if (vv > e->fv1) e->fv1 = vv;
		}
	}
	if (!vram)
		return 0;
	/* rectangles: the union with what the entry had, or after a reset only
	   what this frame needs */
	for (pass = 0; pass < 2; pass++) {
		int ok = 1;
		for (i = 0; i < g_nframe && ok; i++) {
			e = &g_tc[g_frameList[i]];
			if (e->fu0 < 0 || e->fv0 < 0 || e->fu1 - e->fu0 >= ATLAS || e->fv1 - e->fv0 >= ATLAS / 2)
				return 0;
			if (e->has_rect && e->fu0 >= e->cu0 && e->fu1 <= e->cu1 && e->fv0 >= e->cv0 && e->fv1 <= e->cv1) {
				if (!e->valid)
					tc_decode(e, vram);
				continue;
			}
			if (e->has_rect) {
				const int u0 = e->cu0 < e->fu0 ? e->cu0 : e->fu0, u1 = e->cu1 > e->fu1 ? e->cu1 : e->fu1;
				const int v0 = e->cv0 < e->fv0 ? e->cv0 : e->fv0, v1 = e->cv1 > e->fv1 ? e->cv1 : e->fv1;
				if (u1 - u0 < ATLAS && v1 - v0 < ATLAS / 2)
					e->fu0 = u0, e->fu1 = u1, e->fv0 = v0, e->fv1 = v1;
			}
			if (!tc_alloc(e->fu1 - e->fu0 + 1, e->fv1 - e->fv0 + 1, &e->ax, &e->ay)) {
				ok = 0;
				break;
			}
			e->has_rect = 1;
			e->cu0 = e->fu0, e->cu1 = e->fu1, e->cv0 = e->fv0, e->cv1 = e->fv1;
			tc_decode(e, vram);
		}
		if (ok)
			return 1;
		tc_reset();
		/* only this frame's boxes again */
		for (i = 0; i < g_nframe; i++) {
			e = &g_tc[g_frameList[i]];
			e->has_rect = 0;
		}
	}
	tc_reset();
	g_tcFallback++;
	return 0;
}

/* the frame's vertices with atlas coordinates (tc_prepare done) */
static void tc_vertices(const c2c_hwframe *f)
{
	int i;
	for (i = 0; i < f->nv; i++) {
		const c2c_hwvert *s = &f->v[i];
		fast_vert *d = &g_fv[i];
		d->x = s->x, d->y = s->y;
		d->r = s->r, d->g = s->g, d->b = s->b;
		d->f = (s->f & C2C_HWF_SEMI) ? 1 : 0;
		if (s->f & C2C_HWF_TEX) {
			const tc_entry *e = g_triEntry[i / 3];
			d->u = (int16_t)(e->ax + s->u - e->cu0);
			d->v = (int16_t)(e->ay + s->v - e->cv0);
			d->f |= 2;
			if (s->f & C2C_HWF_RAW)
				d->r = d->g = d->b = 128;
		} else
			d->u = d->v = 4;
	}
}

static void fast_shutdown(void)
{
	if (g_atlas) glDeleteTextures(1, &g_atlas);
	if (g_fast) glDeleteProgram(g_fast);
	g_atlas = g_fast = 0;
	g_fastOk = 0;
}

static int fast_init(void)
{
	static uint16_t white[8 * 8];
	int i;
	fast_shutdown();
	if (getenv("C2C_NOFAST"))
		return 0;
	if (!g_fv)
		g_fv = (fast_vert *)malloc(sizeof(fast_vert) * C2C_HW_MAXV);
	if (!g_dec)
		g_dec = (uint16_t *)malloc(sizeof(uint16_t) * ATLAS * (ATLAS / 2));
	if (!g_fv || !g_dec)
		return 0;
	g_fast = link(VS_FAST, FS_FAST);
	if (!g_fast)
		return 0;
	glUseProgram(g_fast);
	glUniform1i(glGetUniformLocation(g_fast, "atlas"), 1);
	g_uFastPass = glGetUniformLocation(g_fast, "u_pass");
	g_uFastSemi = glGetUniformLocation(g_fast, "u_semi");
	glUniform2f(g_uFastSemi, 1, 1);
	g_semiF = g_semiA = 1;
	glActiveTexture(GL_TEXTURE1);
	glGenTextures(1, &g_atlas);
	glBindTexture(GL_TEXTURE_2D, g_atlas);
	nearest();
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ATLAS, ATLAS, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, 0);
	for (i = 0; i < 64; i++)
		white[i] = 0xffff;
	glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 8, 8, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, white);
	glActiveTexture(GL_TEXTURE0);
	memset(g_tcHash, 0, sizeof(g_tcHash));
	g_ntc = 0;
	tc_reset();
	g_tcResets = 0;
	g_fastOk = 1;
	return 1;
}

/* CPU-written rects -> mirror */
static void upload_dirty(int full)
{
	int r[64][4], n, i;
	const uint16_t *vram = c2c_hw_vram();
	n = c2c_hw_take_dirty(r, 64);
	if (!vram)
		return;
	glBindTexture(GL_TEXTURE_2D, g_mirror);
	if (n < 0 || full) {
		mirror_put(0, 0, 1024, 512, vram, 1024);
		for (i = 0; i < g_ntc; i++)
			g_tc[i].valid = 0;
		return;
	}
	for (i = 0; i < n; i++)
		tc_invalidate(r[i][0], r[i][1], r[i][2], r[i][3]);
	for (i = 0; i < n; i++)
		mirror_put(r[i][0], r[i][1], r[i][2], r[i][3], vram + r[i][1] * 1024 + r[i][0], 1024);
}

static int g_sciX, g_sciY, g_sciW = 1024, g_sciH = 512;

static void apply_scissor(void)
{
	const int s = g_scale;
	fb_box(1, g_sciX * s, g_sciY * s, g_sciW * s, g_sciH * s);
}

static void set_blend(int mode)
{
	switch (mode) {
	case 0:             /* B/2 + F/2 */
		glBlendColor(0, 0, 0, 0.5f);
		glBlendEquation(GL_FUNC_ADD);
		glBlendFunc(GL_CONSTANT_ALPHA, GL_CONSTANT_ALPHA);
		break;
	case 1:             /* B + F */
		glBlendEquation(GL_FUNC_ADD);
		glBlendFunc(GL_ONE, GL_ONE);
		break;
	case 2:             /* B - F */
		glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
		glBlendFunc(GL_ONE, GL_ONE);
		break;
	default:            /* B + F/4 */
		glBlendColor(0, 0, 0, 0.25f);
		glBlendEquation(GL_FUNC_ADD);
		glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE);
		break;
	}
}

static int g_curFast;           /* the frame being replayed uses the texture cache */

/* where the GL thread's time goes (c2c_hwgl_timing) */
static unsigned g_tmUpload, g_tmPrep, g_tmDraw, g_tmFrames, g_tmCalls, g_tmBlits, g_tmUpdates;
/* why a fast-path draw call ended: blend mode change, subtract mode, other op, vertex gap */
static unsigned g_brMode, g_brSub, g_brOp, g_brGap;

static unsigned us_now(void)
{
	struct timeval tv;
	gettimeofday(&tv, 0);
	return (unsigned)(tv.tv_sec * 1000000u + tv.tv_usec);
}

/* microseconds since t0; 0 when the clock jumped (seen on the phone) */
static unsigned us_since(unsigned t0)
{
	const unsigned d = us_now() - t0;
	return d < 1000000u ? d : 0;
}

static void verts_attribs(void)
{
	const c2c_hwvert *z = 0;
	if (g_curFast) {
		/* from the buffer object (client arrays cost the E7 driver
		   hundreds of ms a frame) */
		const fast_vert *fz = 0;
		glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
		glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, sizeof(fast_vert), &fz->x);
		glVertexAttribPointer(1, 2, GL_SHORT, GL_FALSE, sizeof(fast_vert), &fz->u);
		glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(fast_vert), &fz->r);
		glEnableVertexAttribArray(1);
		glEnableVertexAttribArray(2);
		glDisableVertexAttribArray(3);
		return;
	}
	glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
	glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, sizeof(c2c_hwvert), &z->x);
	glVertexAttribPointer(1, 2, GL_SHORT, GL_FALSE, sizeof(c2c_hwvert), &z->u);
	glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(c2c_hwvert), &z->r);
	glVertexAttribPointer(3, 4, GL_SHORT, GL_FALSE, sizeof(c2c_hwvert), &z->tx);
	glEnableVertexAttribArray(2);
	glEnableVertexAttribArray(3);
}

static void blit(const c2c_hwop *o)
{
	const GLshort v[] = {
		(GLshort)o->a, (GLshort)o->b, (GLshort)(o->a + o->c), (GLshort)o->b,
		(GLshort)o->a, (GLshort)(o->b + o->d), (GLshort)(o->a + o->c), (GLshort)(o->b + o->d)
	};
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glDisableVertexAttribArray(2);
	glDisableVertexAttribArray(3);
	glUseProgram(g_blit);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_BLEND);
	glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, 0, v);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glEnable(GL_SCISSOR_TEST);
	glUseProgram(g_curFast ? g_fast : g_prog);
	verts_attribs();
}

/* Fast path: one draw call for consecutive ops. Blended pixels are
   premultiplied in the shader (u_semi = colour factor, alpha) and blended
   with ONE, ONE_MINUS_SRC_ALPHA, which leaves opaque pixels (alpha 1)
   unblended: B/2 + F/2, B + F and B + F/4 need no second pass, and opaque
   and blended primitives can share a call in their PSX order. B - F keeps
   the two passes. */
static int g_pendFirst, g_pendEnd, g_pendMode;

static void set_semi(float f, float a)
{
	if (f != g_semiF || a != g_semiA) {
		glUniform2f(g_uFastSemi, f, a);
		g_semiF = f, g_semiA = a;
	}
}

static void flush_pending(void)
{
	if (g_pendFirst < 0)
		return;
	glUniform1f(g_uFastPass, 2);
	if (g_pendMode < 0)
		glDisable(GL_BLEND);
	else {
		static const float fa[4][2] = { { 0.5f, 0.5f }, { 1, 0 }, { 1, 1 }, { 0.25f, 0 } };
		glEnable(GL_BLEND);
		glBlendEquation(GL_FUNC_ADD);
		glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
		set_semi(fa[g_pendMode][0], fa[g_pendMode][1]);
	}
	glDrawArrays(GL_TRIANGLES, g_pendFirst, g_pendEnd - g_pendFirst);
	g_tmCalls++;
	g_pendFirst = -1;
}

/* adds a DRAW op to the pending call; 0: draw it the two-pass way */
static int fast_draw(const c2c_hwop *o)
{
	const int first = o->a, end = o->a + o->b;
	const int mode = (o->mode >= 0 && (int)o->color < end) ? o->mode : -1;
	if (mode == 2) {
		/* its opaque pixels in the pending call (its subtracted ones are
		   discarded there), then those in a B - F call */
		if (g_pendFirst >= 0 && g_pendEnd == first)
			g_pendEnd = end;
		else {
			flush_pending();
			g_pendFirst = first, g_pendEnd = end, g_pendMode = -1;
		}
		flush_pending();
		glEnable(GL_BLEND);
		set_blend(2);
		set_semi(1, 1);
		glUniform1f(g_uFastPass, 3);
		glDrawArrays(GL_TRIANGLES, (int)o->color, end - (int)o->color);
		g_tmCalls++;
		g_brSub++;
		return 1;
	}
	if (g_pendFirst >= 0 && g_pendEnd == first && (mode < 0 || g_pendMode < 0 || mode == g_pendMode)) {
		g_pendEnd = end;
		if (mode >= 0)
			g_pendMode = mode;
		return 1;
	}
	if (g_pendFirst >= 0) {
		if (g_pendEnd != first) g_brGap++;
		else g_brMode++;
	}
	flush_pending();
	g_pendFirst = first, g_pendEnd = end, g_pendMode = mode;
	return 1;
}

static void replay(const c2c_hwframe *f)
{
	int i;
	GLint uPass;
	g_curFast = 0;
	unsigned t0 = us_now(), t1;
	g_vbo = g_vbos[g_vboNext++ % 3];
	if (g_fastOk) {
		glActiveTexture(GL_TEXTURE1);
		glBindTexture(GL_TEXTURE_2D, g_atlas);
		if (tc_prepare(f)) {
			tc_vertices(f);
			/* flag the subtracted vertices (pass 2 leaves them to pass 3) */
			for (i = 0; i < f->nop; i++) {
				const c2c_hwop *o = &f->op[i];
				int j;
				if (o->type == C2C_HWOP_DRAW && o->mode == 2)
					for (j = (int)o->color; j < o->a + o->b; j++)
						if (g_fv[j].f & 1)
							g_fv[j].f |= 4;
			}
			g_curFast = 1;
		}
		glActiveTexture(GL_TEXTURE0);
	}
	if (g_curFast) {
		uPass = g_uFastPass;
		glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
		if (f->nv)
			glBufferData(GL_ARRAY_BUFFER, f->nv * sizeof(fast_vert), g_fv, GL_STREAM_DRAW);
		glUseProgram(g_fast);
	} else {
		/* the decoding shader: a frame the atlas cannot hold */
		uPass = g_uPass;
		glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
		if (f->nv)
			glBufferData(GL_ARRAY_BUFFER, f->nv * sizeof(c2c_hwvert), f->v, GL_STREAM_DRAW);
		glUseProgram(g_prog);
	}
	verts_attribs();
	g_tmPrep += us_since(t0);
	t1 = us_now();
	glEnable(GL_SCISSOR_TEST);
	apply_scissor();
	g_pendFirst = -1;
	for (i = 0; i < f->nop; i++) {
		const c2c_hwop *o = &f->op[i];
		if (g_curFast && o->type == C2C_HWOP_DRAW && fast_draw(o))
			continue;
		if (g_pendFirst >= 0 && o->type != C2C_HWOP_DRAW)
			g_brOp++;
		flush_pending();
		switch (o->type) {
		case C2C_HWOP_DRAW: {
			const int first = o->a, n = o->b, semi = (int)o->color;
			if (g_curFast)
				set_semi(1, 1);
			glDisable(GL_BLEND);
			glUniform1f(uPass, 0);
			glDrawArrays(GL_TRIANGLES, first, n);
			g_tmCalls++;
			if (o->mode >= 0 && semi < first + n) {
				glEnable(GL_BLEND);
				set_blend(o->mode);
				glUniform1f(uPass, 1);
				glDrawArrays(GL_TRIANGLES, semi, first + n - semi);
				g_tmCalls++;
				glDisable(GL_BLEND);
			}
			break;
		}
		case C2C_HWOP_SCISSOR:
			g_sciX = o->a, g_sciY = o->b, g_sciW = o->c, g_sciH = o->d;
			apply_scissor();
			break;
		case C2C_HWOP_FILL: {
			const int s = g_scale;
			fb_box(1, o->a * s, o->b * s, o->c * s, o->d * s);
			glClearColor((o->color & 0xff) / 255.0f, ((o->color >> 8) & 0xff) / 255.0f,
				((o->color >> 16) & 0xff) / 255.0f, 1);
			glClear(GL_COLOR_BUFFER_BIT);
			apply_scissor();
			break;
		}
		case C2C_HWOP_BLIT:
			blit(o);
			g_tmBlits++;
			break;
		}
	}
	flush_pending();
	g_tmDraw += us_since(t1);
	g_tmFrames++;
	g_dispX = f->disp_x, g_dispY = f->disp_y;
	g_dispW = f->disp_w, g_dispH = f->disp_h;
}

int c2c_hwgl_update(int *cpu_frame)
{
	c2c_hwframe *f;
	int took = 0;
	if (!g_ready)
		return 0;
	/* Present once, but keep the GPU's persistent VRAM writes in FIFO order.
	   The newest frame can display pixels drawn into VRAM by an older frame.
	   Bound this pass to the current queue so it cannot starve the UI. */
	int queued = c2c_hw_pending();
	glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
	fb_box(0, 0, 0, 1024 * g_scale, 512 * g_scale);
	glActiveTexture(GL_TEXTURE0);
	glDisable(GL_DITHER);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
	g_tmUpdates++;
	while (queued-- > 0 && (f = c2c_hw_next()) != 0) {
		const unsigned t0 = us_now();
		upload_dirty(f->full_upload);
		g_tmUpload += us_since(t0);
		replay(f);
		*cpu_frame = f->cpu_frame;
		c2c_hw_release(f);
		took = 1;
	}
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_BLEND);
	glBlendEquation(GL_FUNC_ADD);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glClearColor(0, 0, 0, 1);
	glDisableVertexAttribArray(2);
	glDisableVertexAttribArray(3);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	return took;
}

void c2c_hwgl_drop(void)
{
	c2c_hwframe *f;
	while ((f = c2c_hw_next()) != 0)
		c2c_hw_release(f);
}

void c2c_hwgl_cache_stats(unsigned *decoded, unsigned *resets, unsigned *fallback)
{
	*decoded = g_tcDecoded, *resets = g_tcResets, *fallback = g_tcFallback;
}

void c2c_hwgl_timing(char *buf, int size)
{
	/* tenths, as integers: the phone's printf garbled a %f line once */
	const unsigned n = g_tmFrames ? g_tmFrames : 1;
#define T10(x) (unsigned)((x) / 100 / n) / 10, (unsigned)((x) / 100 / n) % 10
	snprintf(buf, size, "gl per frame: upload %u.%u ms, prepare %u.%u ms, draw %u.%u ms (%u calls, %u.%u blits; calls split by blend mode %u, subtract %u, other ops %u, gaps %u); %u frames in %u updates",
		T10(g_tmUpload), T10(g_tmPrep), T10(g_tmDraw),
		g_tmCalls / n, g_tmBlits * 10 / n / 10, g_tmBlits * 10 / n % 10,
		g_brMode / n, g_brSub / n, g_brOp / n, g_brGap / n, g_tmFrames, g_tmUpdates);
	g_brMode = g_brSub = g_brOp = g_brGap = 0;
#undef T10
	g_tmUpload = g_tmPrep = g_tmDraw = g_tmFrames = g_tmCalls = g_tmBlits = g_tmUpdates = 0;
}

void c2c_hwgl_view(struct c2c_hwgl_view *v)
{
	v->tex = g_fbTex;
	v->tex_w = 1024 * g_scale;
	v->tex_h = 512 * g_scale;
	v->x = g_dispX, v->y = g_dispY, v->w = g_dispW, v->h = g_dispH;
}
