/*
 * qgl_e7.c -- the qgl* function pointers ref_gl calls, implemented on GLES2.
 *
 * ref_gl is OpenGL 1.x fixed-function. GLES2 has no matrix stack, glBegin/glEnd,
 * texture environment or alpha test, so those live here: matrices are kept on
 * the CPU and sent as one MVP uniform; glBegin/End vertices are triangulated into
 * a batch that is drawn when any state changes; one shader does the texture
 * combine (unit0 modulate/replace, unit1 modulate for lightmaps) and alpha test.
 *
 * Viewport/scissor/readpixels coordinates are in the renderer's virtual size
 * (e.g. 400x240) and are scaled to the real window, so 2D stays the same size
 * while 3D renders at full resolution.
 */
#include "../ref_gl/gl_local.h"
#include "e7_host.h"
#include <math.h>
#include "qgl_ptrs.inc"

#define MAXV	12288			/* batch capacity, vertices (multiple of 3) */
#define MAXPOLY	2048

/* 32 bytes: the colour as bytes, not floats (the driver copies every vertex
   on each draw call; that copy is most of the draw time on the E7) */
typedef struct { float x, y, z, u0, v0, u1, v1; unsigned char c[4]; } vert_t;

/* Begin/End vertices go straight into the batch once, with 16-bit indices
   for the triangles: a polygon's corners are no longer copied per triangle */
#define MAXI	(MAXV * 3)
static vert_t	batch[MAXV];
static int		nbatch;
static unsigned short idx[MAXI];
static int		nidx;
static int		pbase, npoly;		/* the open Begin/End primitive */
static GLenum	pmode;

static float	curcol[4] = { 1, 1, 1, 1 };
static unsigned char curc[4] = { 255, 255, 255, 255 };
static float	curtc[2][2];
static float	mv[16], pr[16], *curm;
static float	mvstack[32][16], prstack[4][16];
static int		mvsp, prsp;
static GLenum	mmode = GL_MODELVIEW;

static int		texon[2], envrepl[2], alphatest;
static float	alpharef = 0.5f;
static int		activeunit;
static GLuint	bound[2];
static float	scx = 1, scy = 1;

static int		arr_v_on, arr_c_on, arr_vsize, arr_vstride, arr_csize, arr_cstride;
static const float *arr_v, *arr_c;

static GLuint	prog;
static GLint	uMVP, uTex0, uTex1, uRepl, uAlpha;

static const char *VS =
	"attribute vec3 aPos; attribute vec2 aT0; attribute vec2 aT1; attribute vec4 aCol;\n"
	"uniform mat4 uMVP; varying vec2 vT0; varying vec2 vT1; varying vec4 vCol;\n"
	"void main(){ vT0=aT0; vT1=aT1; vCol=aCol; gl_Position=uMVP*vec4(aPos,1.0); }\n";
static const char *FS =
	"precision mediump float; varying vec2 vT0; varying vec2 vT1; varying vec4 vCol;\n"
	"uniform sampler2D s0; uniform sampler2D s1; uniform float uTex0; uniform float uTex1;\n"
	"uniform float uRepl; uniform float uAlpha;\n"
	"void main(){ vec4 c = vCol;\n"
	"  if (uTex0 > 0.5) { vec4 t = texture2D(s0, vT0); c = (uRepl > 0.5) ? t : t * vCol; }\n"
	"  if (uTex1 > 0.5) c *= texture2D(s1, vT1);\n"
	"  if (uAlpha >= 0.0 && c.a <= uAlpha) discard;\n"
	"  gl_FragColor = c; }\n";

char *strlwr (char *s)
{
	char *p;
	for (p = s; *p; p++)
		if (*p >= 'A' && *p <= 'Z') *p += 32;
	return s;
}

/* ref_gl converts floats with this (x86 asm on Windows) */
long Q_ftol (float f) { return (long) f; }

/* ---------------------------------------------------------------- matrices */
static void Ident (float *m)
{
	int i;
	for (i = 0; i < 16; i++) m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
}

