#ifndef GFX_COUNT_H
#define GFX_COUNT_H

#include <stdint.h>

struct GfxCounters {
    uint64_t draw_calls, triangles, vbo_bytes;
    uint64_t tex_uploads, tex_upload_bytes, tex_resident_bytes, texture_binds;
    uint64_t shader_compiles, shader_switches, state_changes;
};

extern struct GfxCounters gfx_counters, gfx_totals;
extern struct GfxRenderingAPI gfx_count_api;
void gfx_count_next_frame(void);

/* Instruction-count markers for the QEMU plugin (games/sm64/prof/e7insn.c).
 * Empty and never inlined: the plugin watches their entry addresses. */
void e7prof_mark_frame(void);
void e7prof_mark_gfx_begin(void);
void e7prof_mark_gfx_end(void);
void e7prof_mark_audio_begin(void);
void e7prof_mark_audio_end(void);

#endif
