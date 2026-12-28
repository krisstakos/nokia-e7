#include "draw.h"
#include "endless.h"
#include "worlds.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

static Frame *frames[2];
Frame *cur, *saved;
bb_stats bb_stat;
static u32 stamp;
static int have;

/* ------------------------------------------------------------- textures */
#define NTEX 512
static Tex tex[NTEX];
static u32 mix(u32 h, u32 v) { return (h ^ v) * 16777619u; }
static u32 tex_hash(u32 data, u32 pal, u32 bytes) {
    u32 h = 2166136261u, step = bytes > 256 ? (bytes / 64) & ~3u : 4;
    for (u32 i = 0; i + 4 <= bytes; i += step) h = mix(h, R32((data & ~3u) + i));
    if (pal) for (u32 i = 0; i < 512; i += 16) h = mix(h, R16(pal + i));
    return h;
}
static u16 to5551(u16 p) { return (u16)((p & 0xffc0) | ((p & 0x1f) << 1) | 1); }
static Tex *get_tex(u32 data, u32 pal, u32 w, u32 h, int kind) {
    static u16 px[512 * 512];
    if (!data || !w || !h || w > 2048 || h > 2048 || w * h > 512 * 512) return 0;
    u32 slot = (mix(mix(data >> 3, pal >> 3), (u32)kind) >> 4) % NTEX;
    Tex *t = 0, *old = 0;
    for (int i = 0; i < 24; i++) {                      /* a short walk, then the oldest there goes */
        Tex *q = &tex[(slot + i) % NTEX];
        if (q->used && q->data == data && q->pal == pal && q->w == w && q->h == h && q->kind == kind) { t = q; break; }
        if (!old || (old->used && (!q->used || q->last < old->last))) old = q;
    }
    if (t && t->checked == stamp) return t;             /* looked at once a picture */
    const u32 hash = tex_hash(data, pal, w * h * (pal ? 1 : 2));
    if (t && t->hash == hash) { t->checked = t->last = stamp; return t; }
    if (!t) {
        t = old;
        if (t->used) be_forget(t);
        t->data = data; t->pal = pal; t->w = (u16)w; t->h = (u16)h; t->kind = (u8)kind; t->used = 1; t->id = 0;
    }
    t->hash = hash; t->checked = t->last = stamp; t->eye = 0;
    const u32 n = w * h; const u16 *s = (const u16 *)data; const u16 *out = px;
    t->world = 0;                                       /* the endless track's, that has other looks? */
    if (kind != T_4444) for (int k = 0; k < (int)(sizeof world / sizeof *world); k++) if (w == (u32)world[k].w && h == (u32)world[k].h) {
        u32 sg = 2166136261u;
        for (u32 i = 0; i < 64; i++) sg = mix(sg, pal ? R16(pal + ((const u8 *)data)[i * (n / 64)] * 2) : s[i * (n / 64)]);
        if (sg == world[k].sign) t->world = (u8)world[k].id;
    }
    if (kind == T_4444) for (u32 i = 0; i < n; i++) px[i] = (u16)((s[i] << 4) | (s[i] >> 12));
    else if (pal) {
        u16 p[256]; const u8 *b = (const u8 *)data;
        for (int i = 0; i < 256; i++) { p[i] = R16(pal + i * 2); if (kind == T_KEY) p[i] = to5551(p[i]); }
        if (kind == T_KEY) p[0] = 0;
        for (u32 i = 0; i < n; i++) px[i] = p[b[i]];
    } else if (kind == T_KEY) for (u32 i = 0; i < n; i++) px[i] = s[i] ? to5551(s[i]) : 0;
    else {
        out = s;
        /* Bounce's eyes: their pupils lie on the eyeball and need a push forward */
        if (w == 128 && h == 128) t->eye = !s[0] && s[16 * 128 + 80] == 0x20 && s[79 * 128 + 32] == 0xffff && !s[111 * 128 + 80];
    }
    be_upload(t, out);
    bb_stat.uploads++;
    return t;
}
void tex_forget(u32 lo, u32 hi) {
    /* the block may come back with another picture that hashes alike; the saved
     * picture may still show it, so only look again, do not delete */
    for (int i = 0; i < NTEX; i++)
        if (tex[i].used && ((tex[i].data >= lo && tex[i].data < hi) || (tex[i].pal >= lo && tex[i].pal < hi))) {
            tex[i].hash = ~tex[i].hash; tex[i].checked = 0;
        }
}

