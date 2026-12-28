/* The endless level. data/endless.hgr holds a box of track pieces, each a section
 * of its own; here they are put one behind the other while the ball rolls: always
 * the one behind, the one under the ball and two ahead. The game's own functions
 * do the work (link and unlink sections, place objects with their collision).
 *
 * The run ends when the clock does; rings give time, less and less of it. When
 * the ball has got far from the origin everything moves back there in one go, so
 * the numbers never grow and the track never ends. */
#include "bb.h"
#include "endless.h"
#include "endless_track.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AHEAD 2
#define FAR_AWAY 30000.0f
#define START_X 4150.0f                     /* the first piece begins under the tilting box */
#define START_Y 16010.0f
#define START_Z -13110.0f

EndlessRun bb_run;
EndlessBest bb_best;
int bb_world;
#define TRIAL 60.0f
#define POINTS 0x50                         /* in the scene; the game's score is points x seconds x 10 */
#define PLAYED 0x6C                         /* those seconds. Held at 60 in the new modes, or just waiting would score */

/* ---------------------------------------------------- the game's functions */
typedef struct { u32 s; } Str;
static u32 *str(Str *t, const char *c) { t->s = ~0u; CALL(G(0x64DD0), t, c, 0, 0); return &t->s; }
static void unstr(Str *t) { CALL(G(0x65020), t, 0, 0, 0); }
static u32 find(u32 fn, u32 where, const char *name) {
    Str t; const u32 r = CALL(G(fn), where, str(&t, name), 0, 0); unstr(&t); return r;
}
static u32 find_node(u32 sc, const char *n) { return find(0x85460, R32(sc + 0xAC), n); }
static void link_section(u32 sc, const char *n, int on) {
    Str a, b;
    str(&a, n);
    if (on) { str(&b, "scene"); CALL(G(0x27EB8), sc, &a, &b, 0); unstr(&b); } else CALL(G(0x2E594), sc, &a, 0, 0);
    unstr(&a);
}
static void world(u32 node, float *m) { CALL(G(0x84C08), m, node, 0, 0); }
static void fire(u32 sc, const char *name) {          /* starts a script of the level */
    Str t; const u32 r = CALL(G(0x28058), sc, str(&t, name), 0, 0); unstr(&t);
    if (HP(r)) CALL(G(0x53CE4), r, 2, 0, 0);
}
static void place(u32 obj, const float *r9, const float *p3) {
    /* twice: collision keeps the last two places, and would see a jump as speed */
    for (int i = 0; i < 2; i++) { CALL(G(0x359AC), obj, r9, 1, 0); CALL(G(0x33F7C), obj, p3, 1, 0); }
}
/* the script variables, by name */
static u32 var_find(u32 sc, const char *name) {
    const u32 names = R32(sc + 0x80), n = R32(sc + 0x84), vals = R32(sc + 0x8C);
    if (!HP(names) || !HP(vals) || n > 256) return 0;
    Str t; str(&t, name); u32 r = 0;
    for (u32 i = 0; i < n && !r; i++) if (!CALL(G(0x65E24), names + i * 4, &t, 0, 0)) r = vals + i * 4;
    unstr(&t);
    return r;
}

static u32 clockVar, clockVals;
static u32 clock_var(u32 sc) {
    if (!clockVar || R32(sc + 0x8C) != clockVals) { clockVals = R32(sc + 0x8C); clockVar = var_find(sc, "timer01"); }
    return clockVar;
}

/* ------------------------------------------------------------- the pieces */
typedef struct { u32 obj; int depth, gad; float m[12]; } Thing;         /* where it is in its piece; depth 99: a trigger; gad: moved below, its number + 1 */
typedef struct { u32 node; int linked, n; Thing *t; } Section;
typedef struct { int piece; float x, y, z, yaw; } Placed;               /* piece: 1.. , 0 none */
static Section sec[PIECES + 1];
static Placed line[AHEAD + 2];              /* [0] behind, [1] under the ball, then ahead */
#define GADGETS 24
static u32 gob[PIECES + 1][GADGETS]; static float gst[PIECES + 1][GADGETS];     /* the things that move and what they are doing */
static u32 scene, root, seed = 1;
#define RECENT 9
static int recent[RECENT], made, stuck; static float along, lastTime;

static u32 rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static const TrackPiece *tp(const Placed *p) { return &track[p->piece - 1]; }
static void sec_name(char *b, int i) { sprintf(b, "N_p%02d", i); }
static int by_depth(const void *a, const void *b) { return ((const Thing *)a)->depth - ((const Thing *)b)->depth; }