static void Mul (float *out, const float *a, const float *b)	/* out = a * b, column-major */
{
	float t[16];
	int r, c, k;
	for (c = 0; c < 4; c++)
		for (r = 0; r < 4; r++)
		{
			float s = 0;
			for (k = 0; k < 4; k++) s += a[k * 4 + r] * b[c * 4 + k];
			t[c * 4 + r] = s;
		}
	memcpy (out, t, sizeof(t));
}

/* ---------------------------------------------------------------- batching */

/* uniforms as last sent (our program keeps them while the frontend uses its own) */
static float	u_mvp[16], u_tex0 = -9, u_tex1 = -9, u_repl = -9, u_alpha = -9;

static void Uniform1 (GLint loc, float *last, float v)
{
	if (*last != v) { *last = v; glUniform1f (loc, v); }
}

static void Flush (void)
{
	float mvp[16];

	if (!nidx)
	{
		nbatch = 0;
		return;
	}
	Mul (mvp, pr, mv);
	if (memcmp (mvp, u_mvp, sizeof(mvp)))
	{
		memcpy (u_mvp, mvp, sizeof(mvp));
		glUniformMatrix4fv (uMVP, 1, GL_FALSE, mvp);
	}
	Uniform1 (uTex0, &u_tex0, (float) texon[0]);
	Uniform1 (uTex1, &u_tex1, (float) texon[1]);
	Uniform1 (uRepl, &u_repl, (float) envrepl[0]);
	Uniform1 (uAlpha, &u_alpha, alphatest ? alpharef : -1.0f);
	glVertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE, sizeof(vert_t), &batch[0].x);
	glVertexAttribPointer (1, 2, GL_FLOAT, GL_FALSE, sizeof(vert_t), &batch[0].u0);
	glVertexAttribPointer (2, 2, GL_FLOAT, GL_FALSE, sizeof(vert_t), &batch[0].u1);
	glVertexAttribPointer (3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(vert_t), batch[0].c);
	glDrawElements (GL_TRIANGLES, nidx, GL_UNSIGNED_SHORT, idx);
	nbatch = nidx = 0;
}

/* Every state change ends the batch: one more draw call, and each costs the
   SGX driver ~0.15 ms, so the setters below skip calls that change nothing.
   FLUSH(c) ends the batch; c names the reason, for reading the code. */
#define FLUSH(c)	do { if (nidx) Flush (); } while (0)

/* GL state as last set, -1 unknown (E7GL_Restore: the frontend draws between frames) */
static int	c_cap[7], c_bs, c_bd, c_df, c_dm, c_cull;

static void E7_Begin (GLenum mode)
{
	/* room for the largest primitive, so it never straddles a flush */
	if (nbatch + MAXPOLY > MAXV || nidx + 3 * MAXPOLY > MAXI)
		FLUSH (F_FULL);
	pmode = mode;
	pbase = nbatch;
	npoly = 0;
}

static void PushVert (float x, float y, float z)
{
	vert_t *v;
	if (npoly >= MAXPOLY)
		return;
	v = &batch[nbatch++];
	npoly++;
	v->x = x; v->y = y; v->z = z;
	v->u0 = curtc[0][0]; v->v0 = curtc[0][1];
	v->u1 = curtc[1][0]; v->v1 = curtc[1][1];
	memcpy (v->c, curc, 4);
}

#define TRI(a, b, c)	(ix[0] = (unsigned short) (pbase + (a)), ix[1] = (unsigned short) (pbase + (b)), \
						 ix[2] = (unsigned short) (pbase + (c)), ix += 3)

static void E7_End (void)
{
	unsigned short *ix = idx + nidx;
	int i;

	switch (pmode)
	{
	case GL_POLYGON:
	case GL_TRIANGLE_FAN:
		for (i = 1; i + 1 < npoly; i++)
			TRI (0, i, i + 1);
		break;
	case GL_TRIANGLE_STRIP:
		for (i = 0; i + 2 < npoly; i++)
			if (i & 1) TRI (i + 1, i, i + 2);
			else       TRI (i, i + 1, i + 2);
		break;
	case GL_TRIANGLES:
		for (i = 0; i + 2 < npoly; i += 3)
			TRI (i, i + 1, i + 2);
		break;
	case GL_QUADS:
		for (i = 0; i + 3 < npoly; i += 4)
		{
			TRI (i, i + 1, i + 2);
			TRI (i, i + 2, i + 3);
		}
		break;
	default:				/* lines/points (debug views) are not drawn */
		nbatch = pbase;		/* drop their vertices */
		break;
	}
	nidx = (int) (ix - idx);
	npoly = 0;
}

