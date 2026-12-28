/*
 * Nokia E7 renderer: display list interpreter + GLES2 in one, in place of
 * gfx_pc.c and gfx_opengl.c (which `make E7_RENDERER=0` still builds).
 *
 * gfx_pc refilled one vertex buffer for each of the ~100 draws of a frame.
 * The phone's driver waits for the GPU at every refill, so most of a frame was
 * spent there. Here the whole frame is collected first and goes out as one
 * vertex buffer, one index buffer and as few draws as its states allow:
 *
 *  - a vertex is written once per material and shared by its triangles
 *  - constants (prim, env, fog colour) are in the vertices, so that a change
 *    of colour does not split a draw
 *  - a solid draw (tests and writes depth, no blending) joins an earlier one
 *    of the same state when only solid draws lie between them: the picture
 *    does not depend on their order
 *  - 16-bit textures stay 16-bit
 */
#ifdef E7_RENDERER

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <GLES2/gl2.h>

#ifndef _LANGUAGE_C
#define _LANGUAGE_C
#endif
#include <PR/gbi.h>

#include "../gfx/gfx_pc.h"
#include "../gfx/gfx_cc.h"
#include "../gfx/gfx_window_manager_api.h"
#include "../gfx/gfx_rendering_api.h"
#include "../platform.h"
#include "../configfile.h"
#include "e7_host.h"
#include "gfx_e7.h"

#define SCREEN_WIDTH 320
#define SCREEN_HEIGHT 240
#define RATIO_X (gfx_current_dimensions.width / (float)SCREEN_WIDTH)
#define RATIO_Y (gfx_current_dimensions.height / (float)SCREEN_HEIGHT)

#define MAX_LIGHTS 2
#define MAX_VERTICES 64
#define MAX_TEXTURES 512
#define OVERLAY_TEX MAX_TEXTURES         /* one more, never recycled */
#define TEX_HASH 1024

#define OUT_VERTS 8192
#define OUT_IDX   24576
#define MAX_DRAWS 384
#define MAX_PARTS 1024
#define MAX_VIEWS 64

#if defined(__arm__)
#define PLD(p) __builtin_prefetch(p)
#else
#define PLD(p) ((void)0)
#endif

/* ---- types ------------------------------------------------------------ */

typedef uint32_t rgba_t;                 /* r in the low byte, as in memory */
#define RGBA(r, g, b, a) ((rgba_t)(uint8_t)(r) | (rgba_t)(uint8_t)(g) << 8 | (rgba_t)(uint8_t)(b) << 16 | (rgba_t)(uint8_t)(a) << 24)

struct OutVertex {
    float x, y, z, w;
    float u, v;
    rgba_t fog;                          /* colour, factor in alpha */
    rgba_t in[3];
};

struct LoadedVertex {
    float x, y, z, w;
    float u, v;
    rgba_t color;                        /* alpha: fog factor with G_FOG */
    uint32_t serial;                     /* emitted as `idx` under this material */
    uint16_t idx;
    uint8_t clip_rej;
};

struct Texture {
    const uint8_t *addr;
    struct Texture *next;
    GLuint name;
    uint8_t fmt, siz;
    uint8_t sampler;                     /* what GL has: SAMPLER(); 0xff none */
};
#define SAMPLER(linear, cms, cmt) ((uint32_t)((linear) | ((cms) & 3) << 1 | ((cmt) & 3) << 3))

struct Program {
    uint32_t shader_id;
    GLuint name;
    uint8_t attribs;                     /* bit per attribute it reads */
    uint8_t num_inputs;
    bool used_textures[2];
};
enum { AT_POS, AT_UV, AT_FOG, AT_IN1, NUM_ATTRIBS = 6 };

struct Combiner {
    uint32_t cc_id;
    uint8_t prg, num_inputs;
    bool used_textures[2], lod;
    uint8_t map[2][4];
};

struct XYWH { uint16_t x, y, width, height; };
struct View { struct XYWH viewport, scissor; };

enum { F_TEST = 1, F_MASK = 2, F_DECAL = 4, F_BLEND = 8, F_SOLID = 16 };

/* key0: tex0 | tex1 << 10 | sampler0 << 20 | sampler1 << 25; key1: prg | flags << 8 | view << 16 */
struct Draw { uint32_t key0, key1; int16_t first, last; };
struct Part { uint32_t start; uint16_t n; int16_t next; };

/* what turns a loaded vertex into an OutVertex */
struct Plan {
    float su, sv, ou, ov;
    rgba_t fog;                          /* its colour, alpha 0 */
    rgba_t mask[3], konst[3];            /* input = (shade & mask) | konst */
};

/* ---- state ------------------------------------------------------------ */

struct GfxDimensions gfx_current_dimensions;

static struct {
    float stack[11][4][4];
    uint8_t stack_size;
    bool mp_dirty, lights_changed;
    float MP[4][4];                      /* x already scaled for the aspect ratio */
    float P[4][4];

    Light_t lights[MAX_LIGHTS + 1];
    int32_t light_coef[MAX_LIGHTS][3];   /* direction in model space, 2^22 / 127 */
    float lookat[2][3];
    uint8_t num_lights;                  /* includes the ambient light */

    uint32_t geometry_mode;
    int16_t fog_mul, fog_offset;
    uint16_t tex_s, tex_t;
    struct LoadedVertex vtx[MAX_VERTICES + 4] __attribute__((aligned(32)));
} rsp;

static struct {
    const uint8_t *palette;
    struct { const uint8_t *addr; uint8_t siz, tile_number; } to_load;
    struct { const uint8_t *addr; uint32_t size_bytes; } loaded[2];
    struct {
        uint8_t fmt, siz, cms, cmt;
        uint16_t uls, ult, lrs, lrt;
        uint32_t line_size_bytes;
    } tile;
    bool textures_changed[2];
    uint32_t other_mode_l, other_mode_h, combine_mode;
    rgba_t env_color, prim_color, fog_color, fill_color;
    struct View view;
    void *z_buf_address, *color_image_address;
} rdp;

static bool dirty = true;                /* the material must be looked at again */
static uint32_t serial = 1;
static struct Plan plan;
static struct Combiner *cur_comb;
static struct Texture *cur_tex[2];

static struct Texture textures[MAX_TEXTURES + 1];
static struct Texture *tex_hash[TEX_HASH];
static uint32_t num_textures;

static struct Program programs[64];
static int num_programs;
static struct Combiner combiners[96];
static int num_combiners;

static struct OutVertex out_v[OUT_VERTS] __attribute__((aligned(32)));
static uint16_t out_i[OUT_IDX], all_i[OUT_IDX];
static struct Draw draws[MAX_DRAWS];
static struct Part parts[MAX_PARTS];
static struct View views[MAX_VIEWS];
static uint32_t nv, ni;
static int num_draws, num_parts, num_views;
static int cur_draw = -1;

/* what GL has now; -1 = not known */
static struct {
    int prog, blend, test, mask, decal, active;
    int tex[2], attribs;
    struct View view;
    bool view_known;
} gl;
static GLuint buffers[3][2];

static struct GfxE7Stats stats;
static struct GfxWindowManagerAPI *gfx_wapi;
static bool dropped_frame;
static float aspect_scale;

/* ---- shaders ---------------------------------------------------------- */

static const char *item_str(uint32_t item, bool with_alpha, bool only_alpha, bool has_alpha, bool single) {
    static const char *const in_rgb[] = { "vInput1.rgb", "vInput2.rgb", "vInput3.rgb", "vInput3.rgb" };
    static const char *const in_all[] = { "vInput1", "vInput2", "vInput3", "vInput3" };
    static const char *const in_a[] = { "vInput1.a", "vInput2.a", "vInput3.a", "vInput3.a" };
    if (item >= SHADER_INPUT_1 && item <= SHADER_INPUT_4) {
        const int i = item - SHADER_INPUT_1;
        return only_alpha ? in_a[i] : with_alpha || !has_alpha ? in_all[i] : in_rgb[i];
    }
    if (only_alpha)
        return item == SHADER_0 ? "0.0" : item == SHADER_TEXEL1 ? "texVal1.a" : "texVal0.a";
    switch (item) {
        case SHADER_TEXEL0: return with_alpha ? "texVal0" : "texVal0.rgb";
        case SHADER_TEXEL1: return with_alpha ? "texVal1" : "texVal1.rgb";
        case SHADER_TEXEL0A: return single ? "texVal0.a" : with_alpha ? "vec4(texVal0.a)" : "vec3(texVal0.a)";
        default: return with_alpha ? "vec4(0.0)" : "vec3(0.0)";
    }
}

