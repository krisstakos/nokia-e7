/*
 * Headless profiling host for the E7 port (TARGET_E7PROF build).
 *
 * Implements e7_host.h without a window, GPU or sound card, runs the game for
 * N frames with no input (title screen -> attract-mode demos in several
 * levels) and writes one CSV line per frame: GPU workload from the counting
 * renderer, heap and main-pool use, and the current level.
 * Runs under qemu-arm -cpu arm1136 with games/sm64/prof/e7insn.c, which
 * counts instructions between the e7prof_mark_* calls.
 *
 *   sm64prof <frames> <out.csv>
 * Environment: see host_common.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <malloc.h>
#include <sys/stat.h>

#include "e7_host.h"
#include "gfx_count.h"
#ifdef PROF_NEW
#include "gfx_e7.h"
void glGetShaderiv(unsigned s, unsigned p, int *v) { (void)s; (void)p; *v = 1; }
void glGetProgramiv(unsigned s, unsigned p, int *v) { (void)s; (void)p; *v = 1; }
unsigned long gl_calls;
struct GfxCounters gfx_counters;
#endif

extern uint32_t main_pool_available(void);
extern int16_t gCurrLevelNum;
extern int16_t gCurrAreaIndex;

#include "host_common.h"
void e7host_swap_buffers(void) { }

/* distinct bodies so -fipa-icf can't fold them into one address */
static volatile unsigned mark_hits[5];
__attribute__((noinline, noipa)) void e7prof_mark_frame(void)       { mark_hits[0]++; }
__attribute__((noinline, noipa)) void e7prof_mark_gfx_begin(void)   { mark_hits[1]++; }
__attribute__((noinline, noipa)) void e7prof_mark_gfx_end(void)     { mark_hits[2]++; }
__attribute__((noinline, noipa)) void e7prof_mark_audio_begin(void) { mark_hits[3]++; }
__attribute__((noinline, noipa)) void e7prof_mark_audio_end(void)   { mark_hits[4]++; }

int main(int argc, char **argv) {
    const long frames = argc > 1 ? atol(argv[1]) : 3000;
    FILE *out = fopen(argc > 2 ? argv[2] : "frames.csv", "w");
    if (!out) { perror("csv"); return 1; }
    mkdir("/tmp/sm64prof", 0755);

    host_start();
    static char arg0[] = "sm64prof";
    static char *gargv[] = { arg0, NULL };
    sm64_init(1, gargv);

    fprintf(out, "frame,level,area,draw_calls,triangles,vbo_bytes,tex_uploads,tex_upload_bytes,"
                 "tex_resident_bytes,shader_switches,state_changes,heap_bytes,pool_free\n");
    for (frame = 0; frame < (uint64_t)frames; frame++) {
        host_before_frame();
        sm64_frame();
#ifdef PROF_NEW
        struct GfxE7Stats st;
        gfx_e7_take_stats(&st);
        memset(&gfx_counters, 0, sizeof(gfx_counters));
        gfx_counters.draw_calls = st.draws;
        gfx_counters.triangles = st.tris;
        gfx_counters.vbo_bytes = st.verts * 40 + st.tris * 6;
        gfx_counters.tex_uploads = st.uploads;
        gfx_counters.state_changes = gl_calls;
        gfx_counters.shader_switches = st.parts;
        gl_calls = 0;
#endif
        const struct mallinfo2 mi = mallinfo2();
        const struct GfxCounters *c = &gfx_counters;
        fprintf(out, "%llu,%d,%d,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%zu,%u\n",
                (unsigned long long)frame, gCurrLevelNum, gCurrAreaIndex,
                (unsigned long long)c->draw_calls, (unsigned long long)c->triangles,
                (unsigned long long)c->vbo_bytes, (unsigned long long)c->tex_uploads,
                (unsigned long long)c->tex_upload_bytes, (unsigned long long)c->tex_resident_bytes,
                (unsigned long long)c->shader_switches, (unsigned long long)c->state_changes,
                mi.uordblks + mi.hblkhd, main_pool_available());
#ifndef PROF_NEW
        gfx_count_next_frame();
#endif
    }
    e7prof_mark_frame();   /* closes the last frame for the plugin */
    fclose(out);
    sm64_shutdown();
    return 0;
}
