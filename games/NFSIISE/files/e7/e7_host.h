/*
 * Need For Speed II SE on the Nokia E7: the C ABI between the game side
 * (libnfs2se.a: the C++ translation of the game + the wrapper's C files + sdl_e7.c)
 * and the Qt frontend (qt/main.cpp).
 *
 * The game runs on its own thread (it blocks in its own message loop). The Qt
 * GUI thread owns the window and the input; the game thread owns the GL context
 * (made current from it) and swaps through the host, which draws the touch
 * buttons first.
 */
#ifndef E7_HOST_H
#define E7_HOST_H

#ifdef __cplusplus
extern "C" {
#endif

/* ---- implemented by the Qt frontend ---------------------------------- */

/* drawable size in pixels (640x360 on the E7) */
void e7host_get_size(int *w, int *h);
/* make the GL context current on the calling (game) thread / release it */
int  e7host_gl_make_current(void);
void e7host_gl_done_current(void);
/* Present the rendered frame. The GL thread enters with framebuffer 0 bound,
 * texture unit 0 active, and depth and blend disabled. The renderer restores
 * the game program, bindings and draw state after the swap. */
void e7host_gl_swap(void);
unsigned e7host_profile_ticks(void);
/* message to the user (blocks until dismissed); kind: 0 info, 1 warning, 2 error.
 * The text is also appended to fatal.txt for errors. */
void e7host_message(const char *title, const char *text, int kind);
/* Request 16-bit stereo at `rate` Hz. Returns whether the request was accepted. */
int  e7host_audio_open(int rate);
void e7host_audio_close(void);
/* the game quits: tell the GUI thread to close the app */
void e7host_quit(void);

/* phone vibration (common/e7vibra) */
void e7vibra_pulse(int ms, int level);

/* ---- implemented by the game side (sdl_e7.c) --------------------------- */

/* run the game: chdir to datadir (holding gamedata/ and fedata/) and enter the
 * game's own main loop. Returns when the game ends. */
int  e7_game_main(const char *datadir);

/* Implemented by the E7 renderer. Odd values mark a draw or upload in progress. */
unsigned e7_graphics_progress(void);
typedef struct {
    unsigned draws;
    unsigned uploads;
    unsigned width;
    unsigned height;
    unsigned textureSlots;
    unsigned paletteUploads;  /* of the uploads: a paletted texture converted again */
    unsigned pages, pageUploads;
    unsigned textureKB;       /* storage of the textures of their own (RGBA8) */
    unsigned drawTicks, uploadTicks, blitTicks; /* fast counter ticks in those GL calls */
    unsigned gamma100;        /* the game's gamma times 100 */
    unsigned finishTicks, finishCount; /* glFinish before the swap, every 16th frame */
} E7RenderStats;
void e7_render_stats(E7RenderStats *stats);
/* GL thread: free the texture pages (they refill on demand) before the window is covered: a
   dialog or the long-press feedback over a race froze the swap when GPU memory was short */
unsigned e7_render_release_gpu(void);
void e7_set_fast_render_height(int height);  /* zero uses full resolution */
enum {
    E7ProfileTriangle, E7ProfileDraw, E7ProfileTextureBind, E7ProfileTextureUpload,
    E7ProfileCount
};
typedef struct {
    unsigned ticks;
    unsigned samples;
} E7ProfileTimes;
void e7_set_render_profiling(int enabled);
void e7_render_profile(E7ProfileTimes times[E7ProfileCount]);

/* sound: the game's mixer is pulled on its own thread into a ring; the GUI
 * thread takes 16 bit stereo from it. Returns bytes copied (<= maxbytes). */
int  e7_audio_pull(char *dst, int maxbytes);

/* input, any thread. Keys use SDL keycodes + scancodes (see SDL_keycode.h). */
void e7_key(int sdl_sym, int sdl_scancode, int down);
void e7_text(const char *utf8);
/* finger: x, y 0..1 over the window; phase 0 down, 1 move, 2 up; id > 0 */
void e7_finger(int id, float x, float y, float dx, float dy, int phase);
void e7_cancel_touch(void);
int e7_menu_active(void);              /* the game is in its (mouse driven) menus */
int e7_game_paused(void);              /* the race's pause flags: set in its pause menu, may stay set after */
int e7_race_clock(void);               /* the race clock: runs from the countdown, stops while paused */
/* app switched out / back (SDL_APP_*BACKGROUND/FOREGROUND) */
void e7_focus(int active);
/* the window closed */
void e7_quit_request(void);

/* virtual joystick (the tilted phone). mode: 0 none, 1 present. steer -32767..32767,
 * buttons: bit n = button n pressed */
void e7_joy_set(int present, int steer, unsigned buttons);
/* the game's rumble request and its force-feedback jolts (e7_ff_jolt) reach e7vibra_pulse */

#ifdef __cplusplus
}
#endif
#endif