static int formula(char *b, const struct CCFeatures *f, bool with_alpha, bool only_alpha) {
    const uint8_t *c = f->c[only_alpha];
    const bool oa = f->opt_alpha;
    const char *s[4];
    for (int i = 0; i < 4; i++) s[i] = item_str(c[i], with_alpha, only_alpha, oa, i == 2);
    if (f->do_single[only_alpha]) return sprintf(b, "%s", s[3]);
    if (f->do_multiply[only_alpha]) return sprintf(b, "%s * %s", s[0], s[2]);
    if (f->do_mix[only_alpha]) return sprintf(b, "mix(%s, %s, %s)", s[1], s[0], s[2]);
    return sprintf(b, "(%s - %s) * %s + %s", s[0], s[1], s[2], s[3]);
}

static GLuint compile_shader(GLenum type, const char *src) {
    GLuint sh = glCreateShader(type);
    GLint ok = 0;
    glShaderSource(sh, 1, &src, NULL);
    glCompileShader(sh);
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        glGetShaderInfoLog(sh, sizeof(log) - 1, NULL, log);
        sys_fatal("shader compilation failed:\n%s\n%s", log, src);
    }
    return sh;
}

static void gl_use_program(int prg) {
    if (gl.prog == prg) return;
    gl.prog = prg;
    glUseProgram(programs[prg].name);
}

static int create_program(uint32_t shader_id) {
    struct CCFeatures f;
    char vs[1024], fs[2048];
    int v = 0, n = 0;

    if (num_programs == (int)(sizeof(programs) / sizeof(programs[0]))) sys_fatal("too many shader programs");
    gfx_cc_get_features(shader_id, &f);
    const bool tex = f.used_textures[0] || f.used_textures[1];
    const int size = f.opt_alpha ? 4 : 3;
    const int inputs = f.num_inputs > 3 ? 3 : f.num_inputs;
    if (f.num_inputs > 3) fprintf(stderr, "gfx_e7: shader %08x has %d inputs\n", (unsigned)shader_id, f.num_inputs);

    v += sprintf(vs + v, "#version 100\nattribute vec4 aVtxPos;\n");
    n += sprintf(fs + n, "#version 100\nprecision mediump float;\n");
    if (tex) {
        v += sprintf(vs + v, "attribute vec2 aTexCoord;\nvarying vec2 vTexCoord;\n");
        n += sprintf(fs + n, "varying vec2 vTexCoord;\n");
    }
    if (f.opt_fog) {
        v += sprintf(vs + v, "attribute vec4 aFog;\nvarying vec4 vFog;\n");
        n += sprintf(fs + n, "varying vec4 vFog;\n");
    }
    for (int i = 1; i <= inputs; i++) {
        v += sprintf(vs + v, "attribute vec4 aInput%d;\nvarying vec%d vInput%d;\n", i, size, i);
        n += sprintf(fs + n, "varying vec%d vInput%d;\n", size, i);
    }
    for (int i = 0; i < 2; i++)
        if (f.used_textures[i]) n += sprintf(fs + n, "uniform sampler2D uTex%d;\n", i);
    v += sprintf(vs + v, "void main() {\n%s%s", tex ? "vTexCoord = aTexCoord;\n" : "", f.opt_fog ? "vFog = aFog;\n" : "");
    for (int i = 1; i <= inputs; i++)
        v += sprintf(vs + v, "vInput%d = aInput%d%s;\n", i, i, size == 4 ? "" : ".rgb");
    v += sprintf(vs + v, "gl_Position = aVtxPos;\n}\n");

    n += sprintf(fs + n, "void main() {\n");
    for (int i = 0; i < 2; i++)
        if (f.used_textures[i]) n += sprintf(fs + n, "vec4 texVal%d = texture2D(uTex%d, vTexCoord);\n", i, i);
    n += sprintf(fs + n, "vec%d texel = ", size);
    if (f.opt_alpha && !f.color_alpha_same) {
        n += sprintf(fs + n, "vec4(");
        n += formula(fs + n, &f, false, false);
        n += sprintf(fs + n, ", ");
        n += formula(fs + n, &f, true, true);
        n += sprintf(fs + n, ")");
    } else {
        n += formula(fs + n, &f, f.opt_alpha, false);
    }
    n += sprintf(fs + n, ";\n");
    if (f.opt_texture_edge && f.opt_alpha)
        n += sprintf(fs + n, "if (texel.a > 0.3) texel.a = 1.0; else discard;\n");
    if (f.opt_fog)
        n += sprintf(fs + n, f.opt_alpha ? "texel.rgb = mix(texel.rgb, vFog.rgb, vFog.a);\n"
                                         : "texel = mix(texel, vFog.rgb, vFog.a);\n");
    n += sprintf(fs + n, f.opt_alpha ? "gl_FragColor = texel;\n}\n" : "gl_FragColor = vec4(texel, 1.0);\n}\n");

    struct Program *p = &programs[num_programs];
    p->shader_id = shader_id;
    p->num_inputs = inputs;
    p->used_textures[0] = f.used_textures[0];
    p->used_textures[1] = f.used_textures[1];
    p->attribs = 1 << AT_POS | (tex ? 1 << AT_UV : 0) | (f.opt_fog ? 1 << AT_FOG : 0) | ((1 << inputs) - 1) << AT_IN1;
    p->name = glCreateProgram();
    glAttachShader(p->name, compile_shader(GL_VERTEX_SHADER, vs));
    glAttachShader(p->name, compile_shader(GL_FRAGMENT_SHADER, fs));
    /* the same places in every program: the pointers are set once a frame */
    static const char *const names[NUM_ATTRIBS] = { "aVtxPos", "aTexCoord", "aFog", "aInput1", "aInput2", "aInput3" };
    for (int i = 0; i < NUM_ATTRIBS; i++)
        if (p->attribs & (1 << i)) glBindAttribLocation(p->name, i, names[i]);
    glLinkProgram(p->name);
    GLint ok = 0;
    glGetProgramiv(p->name, GL_LINK_STATUS, &ok);
    if (!ok) sys_fatal("shader program %08x failed to link", (unsigned)shader_id);
    gl_use_program(num_programs);
    if (f.used_textures[0]) glUniform1i(glGetUniformLocation(p->name, "uTex0"), 0);
    if (f.used_textures[1]) glUniform1i(glGetUniformLocation(p->name, "uTex1"), 1);
    stats.shaders++;
    return num_programs++;
}

static int lookup_program(uint32_t shader_id) {
    for (int i = 0; i < num_programs; i++)
        if (programs[i].shader_id == shader_id) return i;
    return create_program(shader_id);
}

static void generate_cc(struct Combiner *comb, uint32_t cc_id) {
    uint8_t c[2][4];
    uint32_t shader_id = (cc_id >> 24) << 24;
    memset(comb, 0, sizeof(*comb));
    for (int i = 0; i < 4; i++) {
        c[0][i] = (cc_id >> (i * 3)) & 7;
        c[1][i] = (cc_id >> (12 + i * 3)) & 7;
    }
    for (int i = 0; i < 2; i++) {
        if (c[i][0] == c[i][1] || c[i][2] == CC_0) c[i][0] = c[i][1] = c[i][2] = 0;
        uint8_t input_number[8] = { 0 };
        int next_input = SHADER_INPUT_1;
        for (int j = 0; j < 4; j++) {
            int val = 0;
            switch (c[i][j]) {
                case CC_0: break;
                case CC_TEXEL0: val = SHADER_TEXEL0; break;
                case CC_TEXEL1: val = SHADER_TEXEL1; break;
                case CC_TEXEL0A: val = SHADER_TEXEL0A; break;
                default:   /* prim, shade, env, lod */
                    if (input_number[c[i][j]] == 0) {
                        comb->map[i][next_input - 1] = c[i][j];
                        input_number[c[i][j]] = next_input++;
                    }
                    val = input_number[c[i][j]];
                    break;
            }
            shader_id |= val << (i * 12 + j * 3);
        }
    }
    comb->cc_id = cc_id;
    comb->prg = lookup_program(shader_id);
    const struct Program *p = &programs[comb->prg];
    comb->num_inputs = p->num_inputs;
    comb->used_textures[0] = p->used_textures[0];
    comb->used_textures[1] = p->used_textures[1];
    for (int j = 0; j < comb->num_inputs; j++)
        if (comb->map[0][j] == CC_LOD || comb->map[1][j] == CC_LOD) comb->lod = true;
}

static struct Combiner *lookup_combiner(uint32_t cc_id) {
    if (cur_comb && cur_comb->cc_id == cc_id) return cur_comb;
    for (int i = 0; i < num_combiners; i++)
        if (combiners[i].cc_id == cc_id) return &combiners[i];
    if (num_combiners == (int)(sizeof(combiners) / sizeof(combiners[0]))) num_combiners = 0;
    struct Combiner *comb = &combiners[num_combiners++];
    generate_cc(comb, cc_id);
    return comb;
}

/* ---- drawing what was collected --------------------------------------- */

