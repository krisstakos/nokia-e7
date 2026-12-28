/* GLES2 replay of the hardware-mode frames recorded by e7/port/c2c_hwgpu.c.
 * Plain GLES2 (no Qt): used by the E7 frontend (e7/qt/main.cpp) and by the
 * headless host test (e7/host, EGL + Mesa). Call everything on the GL thread.
 *
 * The PSX VRAM is a framebuffer object of 1024*scale x 512*scale (RGB565);
 * the game's textures are read from a 1024x512 mirror of gpulib's VRAM
 * whose texture format init picks by a self-test (see c2c_hwgl_diag). */
#ifndef C2C_HWGL_H
#define C2C_HWGL_H

#include <GLES2/gl2.h>

struct c2c_hwgl_view {
	GLuint tex;             /* the VRAM framebuffer texture */
	int tex_w, tex_h;       /* its size (1024 x 512 times the scale) */
	int x, y, w, h;         /* the displayed area in VRAM pixels */
};

/* 0 when the GL objects could not be made (no FBO support): stay in software */
int c2c_hwgl_init(int scale);
void c2c_hwgl_shutdown(void);
int c2c_hwgl_scale(void);
/* the viewport/scissor correction measured at init (EKA2L1 upscaling; 1 = none) */
float c2c_hwgl_viewport_fix(void);
int c2c_hwgl_probe(void);
/* init's report: GL renderer, shader precision, the self-test per mirror
   format (wrong pixels, first example), the format in use */
const char *c2c_hwgl_diag(void);
/* the texture cache so far: entries decoded, atlas restarts, frames drawn by
   the decoding shader instead */
void c2c_hwgl_cache_stats(unsigned *decoded, unsigned *resets, unsigned *fallback);
/* GL thread time per frame since the last call, as text (resets the counters) */
void c2c_hwgl_timing(char *buf, int size);           /* the probe's pixel count (64 = no scaling) */
/* Replays the queued frames in order before presenting the newest display area.
   Returns 1 when a frame was taken: *cpu_frame tells whether it is
   a 24-bit/blank frame to show from the CPU copy instead. Leaves the default
   framebuffer bound, GL_ARRAY_BUFFER unbound, attributes 0 and 1 enabled,
   blending and scissor off (blend function SRC_ALPHA, ONE_MINUS_SRC_ALPHA),
   clear colour black, texture unit 0 active. */
int c2c_hwgl_update(int *cpu_frame);
void c2c_hwgl_view(struct c2c_hwgl_view *v);
/* frames finished while nothing can be drawn (app in the background) */
void c2c_hwgl_drop(void);

#endif