static int collect(u32 sc) {
    char nm[16];
    for (int i = 1; i <= PIECES; i++) {
        sec_name(nm, i); free(sec[i].t); memset(&sec[i], 0, sizeof sec[i]);
        if (!(sec[i].node = find_node(sc, nm))) return 0;
        sec[i].linked = 1;
    }
    for (int pass = 0; pass < 2; pass++) for (int l = 0; l < 2; l++) {      /* count, then keep */
        const u32 arr = R32(sc + (l ? 0xC0 : 0xB4)), n = R32(sc + (l ? 0xC4 : 0xB8));
        if (!HP(arr) || n > 4096) continue;
        for (u32 k = 0; k < n; k++) {
            const u32 o = R32(arr + k * 4), kids = l && HP(o) && (s32)R32(o + 0x6C) > 0 ? R32(o + 0x68) : 0;
            /* a trigger has an empty node; what feels the ball hangs on the coin's */
            const u32 node = l ? HP(kids) && HP(R32(kids)) ? R32(R32(kids) + 0x3C) : 0 : HP(o) ? R32(o + 0x9C) : 0;
            int depth = 0, at = 0;
            for (u32 q = node; HP(q) && !at && depth < 40; q = R32(q + 0x3C), depth++)
                for (int i = 1; i <= PIECES; i++) if (sec[i].node == q) { at = i; break; }
            if (!at) continue;
            Section *s = &sec[at];
            if (pass) {
                Thing *t = &s->t[s->n]; char g[64]; int p, q; t->obj = o; t->depth = l ? 99 : depth; t->gad = 0; world(node, t->m);
                if (!l && node_name(node, g, sizeof g) && sscanf(g, "O_g%d_%d", &p, &q) == 2 && p == at && q < GADGETS) { t->gad = q + 1; gob[at][q] = o; }
            }
            s->n++;
        }
        if (l) for (int i = 1; i <= PIECES; i++) {
            if (pass) { qsort(sec[i].t, (size_t)sec[i].n, sizeof(Thing), by_depth); continue; }
            sec[i].t = malloc(sizeof(Thing) * (size_t)(sec[i].n + 1)); sec[i].n = 0;
            if (!sec[i].t) return 0;
        }
    }
    return 1;
}
static void put_piece(const Placed *p) {
    const Section *s = &sec[p->piece];
    const float c = cosf(p->yaw), n = sinf(p->yaw);
    for (int i = 0; i < s->n; i++) {
        const float *m = s->t[i].m; float r[9], q[3] = { 0, 0, 0 };
        if (s->t[i].gad) continue;
        if (s->t[i].depth == 99) {          /* follows its coin, but has to be told */
            for (int k = 0; k < 2; k++) CALL(G(0x33F7C), s->t[i].obj, q, 1, 0);
            continue;
        }
        for (int k = 0; k < 3; k++) { r[k] = c * m[k] - n * m[8 + k]; r[3 + k] = m[4 + k]; r[6 + k] = n * m[k] + c * m[8 + k]; }
        q[0] = p->x + c * m[3] - n * m[11]; q[1] = p->y + m[7]; q[2] = p->z + n * m[3] + c * m[11];
        place(s->t[i].obj, r, q);
    }
}
/* ------------------------------------------------------------ the machines */
static void to_world(const Placed *p, const TrackPoint *t, float *o);
/* What tools/endless.py calls a gadget: s along the piece, side, up, and
 *   BOOST  a speed, b half its width, c half its length     TRAMP  a speed upwards, b half its width, c where it lands
 *   CANNON a height of the shot, b where it lands, c reach  HAMMER a when, b seconds a stroke
 *   ROCK   a how far it rolls, b speed, c when              ICE    -
 *   RAFT   a how far sideways, b how fast, c when           TILE   a seconds until it falls, b half its size */