static void gl_active(int unit) {
    if (gl.active != unit) { gl.active = unit; glActiveTexture(GL_TEXTURE0 + unit); }
}
static void gl_bind(int unit, int tex) {
    if (gl.tex[unit] == tex) return;
    gl_active(unit);
    gl.tex[unit] = tex;
    glBindTexture(GL_TEXTURE_2D, textures[tex].name);
}
static void gl_forget(void) {
    memset(&gl, 0xff, sizeof(gl));
    gl.view_known = false;
}
static inline void gl_cap(int *have, GLenum cap, int want) {
    if (*have == want) return;
    *have = want;
    if (want) glEnable(cap); else glDisable(cap);
}
static GLenum wrap_mode(uint32_t cm) {
    return cm & G_TX_CLAMP ? GL_CLAMP_TO_EDGE : cm & G_TX_MIRROR ? GL_MIRRORED_REPEAT : GL_REPEAT;
}

static void gl_texture(int unit, int tex, uint32_t sampler) {
    struct Texture *t = &textures[tex];
    gl_bind(unit, tex);
    if (t->sampler == sampler) return;
    const uint32_t old = t->sampler == 0xff ? ~sampler : t->sampler;
    gl_active(unit);
    if ((old ^ sampler) & 1) {
        const GLenum filter = sampler & 1 ? GL_LINEAR : GL_NEAREST;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    }
    if ((old ^ sampler) & 6) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap_mode(sampler >> 1 & 3));
    if ((old ^ sampler) & 24) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap_mode(sampler >> 3 & 3));
    t->sampler = sampler;
}

static void close_part(void) {
    if (cur_draw < 0) return;
    struct Part *p = &parts[draws[cur_draw].last];
    p->n = ni - p->start;
}

static void submit(void) {
    close_part();
    if (ni) {
        const uint32_t t0 = e7host_time_us();
        static int turn;
        uint32_t n = 0;
        static uint32_t first[MAX_DRAWS];
        for (int d = 0; d < num_draws; d++) {
            first[d] = n;
            for (int p = draws[d].first; p >= 0; p = parts[p].next) {
                memcpy(all_i + n, out_i + parts[p].start, parts[p].n * sizeof(all_i[0]));
                n += parts[p].n;
            }
        }
        turn = (turn + 1) % 3;      /* not one the GPU may still be reading */
        glBindBuffer(GL_ARRAY_BUFFER, buffers[turn][0]);
        glBufferData(GL_ARRAY_BUFFER, nv * sizeof(out_v[0]), out_v, GL_STREAM_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[turn][1]);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, n * sizeof(all_i[0]), all_i, GL_STREAM_DRAW);
        const char *base = NULL;
        glVertexAttribPointer(AT_POS, 4, GL_FLOAT, GL_FALSE, sizeof(out_v[0]), base);
        glVertexAttribPointer(AT_UV, 2, GL_FLOAT, GL_FALSE, sizeof(out_v[0]), base + 16);
        for (int i = 0; i < 4; i++)
            glVertexAttribPointer(AT_FOG + i, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(out_v[0]), base + 24 + 4 * i);

        for (int d = 0; d < num_draws; d++) {
            const uint32_t count = (d + 1 < num_draws ? first[d + 1] : n) - first[d];
            if (!count) continue;
            const uint32_t k0 = draws[d].key0, k1 = draws[d].key1;
            const int prg = k1 & 0xff, flags = k1 >> 8 & 0xff;
            const struct View *vw = &views[k1 >> 16];
            const struct Program *p = &programs[prg];
            if (!gl.view_known || memcmp(&gl.view.viewport, &vw->viewport, sizeof(vw->viewport)))
                glViewport(vw->viewport.x, vw->viewport.y, vw->viewport.width, vw->viewport.height);
            if (!gl.view_known || memcmp(&gl.view.scissor, &vw->scissor, sizeof(vw->scissor)))
                glScissor(vw->scissor.x, vw->scissor.y, vw->scissor.width, vw->scissor.height);
            gl.view = *vw;
            gl.view_known = true;
            gl_cap(&gl.test, GL_DEPTH_TEST, !!(flags & F_TEST));
            if (gl.mask != !!(flags & F_MASK)) { gl.mask = !!(flags & F_MASK); glDepthMask(gl.mask ? GL_TRUE : GL_FALSE); }
            gl_cap(&gl.decal, GL_POLYGON_OFFSET_FILL, !!(flags & F_DECAL));
            gl_cap(&gl.blend, GL_BLEND, !!(flags & F_BLEND));
            gl_use_program(prg);
            if (gl.attribs != p->attribs) {
                const int diff = gl.attribs < 0 ? (1 << NUM_ATTRIBS) - 1 : gl.attribs ^ p->attribs;
                for (int i = 0; i < NUM_ATTRIBS; i++) {
                    if (!(diff >> i & 1)) continue;
                    if (p->attribs >> i & 1) glEnableVertexAttribArray(i); else glDisableVertexAttribArray(i);
                }
                gl.attribs = p->attribs;
            }
            if (p->used_textures[0]) gl_texture(0, k0 & 0x3ff, k0 >> 20 & 0x1f);
            if (p->used_textures[1]) gl_texture(1, k0 >> 10 & 0x3ff, k0 >> 25 & 0x1f);
            glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, base + first[d] * sizeof(all_i[0]));
            stats.draws++;
        }
        stats.parts += num_parts;
        stats.tris += n / 3;
        stats.verts += nv;
        stats.submits++;
        stats.us_submit += e7host_time_us() - t0;
    }
    nv = ni = 0;
    num_draws = num_parts = num_views = 0;
    cur_draw = -1;
    serial++;
    dirty = true;
}

/* ---- textures --------------------------------------------------------- */

static void tex_image(GLenum format, GLenum type, int bytes, const void *data, int w, int h) {
    glPixelStorei(GL_UNPACK_ALIGNMENT, bytes);
    glTexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, format, type, data);
    stats.uploads++;
}
#define N64_16(p, i) ((uint16_t)((p)[2 * (i)] << 8 | (p)[2 * (i) + 1]))

static void upload(int tile) {
    static union { uint16_t s[16384]; uint32_t w[8192]; } buf;
    const uint8_t *src = rdp.loaded[tile].addr;
    uint32_t bytes = rdp.loaded[tile].size_bytes;
    const uint32_t line = rdp.tile.line_size_bytes ? rdp.tile.line_size_bytes : 8;
    const uint8_t fmt = rdp.tile.fmt, siz = rdp.tile.siz;
    uint32_t w = line, h = bytes / line;

    if (fmt == G_IM_FMT_RGBA && siz == G_IM_SIZ_32b) {
        w = line / 2;
        h = bytes / 2 / line;
        tex_image(GL_RGBA, GL_UNSIGNED_BYTE, 4, src, w, h);
        return;
    }
    if (bytes > 8192) bytes = 8192;      /* TMEM is 4 KB; the buffer holds twice that */
    if (siz == G_IM_SIZ_16b) w = line / 2;
    if (siz == G_IM_SIZ_4b) w = line * 2;
    if (fmt == G_IM_FMT_RGBA && siz == G_IM_SIZ_16b) {
        for (uint32_t i = 0; i < bytes / 2; i++) buf.s[i] = N64_16(src, i);   /* the N64's 5551 is GL's */
        tex_image(GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, 2, buf.s, w, h);
    } else if (fmt == G_IM_FMT_CI) {
        if (siz == G_IM_SIZ_4b)
            for (uint32_t i = 0; i < bytes; i++) {
                buf.s[2 * i] = N64_16(rdp.palette, src[i] >> 4);
                buf.s[2 * i + 1] = N64_16(rdp.palette, src[i] & 15);
            }
        else
            for (uint32_t i = 0; i < bytes; i++) buf.s[i] = N64_16(rdp.palette, src[i]);
        tex_image(GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, 2, buf.s, w, h);
    } else if (fmt == G_IM_FMT_IA && siz == G_IM_SIZ_4b) {
        static const uint8_t i3to4[8] = { 0, 2, 4, 6, 8, 11, 13, 15 };
        for (uint32_t i = 0; i < 2 * bytes; i++) {
            const uint32_t p = i & 1 ? src[i / 2] & 15 : src[i / 2] >> 4;
            buf.s[i] = i3to4[p >> 1] * 0x1110 | (p & 1 ? 15 : 0);
        }
        tex_image(GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, 2, buf.s, w, h);
    } else if (fmt == G_IM_FMT_IA && siz == G_IM_SIZ_8b) {
        for (uint32_t i = 0; i < bytes; i++) buf.s[i] = (src[i] >> 4) * 0x1110 | (src[i] & 15);
        tex_image(GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, 2, buf.s, w, h);
    } else if (fmt == G_IM_FMT_IA && siz == G_IM_SIZ_16b) {
        for (uint32_t i = 0; i < bytes / 2; i++) buf.w[i] = src[2 * i] * 0x010101u | (uint32_t)src[2 * i + 1] << 24;
        tex_image(GL_RGBA, GL_UNSIGNED_BYTE, 4, buf.w, w, h);
    } else if (fmt == G_IM_FMT_I && siz == G_IM_SIZ_4b) {
        for (uint32_t i = 0; i < 2 * bytes; i++)
            buf.s[i] = (i & 1 ? src[i / 2] & 15 : src[i / 2] >> 4) * 0x1110 | 15;
        tex_image(GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, 2, buf.s, w, h);
    } else if (fmt == G_IM_FMT_I && siz == G_IM_SIZ_8b) {
        for (uint32_t i = 0; i < bytes; i++) buf.w[i] = src[i] * 0x010101u | 0xff000000u;
        tex_image(GL_RGBA, GL_UNSIGNED_BYTE, 4, buf.w, w, h);
    } else {
        sys_fatal("unsupported texture format %u size %u", fmt, siz);
    }
}

