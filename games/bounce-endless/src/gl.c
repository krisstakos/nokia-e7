/* The list on the E7's GPU (VideoCore III, GLES2). Rules learned in the other
 * ports and here: vertex buffers filled once a picture, mediump, 16-bit textures, simple shaders,
 * no framebuffer objects, no glGet in a frame. */
#include "draw.h"
#include <GLES2/gl2.h>
#include <string.h>
#include <stddef.h>
#include <stdio.h>

enum { P_FLAT, P_MOD, P_KEY, P_ADD, P_ADDKEY, P_TINT, NPROG };
static const char VS[] =
    "attribute vec4 a_pos; attribute vec2 a_uv; attribute vec4 a_col;\n"
    "uniform mediump float u_scale;\n"
    "varying mediump vec2 v_uv; varying mediump vec4 v_col;\n"
    "void main() { gl_Position = a_pos; v_uv = a_uv * (1.0 / 4096.0); v_col = vec4(a_col.rgb * u_scale, a_col.a); }\n";
#define HEAD "precision mediump float; varying mediump vec2 v_uv; varying mediump vec4 v_col; uniform sampler2D u_tex; uniform vec3 u_tint;\nvoid main() { "
static const char *const FS[NPROG] = {
    HEAD "gl_FragColor = v_col; }\n",
    HEAD "gl_FragColor = texture2D(u_tex, v_uv) * v_col; }\n",
    HEAD "vec4 t = texture2D(u_tex, v_uv); if (t.a < 0.5) discard; gl_FragColor = vec4(t.rgb * v_col.rgb, v_col.a); }\n",
    HEAD "vec4 t = texture2D(u_tex, v_uv); gl_FragColor = vec4(t.rgb + v_col.rgb, v_col.a); }\n",
    HEAD "vec4 t = texture2D(u_tex, v_uv); if (t.a < 0.5) discard; gl_FragColor = vec4(t.rgb + v_col.rgb, v_col.a); }\n",
    HEAD "vec4 t = texture2D(u_tex, v_uv) * v_col; gl_FragColor = vec4(t.rgb + u_tint, t.a); }\n",
};
static struct { GLuint id; GLint scale, tint; float curScale; u32 curTint; } prog[NPROG];
static int ready;
#define RING 4
static GLuint vbo[RING], ibo[RING];
/* textures are made on the host's side of the switch: the game only queues */
static GLuint bound;

static GLuint shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type); GLint ok = 0;
    glShaderSource(s, 1, &src, 0); glCompileShader(s); glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char b[300] = ""; glGetShaderInfoLog(s, sizeof b, 0, b); bb_log("shader: %s", b); }
    return s;
}
int bb_gl_init(void) {
    const GLuint vs = shader(GL_VERTEX_SHADER, VS);
    for (int i = 0; i < NPROG; i++) {
        const GLuint p = glCreateProgram(); GLint ok = 0;
        glAttachShader(p, vs); glAttachShader(p, shader(GL_FRAGMENT_SHADER, FS[i]));
        glBindAttribLocation(p, 0, "a_pos"); glBindAttribLocation(p, 1, "a_uv"); glBindAttribLocation(p, 2, "a_col");
        glLinkProgram(p); glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) { bb_log("program %d does not link", i); return 0; }
        prog[i].id = p; prog[i].scale = glGetUniformLocation(p, "u_scale"); prog[i].tint = glGetUniformLocation(p, "u_tint");
        prog[i].curScale = -1; prog[i].curTint = 0xffffffffu;
        glUseProgram(p); glUniform1i(glGetUniformLocation(p, "u_tex"), 0);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    bb_log("GL: %s / %s", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));
    glGenBuffers(RING, vbo); glGenBuffers(RING, ibo);
    ready = 1;
    return 1;
}
void be_upload(Tex *t, const u16 *px) {
    GLuint id = t->id;
    const int pot = !(t->w & (t->w - 1)) && !(t->h & (t->h - 1)), mip = pot && t->kind == T_565 && t->w >= 8 && t->h >= 8;
    const GLenum type = t->kind == T_565 ? GL_UNSIGNED_SHORT_5_6_5 : t->kind == T_KEY ? GL_UNSIGNED_SHORT_5_5_5_1 : GL_UNSIGNED_SHORT_4_4_4_4;
    const GLenum fmt = t->kind == T_565 ? GL_RGB : GL_RGBA;
    if (!id) { glGenTextures(1, &id); t->id = id; }
    glBindTexture(GL_TEXTURE_2D, id); bound = id;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mip ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    const GLint wrap = pot && t->kind != T_4444 ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    glTexImage2D(GL_TEXTURE_2D, 0, fmt, t->w, t->h, 0, fmt, type, px);
    if (mip) glGenerateMipmap(GL_TEXTURE_2D);
}
void be_forget(Tex *t) { if (t->id) { GLuint id = t->id; glDeleteTextures(1, &id); if (bound == id) bound = 0; } t->id = 0; }

