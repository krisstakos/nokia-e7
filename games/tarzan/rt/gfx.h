#ifndef TZ_GFX_H
#define TZ_GFX_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* frontend settings, read at the start of each picture */
extern struct tz_gfx_opt {
	int w, h;               /* size of the picture in pixels */
	int fbo;                /* GL framebuffer to draw into */
	int wide;               /* 1: 16:9 view, 0: 4:3 with bars */
	int filter;             /* 0 pixelated, 1 smooth */
} tz_gfx_opt;

typedef struct {
	float x, y, z, w;       /* clip space of the whole picture */
	float u0, v0, u1, v1;
	uint32_t shade, prim, env;   /* bytes r g b a */
} GVtx;

/* ---- gl.c ---- */
enum { BL_NONE, BL_ALPHA, BL_ADD };
enum { PF_FOG = 1, PF_EDGE = 2, PF_THRESH = 4, PF_TEX0 = 8, PF_TEX1 = 16, PF_2CYC = 32, PF_PRIM = 64, PF_ENV = 128, PF_OPAQUE = 256 };
enum { TF_5551, TF_LA, TF_8888 };
int  gl_init(void);                     /* needs a current GLES2 context */
void gl_lost(void);                     /* the context is gone: forget its objects */
void gl_begin(void);
void gl_end(void);
void gl_program(uint32_t cc0, uint32_t cc1, int flags);
void gl_state(int blend, int ztest, int zwrite, int decal);
void gl_scissor(int x, int y, int w, int h);
void gl_fog(uint32_t rgba, float lod, float thresh);
void gl_bind(int unit, unsigned tex, int linear, int wrap_s, int wrap_t);  /* wrap: 0 clamp 1 repeat 2 mirror */
unsigned gl_texture(int fmt, int w, int h, const void *px, unsigned reuse);
void gl_deltex(unsigned t);
void gl_clear(int color, uint32_t rgba, int depth);
int gl_room(int nvert, int nindex);     /* call before gl_vert / gl_tri */
int gl_vert(GVtx **out);                /* a new vertex; returns its number */
void gl_tri(int a, int b, int c);
extern unsigned tz_gl_epoch;            /* changes when vertex numbers start again */
unsigned gl_page(int f, int w, int h);
void gl_subtexture(unsigned t, int f, int x, int y, int w, int h, const void *px);
void gl_flush(void);
int gl_prog_flags(uint32_t cc0, uint32_t cc1, int two);      /* which of TEX0 TEX1 PRIM ENV the combiner reads */
#ifdef __cplusplus
}
#endif
#endif