static float gtime, hit, flight = -1; static const Gadget *shot; static Placed shotAt; static int flash;
static float at_path(const Placed *p, float s, float *o) {      /* a place on the middle line and its direction */
    const TrackPiece *t = tp(p); int i = 0; float v[3];
    while (i + 2 < t->n && t->p[i + 1].s <= s) i++;
    const float k = (s - t->p[i].s) / (t->p[i + 1].s - t->p[i].s);
    to_world(p, &t->p[i], o); to_world(p, &t->p[i + 1], v);
    const float yaw = atan2f(v[2] - o[2], v[0] - o[0]);
    for (int q = 0; q < 3; q++) o[q] += k * (v[q] - o[q]);
    return yaw;
}
static float gad_at(const Placed *p, const Gadget *g, float s, float side, float up, float *o) {
    const float yaw = at_path(p, s, o); (void)g;
    o[0] -= sinf(yaw) * side; o[1] += up; o[2] += cosf(yaw) * side;
    return yaw;
}
/* yaw, then a turn about the way it points (roll) or about its side (pitch) */
static void turned(float yaw, float roll, float pitch, float *r) {
    const float c = cosf(yaw), n = sinf(yaw), a = cosf(roll), b = sinf(roll), e = cosf(pitch), f = sinf(pitch);
    const float m[9] = { e, -f, 0, a * f, a * e, -b, b * f, b * e, a };
    for (int k = 0; k < 3; k++) { r[k] = c * m[k] - n * m[6 + k]; r[3 + k] = m[3 + k]; r[6 + k] = n * m[k] + c * m[6 + k]; }
}
typedef struct { float p[3], yaw, c, n; } Spot;
static Spot spot[PIECES + 1][GADGETS];
static void gadgets_place(const Placed *p) {
    const TrackPiece *t = tp(p);
    for (int i = 0; i < t->gadgets; i++) {
        const Gadget *g = &t->g[i]; Spot *q = &spot[p->piece][i];
        q->yaw = gad_at(p, g, g->s, g->side, g->up, q->p); q->c = cosf(q->yaw); q->n = sinf(q->yaw);
    }
}
static void move_to(u32 obj, const float *r, const float *p) { CALL(G(0x359AC), obj, r, 1, 0); CALL(G(0x33F7C), obj, p, 1, 0); }
/* every machine of a piece to where it is now; jump: from somewhere else, not by moving */
static void gadgets_move(const Placed *p, int jump) {
    const TrackPiece *t = tp(p);
    for (int i = 0; i < t->gadgets; i++) {
        const Gadget *g = &t->g[i]; const u32 o = gob[p->piece][i]; float *st = &gst[p->piece][i], q[3], r[9], yaw;
        const Spot *w = &spot[p->piece][i];
        if (!g->moves || !o || (!jump && *st == 0 && (g->kind == G_ICE || g->kind == G_TILE))) continue;
        memcpy(q, w->p, sizeof q); yaw = w->yaw;
        if (g->kind == G_HAMMER) {
            /* up slowly, a moment there, down fast, lies there */
            const float k = fmodf(gtime + g->a, g->b) / g->b, up = 1.35f;
            const float a = k < .45f ? up * k / .45f : k < .62f ? up : k < .72f ? up * (1 - (k - .62f) * (k - .62f) * 100) : 0;
            if (*st > .05f && a <= .05f && k > .6f && p == &line[1]) fire(scene, "T_s_hammer");
            if (!jump && a == *st) continue;                    /* rests */
            *st = a;
            turned(g->side > 0 ? yaw + 3.14159265f : yaw, -a, 0, r);
        } else if (g->kind == G_ROCK) {
            const float d = fmodf(gtime * g->b + g->c * g->a, g->a);
            yaw = gad_at(p, g, g->s - d, g->side, g->up, q); turned(yaw, 0, d / g->up, r);
            if (*st > d) jump = 1;
            *st = d;
        } else if (g->kind == G_RAFT) {
            const float m = g->a * sinf(gtime * g->b + g->c); q[0] -= w->n * m; q[2] += w->c * m; turned(yaw, 0, 0, r);
        } else {
            turned(yaw, 0, 0, r);
            if (g->kind == G_TILE && *st > g->a) { const float f = *st - g->a; q[1] -= f < 1.5f ? 1500 * f * f : 9000; }
            else if (g->kind == G_TILE && *st > 0) q[1] -= 7 * (1 + sinf(*st * 60));
            if (g->kind == G_ICE && *st > 0) { q[1] -= 9000; if (*st > 1 && !jump) continue; *st = 2; jump = 1; }
        }
        if (jump) place(o, r, q); else move_to(o, r, q);
    }
}
static void gadgets_reset(const Placed *p) { gadgets_place(p); memset(gst[p->piece], 0, sizeof gst[0]); gadgets_move(p, 1); }
static void set_speed(u32 ball, float x, float y, float z) { RF(ball + 0x38) = x; RF(ball + 0x3C) = y; RF(ball + 0x40) = z; }
/* throws the ball so that it comes down at place `to` of the piece */
static void throw_to(u32 ball, const Placed *p, const float *b, float vy, float to, float side) {
    float q[3]; gad_at(p, 0, to, side, 110, q);
    const float g = -RF(D(0x400204)), dy = q[1] - b[1], w = vy * vy - 2 * g * dy, t = (vy + sqrtf(w > 0 ? w : 0)) / g;
    set_speed(ball, (q[0] - b[0]) / t, vy, (q[2] - b[2]) / t);
}
/* what they do to the ball; b: where it is */
static void gadgets_act(u32 ball, const Placed *p, const float *b, float dt) {
    const TrackPiece *t = tp(p);
    for (int i = 0; i < t->gadgets; i++) {
        const Gadget *g = &t->g[i]; float *st = &gst[p->piece][i], q[3]; const u32 o = gob[p->piece][i];
        if (g->kind == G_RAFT) continue;
        float c = spot[p->piece][i].c, n = spot[p->piece][i].n; memcpy(q, spot[p->piece][i].p, sizeof q);
        if (g->kind == G_ROCK) { const float yaw = gad_at(p, g, g->s - *st, g->side, g->up, q); c = cosf(yaw); n = sinf(yaw); }
        const float dx = b[0] - q[0], dy = b[1] - q[1], dz = b[2] - q[2], ahead = c * dx + n * dz, side = -n * dx + c * dz;
        if (g->kind == G_TILE) {
            if (*st > 0) *st += dt;
            else if (fabsf(ahead) < g->b && fabsf(side) < g->b && dy > 0 && dy < 190) { *st = dt; fire(scene, "T_s_tile"); }
            continue;
        }
        if (fabsf(ahead) > 1100 || fabsf(dy) > 900) continue;
        if (g->kind == G_BOOST) {
            if (*st > 0) { *st -= dt; if (*st < 0) *st = 0; }
            if (*st == 0 && fabsf(ahead) < g->c && fabsf(side) < g->b && dy < 190 && dy > -100) {
                at_path(p, g->s + 700 < t->len ? g->s + 700 : t->len, q); const float v = hypotf(RF(ball + 0x38), RF(ball + 0x40)), w = v > g->a ? v : g->a;
                const float hx = q[0] - b[0], hz = q[2] - b[2], l = hypotf(hx, hz) + 1;      /* towards the middle further on */
                set_speed(ball, w * hx / l, RF(ball + 0x3C) < 0 ? RF(ball + 0x3C) : 0, w * hz / l); *st = 1; fire(scene, "T_s_boost");
            }
        } else if (g->kind == G_TRAMP) {
            if (*st > 0) { *st -= dt; if (*st < 0) *st = 0; }
            if (*st == 0 && ahead > -210 && ahead < 210 && fabsf(side) < g->b && dy < 210 && dy > -100) { throw_to(ball, p, b, g->a, g->c, side * .5f + g->side); *st = 1; fire(scene, "T_s_tramp"); }
        } else if (g->kind == G_CANNON) {
            if (flight < 0 && *st == 0 && ahead > -g->c && ahead < g->c && fabsf(side) < 600) { flight = 0; shot = g; shotAt = *p; *st = 1; fire(scene, "T_s_load"); }
        } else if (g->kind == G_HAMMER) {
            const float in = g->side > 0 ? -side : side;            /* along the arm */
            if (*st < .3f && fabsf(ahead) < 190 && in > 60 && in < 1190 && dy < 230 && hypotf(RF(ball + 0x38), RF(ball + 0x40)) > 1) {
                const float a = fmodf(gtime + g->a, g->b) / g->b;
                if (a > .66f && a < .76f) { const float k = g->side > 0 ? -350 : 350; set_speed(ball, c * 350 - n * k, 700, n * 350 + c * k); fire(scene, "T_s_hammer"); }
                else if (dy < 170) { const float k = ahead < 0 ? -1 : 1, v = c * RF(ball + 0x38) + n * RF(ball + 0x40); if (v * k < 0) set_speed(ball, k * c * 160, 120, k * n * 160); }     /* it lies in the way */
            }
        } else if (g->kind == G_ROCK) {
            /* off to the side, away from the nearer edge, and on */
            if (hypotf(ahead, side) < g->up + 65 && fabsf(dy) < g->up + 80 && gtime > hit) { const float k = fabsf(g->side) > 250 ? (g->side < 0 ? 1 : -1) : side < 0 ? -1 : 1; set_speed(ball, c * 250 - n * 750 * k, 620, n * 250 + c * 750 * k); hit = gtime + .8f; fire(scene, "T_s_hammer"); }
        } else if (g->kind == G_ICE && *st == 0 && o && fabsf(ahead) < 205 && fabsf(side) < 185 && fabsf(dy) < 205) {
            char nm[24]; sprintf(nm, "T_g%02d_%d", p->piece, i); fire(scene, nm); *st = 1;
            RF(ball + 0x38) *= .96f; RF(ball + 0x40) *= .96f; R32(scene + 0x4C) += 1; R32(scene + POINTS) += 2;         /* a coin's worth */
        }
    }
}
/* in the cannon and through the air; 1 while the ball is ours */
static int fly(u32 ball, float dt) {
    float a[3], z[3], q[3], r[3];
    if (flight < 0) return 0;
    gad_at(&shotAt, shot, shot->s, 0, 230, a); gad_at(&shotAt, shot, shot->b, 0, 130, z);
    const float wait = .55f, air = 2.1f, was = flight; flight += dt;
    camera_snap();                          /* stays right behind it */
    if (was < wait && flight >= wait) { fire(scene, "T_s_shoot"); flash = 5; }
    const float mid = wait + air * .5f;
    if (was < mid && flight >= mid) { bb_world = (bb_world + 1) % 3; flash = 14; }       /* down into another world */
    float k = (flight - wait) / air, e = (was - wait) / air; k = k < 0 ? 0 : k > 1 ? 1 : k; e = e < 0 ? 0 : e;
    for (int i = 0; i < 3; i++) { q[i] = a[i] + (z[i] - a[i]) * k; r[i] = a[i] + (z[i] - a[i]) * e; }
    q[1] += 4 * shot->a * k * (1 - k); r[1] += 4 * shot->a * e * (1 - e);
    CALL(G(0x33F7C), ball, q, 1, 0);
    if (k < 1) set_speed(ball, (q[0] - r[0]) / dt, (q[1] - r[1]) / dt, (q[2] - r[2]) / dt);
    else { const float l = hypotf(z[0] - a[0], z[2] - a[2]); set_speed(ball, 2600 * (z[0] - a[0]) / l, -300, 2600 * (z[2] - a[2]) / l); flight = -1; }
    return 1;
}
static float awake[PIECES + 1];
static void show(int i, int on) {
    char nm[16];
    if (i < 1 || sec[i].linked == on) return;
    sec_name(nm, i); link_section(scene, nm, on); sec[i].linked = on;
    if (!on) awake[i] = 7;
}
static void to_world(const Placed *p, const TrackPoint *t, float *o) {
    const float c = cosf(p->yaw), n = sinf(p->yaw);
    o[0] = p->x + c * t->x - n * t->z; o[1] = p->y + t->y; o[2] = p->z + n * t->x + c * t->z;
}
/* something not seen lately, not too hard yet, that keeps the track heading away */
static int choose(float yaw) {
    const int last = line[AHEAD].piece ? tp(&line[AHEAD])->pace : 0;
#ifdef BB_BOT
    { const char *e = getenv("BB_FIRST"); for (int i = 0; e && i < made; i++) if ((e = strchr(e, ','))) e++; if (e && atoi(e) > 0) return atoi(e); }
#endif
    if (made == 0) return 1;                                /* hills with boosts: off we go */
    if (made % 7 == 6) return CANNON_PIECE;                  /* on to the next world */
    int sum = 0, w[PIECES + 1];
    for (int i = 1; i <= PIECES; i++) {
        const TrackPiece *t = &track[i - 1];
        w[i] = t->level > bb_run.level ? 0 : t->weight;
        for (int k = 0; k < RECENT; k++) if (recent[k] == i) w[i] = 0;
        if (t->pace == 2 && last == 2) w[i] = 0;                /* after a hard one something fast */
        if (t->pace == 2 && last != 2) w[i] *= 2;
        for (int k = 0; k < AHEAD + 2; k++) if (line[k].piece == i) w[i] = 0;
        float turn = t->yaw; if (fabsf(turn) > 3.2f) turn = 0;  /* the spiral: once around */
        if (fabsf(yaw + turn) > 1.4f && fabsf(yaw + turn) > fabsf(yaw)) w[i] = 0;
        if (t->level && t->level + 1 >= bb_run.level) w[i] = w[i] * 3 / 2;     /* the new ones a bit more often */
        sum += w[i];
    }
    if (!sum) return line[1].piece == 1 || line[2].piece == 1 ? 4 : 1;
    int k = (int)(rnd() % (u32)sum);
    for (int i = 1; i <= PIECES; i++) if ((k -= w[i]) < 0) return i;
    return 1;
}
static void add_next(Placed *to, const Placed *from) {
    if (from->piece) {
        const TrackPiece *t = tp(from); float o[3];
        to_world(from, &t->p[t->n - 1], o);
        to->x = o[0]; to->y = o[1]; to->z = o[2]; to->yaw = from->yaw + t->yaw;
        while (to->yaw > 3.14159265f) to->yaw -= 6.28318531f;
        while (to->yaw < -3.14159265f) to->yaw += 6.28318531f;
    } else { to->x = START_X; to->y = START_Y; to->z = START_Z; to->yaw = 0; }
    to->piece = choose(to->yaw);
    recent[made++ % RECENT] = to->piece;
    put_piece(to); show(to->piece, 1); gadgets_reset(to);
}
static void step_on(void) {
    const int old = line[0].piece;
    memmove(line, line + 1, sizeof line - sizeof line[0]);
    line[AHEAD + 1].piece = 0;
    show(old, 0);
    add_next(&line[AHEAD + 1], &line[AHEAD]);
    bb_run.pieces++; bb_run.level = bb_run.pieces / 6;
}