static void E7_Vertex3f (GLfloat x, GLfloat y, GLfloat z) { PushVert (x, y, z); }
static void E7_Vertex3fv (const GLfloat *v) { PushVert (v[0], v[1], v[2]); }
static void E7_Vertex2f (GLfloat x, GLfloat y) { PushVert (x, y, 0); }
static void E7_TexCoord2f (GLfloat s, GLfloat t) { curtc[0][0] = s; curtc[0][1] = t; }
static void E7_MTexCoord2f (GLenum target, GLfloat s, GLfloat t)
{
	int u = (target == GL_TEXTURE1_ARB || target == GL_TEXTURE1_SGIS) ? 1 : 0;
	curtc[u][0] = s; curtc[u][1] = t;
}
static unsigned char ColorByte (float f) { return f <= 0 ? 0 : f >= 1 ? 255 : (unsigned char) (f * 255.0f + 0.5f); }
static void E7_Color4f (GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
	curcol[0] = r; curcol[1] = g; curcol[2] = b; curcol[3] = a;
	curc[0] = ColorByte (r); curc[1] = ColorByte (g); curc[2] = ColorByte (b); curc[3] = ColorByte (a);
}
static void E7_Color3f (GLfloat r, GLfloat g, GLfloat b) { E7_Color4f (r, g, b, 1); }
static void E7_Color3fv (const GLfloat *v) { E7_Color4f (v[0], v[1], v[2], 1); }
static void E7_Color4fv (const GLfloat *v) { E7_Color4f (v[0], v[1], v[2], v[3]); }
static void E7_Color4ubv (const GLubyte *v)
{
	curcol[0] = v[0] / 255.0f; curcol[1] = v[1] / 255.0f; curcol[2] = v[2] / 255.0f; curcol[3] = v[3] / 255.0f;
	memcpy (curc, v, 4);
}

/* vertex arrays: only ArrayElement inside Begin/End is used */
static void E7_EnableClientState (GLenum a) { if (a == GL_VERTEX_ARRAY) arr_v_on = 1; else if (a == GL_COLOR_ARRAY) arr_c_on = 1; }
static void E7_DisableClientState (GLenum a) { if (a == GL_VERTEX_ARRAY) arr_v_on = 0; else if (a == GL_COLOR_ARRAY) arr_c_on = 0; }
static void E7_VertexPointer (GLint size, GLenum type, GLsizei stride, const GLvoid *p)
{
	arr_vsize = size; arr_vstride = stride ? stride : size * 4; arr_v = (const float *) p;
}
static void E7_ColorPointer (GLint size, GLenum type, GLsizei stride, const GLvoid *p)
{
	arr_csize = size; arr_cstride = stride ? stride : size * 4; arr_c = (const float *) p;
}
static void E7_ArrayElement (GLint i)
{
	if (arr_c_on && arr_c)
	{
		const float *c = (const float *) ((const char *) arr_c + i * arr_cstride);
		E7_Color4f (c[0], c[1], c[2], arr_csize > 3 ? c[3] : 1);
	}
	if (arr_v_on && arr_v)
	{
		const float *v = (const float *) ((const char *) arr_v + i * arr_vstride);
		PushVert (v[0], v[1], arr_vsize > 2 ? v[2] : 0);
	}
}
static void E7_ClientActiveTexture (GLenum t) { }