static int stDepth, stWrite, stBlend, stCull, stProg; static u32 stFunc, stMode;
static GLenum depth_func(u32 f) {
    switch (f) { case 1: return GL_GEQUAL; case 2: case 4: return GL_LEQUAL; case 3: return GL_GREATER; case 5: return GL_EQUAL; case 6: return GL_NOTEQUAL; }
    return GL_ALWAYS;
}
/* One vertex and one index buffer a picture. Measured on the phone (35 draws,
 * 635 triangles): our GL calls took 1.8 ms this way and 22 ms with the arrays
 * left in our memory, which the driver goes through again for every draw. */
static int ring;
static void send(const Frame *f, int fresh) {
    if (fresh) ring = (ring + 1) % RING;                           /* never one the GPU still reads */
    glBindBuffer(GL_ARRAY_BUFFER, vbo[ring]);
    if (fresh) glBufferData(GL_ARRAY_BUFFER, f->nv * sizeof(Vert), f->v, GL_STREAM_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo[ring]);
    if (fresh) glBufferData(GL_ELEMENT_ARRAY_BUFFER, f->ni * 2, f->idx, GL_STREAM_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(Vert), 0);
    glVertexAttribPointer(1, 2, GL_SHORT, GL_FALSE, sizeof(Vert), (const void *)offsetof(Vert, u));
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vert), (const void *)offsetof(Vert, c));
}
/* batches from..to-1; the second part of a list reuses the buffers of the first */
static void draw_list(const Frame *f, int from, int to) {
    if (from >= to) return;
    if (f->ni) send(f, from == 0);
    for (int i = from; i < to; i++) {
        const Batch *b = &f->b[i];
        if (b->kind == B_CLEAR) {
            if (b->depth && stWrite != 1) { glDepthMask(GL_TRUE); stWrite = 1; }
            glClearColor(((b->colour >> 16) & 255) / 255.f, ((b->colour >> 8) & 255) / 255.f, (b->colour & 255) / 255.f, 1);
            glClear(GL_COLOR_BUFFER_BIT | (b->depth ? GL_DEPTH_BUFFER_BIT : 0));
            continue;
        }
        if (b->count <= 0) continue;
        const int d3 = b->kind == B_3D, depth = d3 && b->depth, write = depth && b->depthWrite, cull = d3 && b->cull, blend = d3 ? b->blend : 1;
        if (depth != stDepth) { if (depth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); stDepth = depth; }
        if (depth && depth_func(b->depthFunc) != stFunc) { stFunc = depth_func(b->depthFunc); glDepthFunc(stFunc); }
        if (write != stWrite) { glDepthMask(write ? GL_TRUE : GL_FALSE); stWrite = write; }
        if (cull != stCull) { if (cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE); stCull = cull; }
        if (blend != stBlend) { if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND); stBlend = blend; }
        if (blend) {
            const u32 mode = d3 ? 0x80000000u | (u32)(b->src <= 0x100 ? 0 : b->src) << 12 | b->dst : b->additive;
            if (mode != stMode) {
                stMode = mode;
                if (!d3) glBlendFunc(GL_SRC_ALPHA, b->additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
                else {
                    if (b->dst <= 0x100) glBlendColor(0, 0, 0, b->dst / 256.f);
                    glBlendFunc(b->src <= 0x100 ? GL_SRC_ALPHA : b->src == 0x102 ? GL_ONE_MINUS_DST_COLOR : GL_DST_COLOR,
                                b->dst == 0 ? GL_ZERO : b->dst == 0x100 ? GL_ONE : b->dst < 0x100 ? GL_CONSTANT_ALPHA : b->dst == 0x102 ? GL_ONE_MINUS_SRC_COLOR : GL_SRC_COLOR);
                }
            }
        }
        const Tex *t = b->tex && b->tex->id ? b->tex : 0;
        const int key = t && t->kind == T_KEY;
        const int p = !t ? P_FLAT : !d3 ? (b->tint ? P_TINT : P_MOD) : b->env == 2 ? (key ? P_ADDKEY : P_ADD) : key ? P_KEY : P_MOD;
        if (p != stProg) { glUseProgram(prog[p].id); stProg = p; }
        const float scale = t && b->env == 1 ? 2.f : 1.f;
        if (prog[p].curScale != scale) { glUniform1f(prog[p].scale, scale); prog[p].curScale = scale; }
        if (p == P_TINT && prog[p].curTint != b->tint) {
            glUniform3f(prog[p].tint, ((b->tint >> 16) & 255) / 255.f, ((b->tint >> 8) & 255) / 255.f, (b->tint & 255) / 255.f);
            prog[p].curTint = b->tint;
        }
        if (t && bound != t->id) { glBindTexture(GL_TEXTURE_2D, t->id); bound = t->id; }
        glDrawElements(GL_TRIANGLES, b->count, GL_UNSIGNED_SHORT, (const void *)(b->first * 2));
    }
}
/* Edge smoothing, the filter of the Zelda and Mario Kart ports: the 3D part is
 * drawn into a texture; four taps half a texel off on the diagonals (each one
 * the mean of 2x2) are mixed in where the contrast is high. What lies on top,
 * texts and icons, goes straight to the window and stays sharp. */
