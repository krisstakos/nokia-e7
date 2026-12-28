/*
 * Nokia E7 (Symbian^3) port of Quake II: the C ABI between the engine (C,
 * libquake2.a) and the Qt frontend (C++, qt/main.cpp). The frontend implements
 * every e7host_*; the engine implements q2_* and the e7_* input/overlay calls.
 */
#ifndef E7_HOST_H
#define E7_HOST_H

#ifdef __cplusplus
extern "C" {
#endif

/* ---- implemented by the Qt frontend ---------------------------------- */

/* window (drawable) size in pixels: 640x360 in landscape on the E7 */
void e7host_get_size(int *w, int *h);
/* show a finished frame: w*h RGB565 pixels, rows packed; swaps buffers */
void e7host_present(const unsigned short *rgb565, int w, int h);
/* the GPU renderer finished a frame: the frontend draws the touch overlay and swaps */
void e7host_gl_swap(void);
/* writable folder for config/saves/log, no trailing slash */
const char *e7host_user_path(void);
/* show the message (and keep it in fatal.txt); the engine stops afterwards */
void e7host_fatal(const char *msg);
/* ask the frontend to close the app */
void e7host_quit(void);
/* sound output: 16 bit stereo at `rate` Hz (the frontend resamples if the
 * device refuses it); returns 0 on failure */
int  e7host_audio_open(int rate);
void e7host_audio_close(void);

/* UDP for multiplayer, via Qt's sockets (slot 0 = server, 1 = client). Nothing
 * blocks except e7host_resolve. */
int  e7host_net_open(int slot, int port);              /* port 0 = any; 1 on success */
void e7host_net_close(int slot);
void e7host_net_send(int slot, const unsigned char ip[4], int port, const void *data, int len, int broadcast);
int  e7host_net_recv(int slot, unsigned char ip[4], int *port, void *buf, int maxlen); /* 0: nothing waiting */
int  e7host_resolve(const char *name, unsigned char ip[4]);   /* 1 on success */

/* ---- implemented by the engine ---------------------------------------- */

/* basedir = folder that holds baseq2/; returns 0 on success */
int  q2_init(const char *basedir);
/* one engine frame; msec since the last call. Returns 0 once the game quit */
int  q2_frame(int msec);
/* save config and shut the subsystems down (idempotent) */
void q2_shutdown(void);

/* sound ring: the frontend pulls what the mixer produced (16 bit stereo).
 * Returns the number of bytes copied (<= maxbytes), 0 when nothing is ready. */
int  e7_audio_pull(char *dst, int maxbytes);

/* keyboard: Qt key code -> engine; down = 1/0. Returns 1 if the key was used. */
int  e7_key_event(int qt_key, int down, int unicode);
void e7_all_keys_up(void);

/* touch input; coordinates are window pixels, id = touch point id */
void e7_touch_down(int id, int x, int y);
void e7_touch_move(int id, int x, int y);
void e7_touch_up(int id);
void e7_touch_all_up(void);
void e7_joystick(int connected, const float axes[4], unsigned buttons);
int e7_aim_available(void);
void e7_motion_aim(int engaged, float yaw, float pitch);
void e7_touch_begin(void);	/* first finger of a new sequence: drop stale touches */

/* HDMI TV out: 1 cable in, 0 out, -1 unknown (may come before q2_init). The
 * system mirrors the screen to the TV itself; the engine only adapts the overlay. */
void e7_tv_out(int connected);

/* accelerometer reading in m/s^2, device axes (Qt Mobility convention) */
void e7_accel(float x, float y, float z);

/* on-screen controls, in a virtual 640x360 space, for the frontend to draw */
#define E7_MAX_BTN 20
typedef struct {
	short x, y, w, h;       /* bounding box */
	char  round;            /* 1 = circle (w == h), 0 = rounded rectangle */
	char  pressed;          /* held (game) or selected (layout editor) */
	char  fixed;            /* 1: ignore the user's opacity setting */
	char  label[40];        /* icon id; "#text" = a text panel */
} e7_btn_t;
typedef struct {
	int       visible;
	float     opacity;      /* user setting for the game buttons, 0.2 .. 1 */
	int       edit;         /* layout editor is open */      /* 0: hide everything (keyboard in use / touch off) */
	int       nbtn;
	e7_btn_t  btn[E7_MAX_BTN];
	int       stick;        /* 1 when the move stick is being held */
	short     sx, sy;       /* stick base centre */
	short     kx, ky;       /* knob centre */
	int       serial;       /* bumps whenever the layout/pressed state changes */
} e7_overlay_t;
void e7_overlay_get(e7_overlay_t *o);

#ifdef __cplusplus
}
#endif
#endif