/* false: the cache was full and has been emptied, start again */
static bool import_texture(int tile) {
    const uint8_t *addr = rdp.loaded[tile].addr;
    const uint8_t fmt = rdp.tile.fmt, siz = rdp.tile.siz;
    if (!addr) {
        if (!cur_tex[tile]) cur_tex[tile] = &textures[OVERLAY_TEX];
        return true;
    }
    struct Texture **slot = &tex_hash[((uintptr_t)addr >> 5) & (TEX_HASH - 1)];
    for (struct Texture *t = *slot; t; t = t->next)
        if (t->addr == addr && t->fmt == fmt && t->siz == siz) { cur_tex[tile] = t; return true; }
    if (num_textures == MAX_TEXTURES) {
        submit();                         /* held draws use these names */
        num_textures = 0;
        memset(tex_hash, 0, sizeof(tex_hash));
        rdp.textures_changed[0] = rdp.textures_changed[1] = true;
        return false;
    }
    struct Texture *t = &textures[num_textures++];
    t->addr = addr;
    t->fmt = fmt;
    t->siz = siz;
    t->next = *slot;
    *slot = t;
    cur_tex[tile] = t;
    gl_bind(0, t - textures);
    gl_active(0);
    upload(tile);
    return true;
}

/* ---- material --------------------------------------------------------- */

static int current_view(void) {
    for (int i = num_views - 1; i >= 0; i--)
        if (!memcmp(&views[i], &rdp.view, sizeof(rdp.view))) return i;
    views[num_views] = rdp.view;
    return num_views++;
}

static rgba_t const_color(uint8_t source) {
    return source == CC_PRIM ? rdp.prim_color : source == CC_ENV ? rdp.env_color : 0;
}

static void update_material(void) {
    if (num_draws >= MAX_DRAWS - 1 || num_parts >= MAX_PARTS - 1 || num_views >= MAX_VIEWS - 1) submit();

    bool use_alpha = (rdp.other_mode_l & (G_BL_A_MEM << 18)) == 0;
    const bool use_fog = (rdp.other_mode_l >> 30) == G_BL_CLR_FOG;
    const bool texture_edge = (rdp.other_mode_l & CVG_X_ALPHA) == CVG_X_ALPHA;
    if (texture_edge) use_alpha = true;
    uint32_t cc_id = rdp.combine_mode;    /* G_AC_DITHER: no noise on GLES */
    if (use_alpha) cc_id |= SHADER_OPT_ALPHA; else cc_id &= ~0xfff000u;
    if (use_fog) cc_id |= SHADER_OPT_FOG;
    if (texture_edge) cc_id |= SHADER_OPT_TEXTURE_EDGE;
    const struct Combiner *comb = cur_comb = lookup_combiner(cc_id);

again:
    for (int i = 0; i < 2; i++)
        if (comb->used_textures[i] && (rdp.textures_changed[i] || !cur_tex[i])) {
            if (!import_texture(i)) goto again;
            rdp.textures_changed[i] = false;
        }

    const bool linear_mode = (rdp.other_mode_h & (3U << G_MDSFT_TEXTFILT)) != G_TF_POINT;
    const uint32_t sampler = SAMPLER(configFiltering && linear_mode, rdp.tile.cms, rdp.tile.cmt);
    uint32_t key0 = 0;
    if (comb->used_textures[0]) key0 |= (uint32_t)(cur_tex[0] - textures) | sampler << 20;
    if (comb->used_textures[1]) key0 |= (uint32_t)(cur_tex[1] - textures) << 10 | sampler << 25;
    uint32_t flags = 0;
    if (rsp.geometry_mode & G_ZBUFFER) flags |= F_TEST;
    if (rdp.other_mode_l & Z_UPD) flags |= F_MASK;
    if ((rdp.other_mode_l & ZMODE_DEC) == ZMODE_DEC) flags |= F_DECAL;
    if (use_alpha) flags |= F_BLEND;
    if ((flags & (F_TEST | F_MASK | F_DECAL)) == (F_TEST | F_MASK) && (!use_alpha || texture_edge)) flags |= F_SOLID;
    const uint32_t key1 = comb->prg | flags << 8 | (uint32_t)current_view() << 16;

    if (cur_draw < 0 || draws[cur_draw].key0 != key0 || draws[cur_draw].key1 != key1) {
        close_part();
        int d = -1;
        for (int k = num_draws - 1; k >= 0; k--) {
            if (draws[k].key0 == key0 && draws[k].key1 == key1) { d = k; break; }
            if (!(flags & draws[k].key1 >> 8 & F_SOLID)) break;
        }
        parts[num_parts].start = ni;
        parts[num_parts].n = 0;
        parts[num_parts].next = -1;
        if (d < 0) {
            d = num_draws++;
            draws[d].key0 = key0;
            draws[d].key1 = key1;
            draws[d].first = num_parts;
        } else {
            parts[draws[d].last].next = num_parts;
        }
        draws[d].last = num_parts++;
        cur_draw = d;
    }

    /* how a vertex looks under this material */
    struct Plan p;
    memset(&p, 0, sizeof(p));
    if (comb->used_textures[0] || comb->used_textures[1]) {
        const uint32_t tw = (uint32_t)(rdp.tile.lrs - rdp.tile.uls + 4) / 4, th = (uint32_t)(rdp.tile.lrt - rdp.tile.ult + 4) / 4;
        const float half = linear_mode ? 0.5f : 0.0f;
        const float iw = 1.0f / tw, ih = 1.0f / th;
        p.su = iw * (1.0f / 32.0f);
        p.sv = ih * (1.0f / 32.0f);
        p.ou = (half - rdp.tile.uls * 0.25f) * iw;
        p.ov = (half - rdp.tile.ult * 0.25f) * ih;
    }
    p.fog = rdp.fog_color & 0xffffff;
    for (int j = 0; j < comb->num_inputs; j++) {
        const uint8_t c = comb->map[0][j], a = comb->map[1][j];
        if (c == CC_SHADE) p.mask[j] |= 0xffffff; else p.konst[j] |= const_color(c) & 0xffffff;
        if (!use_alpha) p.konst[j] |= 0xff000000u;
        else if (a == CC_SHADE && !use_fog) p.mask[j] |= 0xff000000u;
        else if (a == CC_SHADE) p.konst[j] |= 0xff000000u;     /* shade alpha is the fog factor */
        else p.konst[j] |= const_color(a) & 0xff000000u;
    }
    if (memcmp(&p, &plan, sizeof(p))) { plan = p; serial++; }
    dirty = false;
}

/* ---- triangles -------------------------------------------------------- */

static inline uint16_t emit(struct LoadedVertex *restrict v, const uint32_t s) {
    if (v->serial == s) return v->idx;
    struct OutVertex *restrict o = &out_v[nv];
    const rgba_t c = v->color;
    o->x = v->x; o->y = v->y; o->z = v->z; o->w = v->w;
    o->u = v->u * plan.su + plan.ou;
    o->v = v->v * plan.sv + plan.ov;
    o->fog = plan.fog | (c & 0xff000000u);
    o->in[0] = (c & plan.mask[0]) | plan.konst[0];
    o->in[1] = (c & plan.mask[1]) | plan.konst[1];
    o->in[2] = (c & plan.mask[2]) | plan.konst[2];
    v->serial = s;
    v->idx = nv;
    return nv++;
}

/* CC_LOD: a blend by distance, one value per triangle, from v1 (as gfx_pc) */
static void lod_triangle(struct LoadedVertex *v1) {
    float f = (v1->w - 3000.0f) / 3000.0f;
    f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
    const rgba_t c = (uint32_t)(f * 255.0f) * 0x01010101u;
    for (int j = 0; j < cur_comb->num_inputs; j++) {
        if (cur_comb->map[0][j] == CC_LOD) plan.konst[j] = (plan.konst[j] & 0xff000000u) | (c & 0xffffff);
        if (cur_comb->map[1][j] == CC_LOD) plan.konst[j] = (plan.konst[j] & 0xffffff) | (c & 0xff000000u);
    }
    serial++;
}

