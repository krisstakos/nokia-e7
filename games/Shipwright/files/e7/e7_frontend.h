/* Calls from the game side (libultraship backend, audio) into the Nokia E7 Qt
 * frontend (e7/qt). Everything runs on the Qt main thread except audio. */
#ifndef E7_FRONTEND_H
#define E7_FRONTEND_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* size of the GL surface the game renders into */
void e7fe_render_size(uint32_t* width, uint32_t* height);
/* run pending Qt events (input, focus, lifecycle) */
void e7fe_poll_events(void);
// name the calling thread (shows in EKA2L1's log): "<prefix><n>"
void e7fe_name_thread(const char* prefix);
/* next queued key event as a libultraship keyboard scancode; 0 when none */
int e7fe_next_key(int* scancode, int* down);
const char* e7fe_key_name(int scancode);
/* present the frame (eglSwapBuffers via the QGLWidget) */
void e7fe_swap_buffers(void);
/* 0 once the user has asked to quit */
int e7fe_running(void);
/* diagnostics: one line in E:\data\GameStartup\Shipwright.txt, the first
   few hundred calls only (thread-safe) */
void e7fe_trace(const char* where);
/* the window backend's frame-pacing sleep before the current swap, in ms
   (the perf meter subtracts it from the frame's CPU time) */
extern float e7_pace_sleep_ms;
/* a monotonic clock in ms (the frontend's compiler has no <chrono>) */
double e7_now_ms(void);

/* the label of the key bound to an N64 action ("a", "b", "z", "r", "l",
   "start", "cup", "cdown", "cleft", "cright") for the game's button prompts,
   written to out (ASCII, at most max-1 chars); returns its length, or 0 when
   the prompts should keep the N64 buttons (touch controls in use) */
int e7fe_button_label(const char* action, char* out, int max);

/* audio: interleaved s16. open/close from the game's init thread; write and
   queued_bytes are called from the game's audio thread and are thread-safe */
int e7fe_audio_open(int rate, int channels);
void e7fe_audio_close(void);
void e7fe_audio_write(const void* buf, int len);
int e7fe_audio_queued_bytes(void);

/* ---- calls from the frontend into the game side ---- */
/* bracket the frontend's own GL drawing (touch overlay, menu) into the window:
   Fast3D's cached GL state is saved / put back */
void e7_gl_foreign_begin(void);
void e7_gl_foreign_end(void);
void e7_gl_clear_window(void);   /* only between the two */
extern int g_e7WantGameTex;      /* 1: the next picture is drawn into a texture (interpreter.cpp) */
extern unsigned g_e7GameTex;     /* that texture, 0: the picture is in the window */
/* resMul: internal resolution multiplier; texFilter: 0 three-point, 1 linear,
   2 nearest; fps: interpolation target (20 = the game's own rate) */
void e7g_apply_quality(float resMul, int texFilter, int fps);

#ifdef __cplusplus
}
#endif

#endif
