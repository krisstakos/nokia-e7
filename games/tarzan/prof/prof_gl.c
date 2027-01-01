/* GL for the profiler: does nothing but count, and answers what the renderer asks. */
#include <stdio.h>
#include <GLES2/gl2.h>
#include "host_gl.h"
#include "gfx.h"
#include "tarzan.h"
unsigned long gl_calls;
static unsigned long draws, idx, vbytes, tbytes, tex; static FILE *csv; static unsigned id = 1;
void host_gl_init(int w, int h) { tz_gfx_opt.w = w; tz_gfx_opt.h = h; csv = fopen("frames.csv", "w"); fprintf(csv, "draws,tris,vbytes,tex,tbytes,calls,dl,verts\n"); }
void host_gl_shot(const char *p) { (void)p; }
void __attribute__((noinline)) e7prof_frame(void)
{
	static unsigned dl, ve;
	fprintf(csv, "%lu,%lu,%lu,%lu,%lu,%lu,%u,%u\n", draws, idx / 3, vbytes, tex, tbytes, gl_calls, tz_stats.dlcmds - dl, tz_stats.verts - ve);
	dl = tz_stats.dlcmds; ve = tz_stats.verts; draws = idx = vbytes = tbytes = tex = gl_calls = 0;
}
GLuint glCreateShader(GLenum t) { (void)t; return id++; }
GLuint glCreateProgram(void) { return id++; }
void glGetShaderiv(GLuint s, GLenum p, GLint *v) { (void)s; (void)p; *v = 1; }
void glGetProgramiv(GLuint s, GLenum p, GLint *v) { (void)s; (void)p; *v = 1; }
GLint glGetUniformLocation(GLuint p, const GLchar *n) { (void)p; return n[0] & 15; }
void glGenTextures(GLsizei n, GLuint *t) { static unsigned k = 1; while (n--) *t++ = k++; }
void glGenBuffers(GLsizei n, GLuint *t) { while (n--) *t++ = id++; }
void glDrawElements(GLenum m, GLsizei n, GLenum t, const void *p) { (void)m; (void)t; (void)p; gl_calls++; draws++; idx += n; }
void glBufferData(GLenum t, GLsizeiptr n, const void *p, GLenum u) { (void)t; (void)p; (void)u; gl_calls++; vbytes += n; }
void glTexImage2D(GLenum a, GLint b, GLint f, GLsizei w, GLsizei h, GLint c, GLenum d, GLenum ty, const void *p) { (void)a; (void)b; (void)f; (void)c; (void)d; (void)p; gl_calls++; tex++; tbytes += w * h * (ty == GL_UNSIGNED_BYTE && d == GL_RGBA ? 4 : 2); }
