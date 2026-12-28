/*
 * Nokia E7 (Symbian^3) port of Quake III Arena: the C ABI between the engine
 * (C, libquake3.a) and the Qt frontend (C++, qt/main.cpp). The frontend
 * implements every e7host_*; the engine implements q3_* and e7_*.
 */
#ifndef E7_HOST_H
#define E7_HOST_H

#ifdef __cplusplus
extern "C" {
#endif

/* ---- implemented by the Qt frontend ---------------------------------- */

/* window (drawable) size in pixels: 640x360 in landscape on the E7 */
void e7host_get_size(int *w, int *h);
/* the renderer finished a frame: the frontend draws its overlay/menu and swaps */
void e7host_gl_swap(void);
/* writable folder for config/log (no trailing slash) */
const char *e7host_user_path(void);
/* show the message (and keep it in fatal.txt); the engine stops afterwards */
void e7host_fatal(const char *msg);
/* ask the frontend to close the app */
void e7host_quit(void);
/* sound output: 16 bit stereo at `rate` Hz; returns 0 on failure */
int  e7host_audio_open(int rate);
void e7host_audio_close(void);

/* network (UDP): one socket for all game traffic, id's design. The engine
 * opens it in NET_Init and pulls datagrams with e7host_net_recv. */
int  e7host_net_open(int port);                        /* bind Any:port; 0 on failure */
void e7host_net_close(void);
/* send one datagram (port host order); broadcast = to 255.255.255.255 */
void e7host_net_send(const unsigned char ip[4], int port, const void *data, int len, int broadcast);
/* one pending datagram, non-blocking: fills ip + host-order port and data; bytes or 0 */
int  e7host_net_recv(unsigned char ip[4], int *port, void *buf, int maxlen);
/* resolve a name or dotted quad to IPv4 (blocking); 1 = ok */
int  e7host_resolve(const char *name, unsigned char ip[4]);
/* the phone's own IPv4 address for LAN checks; 0 if none */
int  e7host_net_local_ip(unsigned char ip[4]);

/* phone vibration (common/e7vibra) */
void e7vibra_pulse(int ms, int level);

/* ---- implemented by the engine ---------------------------------------- */

/* basedir = folder that holds baseq3/, homedir = writable folder for the
 * config; cmdline = extra "+set x y" commands. Returns 0 on success. */
int  q3_init(const char *basedir, const char *homedir, const char *cmdline);
/* one engine frame; returns 0 once the game wants to quit */
int  q3_frame(void);
/* save the config and shut down (idempotent) */
void q3_shutdown(void);

/* sound ring: the frontend pulls what the mixer produced (16 bit stereo).
 * Returns the number of bytes copied (<= maxbytes). */
int  e7_audio_pull(char *dst, int maxbytes);

/* input, delivered on the engine's thread (the GUI thread) */
int  e7_qtkey(int qt_key, int unicode);   /* Qt key -> Quake key number, 0 = none */
void e7_key(int q3key, int down);         /* key event (K_* or ASCII) */
void e7_char(int ch);                     /* typed character (console/fields) */
void e7_mouse(int dx, int dy);            /* relative mouse (look, or the UI cursor) */
void e7_joy(int axis, int value);         /* analog move: axis 0 side, 1 forward; -127..127 */
void e7_ui_cursor(int x, int y);          /* menu cursor to window pixel (x, y) */
void q3_command(const char *text);        /* appended to the command buffer */
/* pump pending UDP datagrams into SE_PACKET events; called from Sys_GetEvent */
void e7_net_pump(void);
int  e7_qkey(const char *name);           /* Quake key number by name ("MOUSE1", "ESCAPE") */

/* what has the keyboard: bits of KEYCATCH_CONSOLE 1, UI 2, MESSAGE 4, CGAME 8 */
int  q3_keycatcher(void);
/* 1 while a map is running (not the main menu / loading) */
int  q3_in_game(void);
/* the frontend paused the game (its menu) for ms: the clock skips that time */
void e7_time_skip(int ms);
/* cvars, for the frontend's options */
float q3_cvar(const char *name);
void  q3_cvar_set(const char *name, const char *value);

/* GL shim counters, reset each frame by the frontend's stats line */
extern int e7gl_draws, e7gl_tris, e7gl_progswitch, e7gl_texuploads;
/* the GL shim's state again after the frontend drew with its own */
void E7GL_Restore(void);

#ifdef __cplusplus
}
#endif
#endif