/* -------------------------------------------------------------- the list */
static Batch *batch(int kind) {
    if (!cur || cur->nb >= MAXB) return 0;
    Batch *b = &cur->b[cur->nb++];
    memset(b, 0, sizeof *b);
    b->kind = (u8)kind; b->first = cur->ni;
    return b;
}
void frame_start(void) {
    if (!cur) {
        frames[0] = malloc(sizeof(Frame)); frames[1] = malloc(sizeof(Frame));
        if (!frames[0] || !frames[1]) return;
        cur = frames[0]; saved = frames[1]; saved->nv = saved->ni = saved->nb = 0; saved->snapshot = 0;
    } else if (have && !cur->snapshot) { Frame *t = cur; cur = saved; saved = t; }
    cur->nv = cur->ni = cur->nb = 0; cur->snapshot = 0;
    const u32 held = bb_stat.texBytes;
    memset(&bb_stat, 0, sizeof bb_stat);
    bb_stat.texBytes = held;
    have = 0;
    stamp++;
}
int bb_has_picture(void) { return cur && (cur->nb > 0 || cur->snapshot); }
/* What the GPU holds stays below this; the oldest unused go first. */
#define TEX_LIMIT (9 * 1024 * 1024)
static void tex_trim(void) {
    u32 total = 0;
    for (int i = 0; i < NTEX; i++) if (tex[i].used && tex[i].id) total += tex[i].w * tex[i].h * 2u;
    bb_stat.texBytes = total;
    while (total > TEX_LIMIT) {
        Tex *old = 0;
        for (int i = 0; i < NTEX; i++) if (tex[i].used && tex[i].id && tex[i].last + 3 < stamp && (!old || tex[i].last < old->last)) old = &tex[i];
        if (!old) return;
        total -= old->w * old->h * 2u;
        be_forget(old); old->used = 0;
    }
}
void frame_finish(void) {
    endless_draw();
    have = bb_has_picture();
    if (bb_stat.uploads) tex_trim();
    if (cur) { bb_stat.verts = (u32)cur->nv; bb_stat.batches = (u32)cur->nb; }
}

/* the game wipes its picture and depth buffers: the GPU does */
u32 hook_clear(u32 rc) {
    CALL(R32(R32(R32(rc + 0x28)) + 8), R32(rc + 0x28), rc + 0x30, 0, 0);
    R32(rc + 0x30) = SCR_W; R32(rc + 0x34) = SCR_H; R32(rc + 0xEC) = 0; R32(rc + 0xF0) = 0;
    R32(rc + 0xF4) = SCR_W; R32(rc + 0xF8) = SCR_H; R32(rc + 0xFC) = SCR_W; R32(rc + 0x100) = SCR_H;
    u32 c = R32(rc + 0x104);
    if ((c & 0xffffff) == 0xff00ff) c = 0xff000000;     /* "no colour" pink */
    Batch *b = batch(B_CLEAR);
    if (bb_run.on && bb_world && bb_top_scene() == bb_game_scene()) c = bb_world == 1 ? 0xff183f3au : 0xff43225au;
    if (b) { b->colour = c; b->depth = R8(rc + 0x119); }
    CALL(R32(R32(R32(rc + 0x2C)) + 0x20), R32(rc + 0x2C), rc + 0x30, 0, 0);
    return 0;
}

/* ------------------------------------------------------------------- 3D */
static u32 n3d; static float vcx, vcy, focal, nearZ = 32, farZ = 26384, err[3];
void draw_set_n3d(u32 n) { n3d = n; }
void draw_set_view(float x, float y, float f) { vcx = x; vcy = y; focal = f; }
void draw_set_range(float n, float f) { nearZ = n; farZ = f; }
void draw_obj_error(const float *e) { err[0] = e[0]; err[1] = e[1]; err[2] = e[2]; }

