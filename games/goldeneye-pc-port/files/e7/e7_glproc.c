/*
 * The GL loader for fast3d's glad on the Nokia E7 (D573). The PC build gets
 * function addresses from SDL_GL_GetProcAddress; the E7 links libGLESv2
 * directly (SDL there has no video), so this is a name -> address table of
 * every GLES 2.0 core entry point (generated from the SDK's GLES2/gl2.h).
 * Kept in its own file: it needs the real <GLES2/gl2.h> prototypes, which
 * glad.h (included by the renderer) would rename to its function pointers.
 */
#include <string.h>
#include <GLES2/gl2.h>
#include <EGL/egl.h>
#include "e7_glproc.h"


/* GL timing, off unless a file "perfgl.on" is in the data folder: the
 * per-frame GL calls then go through timed wrappers and e7GlPerfReport() says
 * which ones the frame time goes to (perf.log, port/src/libultra.c). Two clock
 * reads around each of ~1000 calls a frame are not free, so the pointers are
 * the driver's own otherwise. Render thread only. */
#include <stdio.h>
#include <stdint.h>
unsigned long long e7_now_us(void) __attribute__((weak));   /* e7/qt/main.cpp */
uint64_t sysGetMicroseconds(void);
static unsigned long long nowUs(void) { return e7_now_us ? e7_now_us() : sysGetMicroseconds(); }
enum {
W_glBufferData, W_glDrawArrays, W_glBindTexture, W_glUseProgram, W_glTexImage2D, W_glTexSubImage2D, W_glTexParameteri, W_glUniform1i, W_glUniform1f, W_glUniform2f, W_glUniform4f, W_glUniform4fv, W_glUniformMatrix4fv, W_glVertexAttribPointer, W_glEnableVertexAttribArray, W_glDisableVertexAttribArray, W_glEnable, W_glDisable, W_glBlendFunc, W_glDepthFunc, W_glDepthMask, W_glPolygonOffset, W_glActiveTexture, W_glClear, W_glViewport, W_glScissor, W_glBindBuffer, W_glFlush, W_glFinish, W_glDrawElements, W_COUNT };
static const char *const wname[W_COUNT] = { "BufferData", "DrawArrays", "BindTexture", "UseProgram", "TexImage2D", "TexSubImage2D", "TexParameteri", "Uniform1i", "Uniform1f", "Uniform2f", "Uniform4f", "Uniform4fv", "UniformMatrix4fv", "VertexAttribPointer", "EnableVertexAttribArray", "DisableVertexAttribArray", "Enable", "Disable", "BlendFunc", "DepthFunc", "DepthMask", "PolygonOffset", "ActiveTexture", "Clear", "Viewport", "Scissor", "BindBuffer", "Flush", "Finish", "DrawElements" };
static unsigned long long wus[W_COUNT];
static unsigned wcnt[W_COUNT];
static void GL_APIENTRY T_glBufferData(GLenum a, GLsizeiptr b, const GLvoid *c, GLenum d) { const unsigned long long t = nowUs(); glBufferData(a,b,c,d); wus[W_glBufferData] += nowUs() - t; wcnt[W_glBufferData]++; }
static void GL_APIENTRY T_glDrawElements(GLenum a, GLsizei b, GLenum c, const GLvoid *d) { const unsigned long long t = nowUs(); glDrawElements(a,b,c,d); wus[W_glDrawElements] += nowUs() - t; wcnt[W_glDrawElements]++; }
static void GL_APIENTRY T_glDrawArrays(GLenum a, GLint b, GLsizei c) { const unsigned long long t = nowUs(); glDrawArrays(a,b,c); wus[W_glDrawArrays] += nowUs() - t; wcnt[W_glDrawArrays]++; }
static void GL_APIENTRY T_glBindTexture(GLenum a, GLuint b) { const unsigned long long t = nowUs(); glBindTexture(a,b); wus[W_glBindTexture] += nowUs() - t; wcnt[W_glBindTexture]++; }
static void GL_APIENTRY T_glUseProgram(GLuint a) { const unsigned long long t = nowUs(); glUseProgram(a); wus[W_glUseProgram] += nowUs() - t; wcnt[W_glUseProgram]++; }
static void GL_APIENTRY T_glTexImage2D(GLenum a, GLint b, GLint c, GLsizei d, GLsizei e, GLint f, GLenum g, GLenum h, const GLvoid *i) { const unsigned long long t = nowUs(); glTexImage2D(a,b,c,d,e,f,g,h,i); wus[W_glTexImage2D] += nowUs() - t; wcnt[W_glTexImage2D]++; }
static void GL_APIENTRY T_glTexSubImage2D(GLenum a, GLint b, GLint c, GLint d, GLsizei e, GLsizei f, GLenum g, GLenum h, const GLvoid *i) { const unsigned long long t = nowUs(); glTexSubImage2D(a,b,c,d,e,f,g,h,i); wus[W_glTexSubImage2D] += nowUs() - t; wcnt[W_glTexSubImage2D]++; }
static void GL_APIENTRY T_glTexParameteri(GLenum a, GLenum b, GLint c) { const unsigned long long t = nowUs(); glTexParameteri(a,b,c); wus[W_glTexParameteri] += nowUs() - t; wcnt[W_glTexParameteri]++; }
static void GL_APIENTRY T_glUniform1i(GLint a, GLint b) { const unsigned long long t = nowUs(); glUniform1i(a,b); wus[W_glUniform1i] += nowUs() - t; wcnt[W_glUniform1i]++; }
static void GL_APIENTRY T_glUniform1f(GLint a, GLfloat b) { const unsigned long long t = nowUs(); glUniform1f(a,b); wus[W_glUniform1f] += nowUs() - t; wcnt[W_glUniform1f]++; }
static void GL_APIENTRY T_glUniform2f(GLint a, GLfloat b, GLfloat c) { const unsigned long long t = nowUs(); glUniform2f(a,b,c); wus[W_glUniform2f] += nowUs() - t; wcnt[W_glUniform2f]++; }
static void GL_APIENTRY T_glUniform4f(GLint a, GLfloat b, GLfloat c, GLfloat d, GLfloat e) { const unsigned long long t = nowUs(); glUniform4f(a,b,c,d,e); wus[W_glUniform4f] += nowUs() - t; wcnt[W_glUniform4f]++; }
static void GL_APIENTRY T_glUniform4fv(GLint a, GLsizei b, const GLfloat *c) { const unsigned long long t = nowUs(); glUniform4fv(a,b,c); wus[W_glUniform4fv] += nowUs() - t; wcnt[W_glUniform4fv]++; }
static void GL_APIENTRY T_glUniformMatrix4fv(GLint a, GLsizei b, GLboolean c, const GLfloat *d) { const unsigned long long t = nowUs(); glUniformMatrix4fv(a,b,c,d); wus[W_glUniformMatrix4fv] += nowUs() - t; wcnt[W_glUniformMatrix4fv]++; }
static void GL_APIENTRY T_glVertexAttribPointer(GLuint a, GLint b, GLenum c, GLboolean d, GLsizei e, const GLvoid *f) { const unsigned long long t = nowUs(); glVertexAttribPointer(a,b,c,d,e,f); wus[W_glVertexAttribPointer] += nowUs() - t; wcnt[W_glVertexAttribPointer]++; }
static void GL_APIENTRY T_glEnableVertexAttribArray(GLuint a) { const unsigned long long t = nowUs(); glEnableVertexAttribArray(a); wus[W_glEnableVertexAttribArray] += nowUs() - t; wcnt[W_glEnableVertexAttribArray]++; }
static void GL_APIENTRY T_glDisableVertexAttribArray(GLuint a) { const unsigned long long t = nowUs(); glDisableVertexAttribArray(a); wus[W_glDisableVertexAttribArray] += nowUs() - t; wcnt[W_glDisableVertexAttribArray]++; }
static void GL_APIENTRY T_glEnable(GLenum a) { const unsigned long long t = nowUs(); glEnable(a); wus[W_glEnable] += nowUs() - t; wcnt[W_glEnable]++; }
static void GL_APIENTRY T_glDisable(GLenum a) { const unsigned long long t = nowUs(); glDisable(a); wus[W_glDisable] += nowUs() - t; wcnt[W_glDisable]++; }
static void GL_APIENTRY T_glBlendFunc(GLenum a, GLenum b) { const unsigned long long t = nowUs(); glBlendFunc(a,b); wus[W_glBlendFunc] += nowUs() - t; wcnt[W_glBlendFunc]++; }
static void GL_APIENTRY T_glDepthFunc(GLenum a) { const unsigned long long t = nowUs(); glDepthFunc(a); wus[W_glDepthFunc] += nowUs() - t; wcnt[W_glDepthFunc]++; }
static void GL_APIENTRY T_glDepthMask(GLboolean a) { const unsigned long long t = nowUs(); glDepthMask(a); wus[W_glDepthMask] += nowUs() - t; wcnt[W_glDepthMask]++; }
static void GL_APIENTRY T_glPolygonOffset(GLfloat a, GLfloat b) { const unsigned long long t = nowUs(); glPolygonOffset(a,b); wus[W_glPolygonOffset] += nowUs() - t; wcnt[W_glPolygonOffset]++; }
static void GL_APIENTRY T_glActiveTexture(GLenum a) { const unsigned long long t = nowUs(); glActiveTexture(a); wus[W_glActiveTexture] += nowUs() - t; wcnt[W_glActiveTexture]++; }
static void GL_APIENTRY T_glClear(GLbitfield a) { const unsigned long long t = nowUs(); glClear(a); wus[W_glClear] += nowUs() - t; wcnt[W_glClear]++; }
static void GL_APIENTRY T_glViewport(GLint a, GLint b, GLsizei c, GLsizei d) { const unsigned long long t = nowUs(); glViewport(a,b,c,d); wus[W_glViewport] += nowUs() - t; wcnt[W_glViewport]++; }
static void GL_APIENTRY T_glScissor(GLint a, GLint b, GLsizei c, GLsizei d) { const unsigned long long t = nowUs(); glScissor(a,b,c,d); wus[W_glScissor] += nowUs() - t; wcnt[W_glScissor]++; }
static void GL_APIENTRY T_glBindBuffer(GLenum a, GLuint b) { const unsigned long long t = nowUs(); glBindBuffer(a,b); wus[W_glBindBuffer] += nowUs() - t; wcnt[W_glBindBuffer]++; }
static void GL_APIENTRY T_glFlush(void) { const unsigned long long t = nowUs(); glFlush(); wus[W_glFlush] += nowUs() - t; wcnt[W_glFlush]++; }
static void GL_APIENTRY T_glFinish(void) { const unsigned long long t = nowUs(); glFinish(); wus[W_glFinish] += nowUs() - t; wcnt[W_glFinish]++; }