/* The engine walks through every object of the level several times a tick, also
 * those of pieces that lie in the box. While it does, it only gets to see the ones
 * in use. A piece stays awake for a while after it has gone, so that its coins come
 * back. Not so for the triggers: objects keep the number of theirs in the list
 * (0x19F28, 0x1CDDC, 0x35248), so that list has to stay as it is. */
#define MAXTHINGS 1024
static u8 owner[MAXTHINGS]; static u32 few[MAXTHINGS], all[2];      /* which piece each belongs to; the short list; what was there */
static void owners(u32 sc) {
    const u32 arr = R32(sc + 0xB4), n = R32(sc + 0xB8);
    memset(owner, 0, sizeof owner); memset(awake, 0, sizeof awake);
    if (HP(arr) && n <= MAXTHINGS) for (int i = 1; i <= PIECES; i++) for (int k = 0; k < sec[i].n; k++) if (sec[i].t[k].depth != 99)
        for (u32 j = 0; j < n; j++) if (R32(arr + j * 4) == sec[i].t[k].obj) { owner[j] = (u8)i; break; }
}
int endless_awake(u32 sc, int on) {               /* returns whether the list was short */
    static int shortened; const int was = shortened;
    if (on) {
        shortened = 0;
        const u32 arr = R32(sc + 0xB4), n = R32(sc + 0xB8); u32 m = 0;
        if (!bb_run.on || sc != scene || !HP(arr) || n > MAXTHINGS) return was;
        for (u32 j = 0; j < n; j++) if (!owner[j] || sec[owner[j]].linked || awake[owner[j]] > 0) few[m++] = R32(arr + j * 4);
        all[0] = arr; all[1] = n; R32(sc + 0xB4) = (u32)few; R32(sc + 0xB8) = m; shortened = 1;
    } else if (shortened) {
        if (R32(sc + 0xB4) == (u32)few) { R32(sc + 0xB4) = all[0]; R32(sc + 0xB8) = all[1]; }
        shortened = 0;
    }
    return was;
}
/* ------------------------------------------------------------- the ball */
static void ball_pos(u32 ball, float *p) { float m[12]; world(R32(ball + 0x9C), m); p[0] = m[3]; p[1] = m[7]; p[2] = m[11]; }
/* the nearest place on a piece's middle line; returns the distance to it, flat */
static float nearest(const Placed *p, const float *b, float lo, float hi, float *s, float *y, float *side, float *half) {
    const TrackPiece *t = tp(p); const float c = cosf(p->yaw), n = sinf(p->yaw);
    const float dx = b[0] - p->x, dz = b[2] - p->z, x = c * dx + n * dz, z = -n * dx + c * dz, h = b[1] - p->y;
    float best = 1e18f;
    for (int i = 0; i + 1 < t->n; i++) {
        const TrackPoint *a = &t->p[i], *e = a + 1;
        if (e->s < lo || a->s > hi) continue;
        const float ex = e->x - a->x, ez = e->z - a->z, l = ex * ex + ez * ez;
        float k = l > 0 ? ((x - a->x) * ex + (z - a->z) * ez) / l : 0; k = k < 0 ? 0 : k > 1 ? 1 : k;
        const float qx = x - a->x - k * ex, qz = z - a->z - k * ez, qy = a->y + k * (e->y - a->y), d = qx * qx + qz * qz;
        const float cost = d + (h - qy) * (h - qy) * .25f;          /* the spiral lies above itself */
        if (cost < best) {
            best = cost; *s = a->s + k * (e->s - a->s); *y = p->y + qy; *half = a->half + k * (e->half - a->half);
            *side = (qx * -ez + qz * ex) / sqrtf(l > 1 ? l : 1);
        }
    }
    return best > 1e17f ? 1e9f : fabsf(*side);
}
static float heading(float x, float z) { return atan2f(x, z) * 57.29578f; }
static void respawn(u32 ball) {
    if (stuck > 0 || flight >= 0) return;   /* on its way already */
    gadgets_reset(&line[1]); if (line[2].piece) gadgets_reset(&line[2]);
    const TrackPiece *t = tp(&line[1]); float s = along - 250, w[3], v[3];
    for (int i = 0; i < 6; i += 2) if (t->gap[i + 1] > 0 && s > t->gap[i] - 420 && s < t->gap[i + 1] + 60) s = t->gap[i] - 420;
    if (s < 120) s = 120;
    int i = 0; while (i + 2 < t->n && t->p[i + 1].s <= s) i++;
    const float k = (s - t->p[i].s) / (t->p[i + 1].s - t->p[i].s);
    to_world(&line[1], &t->p[i], w); to_world(&line[1], &t->p[i + 1], v);
    float at[3]; for (int q = 0; q < 3; q++) at[q] = w[q] + k * (v[q] - w[q]);
    if (!strcmp(t->name, "fork") && s > 500 && s < 4700) {        /* no floor in the middle there */
        const float a = sinf(3.14159265f * (s - 500) / 4200), l = hypotf(v[0] - w[0], v[2] - w[2]), o = -(225 + 620 * a * a);
        at[0] += -(v[2] - w[2]) / l * o; at[2] += (v[0] - w[0]) / l * o;
    }
    at[1] += 170;
    for (int q = 0; q < 2; q++) CALL(G(0x33F7C), ball, at, 1, 0);
    { const float l = hypotf(v[0] - w[0], v[2] - w[2]) + 1; set_speed(ball, 1100 * (v[0] - w[0]) / l, 0, 1100 * (v[2] - w[2]) / l); }     /* rolling already */
    RF(ball + 0x148) = heading(v[0] - w[0], v[2] - w[2]);
    camera_snap();
    bb_run.falls++; stuck = 20;
}
/* all of it back towards the origin, in one picture */
static void shift(u32 ball, const float *b) {
    const float d[3] = { -b[0], -b[1], -b[2] }; float p[3];
    for (int i = 0; i < AHEAD + 2; i++) if (line[i].piece) {
        line[i].x += d[0]; line[i].y += d[1]; line[i].z += d[2]; put_piece(&line[i]); gadgets_place(&line[i]); gadgets_move(&line[i], 1);
    }
    for (int i = 0; i < 3; i++) p[i] = b[i] + d[i];
    for (int i = 0; i < 2; i++) CALL(G(0x33F7C), ball, p, 1, 0);
    camera_shift(d);
    bb_run.shifts++;
}

