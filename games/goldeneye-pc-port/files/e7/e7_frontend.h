/* The C ABI between the game side (libge007_e7.a) and the Nokia E7 Qt
 * frontend (e7/qt/main.cpp). Everything runs on the Qt main thread unless
 * noted; the game's N64 threads (pthreads) never call the frontend's GL. */
#ifndef E7_FRONTEND_H
#define E7_FRONTEND_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- frontend -> game ---- */
/* port/src/main.c's main(), renamed: loads config + ROM, starts the game's
   threads and returns (the frontend then drives the frame loop) */
int ge007_main(int argc, char **argv);
/* render the frame the game queued, if any (port/src/libultra.c); 1 if one
   was drawn and presented */
int portRenderWorkerPoll(void);
/* drain SDL events the game side listens to (port/src/video.c) */
void videoPumpEvents(void);

/* a key event (Qt::Key code) into the game's keyboard state (e7/e7_input.cpp) */
void e7_key(int qtKey, int down);
/* touch points in surface pixels (e7/e7_input.cpp) */
void e7_touch_size(int w, int h);
void e7_touch_down(int id, int x, int y);
void e7_touch_pad(int on);               /* a gamepad is in use: only the menu button stays */
int e7_touch_with_pad(int x, int y);     /* may this touch act then? */
void e7_touch_move(int id, int x, int y);
void e7_touch_up(int id);
/* once per frontend tick: sends touch releases held back for the menu */
void e7_input_tick(void);
/* the port's options overlay is open (port/src/optionsoverlay.c) */
int optionsOverlayIsOpen(void);
/* draw the touch controls on the finished frame, before the swap; GL thread
   (e7/e7_input.cpp, called from e7/gfx_e7.cpp) */
void e7_touch_overlay(int fbw, int fbh);
/* the settings menu's Touch rows (port/src/optionsoverlay.c, any thread) */
void e7_touch_edit(void);
void e7_touch_reset_layout(void);

/* ---- game -> frontend ---- */
/* size of the GL surface */
void e7fe_render_size(uint32_t *width, uint32_t *height);
/* present the frame (eglSwapBuffers via the QGLWidget) */
void e7fe_swap_buffers(void);
/* touch control sprites: centre and diameter in the virtual 640x360 space */
enum { E7TI_MENU, E7TI_START, E7TI_FIRE, E7TI_AIM, E7TI_A, E7TI_B, E7TI_RELOAD,
       E7TI_CROUCH, E7TI_STICK, E7TI_KNOB };
typedef struct E7TouchSprite {
    int icon;            /* E7TI_* */
    float x, y, size;
    int pressed, selected;
    float alpha;
} E7TouchSprite;
/* draw them (antialiased, cached textures) on the frame about to be swapped,
   with an optional text banner at the top; fast3d's GL state is put back */
void e7fe_touch_draw(const E7TouchSprite *s, int n, const char *banner);
/* one line for perf.log (data folder), from the render thread: kept in memory
   and written by a low-priority thread, so it costs the frame nothing */
void e7fe_perf_line(const char *line);
/* a monotonic clock in ms */
double e7fe_now_ms(void);
/* 0 once the user has asked to quit */
int e7fe_running(void);
/* audio (e7/e7_audio.c, the game's audio thread): s16 stereo PCM at `rate`
   into the frontend's QAudioOutput sink; queued_bytes is in input-rate bytes */
int e7fe_audio_open(int rate, int channels);
void e7fe_audio_close(void);
void e7fe_audio_write(const void *buf, int len);
int e7fe_audio_queued_bytes(void);
/* audio counters for the perf line, reset on each call */
void e7fe_audio_stats(char *buf, int len);

#ifdef __cplusplus
}
#endif

#endif