/* the GL calls that took the most time, per frame, since the last report */
void e7GlPerfReport(int frames, char *out, int len)
{
    int used = 0, i, k;
    out[0] = 0;
    for (k = 0; k < 8; k++) {
        int best = -1;
        for (i = 0; i < W_COUNT; i++)
            if (wcnt[i] && (best < 0 || wus[i] > wus[best])) best = i;
        if (best < 0 || used >= len) break;
        used += snprintf(out + used, len - used, "%s%s %.1fms/%u", k ? ", " : "", wname[best],
                         wus[best] / 1000.0 / frames, (wcnt[best] + frames / 2) / frames);
        wcnt[best] = 0;
    }
    for (i = 0; i < W_COUNT; i++) { wus[i] = 0; wcnt[i] = 0; }
}

int e7GlTimed(void)
{
    static int on = -1;
    if (on < 0) { FILE *f = fopen("perfgl.on", "r"); on = f != NULL; if (f) fclose(f); }
    return on;
}
void e7GpuFinish(void) { glFinish(); }

#define P(f) { #f, (void *)f, (void *)f },
#define T(f) { #f, (void *)f, (void *)T_##f },
static const struct { const char *name; void *fn, *timed; } procs[] = {
    T(glActiveTexture)
    P(glAttachShader)
    P(glBindAttribLocation)
    T(glBindBuffer)
    P(glBindFramebuffer)
    P(glBindRenderbuffer)
    T(glBindTexture)
    P(glBlendColor)
    P(glBlendEquation)
    P(glBlendEquationSeparate)
    T(glBlendFunc)
    P(glBlendFuncSeparate)
    T(glBufferData)
    P(glBufferSubData)
    P(glCheckFramebufferStatus)
    T(glClear)
    P(glClearColor)
    P(glClearDepthf)
    P(glClearStencil)
    P(glColorMask)
    P(glCompileShader)
    P(glCompressedTexImage2D)
    P(glCompressedTexSubImage2D)
    P(glCopyTexImage2D)
    P(glCopyTexSubImage2D)
    P(glCreateProgram)
    P(glCreateShader)
    P(glCullFace)
    P(glDeleteBuffers)
    P(glDeleteFramebuffers)
    P(glDeleteProgram)
    P(glDeleteRenderbuffers)
    P(glDeleteShader)
    P(glDeleteTextures)
    T(glDepthFunc)
    T(glDepthMask)
    P(glDepthRangef)
    P(glDetachShader)
    T(glDisable)
    T(glDisableVertexAttribArray)
    T(glDrawArrays)
    T(glDrawElements)
    T(glEnable)
    T(glEnableVertexAttribArray)
    T(glFinish)
    T(glFlush)
    P(glFramebufferRenderbuffer)
    P(glFramebufferTexture2D)
    P(glFrontFace)
    P(glGenBuffers)
    P(glGenFramebuffers)
    P(glGenRenderbuffers)
    P(glGenTextures)
    P(glGenerateMipmap)
    P(glGetActiveAttrib)
    P(glGetActiveUniform)
    P(glGetAttachedShaders)
    P(glGetAttribLocation)
    P(glGetBooleanv)
    P(glGetBufferParameteriv)
    P(glGetError)
    P(glGetFloatv)
    P(glGetFramebufferAttachmentParameteriv)
    P(glGetIntegerv)
    P(glGetProgramInfoLog)
    P(glGetProgramiv)
    P(glGetRenderbufferParameteriv)
    P(glGetShaderInfoLog)
    P(glGetShaderPrecisionFormat)
    P(glGetShaderSource)
    P(glGetShaderiv)
    P(glGetString)
    P(glGetTexParameterfv)
    P(glGetTexParameteriv)
    P(glGetUniformLocation)
    P(glGetUniformfv)
    P(glGetUniformiv)
    P(glGetVertexAttribPointerv)
    P(glGetVertexAttribfv)
    P(glGetVertexAttribiv)
    P(glHint)
    P(glIsBuffer)
    P(glIsEnabled)
    P(glIsFramebuffer)
    P(glIsProgram)
    P(glIsRenderbuffer)
    P(glIsShader)
    P(glIsTexture)
    P(glLineWidth)
    P(glLinkProgram)
    P(glPixelStorei)
    T(glPolygonOffset)
    P(glReadPixels)
    P(glReleaseShaderCompiler)
    P(glRenderbufferStorage)
    P(glSampleCoverage)
    T(glScissor)
    P(glShaderBinary)
    P(glShaderSource)
    P(glStencilFunc)
    P(glStencilFuncSeparate)
    P(glStencilMask)
    P(glStencilMaskSeparate)
    P(glStencilOp)
    P(glStencilOpSeparate)
    T(glTexImage2D)
    P(glTexParameterf)
    P(glTexParameterfv)
    T(glTexParameteri)
    P(glTexParameteriv)
    T(glTexSubImage2D)
    T(glUniform1f)
    P(glUniform1fv)
    T(glUniform1i)
    P(glUniform1iv)
    T(glUniform2f)
    P(glUniform2fv)
    P(glUniform2i)
    P(glUniform2iv)
    P(glUniform3f)
    P(glUniform3fv)
    P(glUniform3i)
    P(glUniform3iv)
    T(glUniform4f)
    T(glUniform4fv)
    P(glUniform4i)
    P(glUniform4iv)
    P(glUniformMatrix2fv)
    P(glUniformMatrix3fv)
    T(glUniformMatrix4fv)
    T(glUseProgram)
    P(glValidateProgram)
    P(glVertexAttrib1f)
    P(glVertexAttrib1fv)
    P(glVertexAttrib2f)
    P(glVertexAttrib2fv)
    P(glVertexAttrib3f)
    P(glVertexAttrib3fv)
    P(glVertexAttrib4f)
    P(glVertexAttrib4fv)
    T(glVertexAttribPointer)
    T(glViewport)
};

void *e7GlProc(const char *name)
{
    /* sorted by name (gl2.h order is not): binary search */
    size_t lo = 0, hi = sizeof(procs) / sizeof(procs[0]);
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        const int c = strcmp(name, procs[mid].name);
        if (c == 0)
            return e7GlTimed() ? procs[mid].timed : procs[mid].fn;
        if (c < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    /* not core: an extension, if the driver has it */
    return (void *)eglGetProcAddress(name);
}
