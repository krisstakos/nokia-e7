/*
 * Nokia E7 port: window-manager and audio backends for sm64ex.
 * The Qt frontend owns the window, the EGL context and the event loop; these
 * backends only forward to the e7host_* functions it provides.
 */
#if defined(WAPI_E7) || defined(AAPI_E7)

#include <stdio.h>
#include <stdbool.h>
#include "../gfx/gfx_window_manager_api.h"
#include "../audio/audio_api.h"
#include "e7_host.h"
#include "e7_backends.h"
#include "e7_touch.h"

#ifdef WAPI_E7

extern void gfx_reset_rendering_state(void); /* gfx_pc.c (E7 patch) */

static kb_callback_t kb_down, kb_up;
static void (*kb_all_up)(void);

static void e7_wm_init(const char *title) { (void)title; }

static void e7_wm_set_keyboard_callbacks(kb_callback_t on_down, kb_callback_t on_up, void (*on_all_up)(void)) {
    kb_down = on_down; kb_up = on_up; kb_all_up = on_all_up;
}

/* The Qt event loop drives frames through sm64_frame(); never called. */
static void e7_wm_main_loop(void (*run_one_game_iter)(void)) { run_one_game_iter(); }

static void e7_wm_get_dimensions(uint32_t *w, uint32_t *h) { e7host_get_size(w, h); }

/* Qt has already dispatched input before calling sm64_frame(). */
static void e7_wm_handle_events(void) { }

static bool e7_wm_start_frame(void) { return !e7host_skip_drawing(); }

static void e7_wm_swap_buffers_begin(void) {
#ifdef CAPI_E7
    uint32_t w, h;
    e7host_get_size(&w, &h);
    e7_touch_draw_overlay(w, h);
    gfx_reset_rendering_state();     /* gfx_pc only; nothing to do in gfx_e7.c */
#endif
}

static void e7_wm_swap_buffers_end(void) { e7host_swap_buffers(); }

static double e7_wm_get_time(void) { return e7host_time(); }

static void e7_wm_shutdown(void) { }

struct GfxWindowManagerAPI gfx_e7 = {
    e7_wm_init,
    e7_wm_set_keyboard_callbacks,
    e7_wm_main_loop,
    e7_wm_get_dimensions,
    e7_wm_handle_events,
    e7_wm_start_frame,
    e7_wm_swap_buffers_begin,
    e7_wm_swap_buffers_end,
    e7_wm_get_time,
    e7_wm_shutdown,
};

int e7_key_down(int scancode) { return kb_down ? kb_down(scancode) : 0; }
int e7_key_up(int scancode) { return kb_up ? kb_up(scancode) : 0; }
void e7_all_keys_up(void) { if (kb_all_up) kb_all_up(); }

#endif /* WAPI_E7 */

#ifdef AAPI_E7

/* 32 kHz, 16-bit stereo = 4 bytes per sample frame, like the SDL backend */
static bool e7_audio_init(void) { return e7host_audio_open(32000) != 0; }
static int  e7_audio_buffered(void) { return e7host_audio_queued() / 4; }
/* Symbian's DevSound has more latency than SDL; keep a bit more queued. */
static int  e7_audio_get_desired_buffered(void) { return 1600; }

static void e7_audio_play(const uint8_t *buf, size_t len) {
    if (e7_audio_buffered() < 6000)
        e7host_audio_write(buf, (int)len);
}

static void e7_audio_shutdown(void) { e7host_audio_close(); }

struct AudioAPI audio_e7 = {
    e7_audio_init,
    e7_audio_buffered,
    e7_audio_get_desired_buffered,
    e7_audio_play,
    e7_audio_shutdown,
};

#endif /* AAPI_E7 */

#endif
