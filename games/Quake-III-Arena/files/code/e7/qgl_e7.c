/*
 * qgl_e7.c -- the qgl* function pointers the Quake III renderer calls,
 * implemented on GLES2 (Nokia E7, PowerVR SGX530).
 *
 * The renderer is OpenGL 1.x fixed function. GLES2 has no matrix stack,
 * glBegin/glEnd, texture environment or alpha test, so:
 *  - matrices live on the CPU and go to the shader as one MVP uniform;
 *  - glBegin/glEnd vertices (2D, sky, debug) are triangulated into a batch
 *    that is drawn when state changes;
 *  - vertex arrays (the world/model path: tess.xyz, svars.colors/texcoords)
 *    are handed to GLES2 as client-side attribute arrays as they are, and
 *    32-bit indices are narrowed to 16 bits;
 *  - the texture combine (unit 0/1 modulate/replace/decal/add) and alpha test
 *    are baked into small shader variants, compiled on first use, so the
 *    common opaque path has no branches and no discard;
 *  - textures are converted to 16 bits (565 / 4444) when the renderer asks
 *    for 16-bit internal formats (r_texturebits 16), halving texture memory.
 */
#include "../renderer/tr_local.h"
#include "e7_host.h"
#include <math.h>
#include "qgl_ptrs.inc"

/* e7 profiling counters (read by the frontend's FPS/stat overlay) */
int e7gl_draws, e7gl_tris, e7gl_progswitch, e7gl_texuploads;

/* ---------------------------------------------------------------- state */

#define MAXV	6144			/* immediate batch capacity (multiple of 3) */
#define MAXPOLY	1024
#define MAXIDX	(SHADER_MAX_INDEXES)

typedef struct { float x, y, z, u0, v0, u1, v1; unsigned char c[4]; } vert_t;

static vert_t	batch[MAXV];
static int		nbatch;
static vert_t	poly[MAXPOLY];
static int		npoly;
static GLenum	pmode;
static unsigned short idx16[MAXIDX];

static unsigned char curcol[4] = { 255, 255, 255, 255 };
static float	curtc[2][2];
static float	mv[16], pr[16], *curm;
static float	mvstack[16][16], prstack[4][16];
static int		mvsp, prsp;
static GLenum	mmode = GL_MODELVIEW;
static int		mvp_dirty = 1;

/* texture env: 0 off, 1 modulate, 2 replace, 3 decal, 4 add */
static int		texon[2], texenv[2] = { 1, 1 };
static int		alphafunc;		/* 0 off, 1 GT, 2 LT, 3 GE */
static float	alpharef;
static GLenum	alphaglfunc = GL_ALWAYS;
static int		alphaon;
static int		activeunit, clientunit;
static GLuint	bound[2];

/* client arrays */
static int		arr_v_on, arr_c_on, arr_t_on[2];
static const void *arr_v, *arr_c, *arr_t[2];
static int		arr_vsize, arr_vstride, arr_ctype, arr_cstride, arr_tstride[2];

/* attribute arrays currently enabled in GLES (bit per attribute) */
static int		gl_attr_on;
static int		gl_prog_key = -1;

/* ---------------------------------------------------------------- shaders */

typedef struct { GLuint prog; GLint uMVP, uAref; float aref_sent; } prog_t;
#define NKEYS (5 * 5 * 4)
static prog_t	progs[NKEYS];
static prog_t	*cur;

static const char *VS =
	"attribute vec4 aPos; attribute vec2 aT0; attribute vec2 aT1; attribute vec4 aCol;\n"
	"uniform mat4 uMVP; varying vec2 vT0; varying vec2 vT1; varying lowp vec4 vCol;\n"
	"void main(){ vT0=aT0; vT1=aT1; vCol=aCol; gl_Position=uMVP*vec4(aPos.xyz,1.0); }\n";

static const char *Combine (int env, const char *s)
{
	static char buf[2][160];
	static int which;
	char *b = buf[which ^= 1];

	switch (env)
	{
	case 1: Com_sprintf (b, 160, "c *= texture2D(%s);\n", s); break;
	case 2: Com_sprintf (b, 160, "c = texture2D(%s);\n", s); break;
	case 3: Com_sprintf (b, 160, "{ lowp vec4 t = texture2D(%s); c.rgb = mix(c.rgb, t.rgb, t.a); }\n", s); break;
	case 4: Com_sprintf (b, 160, "{ lowp vec4 t = texture2D(%s); c.rgb += t.rgb; c.a *= t.a; }\n", s); break;
	default: b[0] = 0; break;
	}
	return b;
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
		ri.Printf (PRINT_WARNING, "e7 shader: %s\n", log);
		glDeleteShader (s);
		return 0;
	}
	return s;
}

