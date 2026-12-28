/* Hardware (GLES2) rendering of the PSX GPU for the c2c E7 port.
 *
 * The game thread runs gpulib as before, but in hardware mode the GP0
 * drawing commands are not rasterised by gpu_unai: c2c_hwgpu.c turns them
 * into vertices and a short op list per displayed frame (c2c_hwframe). The
 * frontend's GL thread replays the frames into a VRAM-sized framebuffer
 * object (e7/qt/c2c_hwgl.cpp) and shows the display area from it.
 *
 * Textures stay where the game uploads them: gpulib's CPU copy of VRAM.
 * Every rect the CPU writes is reported (c2c_hw_take_dirty) and mirrored
 * into a 1024x512 RGBA5551 texture that holds the raw 16-bit words;
 * the fragment shader decodes 4/8/15-bit texels and CLUTs from it. CPU
 * writes are also blitted into the framebuffer object (BLIT ops), so
 * uploaded pictures (legal screens) show up.
 *
 * What Crash 2 does fits this well: it draws only into its two 512x256
 * framebuffers, keeps every texture outside them, and never reads VRAM
 * back or copies rendered areas (checked with the host GP0 trace).
 */
#ifndef C2C_HWGPU_H
#define C2C_HWGPU_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 20 bytes; positions are absolute VRAM coordinates (draw offset applied) */
typedef struct {
	int16_t x, y;
	int16_t u, v;           /* texel coordinates (u in texels of the page's depth) */
	uint8_t r, g, b, f;     /* colour 0..255 (128 = texture unchanged), C2C_HWF_* */
	int16_t tx, ty;         /* texture page origin in VRAM words */
	int16_t cx, cy;         /* CLUT origin */
} c2c_hwvert;

enum {
	C2C_HWF_TEX  = 1,       /* textured */
	C2C_HWF_RAW  = 2,       /* texture not modulated by the colour */
	C2C_HWF_SEMI = 4,       /* semi-transparent primitive */
	C2C_HWF_D8   = 8,       /* 8-bit CLUT texture (default 4-bit) */
	C2C_HWF_D15  = 16,      /* direct 15-bit texture */
	C2C_HWF_COPY = 32       /* VRAM blit: no transparency, no discard */
};

enum { C2C_HWOP_DRAW, C2C_HWOP_SCISSOR, C2C_HWOP_FILL, C2C_HWOP_BLIT };

typedef struct {
	uint8_t type;           /* C2C_HWOP_* */
	int8_t mode;            /* DRAW: -1 opaque only, 0..3 PSX semi-transparency mode */
	uint16_t pad;
	int32_t a, b, c, d;     /* DRAW: first, count; others: x, y, w, h (VRAM) */
	uint32_t color;         /* FILL: 0xBBGGRR; DRAW: first semi-transparent vertex */
} c2c_hwop;

#define C2C_HW_MAXV   24576
#define C2C_HW_MAXOPS 3072

typedef struct {
	c2c_hwvert v[C2C_HW_MAXV];
	int nv;
	c2c_hwop op[C2C_HW_MAXOPS];
	int nop;
	int disp_x, disp_y, disp_w, disp_h;   /* displayed VRAM area */
	int cpu_frame;          /* 24-bit (MDEC) or blank: shown from the CPU frame instead */
	int full_upload;        /* switched to hardware mode: mirror the whole VRAM */
	unsigned seq;
} c2c_hwframe;

/* ---- frontend (GL thread) ---- */
/* the oldest finished frame, or NULL; give it back with c2c_hw_release() */
c2c_hwframe *c2c_hw_next(void);
int c2c_hw_pending(void);               /* finished frames not yet taken */
void c2c_hw_release(c2c_hwframe *f);
/* CPU-written VRAM rects since the last call: up to max as x,y,w,h;
   returns the count, or -1 for "everything" */
int c2c_hw_take_dirty(int (*rects)[4], int max);
const uint16_t *c2c_hw_vram(void);      /* gpulib's 1024x512 VRAM */

/* ---- game thread (c2c_plugins.c) ---- */
int c2c_hw_active(void);
void c2c_hw_set_mode(int on);           /* at a frame boundary */
void c2c_hw_end_frame(int vram_offset, int w, int h, int bgr24, int blank);

/* implemented by the frontend: a hardware frame is ready (game thread) */
void c2c_port_hwframe(void);

#ifdef __cplusplus
}
#endif

#endif