static const char AA_VS[] =
    "attribute vec4 a_pos; uniform vec2 rcp; varying HP vec2 v; varying HP vec4 d0; varying HP vec4 d1;\n"
    "void main() { v = a_pos.xy * 0.5 + 0.5; d0 = vec4(v - rcp, v + vec2(rcp.x, -rcp.y)); d1 = vec4(v + vec2(-rcp.x, rcp.y), v + rcp); gl_Position = a_pos; }\n";
static const char AA_FS[] =
    "precision mediump float; uniform sampler2D u_tex; varying HP vec2 v; varying HP vec4 d0; varying HP vec4 d1;\n"
    "void main() {\n"
    "  vec3 m = texture2D(u_tex, v).rgb;\n"
    "  vec3 a = texture2D(u_tex, d0.xy).rgb; vec3 b = texture2D(u_tex, d0.zw).rgb;\n"
    "  vec3 c = texture2D(u_tex, d1.xy).rgb; vec3 d = texture2D(u_tex, d1.zw).rgb;\n"
    "  float hi = max(m.g, max(max(a.g, b.g), max(c.g, d.g))); float lo = min(m.g, min(min(a.g, b.g), min(c.g, d.g)));\n"
    "  gl_FragColor = vec4(mix(m, (a + b + c + d) * 0.25, clamp((hi - lo) * 4.0 - 0.15, 0.0, 1.0)), 1.0); }\n";
