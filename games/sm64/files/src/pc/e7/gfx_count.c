/*
 * Profiling renderer for the E7 port: implements GfxRenderingAPI without a
 * GPU and counts the work the real GLES2 backend would submit, per frame.
 * Selected with RENDER_API=COUNT (TARGET_E7PROF builds).
 */
#ifdef RAPI_COUNT

#include <stdlib.h>
#include <string.h>
#include "../gfx/gfx_rendering_api.h"
#include "../gfx/gfx_cc.h"
#include "gfx_count.h"

struct ShaderProgram {
    uint32_t shader_id;
    uint8_t num_inputs;
    bool used_textures[2];
};

#define MAX_SHADERS 256
static struct ShaderProgram shaders[MAX_SHADERS];
static int num_shaders;

#define MAX_TEX 16384
static uint32_t tex_bytes[MAX_TEX];  /* last upload size per texture id */
static uint32_t num_tex, bound_tex;

struct GfxCounters gfx_counters;   /* this frame */
struct GfxCounters gfx_totals;     /* since start */

static bool c_z_is_from_0_to_1(void) { return false; }

static void c_unload_shader(struct ShaderProgram *p) { (void)p; }
static void c_load_shader(struct ShaderProgram *p) { (void)p; gfx_counters.shader_switches++; }

static struct ShaderProgram *c_create_and_load_new_shader(uint32_t id) {
    if (num_shaders >= MAX_SHADERS) abort();
    struct CCFeatures f;
    gfx_cc_get_features(id, &f);
    struct ShaderProgram *p = &shaders[num_shaders++];
    p->shader_id = id;
    p->num_inputs = f.num_inputs;
    p->used_textures[0] = f.used_textures[0];
    p->used_textures[1] = f.used_textures[1];
    gfx_counters.shader_compiles++;
    gfx_counters.shader_switches++;
    return p;
}

static struct ShaderProgram *c_lookup_shader(uint32_t id) {
    for (int i = 0; i < num_shaders; i++)
        if (shaders[i].shader_id == id) return &shaders[i];
    return NULL;
}

static void c_shader_get_info(struct ShaderProgram *p, uint8_t *n, bool used[2]) {
    *n = p->num_inputs; used[0] = p->used_textures[0]; used[1] = p->used_textures[1];
}

static uint32_t c_new_texture(void) {
    if (num_tex + 1 >= MAX_TEX) abort();
    return ++num_tex;
}

static void c_select_texture(int tile, uint32_t id) { (void)tile; bound_tex = id; gfx_counters.texture_binds++; }

static void c_upload_texture(const uint8_t *buf, int w, int h) {
    (void)buf;
    const uint32_t bytes = (uint32_t)w * h * 4;  /* gfx_pc always uploads RGBA8888 */
    gfx_counters.tex_uploads++;
    gfx_counters.tex_upload_bytes += bytes;
    if (bound_tex < MAX_TEX) {
        gfx_counters.tex_resident_bytes += bytes - tex_bytes[bound_tex];
        tex_bytes[bound_tex] = bytes;
    }
}

static void c_set_sampler_parameters(int s, bool lin, uint32_t cms, uint32_t cmt) { (void)s; (void)lin; (void)cms; (void)cmt; gfx_counters.state_changes++; }
static void c_set_depth_test(bool b) { (void)b; gfx_counters.state_changes++; }
static void c_set_depth_mask(bool b) { (void)b; gfx_counters.state_changes++; }
static void c_set_zmode_decal(bool b) { (void)b; gfx_counters.state_changes++; }
static void c_set_viewport(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; gfx_counters.state_changes++; }
static void c_set_scissor(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; gfx_counters.state_changes++; }
static void c_set_use_alpha(bool b) { (void)b; gfx_counters.state_changes++; }

static void c_draw_triangles(float buf[], size_t len, size_t tris) {
    (void)buf;
    gfx_counters.draw_calls++;
    gfx_counters.triangles += tris;
    gfx_counters.vbo_bytes += len * sizeof(float);   /* glBufferData per draw */
}

static void c_init(void) { }
static void c_on_resize(void) { }
static void c_start_frame(void) { }
static void c_end_frame(void) { }
static void c_finish_render(void) { }
static void c_shutdown(void) { }

/* called by the profiling host once per frame */
void gfx_count_next_frame(void) {
    const uint64_t resident = gfx_counters.tex_resident_bytes;
    gfx_totals.draw_calls += gfx_counters.draw_calls;
    gfx_totals.triangles += gfx_counters.triangles;
    gfx_totals.vbo_bytes += gfx_counters.vbo_bytes;
    gfx_totals.tex_uploads += gfx_counters.tex_uploads;
    gfx_totals.tex_upload_bytes += gfx_counters.tex_upload_bytes;
    gfx_totals.shader_compiles += gfx_counters.shader_compiles;
    memset(&gfx_counters, 0, sizeof(gfx_counters));
    gfx_counters.tex_resident_bytes = resident;   /* this one is a level, not a rate */
    gfx_totals.tex_resident_bytes = resident;
}

struct GfxRenderingAPI gfx_count_api = {
    c_z_is_from_0_to_1, c_unload_shader, c_load_shader, c_create_and_load_new_shader,
    c_lookup_shader, c_shader_get_info, c_new_texture, c_select_texture, c_upload_texture,
    c_set_sampler_parameters, c_set_depth_test, c_set_depth_mask, c_set_zmode_decal,
    c_set_viewport, c_set_scissor, c_set_use_alpha, c_draw_triangles, c_init, c_on_resize,
    c_start_frame, c_end_frame, c_finish_render, c_shutdown,
};

#endif /* RAPI_COUNT */