/* ----------------------------------------------------------- the best runs */
static int loaded;
static void save_name(char *p, int cap) { snprintf(p, (size_t)cap, "%s/endless.sav", bb_save_dir()); }
void endless_load(void) {
    if (loaded) return;
    loaded = 1;
    char p[300]; save_name(p, sizeof p); FILE *f = fopen(p, "r"); int m, c, t, r, u;
    if (!f) return;
    EndlessBest *e = &bb_best;
    if (fscanf(f, "%d %d %d %d %d", &m, &c, &t, &r, &u) == 5 && m >= 0 && c >= 0 && t >= 0 && r >= 0) { bb_best.metres = m; bb_best.coins = c; bb_best.seconds = t; bb_best.runs = r; bb_best.unlocked = u != 0; }
    int q[7];                               /* the second line came with the modes */
    if (fscanf(f, "%d %d %d %d %d %d %d", q, q + 1, q + 2, q + 3, q + 4, q + 5, q + 6) == 7 && q[0] >= 0 && q[0] < MODES) {
        e->mode = q[0]; e->trialScore = q[1]; e->trialMetres = q[2]; e->rushRate = q[3]; e->rushMetres = q[4]; e->exploreMetres = q[5]; e->exploreFalls = q[6];
    }
    fclose(f);
}
void endless_save(void) {
    char p[300]; save_name(p, sizeof p); FILE *f = fopen(p, "w");
    if (!f) { bb_log("cannot write %s", p); return; }
    fprintf(f, "%d %d %d %d %d\n", bb_best.metres, bb_best.coins, bb_best.seconds, bb_best.runs, bb_best.unlocked);
    const EndlessBest *e = &bb_best;
    fprintf(f, "%d %d %d %d %d %d %d\n", e->mode, e->trialScore, e->trialMetres, e->rushRate, e->rushMetres, e->exploreMetres, e->exploreFalls); fclose(f);
}
static void log_run(void) {
    static const char *const m[] = { "trial", "rush", "explore", "survival" };
    bb_log("endless %s: %d m, %d coins, score %d, %d a minute, %d s, %d falls, level %d, %d shifts", m[bb_best.mode], bb_run.metres, bb_run.coins, bb_run.score, bb_run.rate, (int)bb_run.seconds, bb_run.falls, bb_run.level, bb_run.shifts);
}
static void finish(void) {
    if (!bb_run.on || bb_run.over) return;
    bb_run.over = 1; endless_load();
    if (bb_best.mode == M_TRIAL) {
        bb_run.record = bb_run.score > bb_best.trialScore;
        if (bb_run.record) { bb_best.trialScore = bb_run.score; bb_best.trialMetres = bb_run.metres; }
    } else {
        bb_run.record = bb_run.metres > bb_best.metres;
        if (bb_run.record) bb_best.metres = bb_run.metres;
        if (bb_run.coins > bb_best.coins) bb_best.coins = bb_run.coins;
        if ((int)bb_run.seconds > bb_best.seconds) bb_best.seconds = (int)bb_run.seconds;
    }
    bb_best.runs++; endless_save(); log_run();
}
/* Rush and Explore end when the player leaves: every pause keeps what there is so far */
static int endlessMode(void) { return bb_best.mode == M_RUSH || bb_best.mode == M_EXPLORE; }
static void keep_so_far(void) {
    EndlessBest *e = &bb_best; int better = 0;
    if (!endlessMode() || bb_run.seconds < 1) return;
    if (e->mode == M_RUSH) {
        if (bb_run.seconds >= 60 && bb_run.rate > e->rushRate) { e->rushRate = bb_run.rate; e->rushMetres = bb_run.metres; better = 1; }
    } else if (bb_run.metres > e->exploreMetres || (bb_run.metres == e->exploreMetres && bb_run.falls < e->exploreFalls)) {
        e->exploreMetres = bb_run.metres; e->exploreFalls = bb_run.falls; better = 1;
    }
    if (better) { bb_run.record = 1; endless_save(); }
    log_run();
}

