/*
 * Half-Life (Xash3D FWGS) for the Nokia E7: the C ABI between the engine (C,
 * libhalflife.a) and the Qt frontend (C++, qt/main.cpp). The frontend
 * implements every e7host_*; the engine side (platform/*.c) implements hl_*
 * and the e7_* input calls. Everything runs on the GUI thread: the frontend
 * calls hl_frame from a timer, like the Quake II port.
 */
#ifndef E7_HOST_H
#define E7_HOST_H
#ifdef __cplusplus
extern "C" {
#endif

/* ---- implemented by the Qt frontend ---------------------------------- */
void        e7host_get_size( int *w, int *h );                 /* window size in pixels */
/* a finished software frame: w*h pixels in ref_soft's 16-bit format (high byte
 * RRRGGGBB, low byte GBRGBRGB), stride in pixels; upload, convert, swap */
void        e7host_present( const unsigned short *pixels, int w, int h, int stride );
/* GL renderer: the engine draws in the frontend's GLES2 context.
 * gl_owner(1) when ref_gl takes the context over (the frontend stops drawing
 * frames of its own), gl_owner(0) for ref_soft; gl_proc looks up an ES 2.0
 * core function by name (see gles2_procs.h); gl_swap ends a frame. */
void        e7host_gl_owner( int engine_draws );
void       *e7host_gl_proc( const char *name );
void        e7host_gl_swap( void );
int         e7host_gl_samples( void );                          /* MSAA samples the GL surface got, 0 = none */
void e7host_listdir( const char *path, void (*add)( void *ctx, const char *name ), void *ctx ); /* every entry but . and .. */
const char *e7host_user_path( void );                          /* writable folder, no trailing slash */
void        e7host_fatal( const char *msg );
void        e7host_quit( void );
int         e7host_audio_open( int rate );                     /* 16 bit stereo; 0 on failure */
void        e7host_audio_close( void );
void        e7host_vibrate( int msec );                        /* 0 stops */
void        e7host_text_input( int enable );                   /* virtual keyboard */

/* ---- implemented by the engine ---------------------------------------- */
/* init the engine (Host_Main returns after init on Symbian); basedir holds valve/. 0 on success */
int  hl_init( const char *basedir, int argc, char **argv );
/* one engine frame; 0 once the game quit */
int  hl_frame( void );
void hl_request_quit( void );
void hl_command( const char *cmd );
int  hl_in_level( void );
int  hl_running( void );
/* sound ring: frontend pulls 16 bit stereo. Returns bytes copied. */
int  e7_audio_pull( char *dst, int maxbytes );
/* keys: Qt key code -> engine. Returns 1 if used */
int  e7_key_event( int qt_key, int down, int unicode );
void e7_all_keys_up( void );
void e7_joystick( int connected, const float axes[4], const float triggers[2], unsigned buttons );
int e7_aim_available( void );
void e7_motion_aim( int engaged, float x, float y );
int e7_joystick_active( void );
/* touch, window pixel coordinates */
void e7_touch_down( int id, int x, int y );
void e7_touch_move( int id, int x, int y );
void e7_touch_up( int id );
void e7_touch_all_up( void );
void e7_tv_out( int connected );
void e7_accel( float x, float y, float z );
void e7_active( int active );

#ifdef __cplusplus
}
#endif
#endif
