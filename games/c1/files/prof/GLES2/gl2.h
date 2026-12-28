/* Minimal counting stand-in for <GLES2/gl2.h>, for the headless E7 profile
 * build (-DE7PROF). The functions are implemented in prof_host.c. */
#ifndef PROF_GL2_H
#define PROF_GL2_H
#include <stddef.h>
typedef unsigned int GLuint; typedef int GLint; typedef int GLsizei;
typedef unsigned int GLenum; typedef unsigned char GLboolean; typedef float GLfloat;
typedef unsigned int GLbitfield; typedef char GLchar; typedef long GLsizeiptr;
#define GL_FALSE 0
#define GL_TRUE 1
#define GL_FLOAT 0x1406
#define GL_SHORT 0x1402
#define GL_UNSIGNED_SHORT 0x1403
#define GL_UNSIGNED_BYTE 0x1401
#define GL_TRIANGLES 0x0004
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_DEPTH_TEST 0x0B71
#define GL_CULL_FACE 0x0B44
#define GL_BLEND 0x0BE2
#define GL_SCISSOR_TEST 0x0C11
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_ONE 1
#define GL_ONE_MINUS_SRC_COLOR 0x0301
#define GL_FUNC_ADD 0x8006
#define GL_FUNC_REVERSE_SUBTRACT 0x800B
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_NEAREST 0x2600
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_RGBA 0x1908
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_MAX_TEXTURE_SIZE 0x0D33
#define GL_ARRAY_BUFFER 0x8892
#define GL_STREAM_DRAW 0x88E0
GLuint glCreateShader(GLenum t);
void glShaderSource(GLuint s, GLsizei n, const GLchar *const *src, const GLint *len);
void glCompileShader(GLuint s);
void glGetShaderiv(GLuint s, GLenum p, GLint *v);
void glGetShaderInfoLog(GLuint s, GLsizei m, GLsizei *l, GLchar *log);
GLuint glCreateProgram(void);
void glAttachShader(GLuint p, GLuint s);
void glBindAttribLocation(GLuint p, GLuint i, const GLchar *n);
void glLinkProgram(GLuint p);
void glGetProgramiv(GLuint p, GLenum pn, GLint *v);
void glGetProgramInfoLog(GLuint p, GLsizei m, GLsizei *l, GLchar *log);
void glDeleteShader(GLuint s);
GLint glGetUniformLocation(GLuint p, const GLchar *n);
void glUseProgram(GLuint p);
void glUniform1i(GLint l, GLint v);
void glUniform4f(GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d);
void glUniform2f(GLint l, GLfloat a, GLfloat b);
void glUniform1f(GLint l, GLfloat a);
void glEnableVertexAttribArray(GLuint i);
void glDisable(GLenum c);
void glEnable(GLenum c);
void glBlendFunc(GLenum s, GLenum d);
void glBlendEquation(GLenum m);
void glGenTextures(GLsizei n, GLuint *t);
void glActiveTexture(GLenum t);
void glBindTexture(GLenum tg, GLuint t);
void glTexParameteri(GLenum tg, GLenum p, GLint v);
void glTexImage2D(GLenum tg, GLint lvl, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum ty, const void *px);
void glTexSubImage2D(GLenum tg, GLint lvl, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum ty, const void *px);
void glDeleteTextures(GLsizei n, const GLuint *t);
void glViewport(GLint x, GLint y, GLsizei w, GLsizei h);
void glScissor(GLint x, GLint y, GLsizei w, GLsizei h);
void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
void glClear(GLbitfield m);
void glVertexAttribPointer(GLuint i, GLint sz, GLenum ty, GLboolean n, GLsizei st, const void *p);
void glDrawArrays(GLenum m, GLint f, GLsizei c);
void glGetIntegerv(GLenum p, GLint *v);
void glGenBuffers(GLsizei n, GLuint *b);
void glBindBuffer(GLenum t, GLuint b);
void glBufferData(GLenum t, GLsizeiptr size, const void *data, GLenum usage);
#endif