/* ------------------------------------------------------------ every tick */
static void start(u32 sc) {
    clockVar = 0; scene = sc; made = 0; along = 0; lastTime = -1; stuck = 0;
    memset(&bb_run, 0, sizeof bb_run);
    if (!find_node(sc, "D_respawn")) return;
    if (!collect(sc)) { bb_log("endless: track pieces missing"); return; }
    bb_log("endless: %d things in piece 1, %d objects, %d triggers", sec[1].n, (int)R32(sc + 0xB8), (int)R32(sc + 0xC4));
    endless_load();
    memset(line, 0, sizeof line); memset(recent, 0, sizeof recent);
    seed = bb_best.mode == M_TRIAL ? 20261223 : (u32)host_time_us() | 1;     /* a race needs the same track */
#ifdef BB_BOT
    { const char *e = getenv("BB_SEED"); if (bb_best.mode != M_TRIAL) seed = e ? (u32)atoi(e) * 2654435761u | 1 : 12345; }
#endif
    for (int i = 0; i < 8; i++) rnd();
    owners(sc);
    for (int i = 1; i <= PIECES; i++) { show(i, 0); awake[i] = 1; }
    bb_world = 0; flight = -1; flash = 0; gtime = hit = 0; memset(gst, 0, sizeof gst);
    bb_run.on = 1; bb_run.passed = -628;    /* 0 m is where the ball drops */
    for (int i = 1; i < AHEAD + 2; i++) add_next(&line[i], &line[i - 1]);
}
/* before the game's own tick; sc is the scene being played */
void endless_before(u32 sc) {
    static u32 clock0;                      /* a level's nodes may lie where the last one's did */
    const u32 r = R32(sc + 0xAC), first = R32(sc + 0xB4);
    if (!HP(r) || !HP(first)) { root = 0; bb_run.on = 0; return; }
    if (r != root || first != clock0) { root = r; clock0 = first; start(sc); }
    if (!bb_run.on) return;
    const u32 ball = R32(sc + 0xE4);
    if (bb_best.mode != M_SURVIVAL) RF(sc + PLAYED) = 60;
    if (HP(ball) && line[1].piece) {        /* each piece has its speed; a little more as it goes on */
        RF(ball + 0x15C) = tp(&line[1])->top * (bb_run.level > 6 ? 1.18f : 1 + .03f * bb_run.level);
        RF(ball + 0x1E8) = 3000;            /* and a stronger push than the 2000 of the levels */
    }
}
void endless_after(u32 sc) {
    if (!bb_run.on || bb_run.over || sc != scene) return;
    const u32 ball = R32(sc + 0xE4), tv = clock_var(sc);
    if (!HP(ball)) return;
    bb_run.coins = (int)R32(sc + 0x4C);
    if (tv && bb_best.mode != M_SURVIVAL) {
        /* the game takes the time off the clock elsewhere: see what is gone since we last set it */
        float t = RF(tv);
        RF(sc + PLAYED) = 60;
        if (lastTime > 0 && t > lastTime + 2) { t -= 4; bb_run.rings++; R32(sc + POINTS) += 2; }     /* a ring: as good as a coin, not time */
        if (lastTime > 0 && t < lastTime) bb_run.seconds += lastTime - t;
        if (bb_best.mode == M_TRIAL && lastTime > 0 && (t <= 0 || bb_run.seconds >= TRIAL)) { RF(tv) = 0; bb_run.score = (int)(R32(sc + POINTS) * 600); finish(); return; }
        /* what it shows: down from a minute, or up; never 0, that would be the end */
        RF(tv) = lastTime = bb_best.mode == M_TRIAL ? TRIAL - bb_run.seconds : bb_run.seconds + .05f;
    } else if (tv) {
        const float t = RF(tv);
        if (lastTime > 0 && t > lastTime + 2) {             /* a ring: worth less as it goes on */
            float bonus = 3.2f - 0.3f * bb_run.level; if (bonus < 0.8f) bonus = 0.8f;
            RF(tv) = lastTime + bonus > 40 ? 40 : lastTime + bonus; bb_run.rings++;
        }
        if (lastTime > 0 && t < lastTime) bb_run.seconds += lastTime - t;
        lastTime = RF(tv);
        if (t <= 0 && bb_run.seconds > 1) { finish(); return; }
    }
    bb_run.score = (int)(R32(sc + POINTS) * RF(sc + PLAYED) * 10);
    bb_run.rate = bb_run.seconds > 5 ? (int)(bb_run.score * 60.0f / bb_run.seconds) : 0;
    if (stuck > 0) stuck--;
    const u32 app = bb_app(); float dt = app ? RF(app + 0x3C4) : bb_last_dt;
    if (!(dt > .002f)) dt = .002f;
    if (dt > .05f) dt = .05f;
    gtime += dt; for (int i = 1; i <= PIECES; i++) if (awake[i] > 0) awake[i] -= dt;
    const int flying = fly(ball, dt);
    float b[3], s = 0, y = 0, side = 0, half = 0; ball_pos(ball, b);
    nearest(&line[1], b, along - 700, along + (flying ? 2500 : 900), &s, &y, &side, &half);
    static u32 turn; turn++;
    if (line[1].piece) gadgets_move(&line[1], 0);
    if (line[2].piece && (turn & 1)) gadgets_move(&line[2], 0);
    if (!flying) { gadgets_act(ball, &line[1], b, dt); if (line[2].piece) gadgets_act(ball, &line[2], b, dt); }
    const TrackPiece *t = tp(&line[1]);
    if (s > along && b[1] > y - 500) {
        along = s;
        const int m = (int)((bb_run.passed + along) / 100);
        if (m > bb_run.metres) bb_run.metres = m;
    }
    if (along > t->len - 60) {
        bb_run.passed += t->len; along = 0; step_on();
        if (fabsf(b[0]) > FAR_AWAY || fabsf(b[1]) > FAR_AWAY || fabsf(b[2]) > FAR_AWAY) shift(ball, b);
        return;
    }
    bb_run.lost = b[1] < y - 700 || fabsf(side) > half + 1500;
    if (b[1] < y - 1100 || fabsf(side) > half + 2200) respawn(ball);
}

