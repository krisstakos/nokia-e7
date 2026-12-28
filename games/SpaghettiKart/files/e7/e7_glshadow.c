/* GL state shadow: see glshadow/e7_glshadow.h. One GL context, used by one
 * thread at a time (the game thread, or the GUI thread while it holds it). */
#include <GLES2/gl2.h>

enum { UNITS = 8 };
static struct {
    int known;                  /* bits below */
    GLint active;               /* GL_TEXTURE0 + n */
    GLuint tex[UNITS];
    unsigned texKnown;          /* bit per unit */
    GLuint program, arrayBuf, elemBuf, fbo;
    GLint viewport[4], scissor[4];
    GLint blendSrcRgb, blendDstRgb, blendSrcA, blendDstA, eqRgb, eqA;
    unsigned enables, enablesKnown;   /* bit per cap below */
} s = {
    /* the GL defaults for what a fresh context is known to have */
    0x01 | 0x02 | 0x04 | 0x08 | 0x10 | 0x80 | 0x100,
    GL_TEXTURE0, { 0 }, 0xff, 0, 0, 0, 0, { 0 }, { 0 },
    GL_ONE, GL_ZERO, GL_ONE, GL_ZERO, GL_FUNC_ADD, GL_FUNC_ADD,
    0, 0x3f
};
enum { K_ACTIVE = 0x01, K_PROGRAM = 0x02, K_ARRAY = 0x04, K_ELEM = 0x08, K_FBO = 0x10,
       K_VIEWPORT = 0x20, K_SCISSOR = 0x40, K_BLENDFUNC = 0x80, K_BLENDEQ = 0x100 };
static unsigned hits, misses;
static int g_off;   /* noglcache.on: every query goes to the driver (A/B test) */
void e7gl_shadow_disable(void) { g_off = 1; }

static int capBit(GLenum cap) {
    switch (cap) {
        case GL_BLEND: return 0;
        case GL_CULL_FACE: return 1;
        case GL_DEPTH_TEST: return 2;
        case GL_STENCIL_TEST: return 3;
        case GL_SCISSOR_TEST: return 4;
        case GL_POLYGON_OFFSET_FILL: return 5;
        default: return -1;
    }
}
static int unit(void) { return s.active - GL_TEXTURE0; }

void e7gl_ActiveTexture(GLenum t) {
    if (!g_off && (s.known & K_ACTIVE) && s.active == (GLint)t) return;
    glActiveTexture(t);
    s.active = t; s.known |= K_ACTIVE;
}
void e7gl_BindTexture(GLenum target, GLuint t) {
    glBindTexture(target, t);
    if (target != GL_TEXTURE_2D) return;
    if (!(s.known & K_ACTIVE)) { s.texKnown = 0; return; }
    const int u = unit();
    if (u >= 0 && u < UNITS) { s.tex[u] = t; s.texKnown |= 1u << u; }
}
void e7gl_DeleteTextures(GLsizei n, const GLuint *t) {
    glDeleteTextures(n, t);
    /* deleting a bound texture binds 0 in its place */
    for (GLsizei i = 0; i < n; i++)
        for (int u = 0; u < UNITS; u++)
            if ((s.texKnown & (1u << u)) && s.tex[u] == t[i]) s.tex[u] = 0;
}
void e7gl_UseProgram(GLuint p) {
    glUseProgram(p);
    s.program = p; s.known |= K_PROGRAM;
}
void e7gl_BindBuffer(GLenum target, GLuint b) {
    glBindBuffer(target, b);
    if (target == GL_ARRAY_BUFFER) { s.arrayBuf = b; s.known |= K_ARRAY; }
    else if (target == GL_ELEMENT_ARRAY_BUFFER) { s.elemBuf = b; s.known |= K_ELEM; }
}
void e7gl_DeleteBuffers(GLsizei n, const GLuint *b) {
    glDeleteBuffers(n, b);
    for (GLsizei i = 0; i < n; i++) {
        if (s.arrayBuf == b[i]) s.arrayBuf = 0;
        if (s.elemBuf == b[i]) s.elemBuf = 0;
    }
}
void e7gl_BindFramebuffer(GLenum target, GLuint f) {
    glBindFramebuffer(target, f);
    s.fbo = f; s.known |= K_FBO;
}
void e7gl_DeleteFramebuffers(GLsizei n, const GLuint *f) {
    glDeleteFramebuffers(n, f);
    for (GLsizei i = 0; i < n; i++) if (s.fbo == f[i]) s.fbo = 0;
}
void e7gl_Viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    glViewport(x, y, w, h);
    s.viewport[0] = x; s.viewport[1] = y; s.viewport[2] = w; s.viewport[3] = h; s.known |= K_VIEWPORT;
}
void e7gl_Scissor(GLint x, GLint y, GLsizei w, GLsizei h) {
    glScissor(x, y, w, h);
    s.scissor[0] = x; s.scissor[1] = y; s.scissor[2] = w; s.scissor[3] = h; s.known |= K_SCISSOR;
}
void e7gl_BlendFunc(GLenum a, GLenum b) {
    glBlendFunc(a, b);
    s.blendSrcRgb = s.blendSrcA = a; s.blendDstRgb = s.blendDstA = b; s.known |= K_BLENDFUNC;
}
void e7gl_BlendFuncSeparate(GLenum sr, GLenum dr, GLenum sa, GLenum da) {
    glBlendFuncSeparate(sr, dr, sa, da);
    s.blendSrcRgb = sr; s.blendDstRgb = dr; s.blendSrcA = sa; s.blendDstA = da; s.known |= K_BLENDFUNC;
}
void e7gl_BlendEquation(GLenum m) {
    glBlendEquation(m);
    s.eqRgb = s.eqA = m; s.known |= K_BLENDEQ;
}
void e7gl_BlendEquationSeparate(GLenum mr, GLenum ma) {
    glBlendEquationSeparate(mr, ma);
    s.eqRgb = mr; s.eqA = ma; s.known |= K_BLENDEQ;
}
void e7gl_Enable(GLenum cap) {
    glEnable(cap);
    const int b = capBit(cap);
    if (b >= 0) { s.enables |= 1u << b; s.enablesKnown |= 1u << b; }
}
void e7gl_Disable(GLenum cap) {
    glDisable(cap);
    const int b = capBit(cap);
    if (b >= 0) { s.enables &= ~(1u << b); s.enablesKnown |= 1u << b; }
}
GLboolean e7gl_IsEnabled(GLenum cap) {
    const int b = capBit(cap);
    if (!g_off && b >= 0 && (s.enablesKnown & (1u << b))) { hits++; return (s.enables >> b) & 1; }
    misses++;
    const GLboolean r = glIsEnabled(cap);
    if (b >= 0) { if (r) s.enables |= 1u << b; else s.enables &= ~(1u << b); s.enablesKnown |= 1u << b; }
    return r;
}