static void sp_tri1(struct LoadedVertex *v1, struct LoadedVertex *v2, struct LoadedVertex *v3) {
    if (v1->clip_rej & v2->clip_rej & v3->clip_rej) return;

    const uint32_t cull = rsp.geometry_mode & G_CULL_BOTH;
    if (cull) {
        /* the sign of the area on the screen, without dividing by w */
        const float x1 = v1->x, y1 = v1->y, x2 = v2->x, y2 = v2->y, x3 = v3->x, y3 = v3->y;
        const float cross = v2->w * (x1 * y3 - y1 * x3) - v3->w * (x1 * y2 - y1 * x2) - v1->w * (x2 * y3 - y2 * x3);
        if (cull == G_CULL_FRONT ? cross <= 0.0f : cull == G_CULL_BACK ? cross >= 0.0f : true) return;
    }
    if (nv + 3 > OUT_VERTS || ni + 3 > OUT_IDX) submit();
    if (dirty) update_material();
    if (cur_comb->lod) lod_triangle(v1);
    const uint32_t s = serial;
    uint16_t *o = out_i + ni;
    o[0] = emit(v1, s);
    o[1] = emit(v2, s);
    o[2] = emit(v3, s);
    ni += 3;
}

/* ---- matrices + vertices ---------------------------------------------- */

static void matrix_mul(float res[4][4], const float a[4][4], const float b[4][4]) {
    float tmp[4][4];
    for (int i = 0; i < 4; i++) {
        const float a0 = a[i][0], a1 = a[i][1], a2 = a[i][2], a3 = a[i][3];
        for (int j = 0; j < 4; j++)
            tmp[i][j] = a0 * b[0][j] + a1 * b[1][j] + a2 * b[2][j] + a3 * b[3][j];
    }
    memcpy(res, tmp, sizeof(tmp));
}

static void sp_matrix(uint8_t parameters, const void *addr) {
    float m[4][4];
    memcpy(m, addr, sizeof(m));
    if (parameters & G_MTX_PROJECTION) {
        if (parameters & G_MTX_LOAD) memcpy(rsp.P, m, sizeof(m));
        else matrix_mul(rsp.P, m, rsp.P);
    } else {
        if ((parameters & G_MTX_PUSH) && rsp.stack_size < 11) {
            ++rsp.stack_size;
            memcpy(rsp.stack[rsp.stack_size - 1], rsp.stack[rsp.stack_size - 2], sizeof(m));
        }
        float (*top)[4] = rsp.stack[rsp.stack_size - 1];
        if (parameters & G_MTX_LOAD) memcpy(top, m, sizeof(m));
        else matrix_mul(top, m, top);
        rsp.lights_changed = true;
    }
    rsp.mp_dirty = true;
}

static void sp_pop_matrix(uint32_t count) {
    while (count-- && rsp.stack_size > 1) --rsp.stack_size;
    rsp.mp_dirty = rsp.lights_changed = true;
}

static void normal_dir(float dx, float dy, float dz, float out[3]) {
    const float (*m)[4] = (const float (*)[4])rsp.stack[rsp.stack_size - 1];
    float l = 0;
    for (int i = 0; i < 3; i++) {
        out[i] = dx * m[i][0] + dy * m[i][1] + dz * m[i][2];
        l += out[i] * out[i];
    }
    l = l > 0 ? 1.0f / sqrtf(l) : 0;
    for (int i = 0; i < 3; i++) out[i] *= l;
}

static void update_lights(void) {
    for (int i = 0; i < rsp.num_lights - 1; i++) {
        const Light_t *l = &rsp.lights[i];
        float c[3];
        normal_dir(l->dir[0], l->dir[1], l->dir[2], c);
        for (int j = 0; j < 3; j++) rsp.light_coef[i][j] = (int32_t)(c[j] * (4194304.0f / 127.0f));
    }
    normal_dir(1, 0, 0, rsp.lookat[0]);
    normal_dir(0, 1, 0, rsp.lookat[1]);
    rsp.lights_changed = false;
}

static inline uint32_t min255(int32_t v) { return v > 255 ? 255 : v; }

static void sp_vertex(size_t n, size_t dest, const Vtx *vertices) {
    if (dest + n > MAX_VERTICES) return;
    if (rsp.mp_dirty) {
        matrix_mul(rsp.MP, (const float (*)[4])rsp.stack[rsp.stack_size - 1], (const float (*)[4])rsp.P);
        for (int i = 0; i < 4; i++) rsp.MP[i][0] *= aspect_scale;
        rsp.mp_dirty = false;
    }
    const uint32_t mode = rsp.geometry_mode;
    if ((mode & G_LIGHTING) && rsp.lights_changed) update_lights();
    const int lights = rsp.num_lights - 1;
    const uint8_t *amb = rsp.lights[lights].col;
    const float m00 = rsp.MP[0][0], m01 = rsp.MP[0][1], m02 = rsp.MP[0][2], m03 = rsp.MP[0][3];
    const float m10 = rsp.MP[1][0], m11 = rsp.MP[1][1], m12 = rsp.MP[1][2], m13 = rsp.MP[1][3];
    const float m20 = rsp.MP[2][0], m21 = rsp.MP[2][1], m22 = rsp.MP[2][2], m23 = rsp.MP[2][3];
    const float m30 = rsp.MP[3][0], m31 = rsp.MP[3][1], m32 = rsp.MP[3][2], m33 = rsp.MP[3][3];
    const float fog_mul = rsp.fog_mul, fog_offset = rsp.fog_offset;
    const int32_t ts = rsp.tex_s, tt = rsp.tex_t;

    struct LoadedVertex *d = &rsp.vtx[dest];
    for (const Vtx *vx = vertices, *end = vertices + n; vx < end; vx++, d++) {
        const Vtx_t *v = &vx->v;
        PLD(vx + 3);
        const float ox = v->ob[0], oy = v->ob[1], oz = v->ob[2];
        union { float f; int32_t i; } x, y, z, w;
        x.f = ox * m00 + oy * m10 + oz * m20 + m30;
        y.f = ox * m01 + oy * m11 + oz * m21 + m31;
        z.f = ox * m02 + oy * m12 + oz * m22 + m32;
        w.f = ox * m03 + oy * m13 + oz * m23 + m33;
        d->x = x.f; d->y = y.f; d->z = z.f; d->w = w.f;

        int32_t U = (int16_t)(v->tc[0] * ts >> 16), V = (int16_t)(v->tc[1] * tt >> 16);
        rgba_t color;
        if (mode & G_LIGHTING) {
            const signed char *nn = vx->n.n;
            int32_t r = amb[0], g = amb[1], b = amb[2];
            for (int i = 0; i < lights; i++) {
                const int32_t k = nn[0] * rsp.light_coef[i][0] + nn[1] * rsp.light_coef[i][1] + nn[2] * rsp.light_coef[i][2];
                if (k > 0) {
                    const uint8_t *c = rsp.lights[i].col;
                    r += (int32_t)((uint32_t)(k >> 2) * c[0] >> 20);
                    g += (int32_t)((uint32_t)(k >> 2) * c[1] >> 20);
                    b += (int32_t)((uint32_t)(k >> 2) * c[2] >> 20);
                }
            }
            color = min255(r) | min255(g) << 8 | min255(b) << 16;
            if (mode & G_TEXTURE_GEN) {
                const float (*la)[3] = (const float (*)[3])rsp.lookat;
                const float dotx = nn[0] * la[0][0] + nn[1] * la[0][1] + nn[2] * la[0][2];
                const float doty = nn[0] * la[1][0] + nn[1] * la[1][1] + nn[2] * la[1][2];
                U = (int16_t)(int32_t)((dotx * (1.0f / 127.0f) + 1.0f) * 0.25f * ts);
                V = (int16_t)(int32_t)((doty * (1.0f / 127.0f) + 1.0f) * 0.25f * tt);
            }
        } else {
            color = v->cn[0] | (uint32_t)v->cn[1] << 8 | (uint32_t)v->cn[2] << 16;
        }
        d->u = U;
        d->v = V;

        uint32_t rej = 0;
        if (w.i > 0) {   /* the usual case, on the bits: |x| > w and the sign of x */
            if ((x.i & 0x7fffffff) > w.i) rej |= x.i < 0 ? 1 : 2;
            if ((y.i & 0x7fffffff) > w.i) rej |= y.i < 0 ? 4 : 8;
            if ((z.i & 0x7fffffff) > w.i) rej |= z.i < 0 ? 16 : 32;
        } else {
            if (x.f < -w.f) rej |= 1;
            if (x.f > w.f) rej |= 2;
            if (y.f < -w.f) rej |= 4;
            if (y.f > w.f) rej |= 8;
            if (z.f < -w.f) rej |= 16;
            if (z.f > w.f) rej |= 32;
        }
        d->clip_rej = rej;
        d->serial = 0;

        if (mode & G_FOG) {
            const float aw = fabsf(w.f) < 0.001f ? 0.001f : w.f;
            const float winv = aw < 0.0f ? 32767.0f : 1.0f / aw;
            const int32_t f = (int32_t)(z.f * winv * fog_mul + fog_offset);
            color |= (uint32_t)(f < 0 ? 0 : f > 255 ? 255 : f) << 24;
        } else {
            color |= (uint32_t)v->cn[3] << 24;
        }
        d->color = color;
    }
}

