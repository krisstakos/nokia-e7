/*
 * Nokia E7 (Symbian^3) port: the C ABI between the game (C, libc1.a) and the
 * Qt frontend (C++, sources/c1/qt). The frontend implements every e7host_*
 * function; the game implements c1_* and the input setters.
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
/* run the Qt event loop once (input, window events); called once per frame */
void e7host_pump_events(void);
/* sleep without burning CPU (frame pacing) */
void e7host_sleep_ms(int ms);
/* directory that holds the streams folder with the game data, no trailing slash */
const char *e7host_data_path(void);
/* writable directory (log, settings), without trailing slash */
const char *e7host_user_path(void);
/* show the message (and leave a trace in the private dir) */
void e7host_fatal(const char *msg);
/* ask the frontend to close the app; returns at once */
void e7host_quit(void);

/* 16-bit stereo PCM at the given rate; returns 0 on failure */
int  e7host_audio_open(int sample_rate);
/* bytes queued but not yet played */
int  e7host_audio_queued(void);
/* queue bytes; drops what does not fit */
void e7host_audio_write(const void *buf, int len);
void e7host_audio_close(void);

/* append a line to <private dir>/c1.log */
void e7_log(const char *fmt, ...);

/* the options menu (from the title menu's OPTIONS): the frontend opens it at the next swap */
void e7host_open_menu(void);

/* ---- implemented by the game ----------------------------------------- */

/* initialise and run the game until it exits; returns an exit code */
int  c1_run(void);
/* tell the game loop to stop at the next frame */
void c1_request_quit(void);
/* the game clock (PSX ticks of ~964 us); the menu holds it while the game waits */
int  c1_ticks(void);
void c1_set_ticks(int ticks);
/* the frontend drew with its own GL state: restore the renderer's (its state cache too) */
void e7gl_restore(void);

/* settings the renderer and the surface use (the frontend loads/saves them) */
extern int e7_gfx_aa;         /* 4x MSAA surface (restart) */
extern int e7_gfx_color32;    /* 32-bit surface (restart) */
extern int e7_gfx_dither;
extern int e7_gfx_wide;       /* 0 4:3, 1 wide, 2 wider */
extern int e7_gfx_fps60;
extern int e7_gfx_aa_failed;

/* PS1 pad bits, same values as src/pc/pad.h: the frontend maps keys and touches to these */
#define E7_PAD_L2       0x1
#define E7_PAD_R2       0x2
#define E7_PAD_L1       0x4
#define E7_PAD_R1       0x8
#define E7_PAD_TRIANGLE 0x10
#define E7_PAD_CIRCLE   0x20
#define E7_PAD_CROSS    0x40
#define E7_PAD_SQUARE   0x80
#define E7_PAD_SELECT   0x100
#define E7_PAD_START    0x800
#define E7_PAD_UP       0x1000
#define E7_PAD_RIGHT    0x2000
#define E7_PAD_DOWN     0x4000
#define E7_PAD_LEFT     0x8000
/* down=1: these bits are held (a press shorter than a frame still counts); 0: released */
void e7_pad_set(uint32_t bits, int down);
void e7_pad_clear(void);

#ifdef __cplusplus
}
#endif

#endif
