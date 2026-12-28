/* PC stand-in for gl.c: draws the list in plain C, to see pictures under qemu. */
#include "../src/draw.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
typedef struct { int w, h; u8 *px; } Img;
static Img img[4096]; static int nimg;
void be_upload(Tex *t, const u16 *p) {
    if (!t->id) { if (nimg > 4090) nimg = 0; t->id = ++nimg; }
    Img *m = &img[t->id]; free(m->px);
    m->w = t->w; m->h = t->h; m->px = malloc(t->w * t->h * 4);
    for (int i = 0; i < t->w * t->h; i++) {
        const u32 c = p[i]; u8 *o = m->px + i * 4;
        if (t->kind == T_565) { o[0] = (c >> 11) * 255 / 31; o[1] = ((c >> 5) & 63) * 255 / 63; o[2] = (c & 31) * 255 / 31; o[3] = 255; }
        else if (t->kind == T_KEY) { o[0] = (c >> 11) * 255 / 31; o[1] = ((c >> 6) & 31) * 255 / 31; o[2] = ((c >> 1) & 31) * 255 / 31; o[3] = (c & 1) * 255; }
        else { o[0] = (c >> 12) * 17; o[1] = ((c >> 8) & 15) * 17; o[2] = ((c >> 4) & 15) * 17; o[3] = (c & 15) * 17; }
    }
}
void be_forget(Tex *t) { t->id = 0; }
/* what a picture costs: triangles outside, facing away, pixels tested and coloured, shared corners */
unsigned cost_out, cost_back, cost_test, cost_fill, cost_2d, cost_shared, cost_key;
static int W, H; static u8 *fb; static float *zb;
static const float tint0[3];
static void raster(const Batch *b, const Vert *a, const Vert *c, const Vert *d) {
    const Vert *v[3] = { a, c, d }; float X[3], Y[3], Z[3], Q[3];
    for (int i = 0; i < 3; i++) { Q[i] = 1 / v[i]->w; X[i] = (v[i]->x * Q[i] + 1) * W / 2; Y[i] = (1 - v[i]->y * Q[i]) * H / 2; Z[i] = v[i]->z * Q[i]; }
    float ar = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
    if (ar == 0) return;
    if (b->kind == B_3D && b->cull && ar > 0) { cost_back++; return; }       /* counter-clockwise on screen is the front */
    int x0 = floorf(fminf(X[0], fminf(X[1], X[2]))), x1 = ceilf(fmaxf(X[0], fmaxf(X[1], X[2])));
    int y0 = floorf(fminf(Y[0], fminf(Y[1], Y[2]))), y1 = ceilf(fmaxf(Y[0], fmaxf(Y[1], Y[2])));
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    const Img *m = b->tex && b->tex->id ? &img[b->tex->id] : 0;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        const float px = x + .5f, py = y + .5f;
        float l[3];
        l[0] = ((X[1] - px) * (Y[2] - py) - (X[2] - px) * (Y[1] - py)) / ar;
        l[1] = ((X[2] - px) * (Y[0] - py) - (X[0] - px) * (Y[2] - py)) / ar;
        l[2] = 1 - l[0] - l[1];
        if (l[0] < 0 || l[1] < 0 || l[2] < 0) continue;
        if (b->kind == B_2D) cost_2d++; else cost_test++;
        const float z = l[0] * Z[0] + l[1] * Z[1] + l[2] * Z[2]; float *zp = &zb[y * W + x];
        if (b->kind == B_3D && b->depth) {
            int ok = 1;
            switch (b->depthFunc) { case 1: ok = z >= *zp; break; case 2: case 4: ok = z <= *zp; break; case 3: ok = z > *zp; break; case 5: ok = z == *zp; break; case 6: ok = z != *zp; break; }
            if (!ok) continue;
        }
        float q = 0, u = 0, w = 0, c4[4] = { 0 };
        for (int i = 0; i < 3; i++) { const float k = l[i] * Q[i]; q += k; u += k * v[i]->u; w += k * v[i]->v; for (int j = 0; j < 4; j++) c4[j] += k * v[i]->c[j]; }
        u /= q * 4096; w /= q * 4096;
        float t[4] = { 1, 1, 1, 1 };
        for (int j = 0; j < 4; j++) c4[j] /= q * 255;
        if (m) {
            int tx = (int)floorf(u * m->w), ty = (int)floorf(w * m->h);
            tx = ((tx % m->w) + m->w) % m->w; ty = ((ty % m->h) + m->h) % m->h;
            for (int j = 0; j < 4; j++) t[j] = m->px[(ty * m->w + tx) * 4 + j] / 255.f;
        }
        if (b->kind == B_3D && t[3] < .5f) continue;
        if (b->kind == B_3D) cost_fill++;
        float o[4];
        for (int j = 0; j < 4; j++) o[j] = t[j] * c4[j];
        if (b->kind == B_3D && b->tex) for (int j = 0; j < 3; j++) { if (b->env == 1) o[j] *= 2; else if (b->env == 2) o[j] = t[j] + c4[j]; }
        if (b->kind == B_2D) for (int j = 0; j < 3; j++) o[j] += ((b->tint >> (16 - 8 * j)) & 255) / 255.f;
        u8 *f = fb + (y * W + x) * 3;
        for (int j = 0; j < 3; j++) {
            float s = o[j], e = f[j] / 255.f, r;
            if (s > 1) s = 1;
            if (b->kind == B_2D) r = s * o[3] + e * (b->additive ? 1 : 1 - o[3]);
            else if (b->blend) {
                r = s * (b->src <= 0x100 ? o[3] : b->src == 0x102 ? 1 - e : e) + e * (b->dst <= 0x100 ? b->dst / 256.f : b->dst == 0x102 ? 1 - s : s);
            } else r = s;
            f[j] = r > 1 ? 255 : r < 0 ? 0 : (u8)(r * 255 + .5f);
        }
        if (b->kind == B_3D && b->depth && b->depthWrite) *zp = z;
    }
}
static void lerp(Vert *o, const Vert *a, const Vert *b, float t) {
    o->x = a->x + (b->x - a->x) * t; o->y = a->y + (b->y - a->y) * t; o->z = a->z + (b->z - a->z) * t; o->w = a->w + (b->w - a->w) * t;
    o->u = a->u + (b->u - a->u) * t; o->v = a->v + (b->v - a->v) * t;
    for (int i = 0; i < 4; i++) o->c[i] = a->c[i] + (b->c[i] - a->c[i]) * t;
}
static void draw_list(const Frame *f) {
    for (int i = 0; i < f->nb; i++) {
        const Batch *b = &f->b[i];
        if (b->kind == B_CLEAR) {
            for (int k = 0; k < W * H; k++) { fb[k * 3] = b->colour >> 16; fb[k * 3 + 1] = b->colour >> 8; fb[k * 3 + 2] = b->colour; }
            if (b->depth) for (int k = 0; k < W * H; k++) zb[k] = 1;
            continue;
        }
        for (int k = b->first; k < b->first + b->count; k += 3) {
            Vert p[4]; int n = 0;
            { const Vert q[3] = { f->v[f->idx[k]], f->v[f->idx[k + 1]], f->v[f->idx[k + 2]] }; int o[5] = { 0 };
              for (int e = 0; e < 3; e++) { o[0] += q[e].x < -q[e].w; o[1] += q[e].x > q[e].w; o[2] += q[e].y < -q[e].w; o[3] += q[e].y > q[e].w; o[4] += q[e].z < -q[e].w; }
              cost_out += o[0] == 3 || o[1] == 3 || o[2] == 3 || o[3] == 3 || o[4] == 3;
              for (int e = 0; e < 3; e++) for (int j = k + e - 1; j >= b->first && j > k - 32; j--) if (f->idx[j] == f->idx[k + e]) { cost_shared++; break; }
              if (b->tex && b->tex->kind == T_KEY) cost_key++; }
            for (int e = 0; e < 3; e++) {
                const Vert *s = &f->v[f->idx[k + e]], *t = &f->v[f->idx[k + (e + 1) % 3]]; const float ds = s->z + s->w - 1e-4f, dt = t->z + t->w - 1e-4f;
                if (ds > 0) p[n++] = *s;
                if ((ds > 0) != (dt > 0)) lerp(&p[n++], s, t, ds / (ds - dt));
            }
            for (int e = 2; e < n; e++) raster(b, &p[0], &p[e - 1], &p[e]);
        }
    }
}
const u8 *soft_draw(int w, int h) {
    if (w != W || h != H) { W = w; H = h; free(fb); free(zb); fb = calloc(w * h, 3); zb = calloc(w * h, 4); }
    (void)tint0; cost_out = cost_back = cost_test = cost_fill = cost_2d = cost_shared = cost_key = 0;
    if (cur->snapshot) draw_list(saved);
    draw_list(cur);
    if (getenv("BB_COST")) printf("cost verts %d tris %d draws %d out %u back %u shared-corners %u key %u | screens: tested %.2f coloured %.2f 2d %.2f\n", cur->nv, cur->ni / 3, cur->nb, cost_out, cost_back, cost_shared, cost_key, cost_test / (float)(W * H), cost_fill / (float)(W * H), cost_2d / (float)(W * H));
    return fb;
}