static int answer(GLenum p, GLint *v) {
    switch (p) {
        case GL_ACTIVE_TEXTURE: if (!(s.known & K_ACTIVE)) return 0; v[0] = s.active; return 1;
        case GL_TEXTURE_BINDING_2D: {
            if (!(s.known & K_ACTIVE)) return 0;
            const int u = unit();
            if (u < 0 || u >= UNITS || !(s.texKnown & (1u << u))) return 0;
            v[0] = s.tex[u]; return 1;
        }
        case GL_CURRENT_PROGRAM: if (!(s.known & K_PROGRAM)) return 0; v[0] = s.program; return 1;
        case GL_ARRAY_BUFFER_BINDING: if (!(s.known & K_ARRAY)) return 0; v[0] = s.arrayBuf; return 1;
        case GL_ELEMENT_ARRAY_BUFFER_BINDING: if (!(s.known & K_ELEM)) return 0; v[0] = s.elemBuf; return 1;
        case GL_FRAMEBUFFER_BINDING: if (!(s.known & K_FBO)) return 0; v[0] = s.fbo; return 1;
        case GL_VIEWPORT: if (!(s.known & K_VIEWPORT)) return 0;
            v[0] = s.viewport[0]; v[1] = s.viewport[1]; v[2] = s.viewport[2]; v[3] = s.viewport[3]; return 1;
        case GL_SCISSOR_BOX: if (!(s.known & K_SCISSOR)) return 0;
            v[0] = s.scissor[0]; v[1] = s.scissor[1]; v[2] = s.scissor[2]; v[3] = s.scissor[3]; return 1;
        case GL_BLEND_SRC_RGB: if (!(s.known & K_BLENDFUNC)) return 0; v[0] = s.blendSrcRgb; return 1;
        case GL_BLEND_DST_RGB: if (!(s.known & K_BLENDFUNC)) return 0; v[0] = s.blendDstRgb; return 1;
        case GL_BLEND_SRC_ALPHA: if (!(s.known & K_BLENDFUNC)) return 0; v[0] = s.blendSrcA; return 1;
        case GL_BLEND_DST_ALPHA: if (!(s.known & K_BLENDFUNC)) return 0; v[0] = s.blendDstA; return 1;
        case GL_BLEND_EQUATION_RGB: if (!(s.known & K_BLENDEQ)) return 0; v[0] = s.eqRgb; return 1;
        case GL_BLEND_EQUATION_ALPHA: if (!(s.known & K_BLENDEQ)) return 0; v[0] = s.eqA; return 1;
        default: return 0;
    }
}
static void learn(GLenum p, const GLint *v) {
    switch (p) {
        case GL_ACTIVE_TEXTURE: s.active = v[0]; s.known |= K_ACTIVE; break;
        case GL_CURRENT_PROGRAM: s.program = v[0]; s.known |= K_PROGRAM; break;
        case GL_ARRAY_BUFFER_BINDING: s.arrayBuf = v[0]; s.known |= K_ARRAY; break;
        case GL_ELEMENT_ARRAY_BUFFER_BINDING: s.elemBuf = v[0]; s.known |= K_ELEM; break;
        case GL_FRAMEBUFFER_BINDING: s.fbo = v[0]; s.known |= K_FBO; break;
        case GL_VIEWPORT: s.viewport[0] = v[0]; s.viewport[1] = v[1]; s.viewport[2] = v[2]; s.viewport[3] = v[3];
            s.known |= K_VIEWPORT; break;
        case GL_SCISSOR_BOX: s.scissor[0] = v[0]; s.scissor[1] = v[1]; s.scissor[2] = v[2]; s.scissor[3] = v[3];
            s.known |= K_SCISSOR; break;
        default: break;
    }
}
void e7gl_GetIntegerv(GLenum p, GLint *v) {
    if (!g_off && answer(p, v)) { hits++; return; }
    misses++;
    glGetIntegerv(p, v);
    learn(p, v);
}
unsigned e7gl_shadow_hits(void) { return hits; }
unsigned e7gl_shadow_misses(void) { return misses; }