/* ---- the other commands ------------------------------------------------ */

#define SET(field, value) do { if ((field) != (value)) { (field) = (value); dirty = true; } } while (0)

static void sp_geometry_mode(uint32_t clear, uint32_t set) {
    const uint32_t m = (rsp.geometry_mode & ~clear) | set;
    if ((m ^ rsp.geometry_mode) & G_ZBUFFER) dirty = true;
    rsp.geometry_mode = m;
}

static void set_xywh(struct XYWH *r, float x, float y, float w, float h) {
    const struct XYWH n = { x, y, w, h };
    if (memcmp(r, &n, sizeof(n))) { *r = n; dirty = true; }
}

static void sp_movemem(uint8_t index, uint8_t offset, const void *data) {
    if (index == G_MV_VIEWPORT) {
        const Vp_t *vp = data;
        const float width = 2.0f * vp->vscale[0] / 4.0f, height = 2.0f * vp->vscale[1] / 4.0f;
        const float x = (vp->vtrans[0] / 4.0f) - width / 2.0f;
        const float y = SCREEN_HEIGHT - ((vp->vtrans[1] / 4.0f) + height / 2.0f);
        set_xywh(&rdp.view.viewport, x * RATIO_X, y * RATIO_Y, width * RATIO_X, height * RATIO_Y);
#ifdef F3DEX_GBI_2
    } else if (index == G_MV_LIGHT) {
        const int i = offset / 24 - 2;      /* skip lookat */
        if (i >= 0 && i <= MAX_LIGHTS) memcpy(&rsp.lights[i], data, sizeof(Light_t));
#else
    } else if (index == G_MV_L0 || index == G_MV_L1 || index == G_MV_L2) {
        memcpy(&rsp.lights[(index - G_MV_L0) / 2], data, sizeof(Light_t));
#endif
    }
}

static void sp_moveword(uint8_t index, uint32_t data) {
    if (index == G_MW_NUMLIGHT) {
#ifdef F3DEX_GBI_2
        const uint32_t n = data / 24 + 1;   /* + ambient */
#else
        const uint32_t n = (data - 0x80000000U) / 32;
#endif
        rsp.num_lights = n < 1 ? 1 : n > MAX_LIGHTS + 1 ? MAX_LIGHTS + 1 : n;
        rsp.lights_changed = true;
    } else if (index == G_MW_FOG) {
        rsp.fog_mul = (int16_t)(data >> 16);
        rsp.fog_offset = (int16_t)data;
    }
}

static void dp_set_scissor(uint32_t ulx, uint32_t uly, uint32_t lrx, uint32_t lry) {
    set_xywh(&rdp.view.scissor, ulx / 4.0f * RATIO_X, (SCREEN_HEIGHT - lry / 4.0f) * RATIO_Y,
             (lrx - ulx) / 4.0f * RATIO_X, (lry - uly) / 4.0f * RATIO_Y);
}

static void tile_changed(void) { rdp.textures_changed[0] = rdp.textures_changed[1] = dirty = true; }

static void dp_set_tile(uint8_t fmt, uint32_t siz, uint32_t line, uint32_t tmem, uint8_t tile, uint32_t cmt, uint32_t cms) {
    if (tile == G_TX_RENDERTILE) {
        line *= 8;
        if (rdp.tile.fmt != fmt || rdp.tile.siz != siz || rdp.tile.line_size_bytes != line) {
            rdp.tile.fmt = fmt;
            rdp.tile.siz = siz;
            rdp.tile.line_size_bytes = line;
            tile_changed();
        }
        SET(rdp.tile.cms, cms);
        SET(rdp.tile.cmt, cmt);
    } else if (tile == G_TX_LOADTILE) {
        rdp.to_load.tile_number = (tmem / 256) & 1;
    }
}

static void dp_set_tile_size(uint8_t tile, uint16_t uls, uint16_t ult, uint16_t lrs, uint16_t lrt) {
    if (tile != G_TX_RENDERTILE) return;
    SET(rdp.tile.uls, uls);
    SET(rdp.tile.ult, ult);
    SET(rdp.tile.lrs, lrs);
    SET(rdp.tile.lrt, lrt);
}

static void dp_loaded(uint32_t size_bytes) {
    const int i = rdp.to_load.tile_number;
    if (rdp.loaded[i].addr == rdp.to_load.addr && rdp.loaded[i].size_bytes == size_bytes) return;
    rdp.loaded[i].addr = rdp.to_load.addr;
    rdp.loaded[i].size_bytes = size_bytes;
    rdp.textures_changed[i] = dirty = true;
}
static uint32_t word_shift(void) {
    return rdp.to_load.siz == G_IM_SIZ_16b ? 1 : rdp.to_load.siz == G_IM_SIZ_32b ? 2 : 0;
}
static void dp_load_block(uint8_t tile, uint32_t lrs) {
    if (tile != 1) dp_loaded((lrs + 1) << word_shift());
}
static void dp_load_tile(uint8_t tile, uint32_t uls, uint32_t ult, uint32_t lrs, uint32_t lrt) {
    if (tile == 1) return;
    dp_loaded((((lrs >> G_TEXTURE_IMAGE_FRAC) + 1) * ((lrt >> G_TEXTURE_IMAGE_FRAC) + 1)) << word_shift());
    dp_set_tile_size(G_TX_RENDERTILE, uls, ult, lrs, lrt);
}

static uint32_t comb_component(uint32_t v) {
    switch (v) {
        case G_CCMUX_TEXEL0: return CC_TEXEL0;
        case G_CCMUX_TEXEL1: return CC_TEXEL1;
        case G_CCMUX_PRIMITIVE: return CC_PRIM;
        case G_CCMUX_SHADE: return CC_SHADE;
        case G_CCMUX_ENVIRONMENT: return CC_ENV;
        case G_CCMUX_TEXEL0_ALPHA: return CC_TEXEL0A;
        case G_CCMUX_LOD_FRACTION: return CC_LOD;
        default: return CC_0;
    }
}
static uint32_t color_comb(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    return comb_component(a) | comb_component(b) << 3 | comb_component(c) << 6 | comb_component(d) << 9;
}
static void dp_set_combine_mode(uint32_t rgb, uint32_t alpha) { SET(rdp.combine_mode, rgb | alpha << 12); }

static void dp_set_fill_color(uint32_t packed) {
    const uint32_t r = packed >> 11 & 31, g = packed >> 6 & 31, b = packed >> 1 & 31;
    rdp.fill_color = RGBA(r * 255 / 31, g * 255 / 31, b * 255 / 31, packed & 1 ? 255 : 0);
}

static void draw_rectangle(int32_t ulx, int32_t uly, int32_t lrx, int32_t lry) {
    const uint32_t saved_mode_h = rdp.other_mode_h, saved_geometry = rsp.geometry_mode;
    const struct XYWH saved_viewport = rdp.view.viewport;
    if ((saved_mode_h & (3U << G_MDSFT_CYCLETYPE)) == G_CYC_COPY)
        SET(rdp.other_mode_h, (saved_mode_h & ~(3U << G_MDSFT_TEXTFILT)) | G_TF_POINT);

    const float x0 = (ulx / (4.0f * (SCREEN_WIDTH / 2)) - 1.0f) * aspect_scale;
    const float x1 = (lrx / (4.0f * (SCREEN_WIDTH / 2)) - 1.0f) * aspect_scale;
    const float y0 = -(uly / (4.0f * (SCREEN_HEIGHT / 2))) + 1.0f;
    const float y1 = -(lry / (4.0f * (SCREEN_HEIGHT / 2))) + 1.0f;
    struct LoadedVertex *v = &rsp.vtx[MAX_VERTICES];   /* ul, ll, lr, ur */
    v[0].x = v[1].x = x0;
    v[2].x = v[3].x = x1;
    v[0].y = v[3].y = y0;
    v[1].y = v[2].y = y1;
    for (int i = 0; i < 4; i++) {
        v[i].z = -1.0f;
        v[i].w = 1.0f;
        v[i].serial = 0;
        v[i].clip_rej = 0;
    }
    /* rectangles do not go through the viewport */
    set_xywh(&rdp.view.viewport, 0, 0, gfx_current_dimensions.width, gfx_current_dimensions.height);
    sp_geometry_mode(~0u, 0);
    sp_tri1(&v[0], &v[1], &v[3]);
    sp_tri1(&v[1], &v[2], &v[3]);
    sp_geometry_mode(~0u, saved_geometry);
    if (memcmp(&rdp.view.viewport, &saved_viewport, sizeof(saved_viewport))) { rdp.view.viewport = saved_viewport; dirty = true; }
    SET(rdp.other_mode_h, saved_mode_h);
}