/* ---------------------------------------------------------------- matrices API */
static void E7_MatrixMode (GLenum m) { mmode = m; curm = (m == GL_PROJECTION) ? pr : mv; }
static void E7_LoadIdentity (void) { FLUSH (F_MATRIX); Ident (curm); }
static void E7_LoadMatrixf (const GLfloat *m) { FLUSH (F_MATRIX); memcpy (curm, m, 64); }
static void E7_PushMatrix (void)
{
	if (mmode == GL_PROJECTION) { if (prsp < 4) memcpy (prstack[prsp++], pr, 64); }
	else { if (mvsp < 32) memcpy (mvstack[mvsp++], mv, 64); }
}
static void E7_PopMatrix (void)
{
	FLUSH (F_MATRIX);
	if (mmode == GL_PROJECTION) { if (prsp > 0) memcpy (pr, prstack[--prsp], 64); }
	else { if (mvsp > 0) memcpy (mv, mvstack[--mvsp], 64); }
}
static void E7_Translatef (GLfloat x, GLfloat y, GLfloat z)
{
	float t[16];
	FLUSH (F_MATRIX); Ident (t); t[12] = x; t[13] = y; t[14] = z; Mul (curm, curm, t);
}
static void E7_Scalef (GLfloat x, GLfloat y, GLfloat z)
{
	float t[16];
	FLUSH (F_MATRIX); Ident (t); t[0] = x; t[5] = y; t[10] = z; Mul (curm, curm, t);
}
static void E7_Rotatef (GLfloat deg, GLfloat x, GLfloat y, GLfloat z)
{
	float t[16], a = deg * 3.14159265f / 180.0f, c = (float) cos (a), s = (float) sin (a);
	float l = (float) sqrt (x * x + y * y + z * z), n;

	if (l == 0) return;
	x /= l; y /= l; z /= l; n = 1 - c;
	FLUSH (F_MATRIX); Ident (t);
	t[0] = x * x * n + c;     t[4] = x * y * n - z * s; t[8]  = x * z * n + y * s;
	t[1] = y * x * n + z * s; t[5] = y * y * n + c;     t[9]  = y * z * n - x * s;
	t[2] = x * z * n - y * s; t[6] = y * z * n + x * s; t[10] = z * z * n + c;
	Mul (curm, curm, t);
}
static void E7_Ortho (GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
	float m[16];
	FLUSH (F_MATRIX); Ident (m);
	m[0] = (float) (2 / (r - l)); m[5] = (float) (2 / (t - b)); m[10] = (float) (-2 / (f - n));
	m[12] = (float) (-(r + l) / (r - l)); m[13] = (float) (-(t + b) / (t - b)); m[14] = (float) (-(f + n) / (f - n));
	Mul (curm, curm, m);
}
static void E7_Frustum (GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
	float m[16];
	FLUSH (F_MATRIX);
	memset (m, 0, sizeof(m));
	m[0] = (float) (2 * n / (r - l)); m[5] = (float) (2 * n / (t - b));
	m[8] = (float) ((r + l) / (r - l)); m[9] = (float) ((t + b) / (t - b));
	m[10] = (float) (-(f + n) / (f - n)); m[11] = -1;
	m[14] = (float) (-2 * f * n / (f - n));
	Mul (curm, curm, m);
}
static void E7_GetFloatv (GLenum p, GLfloat *v)
{
	if (p == GL_MODELVIEW_MATRIX) memcpy (v, mv, 64);
	else if (p == GL_PROJECTION_MATRIX) memcpy (v, pr, 64);
	else glGetFloatv (p, v);
}

