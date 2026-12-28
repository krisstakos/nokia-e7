/* One picture as a list: draw.c fills it while the game runs, gl.c (phone) or
 * tests/soft.c (PC) puts it on the screen. */
#ifndef DRAW_H
#define DRAW_H
#include "bb.h"
typedef struct { float x, y, z, w; s16 u, v; u8 c[4]; } Vert;       /* clip space, uv in 1/4096 */
typedef struct Tex {
    u32 data, pal; u16 w, h; u8 kind, eye, used, world; u32 hash, checked, last;
    unsigned id;                                                    /* the back end's */
} Tex;
enum { T_565, T_KEY, T_4444 };              /* Tex.kind: opaque, cut-out, sprite */
enum { B_CLEAR, B_3D, B_2D };
typedef struct {
    u8 kind, env, depth, depthFunc, depthWrite, cull, blend, additive;
    u16 src, dst;                           /* 3D blend factors as the game has them */
    Tex *tex; u32 colour, tint;
    int first, count;                       /* in idx */
} Batch;
#define MAXV 26000
#define MAXI 40000
#define MAXB 1400
typedef struct { Vert v[MAXV]; u16 idx[MAXI]; Batch b[MAXB]; int nv, ni, nb, snapshot; } Frame;
extern Frame *cur, *saved;

void be_upload(Tex *t, const u16 *px);      /* 565, 5551 or 4444 by kind */
void be_forget(Tex *t);
#endif