static void dp_texture_rectangle(int32_t ulx, int32_t uly, int32_t lrx, int32_t lry, int16_t uls, int16_t ult, int16_t dsdx, int16_t dtdy, bool flip) {
    const uint32_t saved_combine = rdp.combine_mode;
    if ((rdp.other_mode_h & (3U << G_MDSFT_CYCLETYPE)) == G_CYC_COPY) {
        dsdx >>= 2;                       /* 4 texels a step in copy mode */
        dp_set_combine_mode(color_comb(0, 0, 0, G_CCMUX_TEXEL0), color_comb(0, 0, 0, G_ACMUX_TEXEL0));
        lrx += 1 << 2;                    /* one more pixel at each edge */
        lry += 1 << 2;
    }
    if (flip) { dsdx = -dsdx; dtdy = -dtdy; }
    const int16_t width = !flip ? lrx - ulx : lry - uly;
    const int16_t height = !flip ? lry - uly : lrx - ulx;
    const float lrs = ((uls << 7) + dsdx * width) >> 7;
    const float lrt = ((ult << 7) + dtdy * height) >> 7;
    struct LoadedVertex *v = &rsp.vtx[MAX_VERTICES];
    v[0].u = uls; v[0].v = ult;
    v[2].u = lrs; v[2].v = lrt;
    v[1].u = !flip ? uls : lrs; v[1].v = !flip ? lrt : ult;
    v[3].u = !flip ? lrs : uls; v[3].v = !flip ? ult : lrt;
    draw_rectangle(ulx, uly, lrx, lry);
    SET(rdp.combine_mode, saved_combine);
}

static void dp_fill_rectangle(int32_t ulx, int32_t uly, int32_t lrx, int32_t lry) {
    if (rdp.color_image_address == rdp.z_buf_address) return;   /* glClear did it */
    const uint32_t mode = rdp.other_mode_h & (3U << G_MDSFT_CYCLETYPE);
    if (mode == G_CYC_COPY || mode == G_CYC_FILL) { lrx += 1 << 2; lry += 1 << 2; }
    for (int i = 0; i < 4; i++) rsp.vtx[MAX_VERTICES + i].color = rdp.fill_color;
    const uint32_t saved_combine = rdp.combine_mode;
    dp_set_combine_mode(color_comb(0, 0, 0, G_CCMUX_SHADE), color_comb(0, 0, 0, G_ACMUX_SHADE));
    draw_rectangle(ulx, uly, lrx, lry);
    SET(rdp.combine_mode, saved_combine);
}

static inline uint32_t mode_bits(uint32_t old, uint32_t shift, uint32_t bits, uint32_t value) {
    const uint32_t mask = (bits >= 32 ? ~0u : (1u << bits) - 1) << shift;
    return (old & ~mask) | value;
}

#define C0(pos, width) ((uint32_t)(cmd->words.w0 >> (pos)) & ((1U << (width)) - 1))
#define C1(pos, width) ((uint32_t)(cmd->words.w1 >> (pos)) & ((1U << (width)) - 1))
#define ADDR ((void *)cmd->words.w1)
#define W1 ((uint32_t)cmd->words.w1)
#define VTX(i) (&rsp.vtx[(i) & (MAX_VERTICES - 1)])

static void run_dl(const Gfx *cmd) {
    for (;; ++cmd) {
        PLD(cmd + 8);
        const uint32_t w0 = cmd->words.w0;
        switch (w0 >> 24) {
            case (uint8_t)G_TRI1:
#ifdef F3DEX_GBI_2
                sp_tri1(VTX(C0(17, 7)), VTX(C0(9, 7)), VTX(C0(1, 7)));
#elif defined(F3DEX_GBI) || defined(F3DLP_GBI)
                sp_tri1(VTX(C1(17, 7)), VTX(C1(9, 7)), VTX(C1(1, 7)));
#else
                sp_tri1(VTX(C1(16, 8) / 10), VTX(C1(8, 8) / 10), VTX(C1(0, 8) / 10));
#endif
                break;
#if defined(F3DEX_GBI) || defined(F3DLP_GBI)
            case (uint8_t)G_TRI2:
                sp_tri1(VTX(C0(17, 7)), VTX(C0(9, 7)), VTX(C0(1, 7)));
                sp_tri1(VTX(C1(17, 7)), VTX(C1(9, 7)), VTX(C1(1, 7)));
                break;
#endif
            case G_VTX:
#ifdef F3DEX_GBI_2
                sp_vertex(C0(12, 8), C0(1, 7) - C0(12, 8), ADDR);
#elif defined(F3DEX_GBI) || defined(F3DLP_GBI)
                sp_vertex(C0(10, 6), C0(16, 8) / 2, ADDR);
#else
                sp_vertex(C0(0, 16) / sizeof(Vtx), C0(16, 4), ADDR);
#endif
                break;
            case G_DL:
                if (C0(16, 1) == 0) run_dl(ADDR);
                else cmd = (const Gfx *)ADDR - 1;
                break;
            case (uint8_t)G_ENDDL:
                return;
            case G_MTX:
#ifdef F3DEX_GBI_2
                sp_matrix(C0(0, 8) ^ G_MTX_PUSH, ADDR);
#else
                sp_matrix(C0(16, 8), ADDR);
#endif
                break;
            case (uint8_t)G_POPMTX:
#ifdef F3DEX_GBI_2
                sp_pop_matrix(W1 / 64);
#else
                sp_pop_matrix(1);
#endif
                break;
            case G_MOVEMEM:
#ifdef F3DEX_GBI_2
                sp_movemem(C0(0, 8), C0(8, 8) * 8, ADDR);
#else
                sp_movemem(C0(16, 8), 0, ADDR);
#endif
                break;
            case (uint8_t)G_MOVEWORD:
#ifdef F3DEX_GBI_2
                sp_moveword(C0(16, 8), W1);
#else
                sp_moveword(C0(0, 8), W1);
#endif
                break;
            case (uint8_t)G_TEXTURE:
                rsp.tex_s = C1(16, 16);
                rsp.tex_t = C1(0, 16);
                break;
#ifdef F3DEX_GBI_2
            case G_GEOMETRYMODE:
                sp_geometry_mode(~C0(0, 24), W1);
                break;
#else
            case (uint8_t)G_SETGEOMETRYMODE:
                sp_geometry_mode(0, W1);
                break;
            case (uint8_t)G_CLEARGEOMETRYMODE:
                sp_geometry_mode(W1, 0);
                break;
#endif
            case (uint8_t)G_SETOTHERMODE_L:
#ifdef F3DEX_GBI_2
                SET(rdp.other_mode_l, mode_bits(rdp.other_mode_l, 31 - C0(8, 8) - C0(0, 8), C0(0, 8) + 1, W1));
#else
                SET(rdp.other_mode_l, mode_bits(rdp.other_mode_l, C0(8, 8), C0(0, 8), W1));
#endif
                break;
            case (uint8_t)G_SETOTHERMODE_H:
#ifdef F3DEX_GBI_2
                SET(rdp.other_mode_h, mode_bits(rdp.other_mode_h, 31 - C0(8, 8) - C0(0, 8), C0(0, 8) + 1, W1));
#else
                SET(rdp.other_mode_h, mode_bits(rdp.other_mode_h, C0(8, 8), C0(0, 8), W1));
#endif
                break;
            case G_SETTIMG:
                rdp.to_load.addr = ADDR;
                rdp.to_load.siz = C0(19, 2);
                break;
            case G_LOADBLOCK:
                dp_load_block(C1(24, 3), C1(12, 12));
                break;
            case G_LOADTILE:
                dp_load_tile(C1(24, 3), C0(12, 12), C0(0, 12), C1(12, 12), C1(0, 12));
                break;
            case G_SETTILE:
                dp_set_tile(C0(21, 3), C0(19, 2), C0(9, 9), C0(0, 9), C1(24, 3), C1(18, 2), C1(8, 2));
                break;
            case G_SETTILESIZE:
                dp_set_tile_size(C1(24, 3), C0(12, 12), C0(0, 12), C1(12, 12), C1(0, 12));
                break;
            case G_LOADTLUT:
                rdp.palette = rdp.to_load.addr;
                break;
            case G_SETENVCOLOR:
                SET(rdp.env_color, RGBA(C1(24, 8), C1(16, 8), C1(8, 8), C1(0, 8)));
                break;
            case G_SETPRIMCOLOR:
                SET(rdp.prim_color, RGBA(C1(24, 8), C1(16, 8), C1(8, 8), C1(0, 8)));
                break;
            case G_SETFOGCOLOR:
                SET(rdp.fog_color, RGBA(C1(24, 8), C1(16, 8), C1(8, 8), C1(0, 8)));
                break;
            case G_SETFILLCOLOR:
                dp_set_fill_color(W1);
                break;
            case G_SETCOMBINE:
                dp_set_combine_mode(color_comb(C0(20, 4), C1(28, 4), C0(15, 5), C1(15, 3)),
                                    color_comb(C0(12, 3), C1(12, 3), C0(9, 3), C1(9, 3)));
                break;
            case G_TEXRECT:
            case G_TEXRECTFLIP: {
#ifdef F3DEX_GBI_2E
                const int32_t lrx = (int32_t)(C0(0, 24) << 8) >> 8, lry = (int32_t)(C1(0, 24) << 8) >> 8;
                ++cmd;
                const int32_t ulx = (int32_t)(C0(0, 24) << 8) >> 8, uly = (int32_t)(C1(0, 24) << 8) >> 8;
                ++cmd;
                const uint32_t uls = C0(16, 16), ult = C0(0, 16), dsdx = C1(16, 16), dtdy = C1(0, 16);
#else
                const int32_t lrx = C0(12, 12), lry = C0(0, 12), ulx = C1(12, 12), uly = C1(0, 12);
                ++cmd;
                const uint32_t uls = C1(16, 16), ult = C1(0, 16);
                ++cmd;
                const uint32_t dsdx = C1(16, 16), dtdy = C1(0, 16);
#endif
                dp_texture_rectangle(ulx, uly, lrx, lry, uls, ult, dsdx, dtdy, w0 >> 24 == G_TEXRECTFLIP);
                break;
            }
            case G_FILLRECT: {
#ifdef F3DEX_GBI_2E
                const int32_t lrx = (int32_t)(C0(0, 24) << 8) >> 8, lry = (int32_t)(C1(0, 24) << 8) >> 8;
                ++cmd;
                dp_fill_rectangle((int32_t)(C0(0, 24) << 8) >> 8, (int32_t)(C1(0, 24) << 8) >> 8, lrx, lry);
#else
                dp_fill_rectangle(C1(12, 12), C1(0, 12), C0(12, 12), C0(0, 12));
#endif
                break;
            }
            case G_SETSCISSOR:
                dp_set_scissor(C0(12, 12), C0(0, 12), C1(12, 12), C1(0, 12));
                break;
            case G_SETZIMG:
                rdp.z_buf_address = ADDR;
                break;
            case G_SETCIMG:
                rdp.color_image_address = ADDR;
                break;
        }
    }
}