/* ---------------------------------------------------------------- state */
static int CapIndex (GLenum c)
{
	switch (c)
	{
	case GL_BLEND: return 0; case GL_DEPTH_TEST: return 1; case GL_CULL_FACE: return 2;
	case GL_SCISSOR_TEST: return 3; case GL_POLYGON_OFFSET_FILL: return 4;
	case GL_STENCIL_TEST: return 5; case GL_DITHER: return 6;
	}
	return -1;
}
static void SetCap (GLenum c, int on)
{
	int i;
	switch (c)
	{
	case GL_TEXTURE_2D:
		if (texon[activeunit] != on) { FLUSH (F_ENABLE); texon[activeunit] = on; }
		return;
	case GL_ALPHA_TEST:
		if (alphatest != on) { FLUSH (F_ENABLE); alphatest = on; }
		return;
	}
	i = CapIndex (c);
	if (i < 0 || c_cap[i] == on)
		return;
	FLUSH (F_ENABLE);
	c_cap[i] = on;
	if (on) glEnable (c); else glDisable (c);
}
static void E7_Enable (GLenum c) { SetCap (c, 1); }
static void E7_Disable (GLenum c) { SetCap (c, 0); }
static void E7_AlphaFunc (GLenum f, GLclampf ref) { if (ref != alpharef) { FLUSH (F_ENABLE); alpharef = ref; } }
static void E7_BlendFunc (GLenum s, GLenum d)
{
	if ((int) s == c_bs && (int) d == c_bd) return;
	FLUSH (F_BLEND); c_bs = s; c_bd = d; glBlendFunc (s, d);
}
static void E7_DepthFunc (GLenum f) { if ((int) f == c_df) return; FLUSH (F_DEPTH); c_df = f; glDepthFunc (f); }
static void E7_DepthMask (GLboolean m) { if ((int) m == c_dm) return; FLUSH (F_DEPTH); c_dm = m; glDepthMask (m); }
static void E7_DepthRange (GLclampd n, GLclampd f) { FLUSH (F_DEPTH); glDepthRangef ((GLclampf) n, (GLclampf) f); }
static void E7_ClearDepth (GLclampd d) { glClearDepthf ((GLclampf) d); }
static void E7_ClearColor (GLclampf r, GLclampf g, GLclampf b, GLclampf a) { glClearColor (r, g, b, a); }
static void E7_Clear (GLbitfield m) { FLUSH (F_OTHER); glClear (m); }
static void E7_CullFace (GLenum m) { if ((int) m == c_cull) return; FLUSH (F_ENABLE); c_cull = m; glCullFace (m); }
static void E7_Viewport (GLint x, GLint y, GLsizei w, GLsizei h)
{
	FLUSH (F_OTHER);
	glViewport ((GLint) (x * scx + 0.5f), (GLint) (y * scy + 0.5f), (GLsizei) (w * scx + 0.5f), (GLsizei) (h * scy + 0.5f));
}
static void E7_Scissor (GLint x, GLint y, GLsizei w, GLsizei h)
{
	FLUSH (F_OTHER);
	glScissor ((GLint) (x * scx + 0.5f), (GLint) (y * scy + 0.5f), (GLsizei) (w * scx + 0.5f), (GLsizei) (h * scy + 0.5f));
}
static void E7_ReadPixels (GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, GLvoid *p)
{
	FLUSH (F_OTHER);
	glPixelStorei (GL_PACK_ALIGNMENT, 1);
	glReadPixels ((GLint) (x * scx), (GLint) (y * scy), (GLsizei) (w * scx), (GLsizei) (h * scy), f, t, p);
}
static void E7_Finish (void) { Flush (); glFinish (); }
static GLenum E7_GetError (void) { return glGetError (); }
static const GLubyte *E7_GetString (GLenum n)
{
	switch (n)
	{
	case GL_VENDOR:		return (const GLubyte *) "Nokia E7 (GLES2)";
	case GL_RENDERER:	return (const GLubyte *) "SGX530 via GLES2";
	case GL_VERSION:	return (const GLubyte *) "1.1 E7";
	case GL_EXTENSIONS:	return (const GLubyte *) "GL_ARB_multitexture";
	}
	return (const GLubyte *) "";
}
static void E7_Noop1 (GLenum a) { }
static void E7_Noop2 (GLenum a, GLenum b) { }
static void E7_PointSize (GLfloat s) { }

/* ---------------------------------------------------------------- textures */
/* Quake II binds numbers it never generated (desktop GL allows that, GLES2 does
   not), so each one is mapped to a real GL texture name on first use */
#define MAXTEXNUM 8192
static GLuint texmap[MAXTEXNUM];

static GLuint MapTex (GLuint q2name)
{
	if (!q2name || q2name >= MAXTEXNUM)
		return 0;
	if (!texmap[q2name])
		glGenTextures (1, &texmap[q2name]);
	return texmap[q2name];
}