static prog_t *GetProg (int t0, int t1, int af)
{
	int key = (t0 * 5 + t1) * 4 + af;
	prog_t *p = &progs[key];
	static const char *afs[4] = { "", "if (c.a <= uAref) discard;\n", "if (c.a >= uAref) discard;\n", "if (c.a < uAref) discard;\n" };
	char fs[1024];
	GLuint vs, f;
	GLint ok = 0;

	if (p->prog)
		return p;
	Com_sprintf (fs, sizeof(fs),
		"precision mediump float; varying vec2 vT0; varying vec2 vT1; varying lowp vec4 vCol;\n"
		"uniform sampler2D s0; uniform sampler2D s1; uniform float uAref;\n"
		"void main(){ lowp vec4 c = vCol;\n%s%s%s gl_FragColor = c; }\n",
		Combine (t0, "s0, vT0"), Combine (t1, "s1, vT1"), afs[af]);
	vs = Compile (GL_VERTEX_SHADER, VS);
	f = Compile (GL_FRAGMENT_SHADER, fs);
	if (!vs || !f)
		return &progs[0];
	p->prog = glCreateProgram ();
	glAttachShader (p->prog, vs);
	glAttachShader (p->prog, f);
	glBindAttribLocation (p->prog, 0, "aPos");
	glBindAttribLocation (p->prog, 1, "aT0");
	glBindAttribLocation (p->prog, 2, "aT1");
	glBindAttribLocation (p->prog, 3, "aCol");
	glLinkProgram (p->prog);
	glDeleteShader (vs);
	glDeleteShader (f);
	glGetProgramiv (p->prog, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		ri.Printf (PRINT_WARNING, "e7 shader link failed (%d)\n", key);
		glDeleteProgram (p->prog);
		p->prog = 0;
		return &progs[0];
	}
	glUseProgram (p->prog);
	p->uMVP = glGetUniformLocation (p->prog, "uMVP");
	p->uAref = glGetUniformLocation (p->prog, "uAref");
	p->aref_sent = -1;
	glUniform1i (glGetUniformLocation (p->prog, "s0"), 0);
	glUniform1i (glGetUniformLocation (p->prog, "s1"), 1);
	gl_prog_key = key;
	return p;
}

/* ---------------------------------------------------------------- matrices */

static void Ident (float *m)
{
	int i;
	for (i = 0; i < 16; i++) m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
}

