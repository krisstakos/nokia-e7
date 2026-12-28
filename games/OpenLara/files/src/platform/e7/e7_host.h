/*
 * OpenLara for the Nokia E7 (Symbian^3 / Anna / Belle).
 * C ABI between the engine side (e7_engine.cpp: the classic fixed-point OpenLara
 * engine, rendered with GLES2 by render_gl.cpp) and the Qt frontend (e7_qt.cpp).
 */
#ifndef E7_HOST_H
#define E7_HOST_H

#ifdef __cplusplus
extern "C" {
#endif

#define E7_SND_RATE 22050

/* virtual controls: bit flags the frontend sets (held state) */
enum {
    E7_UP     = 1 << 0,
    E7_DOWN   = 1 << 1,
    E7_LEFT   = 1 << 2,
    E7_RIGHT  = 1 << 3,
    E7_ACTION = 1 << 4,   /* shoot / grab / use */
    E7_JUMP   = 1 << 5,
    E7_WALK   = 1 << 6,
    E7_LOOK   = 1 << 7,
    E7_DRAW   = 1 << 8,   /* draw / holster weapons */
    E7_ROLL   = 1 << 9,
    E7_MENU   = 1 << 10,  /* inventory / pause (SELECT) */
    E7_START  = 1 << 11,  /* free camera (START) */
    E7_WEAP1  = 1 << 12,  /* pistols, edge-triggered by the frontend */
    E7_WEAP2  = 1 << 13,
    E7_WEAP3  = 1 << 14,
    E7_WEAP4  = 1 << 15
};

/* ---- implemented by the engine side -------------------------------------- */
/* datadir: folder holding data/*.PKD, TRACKS.AD4, TITLE.SCR; userdir: settings + saves */
int  e7_init(const char *datadir, const char *userdir);
void e7_shutdown(void);
/* the app goes to the background: writes the quick-resume save (resume.dat),
   which e7_init() continues from on the next launch */
void e7_suspend(void);
/* advance the game by the real time passed; returns 1 when a new frame was rendered.
   Renders with GLES2 straight into the window at native resolution (e7_frame_direct)
   or into an offscreen texture: call with the GL context current. */
int  e7_frame(int now_ms);
/* GL texture (RGB, top row first) holding the last rendered frame */
unsigned int e7_frame_texture(void);
/* 3D render resolution (the frame texture size); applied on the next frame */
void e7_set_render_size(int w, int h);
/* draw distance in sectors (1024 units; the classic engine uses 10): far clip + fog */
void e7_set_view_dist(int sectors);
/* window size; when it equals the render size the frame is drawn straight into
   the window's back buffer (e7_frame_direct() == 1) instead of e7_frame_texture() */
void e7_set_screen(int w, int h);
/* 1: always render into e7_frame_texture(), even at window size (the frontend
   post-processes it, e.g. FXAA) */
void e7_set_offscreen(int on);
/* 1: bilinear filtering of the 3D textures (the 2D UI stays nearest) */
void e7_set_tex_filter(int on);
int e7_frame_direct(void);
/* renders the current frame into a texture (top row first), e.g. a menu backdrop */
unsigned int e7_snapshot(void);
void e7_set_controls(unsigned int mask, int swap_ab);
/* how far the touch stick turns Lara: 256 full speed (and the stock turn, for
   keys), less for a small sideways push */
void e7_set_turn(int scale256);
void e7_set_analog_look(float x, float y);
void e7_set_audio(int sfx, int music);
/* mono 8-bit mixer -> 16 bit stereo at E7_SND_RATE; returns bytes written */
int  e7_audio_pull(short *dst_stereo, int frames);
/* 1 once the title/inventory is in a state where "back" should open the menu */
int  e7_in_game(void);

#ifdef __cplusplus
}
#endif
#endif