static inline u8 sat(u32 v) { return (u8)(v > 255 ? 255 : v); }
static void vert_colour(u8 *c, u32 vc, u32 flags, const u8 *flat, u32 env) {
    if (flags & 0x10000) { c[0] = (u8)(vc >> 16); c[1] = (u8)(vc >> 8); c[2] = (u8)vc; return; }
    const u32 l = (vc >> 8) & 255;
    if (flags & 0x10) { c[0] = c[1] = c[2] = (u8)l; return; }
    for (int i = 0; i < 3; i++)
        c[i] = env == 1 ? sat(flat[i] * l * 2 / 255) : env == 2 ? sat(flat[i] + l) : (u8)(flat[i] * l / 255);
}
_Static_assert(sizeof(Vert) == 24, "six words");
static inline float clip_z(float z, float push, float A, float B) {
    if (push == 0 && z >= nearZ && z <= farZ) return A * z + B;
    float e = z + push;
    if (e < nearZ) e = nearZ;
    if (e > farZ) e = farZ;
    return (A * e + B) * z / e;
}
/* all twelve triangle painters of the software renderer end up here */
void hook_nr_tris(u32 nr, u32 tris, u32 count) {
    if (!nr || !tris || !count || !cur) return;
    R32(nr + 100) += count;
    const u32 flags = R32(nr + 0x2C), argb = R32(nr + 0x34);
    const int hasTex = (flags & 0x10) != 0, lit = (flags & 0x1000) != 0, hasZ = flags & 1;
    const u32 rawEnv = R32(nr + 0x3C), env = hasTex && lit ? rawEnv : 0;
    Tex *t = 0;
    if (hasTex) {
        const u32 info = R32(nr + 0x28), bit8 = R32(nr + 0x14) == 1;
        t = get_tex(R32(nr + 0x1C), bit8 ? R32(nr + 0x18) : 0, 1u << (info & 0x1f), 1u << ((info >> 8) & 0x1f),
                    (flags & 0x20) ? T_KEY : T_565);
        if (t && t->world && t->world < 4 && bb_world && bb_run.on) t = get_tex((u32)world[t->world - 1].px[bb_world - 1], 0, t->w, t->h, T_565);
    }
    static const u8 night[3][3] = { { 255, 255, 255 }, { 150, 235, 170 }, { 235, 130, 235 } };      /* the sky's light in each world */
    const u8 *sky = t && t->world == 4 && bb_run.on ? night[bb_world] : 0;
    Batch want; memset(&want, 0, sizeof want);
    want.kind = B_3D; want.env = (u8)env; want.tex = t;
    want.depth = (u8)hasZ; want.depthWrite = (flags & 2) != 0; want.depthFunc = (u8)R32(nr + 0x30);
    want.cull = !(flags & 0x400); want.blend = (flags & 0x8000) != 0;
    if (want.blend) { want.src = (u16)R32(nr + 0x44); want.dst = (u16)R32(nr + 0x48); }
    Batch *b = cur->nb ? &cur->b[cur->nb - 1] : 0;
    if (!b || memcmp(b, &want, offsetof(Batch, first)) || b->first + b->count != cur->ni) {
        b = batch(B_3D);
        if (!b) return;
        want.first = cur->ni; *b = want;
    }
    const u8 alpha = want.blend && want.src <= 0x100 ? sat(want.src) : 255;
    const u8 flat[3] = { (u8)(argb >> 16), (u8)(argb >> 8), (u8)argb };
    const int indirect = (flags & 0x800) != 0, smooth = (flags & 0x2000) != 0;
    const u32 stride = hasTex && !lit ? (hasZ ? 12 : 8) : 16;
    const u32 n3dFlags = n3d ? R32(n3d + 0x80) : 0x40;
    const int persp = (n3dFlags & 0x40) != 0;
    u32 lw = R32(nr + 4), lh = R32(nr + 8);
    if (!lw) lw = SCR_W;
    if (!lh) lh = SCR_H;
    const float iw = 2.0f / lw, ih = 2.0f / lh;
    /* view space straight to clip space, no division */
    const float ax = vcx * iw - 1, bx = -focal * iw, ay = 1 - vcy * ih, by = focal * ih;
    const float A = (farZ + nearZ) / (farZ - nearZ), B = -2 * farZ * nearZ / (farZ - nearZ);
    float bias = 0;
    if (n3d) {
        const int zb = (int)R8(n3d + 0x86) - 0x7F;
        if (zb) { bias = zb * ((farZ - nearZ) / 65535.0f) * 2.5f; if (zb < 0 && bias > -3.5f) bias = -3.5f; if (zb > 0 && bias < 3.5f) bias = 3.5f; }
    }
    const int exact = indirect && persp && focal > 1;
    /* neighbouring triangles bring their own copies of the same corner: one is
     * kept, found again by what is in it */
    static u16 seen[256];
    Vert *v = cur->v + cur->nv; const Vert *const end = cur->v + MAXV - 3;
    u16 *ix = cur->idx + cur->ni; const u16 *const istart = ix, *const iend = cur->idx + MAXI - 3;
    for (u32 k = 0; k < count && v <= end && ix <= iend; k++) {
        const u32 *p[3];
        if (indirect) { const u32 *q = (const u32 *)tris + k * 3; p[0] = (const u32 *)q[0]; p[1] = (const u32 *)q[1]; p[2] = (const u32 *)q[2]; if (!p[0] || !p[1] || !p[2]) continue; }
        else { const u32 q = tris + k * stride * 3; p[0] = (const u32 *)q; p[1] = (const u32 *)(q + stride); p[2] = (const u32 *)(q + stride * 2); }
        for (int i = 0; i < 3; i++) {
            if (lit) vert_colour(v[i].c, p[i][3], flags, flat, rawEnv);
            else if (sky) { v[i].c[0] = sky[0]; v[i].c[1] = sky[1]; v[i].c[2] = sky[2]; }
            else if (hasTex) v[i].c[0] = v[i].c[1] = v[i].c[2] = 255;
            else { v[i].c[0] = flat[0]; v[i].c[1] = flat[1]; v[i].c[2] = flat[2]; }
            v[i].c[3] = alpha;
            if (hasTex) { v[i].u = (s16)(p[i][1] >> 16); v[i].v = (s16)p[i][1]; } else v[i].u = v[i].v = 0;
        }
        if (lit && !smooth) for (int i = 0; i < 3; i++) {
            const u8 m = (u8)((v[0].c[i] + v[1].c[i] + v[2].c[i]) / 3); v[0].c[i] = v[1].c[i] = v[2].c[i] = m;
        }
        float push = bias;
        if (t && t->eye) {
            int lo = 1, hi = 1;
            for (int i = 0; i < 3; i++) {
                if (v[i].u < 2048 || v[i].u > 3113) lo = hi = 0;
                if (v[i].v < 41 || v[i].v > 1065) lo = 0;
                if (v[i].v < 3031 || v[i].v > 4055) hi = 0;
            }
            if ((lo || hi) && push > -6) push = -6;
        }
        if (exact && (s32)p[0][7] > 1 && (s32)p[1][7] > 1 && (s32)p[2][7] > 1) {
            for (int i = 0; i < 3; i++) {
                const float x = (s32)p[i][5] + err[0], y = (s32)p[i][6] + err[1], z = (s32)p[i][7] + err[2];
                v[i].x = ax * z + bx * x; v[i].y = ay * z + by * y; v[i].w = z;
                v[i].z = hasZ ? clip_z(z, push, A, B) : 0;
            }
        } else for (int i = 0; i < 3; i++) {
            const s16 sx = (s16)(p[i][0] >> 16), sy = (s16)p[i][0];
            float z = 0, w = 1;
            if (hasZ) {
                s32 q = (s32)((p[i][2] & 0xffffff) >> 8) - 0x7F;
                if (q < 0) q = 0;
                float e = nearZ + q * (1 / 65535.0f) * (farZ - nearZ);
                if (e < 1) e = 1;
                z = (A * e + B) / e;
                if (persp) w = e;
            }
            v[i].x = (sx * iw - 1) * w; v[i].y = (1 - sy * ih) * w; v[i].z = z * w; v[i].w = w;
        }
        Vert *out = v;
        for (int i = 0; i < 3; i++) {
            const u32 *w = (const u32 *)&v[i];
            u32 h = (w[0] ^ (w[1] << 7 | w[1] >> 25) ^ (w[4] * 31)) * 2654435761u >> 24;
            const int at = seen[h]; const u32 *q = (const u32 *)&cur->v[at];
            if (at < out - cur->v && q[0] == w[0] && q[1] == w[1] && q[2] == w[2] && q[3] == w[3] && q[4] == w[4] && q[5] == w[5]) { *ix++ = (u16)at; continue; }
            seen[h] = (u16)(out - cur->v); *ix++ = seen[h];
            if (out != &v[i]) *out = v[i];
            out++;
        }
        v = out;
    }
    const int made = (int)(ix - istart);
    b->count += made; cur->ni += made; cur->nv = (int)(v - cur->v); bb_stat.tris += made / 3;
}

