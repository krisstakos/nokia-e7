/* GL state shadow for the E7 (force-included after symbian_gles2.h into
 * libultraship and ImGui; implementation in e7/e7_glshadow.c).
 *
 * Every glGetIntegerv / glIsEnabled is a synchronous round trip to the
 * VideoCore on the phone: ~170 us each, and ImGui's OpenGL backend alone makes
 * ~19 of them per frame to back its state up. The setters below record the
 * state they set, so those queries are answered from memory. Anything not
 * tracked (or not yet known) still goes to the driver.
 *
 * Code outside these targets (the Qt frontend's overlay) only touches GL
 * between E7ForeignBegin/End, which put back everything it changes through
 * these same setters.
 */
#ifndef E7_GLSHADOW_H
#define E7_GLSHADOW_H

#ifdef __cplusplus
extern "C" {
#endif
void e7gl_ActiveTexture(GLenum texture);
void e7gl_BindTexture(GLenum target, GLuint texture);
void e7gl_DeleteTextures(GLsizei n, const GLuint *textures);
void e7gl_UseProgram(GLuint program);
void e7gl_BindBuffer(GLenum target, GLuint buffer);
void e7gl_DeleteBuffers(GLsizei n, const GLuint *buffers);
void e7gl_BindFramebuffer(GLenum target, GLuint framebuffer);
void e7gl_DeleteFramebuffers(GLsizei n, const GLuint *framebuffers);
void e7gl_Viewport(GLint x, GLint y, GLsizei w, GLsizei h);
void e7gl_Scissor(GLint x, GLint y, GLsizei w, GLsizei h);
void e7gl_BlendFunc(GLenum s, GLenum d);
void e7gl_BlendFuncSeparate(GLenum sr, GLenum dr, GLenum sa, GLenum da);
void e7gl_BlendEquation(GLenum m);
void e7gl_BlendEquationSeparate(GLenum mr, GLenum ma);
void e7gl_Enable(GLenum cap);
void e7gl_Disable(GLenum cap);
GLboolean e7gl_IsEnabled(GLenum cap);
void e7gl_GetIntegerv(GLenum pname, GLint *params);
/* queries answered from memory so far (perf meter) */
unsigned e7gl_shadow_hits(void);
unsigned e7gl_shadow_misses(void);
void e7gl_shadow_disable(void);
#ifdef __cplusplus
}
#endif

#define glActiveTexture e7gl_ActiveTexture
#define glBindTexture e7gl_BindTexture
#define glDeleteTextures e7gl_DeleteTextures
#define glUseProgram e7gl_UseProgram
#define glBindBuffer e7gl_BindBuffer
#define glDeleteBuffers e7gl_DeleteBuffers
#define glBindFramebuffer e7gl_BindFramebuffer
#define glDeleteFramebuffers e7gl_DeleteFramebuffers
#define glViewport e7gl_Viewport
#define glScissor e7gl_Scissor
#define glBlendFunc e7gl_BlendFunc
#define glBlendFuncSeparate e7gl_BlendFuncSeparate
#define glBlendEquation e7gl_BlendEquation
#define glBlendEquationSeparate e7gl_BlendEquationSeparate
#define glEnable e7gl_Enable
#define glDisable e7gl_Disable
#define glIsEnabled e7gl_IsEnabled
#define glGetIntegerv e7gl_GetIntegerv

#endif