static void Mul (float *out, const float *a, const float *b)	/* out = a * b, column-major */
{
	float t[16];
	int r, c;
	for (c = 0; c < 4; c++)
		for (r = 0; r < 4; r++)
			t[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
	memcpy (out, t, sizeof(t));
}

/* bind the shader for the current texture/alpha state and upload the MVP */
static void Prepare (void)
{
	int t0 = texon[0] ? texenv[0] : 0;
	int t1 = texon[1] ? texenv[1] : 0;
	int af = alphaon ? alphafunc : 0;
	int key = (t0 * 5 + t1) * 4 + af;
	prog_t *p = GetProg (t0, t1, af);

	if (key != gl_prog_key || p != cur)
	{
		glUseProgram (p->prog);
		gl_prog_key = key;
		cur = p;
		mvp_dirty = 1;
		e7gl_progswitch++;
	}
	if (mvp_dirty)
	{
		float mvp[16];
		Mul (mvp, pr, mv);
		glUniformMatrix4fv (p->uMVP, 1, GL_FALSE, mvp);
		mvp_dirty = 0;
	}
	if (af && (p->aref_sent != alpharef))
	{
		glUniform1f (p->uAref, alpharef);
		p->aref_sent = alpharef;
	}
}

static void AttrMask (int mask)
{
	int i;
	if (mask == gl_attr_on)
		return;
	for (i = 0; i < 4; i++)
	{
		int b = 1 << i;
		if ((mask & b) && !(gl_attr_on & b)) glEnableVertexAttribArray (i);
		else if (!(mask & b) && (gl_attr_on & b)) glDisableVertexAttribArray (i);
	}
	gl_attr_on = mask;
}

/* ---------------------------------------------------------------- redundant-call skipping */
/* The engine points every draw at the same arrays (tess) and often re-sets
   unchanged state; each GL call still costs this driver a few microseconds,
   ~10 ms a frame over 400 draws. Values as last sent, invalid after
   E7GL_Restore (the Qt frontend draws between frames). */
typedef struct { int size; GLenum type; int norm, stride; const void *p; } attrptr_t;
static attrptr_t c_ptr[4];
static float	c_const[4][4];
static int		c_blend_s = -1, c_blend_d = -1, c_depthfunc = -1, c_depthmask = -1, c_cullface = -1;
static float	c_aref = -1;
enum { CAP_BLEND, CAP_DEPTH, CAP_CULL, CAP_SCISSOR, CAP_POLYOFS, CAP_STENCIL, CAP_DITHER, CAP_COUNT };
static int		c_cap[CAP_COUNT];

static void CacheReset (void)
{
	int i;
	memset (c_ptr, 0, sizeof(c_ptr));
	for (i = 0; i < 4; i++) c_const[i][0] = -12345.0f;
	c_blend_s = c_blend_d = c_depthfunc = c_depthmask = c_cullface = -1;
	c_aref = -1;
	for (i = 0; i < CAP_COUNT; i++) c_cap[i] = -1;
}

static void AttrPtr (int i, int size, GLenum type, int norm, int stride, const void *p)
{
	attrptr_t *c = &c_ptr[i];
	if (c->p == p && c->size == size && c->type == type && c->stride == stride && c->norm == norm)
		return;
	c->p = p; c->size = size; c->type = type; c->stride = stride; c->norm = norm;
	glVertexAttribPointer (i, size, type, norm ? GL_TRUE : GL_FALSE, stride, p);
}

static void AttrConst (int i, float a, float b, float c, float d)
{
	float *k = c_const[i];
	if (k[0] == a && k[1] == b && k[2] == c && k[3] == d)
		return;
	k[0] = a; k[1] = b; k[2] = c; k[3] = d;
	glVertexAttrib4f (i, a, b, c, d);
}

static int CapIndex (GLenum c)
{
	switch (c)
	{
	case GL_BLEND: return CAP_BLEND;
	case GL_DEPTH_TEST: return CAP_DEPTH;
	case GL_CULL_FACE: return CAP_CULL;
	case GL_SCISSOR_TEST: return CAP_SCISSOR;
	case GL_POLYGON_OFFSET_FILL: return CAP_POLYOFS;
	case GL_STENCIL_TEST: return CAP_STENCIL;
	case GL_DITHER: return CAP_DITHER;
	}
	return -1;
}

/* ---------------------------------------------------------------- immediate batch */

static void Flush (void)
{
	if (!nbatch)
		return;
	Prepare ();
	AttrMask (15);
	AttrPtr (0, 3, GL_FLOAT, 0, sizeof(vert_t), &batch[0].x);
	AttrPtr (1, 2, GL_FLOAT, 0, sizeof(vert_t), &batch[0].u0);
	AttrPtr (2, 2, GL_FLOAT, 0, sizeof(vert_t), &batch[0].u1);
	AttrPtr (3, 4, GL_UNSIGNED_BYTE, 1, sizeof(vert_t), batch[0].c);
	glDrawArrays (GL_TRIANGLES, 0, nbatch);
	e7gl_draws++;
	e7gl_tris += nbatch / 3;
	nbatch = 0;
}

static void Tri (const vert_t *a, const vert_t *b, const vert_t *c)
{
	if (nbatch + 3 > MAXV)
		Flush ();
	batch[nbatch++] = *a;
	batch[nbatch++] = *b;
	batch[nbatch++] = *c;
}

static void APIENTRY E7_Begin (GLenum mode) { pmode = mode; npoly = 0; }

static void PushVert (float x, float y, float z)
{
	vert_t *v;
	if (npoly >= MAXPOLY)
		return;
	v = &poly[npoly++];
	v->x = x; v->y = y; v->z = z;
	v->u0 = curtc[0][0]; v->v0 = curtc[0][1];
	v->u1 = curtc[1][0]; v->v1 = curtc[1][1];
	*(int *) v->c = *(int *) curcol;
}

static void APIENTRY E7_End (void)
{
	int i;

	switch (pmode)
	{
	case GL_POLYGON:
	case GL_TRIANGLE_FAN:
		for (i = 1; i + 1 < npoly; i++)
			Tri (&poly[0], &poly[i], &poly[i + 1]);
		break;
	case GL_TRIANGLE_STRIP:
	case GL_QUAD_STRIP:
		for (i = 0; i + 2 < npoly; i++)
			if (i & 1) Tri (&poly[i + 1], &poly[i], &poly[i + 2]);
			else       Tri (&poly[i], &poly[i + 1], &poly[i + 2]);
		break;
	case GL_TRIANGLES:
		for (i = 0; i + 2 < npoly; i += 3)
			Tri (&poly[i], &poly[i + 1], &poly[i + 2]);
		break;
	case GL_QUADS:
		for (i = 0; i + 3 < npoly; i += 4)
		{
			Tri (&poly[i], &poly[i + 1], &poly[i + 2]);
			Tri (&poly[i], &poly[i + 2], &poly[i + 3]);
		}
		break;
	default:				/* lines/points (debug views) are not drawn */
		break;
	}
	npoly = 0;
}

static void APIENTRY E7_Vertex3f (GLfloat x, GLfloat y, GLfloat z) { PushVert (x, y, z); }
static void APIENTRY E7_Vertex3fv (const GLfloat *v) { PushVert (v[0], v[1], v[2]); }
static void APIENTRY E7_Vertex2f (GLfloat x, GLfloat y) { PushVert (x, y, 0); }
static void APIENTRY E7_TexCoord2f (GLfloat s, GLfloat t) { curtc[clientunit][0] = s; curtc[clientunit][1] = t; }
static void APIENTRY E7_TexCoord2fv (const GLfloat *v) { curtc[clientunit][0] = v[0]; curtc[clientunit][1] = v[1]; }
static void APIENTRY E7_MTexCoord2f (GLenum target, GLfloat s, GLfloat t)
{
	int u = (target == GL_TEXTURE1_ARB) ? 1 : 0;
	curtc[u][0] = s; curtc[u][1] = t;
}
static unsigned char Clamp8 (float f)
{
	int i = (int) (f * 255.0f + 0.5f);
	return (unsigned char) (i < 0 ? 0 : i > 255 ? 255 : i);
}
static void APIENTRY E7_Color4f (GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
	curcol[0] = Clamp8 (r); curcol[1] = Clamp8 (g); curcol[2] = Clamp8 (b); curcol[3] = Clamp8 (a);
}
static void APIENTRY E7_Color3f (GLfloat r, GLfloat g, GLfloat b) { E7_Color4f (r, g, b, 1); }
static void APIENTRY E7_Color4ubv (const GLubyte *v) { *(int *) curcol = *(const int *) v; }

/* ---------------------------------------------------------------- vertex arrays */

static void APIENTRY E7_EnableClientState (GLenum a)
{
	if (a == GL_VERTEX_ARRAY) arr_v_on = 1;
	else if (a == GL_COLOR_ARRAY) arr_c_on = 1;
	else if (a == GL_TEXTURE_COORD_ARRAY) arr_t_on[clientunit] = 1;
}
static void APIENTRY E7_DisableClientState (GLenum a)
{
	if (a == GL_VERTEX_ARRAY) arr_v_on = 0;
	else if (a == GL_COLOR_ARRAY) arr_c_on = 0;
	else if (a == GL_TEXTURE_COORD_ARRAY) arr_t_on[clientunit] = 0;
}
static void APIENTRY E7_VertexPointer (GLint size, GLenum type, GLsizei stride, const GLvoid *p)
{
	arr_vsize = size; arr_vstride = stride ? stride : size * 4; arr_v = p;
}
static void APIENTRY E7_ColorPointer (GLint size, GLenum type, GLsizei stride, const GLvoid *p)
{
	arr_ctype = type;
	arr_cstride = stride ? stride : size * (type == GL_UNSIGNED_BYTE ? 1 : 4);
	arr_c = p;
}
static void APIENTRY E7_TexCoordPointer (GLint size, GLenum type, GLsizei stride, const GLvoid *p)
{
	arr_tstride[clientunit] = stride ? stride : size * 4;
	arr_t[clientunit] = p;
}
static void APIENTRY E7_ClientActiveTexture (GLenum t) { clientunit = (t == GL_TEXTURE1_ARB) ? 1 : 0; }
/* Tried and measured on the E7, both slower than the engine's own arrays:
   vertex buffer objects (ten times slower in this driver) and repacking the
   vertices into one 32-byte interleaved array (a third slower). The driver's
   cost is per vertex drawn, so the gains are in drawing fewer of them. */
static void APIENTRY E7_LockArrays (GLint first, GLint count) { }
static void APIENTRY E7_UnlockArrays (void) { }

/* r_primitives 1 path (not the default): one vertex out of the arrays */
static void APIENTRY E7_ArrayElement (GLint i)
{
	int u;
	if (arr_c_on && arr_c)
	{
		if (arr_ctype == GL_UNSIGNED_BYTE)
			*(int *) curcol = *(const int *) ((const char *) arr_c + i * arr_cstride);
		else
		{
			const float *c = (const float *) ((const char *) arr_c + i * arr_cstride);
			E7_Color4f (c[0], c[1], c[2], c[3]);
		}
	}
	for (u = 0; u < 2; u++)
		if (arr_t_on[u] && arr_t[u])
		{
			const float *t = (const float *) ((const char *) arr_t[u] + i * arr_tstride[u]);
			curtc[u][0] = t[0]; curtc[u][1] = t[1];
		}
	if (arr_v_on && arr_v)
	{
		const float *v = (const float *) ((const char *) arr_v + i * arr_vstride);
		PushVert (v[0], v[1], arr_vsize > 2 ? v[2] : 0);
	}
}

/* the world/model path: tess arrays straight to the GPU */
static void APIENTRY E7_DrawElements (GLenum mode, GLsizei count, GLenum type, const GLvoid *indices)
{
	const GLvoid *ix = indices;
	int mask = 1;

	if (!arr_v_on || count <= 0)
		return;
	if (type == GL_UNSIGNED_INT)
	{
		const unsigned int *s = (const unsigned int *) indices;
		int i;
		if (count > MAXIDX)
			count = MAXIDX;
		for (i = 0; i < count; i++)
			idx16[i] = (unsigned short) s[i];
		ix = idx16;
		type = GL_UNSIGNED_SHORT;
	}
	Flush ();
	Prepare ();
	if (arr_c_on) mask |= 8;
	if (arr_t_on[0]) mask |= 2;
	if (arr_t_on[1]) mask |= 4;
	AttrMask (mask);
	AttrPtr (0, arr_vsize, GL_FLOAT, 0, arr_vstride, arr_v);
	if (mask & 2) AttrPtr (1, 2, GL_FLOAT, 0, arr_tstride[0], arr_t[0]);
	else AttrConst (1, curtc[0][0], curtc[0][1], 0, 1);
	if (mask & 4) AttrPtr (2, 2, GL_FLOAT, 0, arr_tstride[1], arr_t[1]);
	else AttrConst (2, curtc[1][0], curtc[1][1], 0, 1);
	if (mask & 8)
	{
		if (arr_ctype == GL_UNSIGNED_BYTE) AttrPtr (3, 4, GL_UNSIGNED_BYTE, 1, arr_cstride, arr_c);
		else AttrPtr (3, 4, GL_FLOAT, 0, arr_cstride, arr_c);
	}
	else
		AttrConst (3, curcol[0] / 255.0f, curcol[1] / 255.0f, curcol[2] / 255.0f, curcol[3] / 255.0f);
	glDrawElements (mode, count, type, ix);
	e7gl_draws++;
	e7gl_tris += count / 3;
}

/* ---------------------------------------------------------------- matrices API */

static void APIENTRY E7_MatrixMode (GLenum m)
{
	mmode = m;
	curm = (m == GL_PROJECTION) ? pr : mv;
}
static void Changed (void) { Flush (); mvp_dirty = 1; }
static void APIENTRY E7_LoadIdentity (void) { Changed (); Ident (curm); }
static void APIENTRY E7_LoadMatrixf (const GLfloat *m) { Changed (); memcpy (curm, m, 64); }
static void APIENTRY E7_PushMatrix (void)
{
	if (mmode == GL_PROJECTION) { if (prsp < 4) memcpy (prstack[prsp++], pr, 64); }
	else { if (mvsp < 16) memcpy (mvstack[mvsp++], mv, 64); }
}
static void APIENTRY E7_PopMatrix (void)
{
	Changed ();
	if (mmode == GL_PROJECTION) { if (prsp > 0) memcpy (pr, prstack[--prsp], 64); }
	else { if (mvsp > 0) memcpy (mv, mvstack[--mvsp], 64); }
}
static void APIENTRY E7_Translatef (GLfloat x, GLfloat y, GLfloat z)
{
	float t[16];
	Changed (); Ident (t); t[12] = x; t[13] = y; t[14] = z; Mul (curm, curm, t);
}
static void APIENTRY E7_Ortho (GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
	float m[16];
	Changed (); Ident (m);
	m[0] = (float) (2 / (r - l)); m[5] = (float) (2 / (t - b)); m[10] = (float) (-2 / (f - n));
	m[12] = (float) (-(r + l) / (r - l)); m[13] = (float) (-(t + b) / (t - b)); m[14] = (float) (-(f + n) / (f - n));
	Mul (curm, curm, m);
}

/* ---------------------------------------------------------------- state */

static void APIENTRY E7_Enable (GLenum c)
{
	switch (c)
	{
	case GL_TEXTURE_2D: if (!texon[activeunit]) { Flush (); texon[activeunit] = 1; } break;
	case GL_ALPHA_TEST: if (!alphaon) { Flush (); alphaon = 1; } break;
	case GL_BLEND: case GL_DEPTH_TEST: case GL_CULL_FACE: case GL_SCISSOR_TEST:
	case GL_POLYGON_OFFSET_FILL: case GL_STENCIL_TEST: case GL_DITHER:
		if (c_cap[CapIndex (c)] != 1) { Flush (); glEnable (c); c_cap[CapIndex (c)] = 1; }
		break;
	default: break;		/* clip plane, fog, lighting... */
	}
}
static void APIENTRY E7_Disable (GLenum c)
{
	switch (c)
	{
	case GL_TEXTURE_2D: if (texon[activeunit]) { Flush (); texon[activeunit] = 0; } break;
	case GL_ALPHA_TEST: if (alphaon) { Flush (); alphaon = 0; } break;
	case GL_BLEND: case GL_DEPTH_TEST: case GL_CULL_FACE: case GL_SCISSOR_TEST:
	case GL_POLYGON_OFFSET_FILL: case GL_STENCIL_TEST: case GL_DITHER:
		if (c_cap[CapIndex (c)] != 0) { Flush (); glDisable (c); c_cap[CapIndex (c)] = 0; }
		break;
	default: break;
	}
}
static void APIENTRY E7_AlphaFunc (GLenum f, GLclampf ref)
{
	Flush ();
	alphaglfunc = f;
	alpharef = ref;
	alphafunc = (f == GL_GREATER) ? 1 : (f == GL_LESS) ? 2 : (f == GL_GEQUAL) ? 3 : 0;
}
static void APIENTRY E7_BlendFunc (GLenum s, GLenum d)
{
	if (c_blend_s == (int) s && c_blend_d == (int) d) return;
	Flush (); glBlendFunc (s, d); c_blend_s = s; c_blend_d = d;
}
static void APIENTRY E7_DepthFunc (GLenum f)
{
	if (c_depthfunc == (int) f) return;
	Flush (); glDepthFunc (f); c_depthfunc = f;
}
static void APIENTRY E7_DepthMask (GLboolean m)
{
	if (c_depthmask == (int) m) return;
	Flush (); glDepthMask (m); c_depthmask = m;
}
static void APIENTRY E7_DepthRange (GLclampd n, GLclampd f) { Flush (); glDepthRangef ((GLclampf) n, (GLclampf) f); }
static void APIENTRY E7_ClearDepth (GLclampd d) { glClearDepthf ((GLclampf) d); }
static void APIENTRY E7_ClearColor (GLclampf r, GLclampf g, GLclampf b, GLclampf a) { glClearColor (r, g, b, a); }
static void APIENTRY E7_ClearStencil (GLint s) { glClearStencil (s); }
static void APIENTRY E7_Clear (GLbitfield m) { Flush (); glClear (m); }
static void APIENTRY E7_CullFace (GLenum m)
{
	if (c_cullface == (int) m) return;
	Flush (); glCullFace (m); c_cullface = m;
}
static void APIENTRY E7_ColorMask (GLboolean r, GLboolean g, GLboolean b, GLboolean a) { Flush (); glColorMask (r, g, b, a); }
static void APIENTRY E7_StencilFunc (GLenum f, GLint r, GLuint m) { Flush (); glStencilFunc (f, r, m); }
static void APIENTRY E7_StencilOp (GLenum a, GLenum b, GLenum c) { Flush (); glStencilOp (a, b, c); }
static void APIENTRY E7_StencilMask (GLuint m) { Flush (); glStencilMask (m); }
static void APIENTRY E7_PolygonOffset (GLfloat f, GLfloat u) { Flush (); glPolygonOffset (f, u); }
static void APIENTRY E7_Viewport (GLint x, GLint y, GLsizei w, GLsizei h) { Flush (); glViewport (x, y, w, h); }
static void APIENTRY E7_Scissor (GLint x, GLint y, GLsizei w, GLsizei h) { Flush (); glScissor (x, y, w, h); }
static void APIENTRY E7_ReadPixels (GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, GLvoid *p)
{
	Flush ();
	glPixelStorei (GL_PACK_ALIGNMENT, 1);
	if (f == GL_RGB && t == GL_UNSIGNED_BYTE)
	{
		/* GLES2 only promises RGBA: read that and pack it down in place */
		unsigned char *d = (unsigned char *) p, *tmp = (unsigned char *) ri.Hunk_AllocateTempMemory (w * h * 4);
		int i;
		glReadPixels (x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
		for (i = 0; i < w * h; i++)
		{
			d[i * 3] = tmp[i * 4]; d[i * 3 + 1] = tmp[i * 4 + 1]; d[i * 3 + 2] = tmp[i * 4 + 2];
		}
		ri.Hunk_FreeTempMemory (tmp);
		return;
	}
	glReadPixels (x, y, w, h, f, t, p);
}
static void APIENTRY E7_Finish (void) { Flush (); glFinish (); }
static GLenum APIENTRY E7_GetError (void) { return glGetError (); }
static void APIENTRY E7_GetIntegerv (GLenum p, GLint *v)
{
	if (p == GL_MAX_ACTIVE_TEXTURES_ARB) *v = 2;
	else glGetIntegerv (p, v);
}
static const GLubyte * APIENTRY E7_GetString (GLenum n)
{
	switch (n)
	{
	case GL_VENDOR:		return (const GLubyte *) "Imagination (E7 GLES2 shim)";
	case GL_RENDERER:	return (const GLubyte *) "PowerVR SGX530";
	case GL_VERSION:	return (const GLubyte *) "1.1 (GLES 2.0)";
	case GL_EXTENSIONS:	return (const GLubyte *) "GL_ARB_multitexture GL_EXT_compiled_vertex_array GL_EXT_texture_env_add";
	}
	return (const GLubyte *) "";
}
static void APIENTRY E7_Noop1 (GLenum a) { }
static void APIENTRY E7_PolygonMode (GLenum a, GLenum b) { }
static void APIENTRY E7_LineWidth (GLfloat w) { }
static void APIENTRY E7_CallList (GLuint l) { }
static void APIENTRY E7_ClipPlane (GLenum p, const GLdouble *eq) { }
static void APIENTRY E7_TexParameterfv (GLenum t, GLenum p, const GLfloat *v) { }

/* ---------------------------------------------------------------- textures */

/* the renderer names textures itself (desktop GL allows binding numbers it
   never generated, GLES2 does not): map each to a real GL name on first use */
#define MAXTEXNUM 4096
static GLuint	texmap[MAXTEXNUM];
static unsigned char texfmt[MAXTEXNUM];	/* 0 RGBA, 1 RGB, 2 565, 3 4444, 4 L, 5 LA */
static unsigned char *conv;
static int		convsize;

static GLuint MapTex (GLuint name)
{
	if (!name || name >= MAXTEXNUM)
		return 0;
	if (!texmap[name])
		glGenTextures (1, &texmap[name]);
	return texmap[name];
}

static void APIENTRY E7_ActiveTexture (GLenum t)
{
	int u = (t == GL_TEXTURE1_ARB) ? 1 : 0;
	if (u == activeunit)
		return;
	activeunit = u;
	glActiveTexture (GL_TEXTURE0 + u);
}
static void APIENTRY E7_BindTexture (GLenum target, GLuint tex)
{
	if (bound[activeunit] == tex)
		return;
	Flush ();
	bound[activeunit] = tex;
	glBindTexture (GL_TEXTURE_2D, MapTex (tex));
}
static void APIENTRY E7_DeleteTextures (GLsizei n, const GLuint *t)
{
	int i;
	Flush ();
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
static void APIENTRY E7_TexParameterf (GLenum target, GLenum pname, GLfloat param)
{
	if ((pname == GL_TEXTURE_WRAP_S || pname == GL_TEXTURE_WRAP_T) && (GLenum) param == GL_CLAMP)
		param = (GLfloat) GL_CLAMP_TO_EDGE;
	if (pname == 0x84FE)		/* anisotropy: none on SGX530 */
		return;
	glTexParameterf (target, pname, param);
}
static void APIENTRY E7_TexEnvf (GLenum target, GLenum pname, GLfloat param)
{
	int e;
	if (pname != GL_TEXTURE_ENV_MODE)
		return;
	switch ((GLenum) param)
	{
	case GL_REPLACE: e = 2; break;
	case GL_DECAL: e = 3; break;
	case GL_ADD: e = 4; break;
	default: e = 1; break;
	}
	if (texenv[activeunit] != e)
	{
		Flush ();
		texenv[activeunit] = e;
	}
}

static int FormatFor (GLint internal)
{
	switch (internal)
	{
	case GL_RGB5: case GL_RGB4: case GL_R3_G3_B2: case GL_RGB4_S3TC: case GL_RGB_S3TC:
		return 2;
	case GL_RGBA4: case GL_RGBA2:
		return 3;
	case 3: case GL_RGB: case GL_RGB8:
		return 1;
	case GL_LUMINANCE: case GL_LUMINANCE8: case GL_INTENSITY: case GL_INTENSITY8:
		return 4;
	case GL_LUMINANCE_ALPHA: case GL_LUMINANCE8_ALPHA8:
		return 5;
	default:
		return 0;
	}
}

/* RGBA8 in -> the stored format; returns the GL format/type to upload with */
static const void *Convert (int fmt, const unsigned char *src, int n, GLenum *gfmt, GLenum *gtype)
{
	int i, need = n * 4;

	*gtype = GL_UNSIGNED_BYTE;
	if (fmt == 0 || !src)
	{
		*gfmt = GL_RGBA;
		return src;
	}
	if (need > convsize)
	{
		free (conv);
		convsize = need;
		conv = (unsigned char *) malloc (convsize);
	}
	switch (fmt)
	{
	case 1:
		*gfmt = GL_RGB;
		for (i = 0; i < n; i++)
		{
			conv[i * 3] = src[i * 4]; conv[i * 3 + 1] = src[i * 4 + 1]; conv[i * 3 + 2] = src[i * 4 + 2];
		}
		break;
	case 2:
	{
		unsigned short *d = (unsigned short *) conv;
		*gfmt = GL_RGB; *gtype = GL_UNSIGNED_SHORT_5_6_5;
		for (i = 0; i < n; i++, src += 4)
			d[i] = (unsigned short) (((src[0] & 0xF8) << 8) | ((src[1] & 0xFC) << 3) | (src[2] >> 3));
		break;
	}
	case 3:
	{
		unsigned short *d = (unsigned short *) conv;
		*gfmt = GL_RGBA; *gtype = GL_UNSIGNED_SHORT_4_4_4_4;
		for (i = 0; i < n; i++, src += 4)
			d[i] = (unsigned short) (((src[0] & 0xF0) << 8) | ((src[1] & 0xF0) << 4) | (src[2] & 0xF0) | (src[3] >> 4));
		break;
	}
	case 4:
		*gfmt = GL_LUMINANCE;
		for (i = 0; i < n; i++)
			conv[i] = src[i * 4];
		break;
	default:
		*gfmt = GL_LUMINANCE_ALPHA;
		for (i = 0; i < n; i++)
		{
			conv[i * 2] = src[i * 4]; conv[i * 2 + 1] = src[i * 4 + 3];
		}
		break;
	}
	return conv;
}

static void APIENTRY E7_TexImage2D (GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format, GLenum type, const GLvoid *data)
{
	GLenum gf, gt;
	const void *d;
	int fmt = (format == GL_RGBA && type == GL_UNSIGNED_BYTE) ? FormatFor (internal) : 0;

	Flush ();
	if (bound[activeunit] < MAXTEXNUM)
		texfmt[bound[activeunit]] = (unsigned char) fmt;
	d = Convert (fmt, (const unsigned char *) data, w * h, &gf, &gt);
	if (!fmt) { gf = format; gt = type; d = data; }
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D (GL_TEXTURE_2D, level, gf, w, h, 0, gf, gt, d);
	e7gl_texuploads++;
}
static void APIENTRY E7_TexSubImage2D (GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const GLvoid *data)
{
	GLenum gf, gt;
	const void *d;
	int fmt = (format == GL_RGBA && type == GL_UNSIGNED_BYTE && bound[activeunit] < MAXTEXNUM) ? texfmt[bound[activeunit]] : 0;

	Flush ();
	d = Convert (fmt, (const unsigned char *) data, w * h, &gf, &gt);
	if (!fmt) { gf = format; gt = type; d = data; }
	glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
	glTexSubImage2D (GL_TEXTURE_2D, level, x, y, w, h, gf, gt, d);
	e7gl_texuploads++;
}

/* ---------------------------------------------------------------- setup */

/* bind our GL state again: the frontend draws its overlay/menu between frames */
void E7GL_Restore (void)
{
	int u;

	gl_prog_key = -1;
	cur = NULL;
	mvp_dirty = 1;
	gl_attr_on = -1;
	AttrMask (0);
	CacheReset ();
	for (u = 1; u >= 0; u--)
	{
		glActiveTexture (GL_TEXTURE0 + u);
		glBindTexture (GL_TEXTURE_2D, MapTex (bound[u]));
	}
	glActiveTexture (GL_TEXTURE0 + activeunit);
	glBindBuffer (GL_ARRAY_BUFFER, 0);
	glBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
}

void E7GL_Flush (void) { Flush (); }

int E7GL_Init (void)
{
	if (!GetProg (1, 0, 0)->prog)
		return 0;
	Ident (mv); Ident (pr);
	curm = mv;
	mmode = GL_MODELVIEW;
	nbatch = npoly = 0;
	texon[0] = texon[1] = 0;
	texenv[0] = texenv[1] = 1;
	alphaon = 0;
	bound[0] = bound[1] = 0;
	activeunit = clientunit = 0;
	E7GL_Restore ();
	return 1;
}

void E7GL_Shutdown (void)
{
	int i;
	for (i = 0; i < NKEYS; i++)
		if (progs[i].prog)
		{
			glDeleteProgram (progs[i].prog);
			progs[i].prog = 0;
		}
	for (i = 0; i < MAXTEXNUM; i++)
		if (texmap[i])
		{
			glDeleteTextures (1, &texmap[i]);
			texmap[i] = 0;
		}
	cur = NULL;
}

qboolean QGL_Init (const char *dllname)
{
	qglActiveTextureARB = E7_ActiveTexture;
	qglAlphaFunc = E7_AlphaFunc;
	qglArrayElement = E7_ArrayElement;
	qglBegin = E7_Begin;
	qglBindTexture = E7_BindTexture;
	qglBlendFunc = E7_BlendFunc;
	qglCallList = E7_CallList;
	qglClear = E7_Clear;
	qglClearColor = E7_ClearColor;
	qglClearDepth = E7_ClearDepth;
	qglClearStencil = E7_ClearStencil;
	qglClientActiveTextureARB = E7_ClientActiveTexture;
	qglClipPlane = E7_ClipPlane;
	qglColor3f = E7_Color3f;
	qglColor4f = E7_Color4f;
	qglColor4ubv = E7_Color4ubv;
	qglColorMask = E7_ColorMask;
	qglColorPointer = E7_ColorPointer;
	qglCullFace = E7_CullFace;
	qglDeleteTextures = E7_DeleteTextures;
	qglDepthFunc = E7_DepthFunc;
	qglDepthMask = E7_DepthMask;
	qglDepthRange = E7_DepthRange;
	qglDisable = E7_Disable;
	qglDisableClientState = E7_DisableClientState;
	qglDrawBuffer = E7_Noop1;
	qglDrawElements = E7_DrawElements;
	qglEnable = E7_Enable;
	qglEnableClientState = E7_EnableClientState;
	qglEnd = E7_End;
	qglFinish = E7_Finish;
	qglGetError = E7_GetError;
	qglGetIntegerv = E7_GetIntegerv;
	qglLineWidth = E7_LineWidth;
	qglLoadIdentity = E7_LoadIdentity;
	qglLoadMatrixf = E7_LoadMatrixf;
	qglLockArraysEXT = E7_LockArrays;
	qglMatrixMode = E7_MatrixMode;
	qglMultiTexCoord2fARB = E7_MTexCoord2f;
	qglOrtho = E7_Ortho;
	qglPolygonMode = E7_PolygonMode;
	qglPolygonOffset = E7_PolygonOffset;
	qglPopMatrix = E7_PopMatrix;
	qglPushMatrix = E7_PushMatrix;
	qglReadPixels = E7_ReadPixels;
	qglScissor = E7_Scissor;
	qglShadeModel = E7_Noop1;
	qglStencilFunc = E7_StencilFunc;
	qglStencilMask = E7_StencilMask;
	qglStencilOp = E7_StencilOp;
	qglTexCoord2f = E7_TexCoord2f;
	qglTexCoord2fv = E7_TexCoord2fv;
	qglTexCoordPointer = E7_TexCoordPointer;
	qglTexEnvf = E7_TexEnvf;
	qglTexImage2D = E7_TexImage2D;
	qglTexParameterf = E7_TexParameterf;
	qglTexParameterfv = E7_TexParameterfv;
	qglTexSubImage2D = E7_TexSubImage2D;
	qglTranslatef = E7_Translatef;
	qglUnlockArraysEXT = E7_UnlockArrays;
	qglVertex2f = E7_Vertex2f;
	qglVertex3f = E7_Vertex3f;
	qglVertex3fv = E7_Vertex3fv;
	qglVertexPointer = E7_VertexPointer;
	qglViewport = E7_Viewport;
	qglGetString = E7_GetString;
	return qtrue;
}

void QGL_Shutdown (void)
{
}

void QGL_EnableLogging (qboolean enable)
{
}