/* ------------------------------------------------------------- our words */
unsigned bb_map_seen; int bb_map_here;

static const char *const modeName[MODES] = { "Time Trial", "Rush", "Explore", "Survival" };
static const char *const modeText[MODES] = { "One minute. Get the best score!", "No limit. Most points per minute!", "Endless lives. How far can you go?", "Rings give time. Stay in the race!" };
static int menu, left, going; static u32 held, blocked;             /* menu 1: choose a mode, 2: how the last run went */
#define ROW_Y 72
#define ROW_H 27
static int on_map(void) { return bb_map_seen && bb_frame_no <= bb_map_seen + 1; }
static void choose_mode(int go) {
    menu = 0;
    if (go) { going = 90; endless_save(); }
}
u32 endless_menu_keys(u32 want) {
    const u32 fresh = want & ~held; held = want;
    if (!on_map()) { menu = going = 0; blocked &= want; return want & ~blocked; }
    if (going > 0) { going--; blocked = want; return going > 85 ? K_SELECT : 0; }       /* the map starts the level */
    if (!menu) {
        blocked &= want;
        if (bb_map_here == 1 && fresh & ~blocked & (K_SELECT | K_LSK)) { endless_load(); menu = 1; blocked = want; return 0; }
        return want & ~blocked;
    }
    blocked = want;
    if (menu == 2) { if (fresh & (K_SELECT | K_LSK | K_RSK)) menu = 0; return 0; }
    if (fresh & K_UP) bb_best.mode = (bb_best.mode + MODES - 1) % MODES;
    if (fresh & K_DOWN) bb_best.mode = (bb_best.mode + 1) % MODES;
    if (fresh & K_RSK) choose_mode(0);
    else if (fresh & (K_SELECT | K_LSK)) choose_mode(1);
    return 0;
}
int endless_menu_tap(int x, int y) {
    if (!on_map() || !menu) return 0;
    if (menu == 2) { menu = 0; return 1; }
    const int i = y < ROW_Y - 18 ? -1 : (y - (ROW_Y - 18)) / ROW_H;
    if (y > SCR_H - 34 && (x < 90 || x > SCR_W - 90)) choose_mode(x < 90);
    else if (i >= 0 && i < MODES && x > 40 && x < SCR_W - 40) { bb_best.mode = i; choose_mode(1); }
    return 1;
}
static void best_text(int mode, char *t) {
    const EndlessBest *e = &bb_best;
    strcpy(t, "-");
    if (mode == M_TRIAL && e->trialScore) sprintf(t, "%d", e->trialScore);
    if (mode == M_RUSH && e->rushRate) sprintf(t, "%d a minute", e->rushRate);
    if (mode == M_EXPLORE && e->exploreMetres) sprintf(t, "%d m, %d %s", e->exploreMetres, e->exploreFalls, e->exploreFalls == 1 ? "life" : "lives");
    if (mode == M_SURVIVAL && e->metres) sprintf(t, "%d m", e->metres);
}
static void board(void) {                   /* a wooden board over the darkened map */
    draw_box(0, 0, SCR_W, 212, 0x00102070);
    draw_box(32, 16, SCR_W - 32, 206, 0x4a2a10ff);
    draw_box(35, 19, SCR_W - 35, 203, 0xb8843cff);
    draw_box(35, 19, SCR_W - 35, 48, 0x8a5a24ff);
}
static void draw_menu(void) {
    char t[64]; board();
    draw_text(SCR_W / 2, 40, 1.2f, 1, 1, "Endless");
    for (int i = 0; i < MODES; i++) {
        const float y = ROW_Y + i * ROW_H;
        if (i == bb_best.mode) draw_box(41, y - 17, SCR_W - 41, y + 7, 0xd83028ff);
        draw_text(50, y, 1, 0, 1, modeName[i]);
        best_text(i, t); draw_text(SCR_W - 50, y, .85f, 2, 1, t);
    }
    draw_text(SCR_W / 2, 193, .85f, 1, 1, modeText[bb_best.mode]);
}
static void draw_left(void) {
    char t[64], b[48]; board();
    draw_text(SCR_W / 2, 40, 1.2f, 1, 1, modeName[bb_best.mode]);
    sprintf(t, "%d m", bb_run.metres); draw_text(SCR_W / 2, 78, 1.4f, 1, 1, t);
    if (bb_best.mode == M_RUSH) sprintf(t, "%d a minute", bb_run.rate); else sprintf(t, "Lives used: %d", bb_run.falls);
    draw_text(SCR_W / 2, 106, 1, 1, 1, t);
    sprintf(t, "Time %d:%02d   Score %d", (int)bb_run.seconds / 60, (int)bb_run.seconds % 60, bb_run.score); draw_text(SCR_W / 2, 134, .85f, 1, 1, t);
    if (bb_run.record) strcpy(t, "New record!");
    else if (bb_best.mode == M_RUSH && bb_run.seconds < 60) strcpy(t, "Play a minute to set a record");
    else { best_text(bb_best.mode, b); sprintf(t, "Best: %s", b); }
    draw_text(SCR_W / 2, 176, 1, 1, 1, t);
}
void endless_draw(void) {
    char t[96], b[48]; static int shown, pulse, page, kept;
    const u32 top = bb_top_scene();
    if (on_map()) {
        if (left) { left = 0; keep_so_far(); menu = 2; }                /* back from a run without an end */
        bb_run.on = bb_run.over = 0; page = 0;
        if (menu == 1) draw_menu();
        else if (menu == 2) draw_left();
        else if (bb_map_here && !going) {
            endless_load(); best_text(bb_best.mode, b);
            if (b[0] != '-') sprintf(t, "%s: %s", modeName[bb_best.mode], b); else strcpy(t, "How far can you go?");
            draw_text(SCR_W / 2, 230, .85f, 1, 1, t);
        }
        return;
    }
    if (bb_run.on && !bb_run.over && top == scene) {
        const int m = bb_run.metres, mode = bb_best.mode;
        if (flash > 0) { draw_box(0, 0, SCR_W, SCR_H, 0xffffff00u | (u32)(flash * 18)); flash--; }
        kept = 0; if (endlessMode() && bb_run.seconds > 1) left = 1;
        if (m / 250 != shown / 250 && m > shown) pulse = 40;            /* a cheer every 250 m */
        shown = m; if (pulse > 0) pulse--;
        sprintf(t, "%d m", m);
        draw_text(SCR_W / 2, 21 + pulse * .1f, 1 + pulse * .02f, 1, 1, t);
        if (mode == M_SURVIVAL && bb_best.metres && m > bb_best.metres && m < bb_best.metres + 60) draw_text(SCR_W / 2, 46, 1, 1, 1, "New record!");
        if (mode == M_RUSH && bb_run.rate) { sprintf(t, "%d a minute", bb_run.rate); draw_text(SCR_W / 2, 42, .85f, 1, 1, t); }
        if (mode == M_EXPLORE) { sprintf(t, "Lives used: %d", bb_run.falls); draw_text(SCR_W / 2, 42, .85f, 1, 1, t); }
    } else if (bb_run.on && !bb_run.over && top) {                      /* paused */
        if (!kept) { kept = 1; keep_so_far(); }
    } else if (bb_run.over && top && top != scene) {                    /* the results */
        const int p = (int)R32(bb_flow() + 0x140);
        if (!page) page = p;
        if (p != page) return;
        draw_text(SCR_W / 2, 20, 1, 1, 1, modeName[bb_best.mode]);
        sprintf(t, "%d m", bb_run.metres); draw_text(SCR_W / 2, 44, 1.2f, 1, 1, t);
        if (bb_run.record) strcpy(t, "New record!"); else { best_text(bb_best.mode, b); sprintf(t, "Best: %s", b); }
        draw_text(SCR_W / 2, 200, 1, 1, 1, t);
    }
}