/* ------------------------------------------------------------------- 2D */
static Vert *quad_batch(Tex *t, int additive, u32 tint, int verts) {
    if (!cur || cur->nv + verts > MAXV || cur->ni + verts > MAXI) return 0;
    Batch *b = cur->nb ? &cur->b[cur->nb - 1] : 0;
    if (!b || b->kind != B_2D || b->tex != t || b->additive != additive || b->tint != tint) {
        b = batch(B_2D);
        if (!b) return 0;
        b->tex = t; b->additive = (u8)additive; b->tint = tint;
    }
    b->count += verts;
    Vert *v = cur->v + cur->nv;
    for (int i = 0; i < verts; i++) cur->idx[cur->ni++] = (u16)cur->nv++;
    return v;
}
static void put(Vert *v, float x, float y, float u, float w, u32 rgba) {
    v->x = x * (2.0f / SCR_W) - 1; v->y = 1 - y * (2.0f / SCR_H); v->z = 0; v->w = 1;
    v->u = (s16)(u * 4096); v->v = (s16)(w * 4096);
    v->c[0] = (u8)(rgba >> 24); v->c[1] = (u8)(rgba >> 16); v->c[2] = (u8)(rgba >> 8); v->c[3] = (u8)rgba;
}
static void quad(Vert *v, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, u32 c) {
    put(v, x0, y1, u0, v1, c); put(v + 1, x1, y1, u1, v1, c); put(v + 2, x1, y0, u1, v0, c);
    v[3] = v[0]; v[4] = v[2]; put(v + 5, x0, y0, u0, v0, c);
}
/* sp: the game's sprite function's stack, surf: the picture (ARGB4444) */
extern int bb_backdrop(void);
int sprite_add(u32 sp, u32 surf) {
    if (R32(sp + 0x7C) != bb_framebuffer || !surf) return 0;
    const u32 w = R32(surf), px = R32(surf + 12); u32 h = R32(surf + 4);
    const s32 sx = (s32)R32(sp + 0xF0), sy = (s32)R32(sp + 0xF4), sw = (s32)R32(sp + 0xF8), sh = (s32)R32(sp + 0xFC);
    if (!px || !w || w > 2048 || sw <= 0 || sh <= 0) return 0;
    if (h < (u32)(sy + sh)) h = (u32)(sy + sh);
    if (h > 2048) return 0;
    const s32 dx0 = (s32)R32(sp + 0x60), dy0 = (s32)R32(sp + 0x64), dx1 = (s32)R32(sp + 0x68), dy1 = (s32)R32(sp + 0x6C);
    const s32 cx0 = (s32)R32(sp + 0x4C), cy0 = (s32)R32(sp + 0x48), cx1 = (s32)R32(sp + 0x44), cy1 = (s32)R32(sp + 0x40);
    if (cx1 <= cx0 || cy1 <= cy0 || dx1 <= dx0 || dy1 <= dy0) return 1;
    const u32 mode = R32(sp + 0x100);
    if (mode > 1) return 0;
    float a = RF(sp + 0x104), ta = RF(sp + 0x118);
    if (a <= 0.004f) return 1;
    if (a > 1) a = 1;
    ta = ta < 0 ? 0 : ta > 1 ? 1 : ta;
    u32 tint = 0; const u32 trgb = R32(sp + 0x11C);
    if (ta > 0) for (int i = 0; i < 24; i += 8) tint |= (u32)(((trgb >> i) & 255) * ta) << i;
    Tex *t = get_tex(px, 0, w, h, T_4444);
    if (!t) return 0;
    const float kx = (float)sw / (dx1 - dx0), ky = (float)sh / (dy1 - dy0);
    float u0 = sx + (cx0 - dx0) * kx, u1 = sx + (cx1 - dx0) * kx, v0 = sy + (cy0 - dy0) * ky, v1 = sy + (cy1 - dy0) * ky;
    if ((u32)sw < w && u1 - u0 > 1) { u0 += 0.5f; u1 -= 0.5f; }     /* keep neighbours in the sheet out */
    if ((u32)sh < h && v1 - v0 > 1) { v0 += 0.5f; v1 -= 0.5f; }
    float x0 = cx0, y0 = cy0, x1 = cx1, y1 = cy1;
    int zoom;
    if (dy1 - dy0 >= SCR_H * 9 / 10 && (zoom = bb_backdrop())) {
        const float cx = (dx0 + dx1) * 0.5f, cy = (dy0 + dy1) * 0.5f, wide = SCR_W * 1.02f / (dx1 - dx0);
        float zy = 1.6f, zx = wide > zy ? wide : zy, up = 0;
        if (zoom == 1) up = (dy1 - dy0) * 0.5f * (zy - 1) * 0.4f;       /* rather the lower part */
        else { zx = wide > 1 ? wide : 1; zy = 1 + 0.7f * (zx - 1); }
        x0 = cx - (dx1 - dx0) * 0.5f * zx; x1 = 2 * cx - x0;
        y0 = cy - (dy1 - dy0) * 0.5f * zy - up; y1 = y0 + (dy1 - dy0) * zy;
        u0 = sx; u1 = sx + sw; v0 = sy; v1 = sy + sh;
    }
    Vert *v = quad_batch(t, mode == 1, tint, 6);
    if (v) quad(v, x0, y0, x1, y1, u0 / w, v0 / h, u1 / w, v1 / h, 0xffffff00u | (u32)(a * 255));
    bb_stat.sprites++;
    return 1;
}
/* our own words in the game's letters; y: the line they stand on; align 0 left, 1 middle, 2 right */
#include "letters.h"
void draw_text(float x, float y, float size, int align, float alpha, const char *t) {
    const int n = (int)(sizeof letter / sizeof *letter); float wide = 0;
    if (alpha <= 0 || !cur) return;
    for (int pass = 0; pass < 2; pass++) {
        float at = align == 0 ? x : align == 1 ? x - wide / 2 : x - wide;
        for (const char *c = t; *c; c++) for (int i = 0; i < n; i++) {
            const Letter *l = &letter[i];
            if (l->c != (unsigned char)*c) continue;
            if (!pass) wide += (l->w - 2) * size;
            else {
                Tex *q = l->h ? get_tex((u32)letterPx, 0, 256, 128, T_4444) : 0;
                Vert *v = q ? quad_batch(q, 0, 0, 6) : 0;
                if (v) quad(v, at, y - l->up * size, at + l->w * size, y + (l->h - l->up) * size, l->x / 256.0f, l->y / 128.0f, (l->x + l->w) / 256.0f, (l->y + l->h) / 128.0f, 0xffffff00u | (u32)(alpha * 255));
                at += (l->w - 2) * size;
            }
            break;
        }
    }
}
void draw_box(float x0, float y0, float x1, float y1, u32 rgba) {
    Vert *v = cur ? quad_batch(0, 0, 0, 6) : 0;
    if (v) quad(v, x0, y0, x1, y1, 0, 0, 0, 0, rgba);
}
/* from 0: the last picture, darkened (behind the pause menu); 1: this picture (fades) */
u32 hook_screen_fill(u32 canvas, float bright, float grey, u32 from) {
    (void)canvas; (void)grey;
    if (!cur) return 0;
    if (bright < 0) bright = 0;
    if (!from) {                    /* no software blur of it: just darker */
        cur->nv = cur->ni = cur->nb = 0; cur->snapshot = 1;
        for (int i = 0; i < saved->nb; i++) if (saved->b[i].tex) saved->b[i].tex->last = stamp;
    }
    if (bright < 0.998f) {
        Vert *v = quad_batch(0, 0, 0, 6);
        if (v) quad(v, 0, 0, SCR_W, SCR_H, 0, 0, 0, 0, (u32)((1 - bright) * 255));
    }
    return 0;
}
/* the picture closes to (or opens from) a circle around cx, cy; 1 = finished */
extern float bb_i_sinf(float), bb_i_cosf(float);
u32 hook_iris(u32 canvas, float t, float dur, s32 cx, s32 cy, u32 open) {
    (void)canvas;
    const float dx = cx > SCR_W / 2 ? cx : SCR_W - cx, dy = cy > SCR_H / 2 ? cy : SCR_H - cy, R = sqrtf(dx * dx + dy * dy);
    float k = dur > 0 && t < dur ? t / dur : 1;
    if (k < 0) k = 0;
    const float r = open ? R * k : R * (1 - k);
    if (r < R) {
        enum { N = 48 };
        Vert *v = quad_batch(0, 0, 0, N * 6);
        if (v) for (int i = 0; i < N; i++, v += 6) {
            const float a0 = i * (6.2831853f / N), a1 = (i + 1) * (6.2831853f / N), o = R * 1.1f + 8;
            const float c0 = bb_i_cosf(a0), s0 = bb_i_sinf(a0), c1 = bb_i_cosf(a1), s1 = bb_i_sinf(a1);
            put(v, cx + r * c0, cy + r * s0, 0, 0, 255); put(v + 1, cx + o * c0, cy + o * s0, 0, 0, 255);
            put(v + 2, cx + o * c1, cy + o * s1, 0, 0, 255); v[3] = v[0]; v[4] = v[2];
            put(v + 5, cx + r * c1, cy + r * s1, 0, 0, 255);
        }
    }
    return t >= dur;
}