#define AA_HEAD "#ifdef GL_FRAGMENT_PRECISION_HIGH\n#define HP highp\n#else\n#define HP mediump\n#endif\n"
static int aaState, aaW, aaH;               /* 0 not made yet, 1 works, -1 refused */
static GLuint aaProg, aaTex, aaDepth, aaFbo, aaVbo;
static int aa_ready(int w, int h) {
    static const float tri[8] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    if (aaState) return aaState > 0 && w == aaW && h == aaH;
    aaState = -1; aaW = w; aaH = h;
    char src[1400]; GLint ok = 0;
    aaProg = glCreateProgram();
    snprintf(src, sizeof src, "%s%s", AA_HEAD, AA_VS); glAttachShader(aaProg, shader(GL_VERTEX_SHADER, src));
    snprintf(src, sizeof src, "%s%s", AA_HEAD, AA_FS); glAttachShader(aaProg, shader(GL_FRAGMENT_SHADER, src));
    glBindAttribLocation(aaProg, 0, "a_pos"); glLinkProgram(aaProg); glGetProgramiv(aaProg, GL_LINK_STATUS, &ok);
    if (!ok) { bb_log("smoothing: the program does not link"); return 0; }
    glUseProgram(aaProg); glUniform1i(glGetUniformLocation(aaProg, "u_tex"), 0);
    glUniform2f(glGetUniformLocation(aaProg, "rcp"), 0.5f / w, 0.5f / h);
    glGenBuffers(1, &aaVbo); glBindBuffer(GL_ARRAY_BUFFER, aaVbo); glBufferData(GL_ARRAY_BUFFER, sizeof tri, tri, GL_STATIC_DRAW);
    while (glGetError()) { }
    glGenTextures(1, &aaTex); glBindTexture(GL_TEXTURE_2D, aaTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    const char *ext = (const char *)glGetString(GL_EXTENSIONS); const int d24 = ext && strstr(ext, "GL_OES_depth24");
    glGenRenderbuffers(1, &aaDepth); glBindRenderbuffer(GL_RENDERBUFFER, aaDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, d24 ? 0x81A6 : GL_DEPTH_COMPONENT16, w, h); glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glGenFramebuffers(1, &aaFbo); glBindFramebuffer(GL_FRAMEBUFFER, aaFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, aaTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, aaDepth);
    const GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER), err = glGetError();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (st == GL_FRAMEBUFFER_COMPLETE && !err) aaState = 1;
    bb_log("smoothing: picture %dx%d depth %d status %x error %x: %s", w, h, d24 ? 24 : 16, st, err, aaState > 0 ? "used" : "refused");
    return aaState > 0;
}
static void fresh_state(void) { bound = 0; stDepth = stWrite = stBlend = stCull = stProg = -1; stFunc = stMode = ~0u; }
static void aa_finish(void) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    /* cleared, so that the GPU does not fetch the window's old picture */
    glDepthMask(GL_TRUE); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE);
    glUseProgram(aaProg); glBindTexture(GL_TEXTURE_2D, aaTex);
    glDisableVertexAttribArray(1); glDisableVertexAttribArray(2);
    glBindBuffer(GL_ARRAY_BUFFER, aaVbo); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glEnableVertexAttribArray(1); glEnableVertexAttribArray(2);
    fresh_state();
}
/* one list; its part up to the last 3D batch may go through the filter */
static void draw_smooth(const Frame *f, int smooth) {
    int n = 0;
    if (smooth) for (int i = 0; i < f->nb; i++) if (f->b[i].kind == B_3D) n = i + 1;
    if (n) {
        glBindFramebuffer(GL_FRAMEBUFFER, aaFbo);
        if (f->b[0].kind != B_CLEAR) { glDepthMask(GL_TRUE); stWrite = 1; glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); }
        draw_list(f, 0, n);
        aa_finish();
    }
    draw_list(f, n, f->nb);
}
void bb_draw(int w, int h) {
    if (!ready || !bb_has_picture()) return;
    const int smooth = bb_smooth && aa_ready(w, h);
    /* the window's owner may have touched any of this */
    glViewport(0, 0, w, h); glDisable(GL_SCISSOR_TEST); glDisable(GL_STENCIL_TEST); glColorMask(1, 1, 1, 1);
    glActiveTexture(GL_TEXTURE0);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glEnableVertexAttribArray(2);
    glFrontFace(GL_CCW); glCullFace(GL_BACK);
    fresh_state();
    if (cur->snapshot) draw_smooth(saved, smooth);
    else if (!cur->nb || cur->b[0].kind != B_CLEAR) { glDepthMask(GL_TRUE); stWrite = 1; glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); }
    if (cur->snapshot) draw_list(cur, 0, cur->nb); else draw_smooth(cur, smooth);
    /* the next upload binds for itself */
    bound = 0;
    glBindBuffer(GL_ARRAY_BUFFER, 0); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);     /* Qt draws with arrays */
}
