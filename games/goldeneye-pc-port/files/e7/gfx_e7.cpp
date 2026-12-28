/*
 * fast3d window backend for the Nokia E7 (replaces port/fast3d/gfx_sdl2.cpp,
 * which the E7 build leaves out). The Qt frontend owns the full-screen GLES2
 * surface and the event loop, and renders the queued frames on its own (main)
 * thread (portRenderWorkerPoll), so the context is always current where fast3d
 * draws: the make-current/release hooks are no-ops.
 *
 * The object keeps the SDL backend's external names (gfx_sdl, gfx_sdl_*,
 * gfx_pre_swap_hook) because port/src/video.c refers to the window backend by
 * them.
 */
#include <stdint.h>
#include <stdbool.h>

#include "gfx_window_manager_api.h"
#include "e7_frontend.h"

extern "C" void sysLogPrintf(int level, const char *fmt, ...);
extern "C" uint64_t sysGetMicroseconds(void);
/* what the end of the frames cost since the last perf line, in us: waiting for
 * the GPU (perfgl.on only), the touch overlay, eglSwapBuffers */
extern "C" { uint64_t e7PresentUs[3]; void e7GpuFinish(void); int e7GlTimed(void); }

namespace {
uint32_t s_w = 640, s_h = 360;
int s_targetFps;
double s_prevMs;

void e7_init(const struct GfxWindowInitSettings *) {
    e7fe_render_size(&s_w, &s_h);
    s_prevMs = e7fe_now_ms();
    sysLogPrintf(3, "gfx_e7: %ux%u GLES2 surface (Qt)", (unsigned)s_w, (unsigned)s_h);
}
void e7_close(void) {}
int e7_get_display_mode(int modenum, int *w, int *h) {
    if (modenum != 0) return 0;
    *w = (int)s_w; *h = (int)s_h; return 1;
}
int e7_get_current_display_mode(int *w, int *h) { return e7_get_display_mode(0, w, h); }
int e7_get_num_display_modes(void) { return 1; }
int32_t e7_get_fullscreen_state(void) { return 1; }
void e7_set_fullscreen_changed_callback(void (*)(bool)) {}
void e7_set_fullscreen(bool) {}
void e7_set_fullscreen_exclusive(bool) {}
void e7_set_fullscreen_flag(int32_t) {}
int32_t e7_get_fullscreen_flag_mode(void) { return 0; }
int32_t e7_get_maximized_state(void) { return 0; }
void e7_set_maximize(bool) {}
void e7_get_active_window_refresh_rate(uint32_t *r) { *r = 60; }
void e7_set_cursor_visibility(bool) {}
void e7_set_closest_resolution(int32_t, int32_t, bool) {}
void e7_set_dimensions(uint32_t, uint32_t, int32_t, int32_t) {}
void e7_get_dimensions(uint32_t *w, uint32_t *h, int32_t *x, int32_t *y) {
    *w = s_w; *h = s_h; *x = *y = 0;
}
void e7_get_centered_positions(int32_t, int32_t, int32_t *x, int32_t *y) { *x = *y = 0; }
/* input arrives through the frontend's Qt events, pumped by its loop */
void e7_handle_events(void) {}
bool e7_start_frame(void) { return true; }
void e7_swap_buffers_end(void) {}
double e7_get_time(void) { return e7fe_now_ms() / 1000.0; }
int32_t e7_get_target_fps(void) { return s_targetFps; }
void e7_set_target_fps(int fps) { s_targetFps = fps; }
bool e7_can_disable_vsync(void) { return false; }
void *e7_get_window_handle(void) { return nullptr; }
void e7_set_window_title(const char *) {}
int e7_get_swap_interval(void) { return 1; }
bool e7_set_swap_interval(int) { return true; }
void e7_swap_buffers_begin(void);
}

#include "e7_diag.h"
extern "C" void (*gfx_pre_swap_hook)(void) = nullptr;

namespace {
void e7_swap_buffers_begin(void) {
    if (gfx_pre_swap_hook)
        gfx_pre_swap_hook();             // frame dumps: without the overlay
    e7fe_render_size(&s_w, &s_h);
    uint64_t t = sysGetMicroseconds(), t2;
    if (e7GlTimed() || e7TestMode == 1) {
        e7GpuFinish();
        t2 = sysGetMicroseconds(); e7PresentUs[0] += t2 - t; t = t2;
    }
    e7_touch_overlay((int)s_w, (int)s_h);
    t2 = sysGetMicroseconds(); e7PresentUs[1] += t2 - t; t = t2;
    e7fe_swap_buffers();
    e7PresentUs[2] += sysGetMicroseconds() - t;
}
}

extern "C" void gfx_sdl_make_context_current(void) {}
extern "C" void gfx_sdl_park_for_exit(void) {}
extern "C" void gfx_sdl_release_context(void) {}
extern "C" void gfx_sdl_update_cached_size(void) { e7fe_render_size(&s_w, &s_h); }

extern "C" struct GfxWindowManagerAPI gfx_sdl = {
    e7_init,
    e7_close,
    e7_get_display_mode,
    e7_get_current_display_mode,
    e7_get_num_display_modes,
    e7_get_fullscreen_state,
    e7_set_fullscreen_changed_callback,
    e7_set_fullscreen,
    e7_set_fullscreen_exclusive,
    e7_set_fullscreen_flag,
    e7_get_fullscreen_flag_mode,
    e7_get_maximized_state,
    e7_set_maximize,
    e7_get_active_window_refresh_rate,
    e7_set_cursor_visibility,
    e7_set_closest_resolution,
    e7_set_dimensions,
    e7_get_dimensions,
    e7_get_centered_positions,
    e7_handle_events,
    e7_start_frame,
    e7_swap_buffers_begin,
    e7_swap_buffers_end,
    e7_get_time,
    e7_get_target_fps,
    e7_set_target_fps,
    e7_can_disable_vsync,
    e7_get_window_handle,
    e7_set_window_title,
    e7_get_swap_interval,
    e7_set_swap_interval,
};