/* ---- overlay ----------------------------------------------------------- */

static int overlay_w = 1, overlay_h = 1;
static bool overlay_open;

void gfx_e7_overlay_texture(const uint32_t *rgba, int w, int h) {
    submit();                             /* it may be in use */
    gl_bind(0, OVERLAY_TEX);
    gl_active(0);
    tex_image(GL_RGBA, GL_UNSIGNED_BYTE, 4, rgba, w, h);
    overlay_w = w;
    overlay_h = h;
}

void gfx_e7_overlay_quad(float x, float y, float w, float h, float u, float v, float uw, float vh) {
    if (nv + 4 > OUT_VERTS || ni + 6 > OUT_IDX || num_draws >= MAX_DRAWS - 1 || num_parts >= MAX_PARTS - 1 || num_views >= MAX_VIEWS - 1) {
        submit();
        overlay_open = false;
    }
    if (!overlay_open) {
        const uint32_t t0 = color_comb(0, 0, 0, G_CCMUX_TEXEL0);
        const struct Combiner *comb = lookup_combiner(t0 | t0 << 12 | SHADER_OPT_ALPHA);
        close_part();
        const struct XYWH full = { 0, 0, gfx_current_dimensions.width, gfx_current_dimensions.height };
        rdp.view.viewport = rdp.view.scissor = full;
        cur_draw = num_draws++;
        draws[cur_draw].key0 = OVERLAY_TEX | SAMPLER(1, G_TX_CLAMP, G_TX_CLAMP) << 20;
        draws[cur_draw].key1 = comb->prg | F_BLEND << 8 | (uint32_t)current_view() << 16;
        draws[cur_draw].first = draws[cur_draw].last = num_parts;
        parts[num_parts].start = ni;
        parts[num_parts].n = 0;
        parts[num_parts++].next = -1;
        overlay_open = true;
    }
    const float sx = 2.0f / gfx_current_dimensions.width, sy = 2.0f / gfx_current_dimensions.height;
    const float tx = 1.0f / overlay_w, ty = 1.0f / overlay_h;
    for (int i = 0; i < 4; i++) {
        const int r = i & 1, b = i >> 1;
        struct OutVertex *o = &out_v[nv + i];
        memset(o, 0, sizeof(*o));
        o->x = (x + (r ? w : 0)) * sx - 1.0f;
        o->y = 1.0f - (y + (b ? h : 0)) * sy;
        o->w = 1.0f;
        o->u = (u + (r ? uw : 0)) * tx;
        o->v = (v + (b ? vh : 0)) * ty;
    }
    static const uint8_t quad[6] = { 0, 2, 1, 1, 2, 3 };
    for (int i = 0; i < 6; i++) out_i[ni++] = nv + quad[i];
    nv += 4;
}

void gfx_e7_foreign_begin(void) { submit(); }
void gfx_e7_foreign_end(void) { gl_forget(); }

/* ---- frame ------------------------------------------------------------- */

void gfx_get_dimensions(uint32_t *width, uint32_t *height) { gfx_wapi->get_dimensions(width, height); }

struct GfxRenderingAPI *gfx_get_current_rendering_api(void) { return NULL; }

void gfx_reset_rendering_state(void) { }   /* gfx_pc's; see gfx_e7_foreign_end */

void gfx_init(struct GfxWindowManagerAPI *wapi, struct GfxRenderingAPI *rapi, const char *window_title) {
    (void)rapi;
    gfx_wapi = wapi;
    gfx_wapi->init(window_title);
    gl_forget();
    glGenBuffers(6, &buffers[0][0]);
    for (int i = 0; i <= MAX_TEXTURES; i++) {
        glGenTextures(1, &textures[i].name);
        textures[i].sampler = 0xff;
    }
    static const uint32_t white = 0xffffffff;
    gfx_e7_overlay_texture(&white, 1, 1);
    glDepthFunc(GL_LEQUAL);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glPolygonOffset(-2, -2);

    /* the programs of a 120 star run (gfx_pc.c), without the noise variants:
     * the phone needs 50-70 ms to compile one */
    static const uint32_t seeds[] = {
        0x01200200, 0x00000045, 0x00000200, 0x01200a00, 0x00000a00, 0x01a00045, 0x00000551, 0x01045045,
        0x05a00a00, 0x01200045, 0x05045045, 0x01045a00, 0x01a00a00, 0x0000038d, 0x01081081, 0x0120038d,
        0x03200045, 0x03200a00, 0x01a00a6f, 0x01141045, 0x07a00a00, 0x05200200, 0x03200200,
    };
    for (size_t i = 0; i < sizeof(seeds) / sizeof(seeds[0]); i++) lookup_program(seeds[i]);
}

void gfx_start_frame(void) {
    gfx_wapi->handle_events();
    gfx_wapi->get_dimensions(&gfx_current_dimensions.width, &gfx_current_dimensions.height);
    if (gfx_current_dimensions.height == 0) gfx_current_dimensions.height = 1;
    gfx_current_dimensions.aspect_ratio = (float)gfx_current_dimensions.width / (float)gfx_current_dimensions.height;
    aspect_scale = (4.0f / 3.0f) / gfx_current_dimensions.aspect_ratio;
}

void gfx_run(Gfx *commands) {
    if (!gfx_wapi->start_frame()) {       /* running late: this one is not drawn */
        dropped_frame = true;
        return;
    }
    dropped_frame = false;

    rsp.stack_size = 1;
    rsp.num_lights = 2;
    rsp.lights_changed = rsp.mp_dirty = dirty = true;

    const uint32_t t0 = e7host_time_us(), s0 = stats.us_submit;
    glDisable(GL_SCISSOR_TEST);
    if (gl.mask != 1) { glDepthMask(GL_TRUE); gl.mask = 1; }
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);

    run_dl(commands);
    overlay_open = false;
    gfx_wapi->swap_buffers_begin();       /* the touch buttons join the frame */
    submit();
    stats.us_list += e7host_time_us() - t0 - (stats.us_submit - s0);
    stats.frames++;
}

void gfx_end_frame(void) {
    if (!dropped_frame) gfx_wapi->swap_buffers_end();
}

void gfx_shutdown(void) {
    if (gfx_wapi && gfx_wapi->shutdown) gfx_wapi->shutdown();
    gfx_wapi = NULL;
}

void gfx_e7_take_stats(struct GfxE7Stats *out) {
    *out = stats;
    memset(&stats, 0, sizeof(stats));
}

#endif /* E7_RENDERER */
