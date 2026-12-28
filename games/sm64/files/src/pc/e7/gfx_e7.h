/* Nokia E7 renderer (gfx_e7.c): what the touch overlay and the frontend use. */
#ifndef GFX_E7_H
#define GFX_E7_H

#include <stdint.h>
#include <stdbool.h>

/* The overlay's texture: 32-bit RGBA, straight alpha, drawn 1:1. */
void gfx_e7_overlay_texture(const uint32_t *rgba, int w, int h);
/* One quad of it, in pixels from the top left; goes out with the frame's own
 * buffer as one more draw. Only between the display list and the swap. */
void gfx_e7_overlay_quad(float x, float y, float w, float h, float u, float v, float uw, float vh);

/* For code that makes its own GL calls after the display list (the layout
 * editor): draws what is held first / forgets the GL state afterwards. */
void gfx_e7_foreign_begin(void);
void gfx_e7_foreign_end(void);

/* counters since the last call of gfx_e7_take_stats, for perf.log */
struct GfxE7Stats {
    uint32_t frames, draws, parts, tris, verts, uploads, shaders, submits;
    uint32_t us_list, us_submit;    /* display list; GL calls */
};
void gfx_e7_take_stats(struct GfxE7Stats *out);

#endif
