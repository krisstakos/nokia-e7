/*
 * Nokia E7 (Symbian^3) port: the C ABI between the game (C) and the Qt
 * frontend (C++, games/sm64/qt). The frontend implements every e7host_*
 * function; the game implements sm64_* and the touch-input setters.
 */
#ifndef E7_HOST_H
#define E7_HOST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- implemented by the Qt frontend ---------------------------------- */

/* drawable size in pixels (640x360 in landscape on the E7) */
void e7host_get_size(uint32_t *w, uint32_t *h);
/* eglSwapBuffers on the game surface */
void e7host_swap_buffers(void);
/* monotonic seconds */
double e7host_time(void);
/* microseconds, wraps; cheap (the kernel's fast counter) */
uint32_t e7host_time_us(void);
/* the frame being made may be left undrawn: the game is behind its 30 Hz */
int e7host_skip_drawing(void);
/* writable directory for saves + config, without trailing slash */
const char *e7host_user_path(void);
/* read-only data directory (next to the exe), without trailing slash */
const char *e7host_data_path(void);
/* show the message, then quit */
void e7host_fatal(const char *msg);
/* ask the frontend to close the app (in-game "Exit Game"); returns at once,
 * the frontend calls sm64_shutdown() later from its own teardown */
void e7host_quit(void);

/* 16-bit stereo PCM at the given rate; returns 0 on failure */
int  e7host_audio_open(int sample_rate);
/* bytes queued but not yet played */
int  e7host_audio_queued(void);
/* queue bytes; drops what does not fit */
void e7host_audio_write(const void *buf, int len);
void e7host_audio_close(void);

/* ---- implemented by the game ----------------------------------------- */

/* everything up to (not including) the first frame */
void sm64_init(int argc, char **argv);
/* where the last frames' time went, for the frontend's perf.log */
struct Sm64Times { uint32_t us_game, us_audio, us_swap, audio_extra; };
void sm64_take_times(struct Sm64Times *out);
int  e7_touch_overlay_visible(void);
/* one 30 Hz game frame: logic, render, swap, audio */
void sm64_frame(void);
/* save config and release backends; does not exit */
void sm64_shutdown(void);

/* PC set-1 scancodes, the same keyspace as the SDL backends
 * (see configfile.c defaults: WASD stick, L/,/K = A/B/Z, Space = Start) */
int  e7_key_down(int scancode);
int  e7_key_up(int scancode);
void e7_all_keys_up(void);

/* touch input, coordinates in drawable pixels; id = touch point id */
void e7_touch_down(int id, int x, int y);
void e7_touch_move(int id, int x, int y);
void e7_touch_up(int id);
void e7_touch_all_up(void);
/* 0 hides the on-screen controls (e.g. while the keyboard is open) */
void e7_touch_set_overlay(int visible);
/* Snapshot from the foreground frame loop. Stick Y is positive down. */
void e7_gamepad_state(int connected, float x, float y, float camera_x, float camera_y, unsigned int buttons);
/* HDMI TV out: 1 cable in, 0 out, -1 unknown (may come before sm64_init).
 * The system mirrors the screen and sound to the TV itself (640x360 -> 720p);
 * the game only hides the touch buttons so the TV picture stays clean. */
void e7_tv_out(int connected);
/* QWERTY slide: 1 open, 0 closed, -1 unknown. Open hides the touch buttons. */
void e7_keyboard_slide(int open);

#ifdef __cplusplus
}
#endif

#endif