#ifdef BB_BOT
/* a simple driver for the tests */
int endless_bot(float *sx, float *sy, float rx, float rz) {
    if (!bb_run.on || bb_run.over || !line[1].piece) return 0;
    const u32 ball = R32(scene + 0xE4); float b[3], w[3]; ball_pos(ball, b);
    float s = along + 650; const Placed *p = &line[1];
    if (s > tp(p)->len) { s -= tp(p)->len; p = &line[2]; }
    const TrackPiece *t = tp(p); int i = 0; while (i + 1 < t->n && t->p[i].s < s) i++;
    to_world(p, &t->p[i], w);
    if (!strcmp(t->name, "fork") && s > 500 && s < 4700) { const float a = sinf(3.14159265f * (s - 500) / 4200), o = -(225 + 620 * a * a); w[0] += -sinf(p->yaw) * o; w[2] += cosf(p->yaw) * o; }
    float dx = w[0] - b[0] - .25f * RF(ball + 0x38), dz = w[2] - b[2] - .25f * RF(ball + 0x40); const float l = hypotf(dx, dz) + 1; dx /= l; dz /= l;
    *sx = dx * rx + dz * rz; *sy = dz * rx - dx * rz;             /* rx, rz: the camera's right */
    static int n; if (++n % 60 == 0) bb_log("%s s %d of %d, %d m, time %d, level %d falls %d speed %d head %d coins %d ball %d %d %d", tp(&line[1])->name, (int)along, (int)tp(&line[1])->len, bb_run.metres, (int)lastTime, bb_run.level, bb_run.falls, (int)hypotf(RF(ball + 0x38), RF(ball + 0x40)), (int)RF(ball + 0x148), bb_run.coins, (int)b[0], (int)b[1], (int)b[2]);
    const TrackPiece *c = tp(&line[1]);
    for (int k = 0; k < 6; k += 2) if (c->gap[k + 1] > 0 && along > c->gap[k] - 200 && along < c->gap[k] - 20) return 2;
    return 1;
}
#endif