static void E7_ActiveTexture (GLenum t)
{
	/* only picks the unit later calls address: nothing to draw first */
	activeunit = (t == GL_TEXTURE1_ARB || t == GL_TEXTURE1_SGIS) ? 1 : 0;
	glActiveTexture (GL_TEXTURE0_ARB + activeunit);
}
static void E7_BindTexture (GLenum target, GLuint tex)
{
	if (bound[activeunit] == tex)
		return;
	FLUSH (F_TEX);
	bound[activeunit] = tex;
	glBindTexture (target, MapTex (tex));
}
static void E7_DeleteTextures (GLsizei n, const GLuint *t)
{
	int i;
	FLUSH (F_OTHER);
	for (i = 0; i < n; i++)
	{
		if (bound[0] == t[i]) bound[0] = 0;
		if (bound[1] == t[i]) bound[1] = 0;
		if (t[i] && t[i] < MAXTEXNUM && texmap[t[i]])
		{
			glDeleteTextures (1, &texmap[t[i]]);
			texmap[t[i]] = 0;
		}
	}
}
static void E7_TexParameterf (GLenum target, GLenum pname, GLfloat param)
{
	if ((pname == GL_TEXTURE_WRAP_S || pname == GL_TEXTURE_WRAP_T) && (GLenum) param == GL_CLAMP)
		param = (GLfloat) GL_CLAMP_TO_EDGE;
	glTexParameterf (target, pname, param);
}
static void E7_TexEnvf (GLenum target, GLenum pname, GLfloat param)
{
	if (pname == GL_TEXTURE_ENV_MODE && envrepl[activeunit] != ((GLenum) param == GL_REPLACE))
	{
		FLUSH (F_ENV);
		envrepl[activeunit] = ((GLenum) param == GL_REPLACE);
	}
}
/* GLES2 wants internalformat == format; the data is already in that layout */
static void E7_TexImage2D (GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format, GLenum type, const GLvoid *data)
{
	FLUSH (F_UPLOAD);	/* queued triangles must see the texture as it was */
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D (target, level, format, w, h, 0, format, type, data);
}
static void E7_TexSubImage2D (GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const GLvoid *data)
{
	FLUSH (F_UPLOAD);	/* queued triangles must see the texture as it was */
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glTexSubImage2D (target, level, x, y, w, h, format, type, data);
}

/* ---------------------------------------------------------------- setup */
void *e7_GetProcAddress (const char *name)
{
	if (!strcmp (name, "glMultiTexCoord2fARB")) return (void *) E7_MTexCoord2f;
	if (!strcmp (name, "glActiveTextureARB")) return (void *) E7_ActiveTexture;
	if (!strcmp (name, "glClientActiveTextureARB")) return (void *) E7_ClientActiveTexture;
	return NULL;
}

static GLuint Compile (GLenum type, const char *src)
{
	GLuint s = glCreateShader (type);
	GLint ok = 0;
	glShaderSource (s, 1, &src, 0);
	glCompileShader (s);
	glGetShaderiv (s, GL_COMPILE_STATUS, &ok);
	if (!ok)
	{
		char log[512];
		glGetShaderInfoLog (s, sizeof(log), 0, log);
		ri.Con_Printf (PRINT_ALL, "shader: %s\n", log);
		return 0;
	}
	return s;
}

/* binds our program, arrays and textures again; the frontend draws in between frames */
void E7GL_Restore (void)
{
	int i;

	for (i = 0; i < 7; i++) c_cap[i] = -1;
	c_bs = c_bd = c_df = c_dm = c_cull = -1;
	glUseProgram (prog);
	glEnableVertexAttribArray (0); glEnableVertexAttribArray (1);
	glEnableVertexAttribArray (2); glEnableVertexAttribArray (3);
	glActiveTexture (GL_TEXTURE0_ARB + 1);
	glBindTexture (GL_TEXTURE_2D, MapTex (bound[1]));
	glActiveTexture (GL_TEXTURE0_ARB);
	glBindTexture (GL_TEXTURE_2D, MapTex (bound[0]));
	glActiveTexture (GL_TEXTURE0_ARB + activeunit);
}

int E7GL_Init (void)
{
	GLuint vs, fs;
	GLint ok = 0;

	vs = Compile (GL_VERTEX_SHADER, VS);
	fs = Compile (GL_FRAGMENT_SHADER, FS);
	if (!vs || !fs)
		return 0;
	prog = glCreateProgram ();
	glAttachShader (prog, vs);
	glAttachShader (prog, fs);
	glBindAttribLocation (prog, 0, "aPos");
	glBindAttribLocation (prog, 1, "aT0");
	glBindAttribLocation (prog, 2, "aT1");
	glBindAttribLocation (prog, 3, "aCol");
	glLinkProgram (prog);
	glGetProgramiv (prog, GL_LINK_STATUS, &ok);
	if (!ok)
		return 0;
	glUseProgram (prog);
	uMVP = glGetUniformLocation (prog, "uMVP");
	uTex0 = glGetUniformLocation (prog, "uTex0");
	uTex1 = glGetUniformLocation (prog, "uTex1");
	uRepl = glGetUniformLocation (prog, "uRepl");
	uAlpha = glGetUniformLocation (prog, "uAlpha");
	glUniform1i (glGetUniformLocation (prog, "s0"), 0);
	glUniform1i (glGetUniformLocation (prog, "s1"), 1);
	Ident (mv); Ident (pr);
	curm = mv;
	nbatch = nidx = 0;
	memset (u_mvp, 0, sizeof(u_mvp));		/* a new program: send every uniform again */
	u_tex0 = u_tex1 = u_repl = u_alpha = -9;
	memset (texon, 0, sizeof(texon));
	memset (envrepl, 0, sizeof(envrepl));
	bound[0] = bound[1] = 0;
	activeunit = 0;
	E7GL_Restore ();
	return 1;
}

void E7GL_Shutdown (void)
{
	if (prog)
		glDeleteProgram (prog);
	prog = 0;
}

void E7GL_Flush (void) { Flush (); }
void E7GL_SetScale (float sx, float sy) { scx = sx; scy = sy; }

qboolean QGL_Init (const char *dllname)
{
	qglAlphaFunc = E7_AlphaFunc;
	qglArrayElement = E7_ArrayElement;
	qglBegin = E7_Begin;
	qglBindTexture = E7_BindTexture;
	qglBlendFunc = E7_BlendFunc;
	qglClear = E7_Clear;
	qglClearColor = E7_ClearColor;
	qglClearDepth = E7_ClearDepth;
	qglColor3f = E7_Color3f;
	qglColor3fv = E7_Color3fv;
	qglColor4f = E7_Color4f;
	qglColor4fv = E7_Color4fv;
	qglColor4ubv = E7_Color4ubv;
	qglColorPointer = E7_ColorPointer;
	qglCullFace = E7_CullFace;
	qglDeleteTextures = E7_DeleteTextures;
	qglDepthFunc = E7_DepthFunc;
	qglDepthMask = E7_DepthMask;
	qglDepthRange = E7_DepthRange;
	qglDisable = E7_Disable;
	qglDisableClientState = E7_DisableClientState;
	qglDrawBuffer = E7_Noop1;
	qglEnable = E7_Enable;
	qglEnableClientState = E7_EnableClientState;
	qglEnd = E7_End;
	qglFinish = E7_Finish;
	qglFrustum = E7_Frustum;
	qglGetError = E7_GetError;
	qglGetFloatv = E7_GetFloatv;
	qglGetString = E7_GetString;
	qglLoadIdentity = E7_LoadIdentity;
	qglLoadMatrixf = E7_LoadMatrixf;
	qglMatrixMode = E7_MatrixMode;
	qglOrtho = E7_Ortho;
	qglPointSize = E7_PointSize;
	qglPolygonMode = E7_Noop2;
	qglPopMatrix = E7_PopMatrix;
	qglPushMatrix = E7_PushMatrix;
	qglReadPixels = E7_ReadPixels;
	qglRotatef = E7_Rotatef;
	qglScalef = E7_Scalef;
	qglScissor = E7_Scissor;
	qglShadeModel = E7_Noop1;
	qglTexCoord2f = E7_TexCoord2f;
	qglTexEnvf = E7_TexEnvf;
	qglTexImage2D = E7_TexImage2D;
	qglTexParameterf = E7_TexParameterf;
	qglTexSubImage2D = E7_TexSubImage2D;
	qglTranslatef = E7_Translatef;
	qglVertex2f = E7_Vertex2f;
	qglVertex3f = E7_Vertex3f;
	qglVertex3fv = E7_Vertex3fv;
	qglVertexPointer = E7_VertexPointer;
	qglViewport = E7_Viewport;
	return true;
}

void QGL_Shutdown (void)
{
}
