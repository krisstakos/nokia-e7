/* Our code inside the game: wide screen camera, analog stick, the merged
 * Bounce Touch levels, menus. Behaviour follows the harness of
 * github.com/Murad101012/Bounce-Boing-Touch-Voyage, which worked out what the
 * fields mean; addresses are those of the original Bounce3D.exe. */
#include "bb.h"
#include "endless.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

extern float bb_i_tanf(float), bb_i_atanf(float);
#define T4(n) extern u8 orig_##n[]
T4(app_tick); T4(projection); T4(n3d_viewport); T4(n3d_matrix_a); T4(n3d_matrix_b);
T4(campos_a); T4(campos_b); T4(campos_c); T4(camera); T4(load_scene); T4(menu);
T4(levels_a); T4(levels_b); T4(levels_c); T4(string_get); T4(string_format); T4(game_tick); T4(objects_tick); T4(object_named); T4(object_named2); T4(object_add);

/* up to four stack arguments are handed on: cheaper than proving there are none */
typedef u32 (*fn8)(u32, u32, u32, u32, u32, u32, u32, u32);
#define A8 u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h
#define ORIG(n) ((fn8)orig_##n)(a, b, c, d, e, f, g, h)

u32 bb_frame_no; float bb_last_dt;
extern void draw_set_n3d(u32 n3d), draw_set_view(float cx, float cy, float focal), draw_set_range(float n, float f);
extern void draw_obj_error(const float *e);

/* ------------------------------------------------------- where things are */
u32 bb_app(void) { const u32 a = R32(D(0x400058)); return HP(a) ? a : 0; }
u32 bb_flow(void) { const u32 a = bb_app(); if (!a) return 0; const u32 g = R32(a + 0x270); return HP(g) ? g : 0; }
u32 bb_settings(void) { const u32 a = bb_app(); if (!a) return 0; const u32 s = R32(a + 0x3DC); return HP(s) ? s : 0; }
u32 bb_top_scene(void) {
    const u32 g = bb_flow(); if (!g) return 0;
    const u32 n = R32(g + 0x128), arr = R32(g + 0x124);
    if (!n || n > 32 || !HP(arr)) return 0;
    const u32 t = R32(arr + (n - 1) * 4);
    return HP(t) ? t : 0;
}
u32 bb_game_scene(void) {
    const u32 t = bb_top_scene();
    return t && t == R32(bb_flow() + 0x13C) ? t : 0;
}
int bb_in_game(void) { return bb_game_scene() != 0; }
static u32 menu_page(void) {
    const u32 t = bb_top_scene();
    if (!t || t != R32(bb_flow() + 0x140)) return 0;
    const u32 p = R32(t + 0x80);
    return HP(p) ? p : 0;
}
int bb_on_menu_page(void) { return menu_page() != 0; }
int bb_ok_is_softkey(void) {
    const u32 t = bb_top_scene(), vt = t ? R32(t) : 0;
    if (vt == G(0xEFDC8) || vt == G(0xEFDD0)) return 1;             /* a message box */
    const u32 p = menu_page();
    if (!p || (s32)R32(p + 0x60) != -1) return 0;
    const u32 sk = R32(p + 0x50);
    return HP(sk) && R32(sk) != 0;
}

/* ------------------------------------------------------------------ input */
static u32 wantKeys, sentKeys, tapKey; static int tapFrames;
static float stickX, stickY, stickMag;
static float camRx = -1, camRz;                 /* camera's right in the world */
static int inputKind;
void bb_keys(u32 k) { wantKeys = k; }
void bb_input_kind(int k) { inputKind = k; }
void bb_stick(float x, float y) {
    const float m = sqrtf(x * x + y * y);
    if (m > 1) { x /= m; y /= m; }
    stickX = x; stickY = y; stickMag = m > 1 ? 1 : m;
}
static void key(u32 k, int down) {
    const u32 sys = R32(R32(G(0x5A668)));
    if (!sys || !R8(sys + 0x19) || !R32(sys + 0x20)) return;
    ((u32 (*)(u32, u32, u32, u32, u32))G(down ? 0x5B768 : 0x5B8D8))(sys, 0, 0, 0, k);
}
/* Options had "Keys" (text 23) and "Display" (24) for the original phones; they
 * now are "Gamepad" and "Motion: off"; text 17 is "Motion: on" (tools/pack.py; the
 * entry is as wide as its first text, so that is the longer one). */
enum { TXT_PAD = 23, TXT_TILT_OFF = 24, TXT_TILT_ON = 17, TXT_SMOOTH_OFF = 58, TXT_SMOOTH_ON = 59 };
static int settingsWanted, tiltToggled, tiltOn = 1;
int bb_settings_wanted(void) { const int w = settingsWanted; settingsWanted = 0; return w; }
int bb_tilt_toggled(void) { const int w = tiltToggled; tiltToggled = 0; return w; }
void bb_show_tilt(int on) { tiltOn = on; }
int bb_smooth; static int smoothToggled;
int bb_smooth_toggled(void) { const int w = smoothToggled; smoothToggled = 0; return w; }
void bb_show_smooth(int on) { bb_smooth = on; }
static u32 our_entry(void) {                /* the text of the selected one, 0 if it isn't ours */
    const u32 p = menu_page(), arr = p ? R32(p + 0x44) : 0, sel = p ? R32(p + 0x60) : 0;
    if (!p || !HP(arr) || sel >= R32(p + 0x48)) return 0;
    const u32 it = R32(arr + sel * 4), id = HP(it) ? R32(it + 0x7C) : 0;
    return id == TXT_PAD || id == TXT_TILT_ON || id == TXT_TILT_OFF || id == TXT_SMOOTH_ON || id == TXT_SMOOTH_OFF ? id : 0;
}
/* a third entry of ours, a copy of the second: items are plain blocks of 0x90
 * bytes, and the list has room (8 places for 6). It goes last, because the pause
 * menu takes entries out of this same list by their place. */
static void add_smooth(u32 page) {
    const u32 arr = R32(page + 0x44), n = R32(page + 0x48);
    if (!HP(arr) || n >= 32 || R32(page + 0x4C) <= n) return;
    for (u32 i = 0; i < n; i++) {
        const u32 it = R32(arr + i * 4);
        if (!HP(it) || R32(it + 0x7C) != TXT_TILT_OFF) continue;
        const u32 mine = (u32)bb_i_malloc(0x90);
        if (!mine) return;
        memcpy((void *)mine, (void *)it, 0x90);
        R32(mine + 0x7C) = TXT_SMOOTH_OFF;
        R32(arr + n * 4) = mine; R32(page + 0x48) = n + 1;
        return;
    }
}
static void tilt_text(u32 page) {
    const u32 arr = R32(page + 0x44), n = R32(page + 0x48);
    if (HP(arr) && n <= 32) for (u32 i = 0; i < n; i++) {
        const u32 it = R32(arr + i * 4), id = HP(it) ? R32(it + 0x7C) : 0;
        const int tilt = id == TXT_TILT_ON || id == TXT_TILT_OFF, smooth = id == TXT_SMOOTH_ON || id == TXT_SMOOTH_OFF;
        if (tilt) R32(it + 0x7C) = tiltOn ? TXT_TILT_ON : TXT_TILT_OFF;
        else if (smooth) R32(it + 0x7C) = bb_smooth ? TXT_SMOOTH_ON : TXT_SMOOTH_OFF;
    }
}
void input_apply(void) {
    static u32 swallowed;
    u32 want = wantKeys;
    if (tapFrames > 0) { tapFrames--; want |= tapKey; }
    if (want & ~sentKeys & ~swallowed & (K_SELECT | K_LSK) && our_entry()) {
        const u32 e = our_entry();
        if (e == TXT_PAD) settingsWanted = 1; else if (e == TXT_SMOOTH_ON || e == TXT_SMOOTH_OFF) smoothToggled = 1; else tiltToggled = 1;
        swallowed = want & (K_SELECT | K_LSK);
    }
    swallowed &= want; want &= ~swallowed;
    if (stickMag > 0) {
        const u32 g = bb_game_scene();
        if (g && R32(g + 0x110) <= 1) want |= K_UP;         /* game_tick turns this into the stick's direction */
        else {
            if (stickY > 0.4f) want |= K_UP; else if (stickY < -0.4f) want |= K_DOWN;
            if (stickX < -0.4f) want |= K_LEFT; else if (stickX > 0.4f) want |= K_RIGHT;
        }
    }
    want = endless_menu_keys(want);
    const u32 diff = want ^ sentKeys;
    for (u32 b = 1; b && b <= K_FORM; b <<= 1) if (diff & b) key(b, (want & b) != 0);
    sentKeys = want;
}
static void tap(u32 k) { tapKey = k; tapFrames = 4; }

typedef struct { s32 l, t, r, b; } Box;
static Box item_box(u32 it, s32 dx, s32 dy) {
    const s32 va = (s32)R32(it + 8), ha = (s32)R32(it + 0xC), w = (s32)R32(it + 0x30), h = (s32)R32(it + 0x34);
    Box o; o.l = (s32)(R32(it + 0x20) + R32(it + 0x28)) + dx; o.t = (s32)(R32(it + 0x24) + R32(it + 0x2C)) + dy;
    if (va == 1) o.t -= h >> 1; else if (va == 2) o.t -= h;
    if (ha == 1) o.l -= w >> 1; else if (ha == 2) o.l -= w;
    o.r = o.l + w; o.b = o.t + h;
    return o;
}
static u32 activeMenu, activeMenuFrame;
int bb_menu_tap(int x, int y) {
    if (endless_menu_tap(x, y)) return 1;
    if (!HP(activeMenu) || bb_frame_no > activeMenuFrame + 3 || R32(activeMenu + 0x8C) != 1) return 0;
    const u32 page = R32(activeMenu + 0x80);
    if (!HP(page)) return 0;
    const u32 sk = R32(page + 0x50), nsk = R32(page + 0x54);
    if (HP(sk) && nsk <= 4) for (u32 k = 0; k < nsk; k++) {
        const u32 it = R32(sk + k * 4);
        if (!HP(it) || (R32(it + 0x4C) & 8)) continue;
        const Box o = item_box(it, 0, 0);
        if (x >= o.l - 14 && x <= o.r + 14 && y >= o.t - 12 && y <= o.b + 12) { tap(k ? K_RSK : K_LSK); return 1; }
    }
    const u32 arr = R32(page + 0x44), n = R32(page + 0x48);
    if (!HP(arr) || n > 64) return 0;
    const s32 dx = (s32)floorf(RF(page + 0x64) + 0.5f), dy = (s32)floorf(RF(page + 0x68) + 0.5f);
    for (u32 i = 0; i < n; i++) {
        const u32 it = R32(arr + i * 4);
        if (!HP(it) || (R32(it + 0x4C) & 9)) continue;
        const Box o = item_box(it, dx, dy);
        if (o.r <= o.l || o.b <= o.t || x < o.l - 16 || x > o.r + 16 || y < o.t - 5 || y > o.b + 5) continue;
        const s32 old = (s32)R32(page + 0x60);
        if (old >= 0 && old < (s32)n && old != (s32)i && HP(R32(arr + old * 4))) R8(R32(arr + old * 4) + 0x54) = 0;
        R32(page + 0x60) = i; R8(it + 0x54) = 1;
        if (!R32(it + 0x10) && R32(it + 0x14) == ~0u) tap(x < (o.l + o.r) / 2 ? K_LEFT : K_RIGHT);
        else tap(K_SELECT);
        return 1;
    }
    return 0;
}

/* -------------------------------------------------- Bounce Touch's levels */
/* Their progress (0..5) is kept beside the game's own save, whose counter
 * goes 1..12 and must not see the levels 101..105. */
static int btDone, btLoaded, btPlaying;
static void bt_file(char *p, int cap) { snprintf(p, cap, "%s/bt_progress.sav", bb_save_dir()); }
static void bt_load(void) {
    if (btLoaded) return;
    btLoaded = 1;
    char p[300]; bt_file(p, sizeof p);
    FILE *f = fopen(p, "r"); int v;
    if (!f) return;
    if (fscanf(f, "%d", &v) == 1 && v >= 0 && v <= 5) btDone = v;
    fclose(f);
}
static void bt_save(void) {
    char p[300]; bt_file(p, sizeof p);
    FILE *f = fopen(p, "w");
    if (!f) { bb_log("cannot write %s", p); return; }
    fprintf(f, "%d\n", btDone); fclose(f);
}
static int level_done(u32 g) {
    if (R8(g + 0x1A)) return 1;
    for (int q = 0; q < 2; q++) {
        const u32 p = R32(g + (q ? 0x118 : 0x10C)), n = R32(g + (q ? 0x11C : 0x110));
        if (HP(p) && n <= 64) for (u32 i = 0; i < n; i++) if (R32(p + i * 12) == 0x15) return 1;
    }
    return 0;
}
static void open_all(void) {                /* a build for trying things: every island can be played (Makefile.symbian) */
#ifdef BB_OPEN_ALL
    const u32 s = bb_settings();
    if (!s) return;
    if (R32(s + 0x90) < 12) R32(s + 0x90) = 12;
    if (R32(s + 0x94) < 3) R32(s + 0x94) = 3;
    btDone = 5;
#endif
}
static void bt_guard(void) {
    const u32 g = bb_flow(), s = bb_settings();
    if (!g) return;
    open_all();
    if (R32(g + 0x14) == 1 && !bb_best.unlocked) { endless_load(); if (!bb_best.unlocked && level_done(g)) { bb_best.unlocked = 1; endless_save(); } }
    static u32 score;                       /* the game's own score levels are 1..3; ours must not reach its save */
    if (s) { if (R32(s + 0x94) > 3) R32(s + 0x94) = score; else score = R32(s + 0x94); }
    bt_load();
    static u32 seen;
    if (s) {
        const u32 n = R32(s + 0x90);
        if (seen >= 2 && !n) { btDone = 0; btPlaying = 0; bt_save(); seen = 0; }     /* New game */
        if (n && n <= 12) seen = n;
    }
    const u32 lvl = R32(g + 0x10);
    if (lvl >= 101 && lvl <= 105) { btPlaying = (int)lvl - 100; R32(g + 0x10) = 0; }
    if (!btPlaying) return;
    if (!level_done(g)) return;
    if (btPlaying > btDone) { btDone = btPlaying; bt_save(); }
    btPlaying = 0;
}
int node_name(u32 node, char *out, int cap) {
    static u32 buf;
    out[0] = 0;
    if (!HP(node)) return 0;
    if (!buf) buf = (u32)bb_i_malloc(64);
    R8(buf) = 0;
    CALL(G(0x651C8), node + 0x4C, buf, 63, 0);
    snprintf(out, cap, "%s", (char *)buf);
    return out[0] != 0;
}
static int name_index(const char *n, const char *prefix) {
    const size_t l = strlen(prefix);
    return !strncmp(n, prefix, l) && n[l] >= '1' && n[l] <= '5' && !n[l + 1] ? n[l] - '0' : 0;
}
static void node_alpha(u32 node, u32 alpha) {
    if (!HP(node) || (R16(node + 0x38) & 0x1F0) != 0x70) return;
    const u32 p = R32(node + 0x78), n = R32(node + 0x7C);
    if (!HP(p) || n > 64) return;
    for (u32 i = 0; i < n; i++) {
        const u32 q = R32(p + i * 4);
        if (HP(q) && R32(q)) CALL(R32(R32(q) + 0x1C), q, alpha, 0, 0);
    }
}
static u32 node_next(u32 c, u32 root) {
    if (HP(R32(c + 0x40))) return R32(c + 0x40);
    while (c != root && HP(c)) { if (HP(R32(c + 0x44))) return R32(c + 0x44); c = R32(c + 0x3C); }
    return 0;
}
static void map_background(u32 map) {
    char n[64];
    if (node_name(R32(map + 0x48), n, sizeof n) && (name_index(n, "D_bt0") || !strncmp(n, "D_endless", 9))) { R32(map + 0x68) = 0x14; R32(map + 0x6C) = 0x14; }
}
/* our island opens when Score Level 1 has been played to its end */
static int endless_open(void) {
#ifdef BB_OPEN_ALL
    return 1;
#endif
    const u32 a = bb_app(), best = a ? R32(a + 0x3DC) : 0;
    endless_load();
    return bb_best.unlocked || (HP(best) && (s32)R32(best + 0x9C) > 0);
}
static u32 mapBall;
static void map_locks(u32 map, u32 level) {
    map_background(map);
    const u32 root = R32(map + 0x3C);
    mapBall = 0;
    if (!HP(root)) return;
    const u32 ours = endless_open() ? ~0u : 25;
    int left = 1024;
    for (u32 c = root; c && left--; c = node_next(c, root)) {
        char n[64]; int i;
        if (!node_name(c, n, sizeof n)) continue;
        if (!strcmp(n, "road_endless") || !strcmp(n, "bridge_endless") || !strcmp(n, "endless_island") || !strcmp(n, "endless_plank")) node_alpha(c, ours);
        else if (!strcmp(n, "endless_ball")) { node_alpha(c, ours); mapBall = c; }
        else if ((i = name_index(n, "D_bt0"))) {
            const u32 a = level >= 3 && btDone >= i - 1 ? ~0u : 25; int m = 512;
            for (u32 k = c; k && m--; k = node_next(k, c)) node_alpha(k, a);
        } else if ((i = name_index(n, "road_bt0"))) node_alpha(c, level >= 3 && btDone >= i - 1 ? ~0u : 25);
    }
}
static int inLevels;
u32 hook_levels_a(A8) { return ORIG(levels_a); }
u32 hook_levels_c(A8) {             /* the map refreshes its nodes */
    if (inLevels) return ORIG(levels_c);
    bt_load(); open_all();
    const u32 s = bb_settings();
    bt_load(); inLevels = 1;
    if (HP(a)) map_background(a);
    const u32 r = ORIG(levels_c);
    if (HP(a)) map_locks(a, s ? R32(s + 0x90) : 0);
    inLevels = 0;
    bt_guard();
    return r;
}
u32 hook_levels_b(A8) {             /* the map's update: moving about, starting a level */
    if (inLevels) return ORIG(levels_b);
    bt_load(); open_all();
    static u32 lastMap, lastFrame; static int lastDone = -1;
    const u32 s = bb_settings(), level = s ? R32(s + 0x90) : 0, score = s ? R32(s + 0x94) : 0;
    int lifted = 0;
    bt_load(); inLevels = 1;
    if (HP(a)) {
        char n[64]; bb_map_seen = bb_frame_no; bb_map_here = 0;
        if (node_name(R32(a + 0x48), n, sizeof n) && s && endless_open()) {
            /* our level's number is 4, more than the game lets through */
            bb_map_here = !strcmp(n, "D_endless");
            if (!strncmp(n, "D_endless", 9) || ((!strcmp(n, "D_score01") || !strcmp(n, "D_skybean01")) && !(sentKeys & K_DOWN))) { R32(s + 0x94) = 4; lifted = 1; }
        }
        if (HP(mapBall)) {                  /* the little ball that never arrives (tools/endless_map.py has the curve) */
            const float t = bb_frame_no * 0.035f, st = sinf(t), ct = cosf(t), q = 1 + st * st;
            RF(mapBall + 0x14) = 44 * ct / q; RF(mapBall + 0x24) = 55 + 62 * st * ct / q + 5 * ct;
        }
    }
    if (level >= 3 && HP(a)) {
        char n[64];
        if (node_name(R32(a + 0x48), n, sizeof n) && (!strcmp(n, "D_skybean02") || name_index(n, "D_bt0"))) {
            R32(s + 0x90) = btDone >= 4 ? 105 : 101 + btDone; lifted = 1;
        }
    }
    const u32 r = ORIG(levels_b);
    if (HP(a)) {
        map_background(a);
        if (lastDone != btDone || lastMap != a || bb_frame_no > lastFrame + 2) {
            lastDone = btDone; lastMap = a; btPlaying = 0;
            CALL(orig_levels_c, a, 0, 0, 1);
            map_locks(a, level);
        }
        lastFrame = bb_frame_no;
    }
    inLevels = 0;
    if (lifted) { R32(s + 0x90) = level; R32(s + 0x94) = score; }
    bt_guard();
    return r;
}

/* --------------------------------------------------------- once a picture */
u32 hook_app_tick(A8) {
    bt_guard();
    bb_frame_no++;
    union { u32 u; float f; } dt; dt.u = b; bb_last_dt = dt.f;
    const u32 s = bb_settings();
    if (s && HP(R32(s + 0x6C))) {               /* jump and change form are two keys */
        const u32 k = R32(s + 0x6C);
        if (R16(k + 10) != 0x50 || R16(k + 12) != 0x51) {
            for (u32 o = 0x1C; o <= 0x58; o += 0x14) { R16(s + o + 10) = 0x50; R16(s + o + 12) = 0x51; }
            R16(k + 10) = 0x50; R16(k + 12) = 0x51;
        }
    }
    audio_pump();
    input_apply();
    return ORIG(app_tick);
}
u32 hook_nothing(void) { return 0; }

/* Loading ran on a second thread while the first one drew. Here it runs in one
 * go and then waits for the splash and loading pictures: draw those. */
static u32 loadScene;
u32 hook_load_scene(A8) { loadScene = a; return ORIG(load_scene); }
void hook_load_wait(void) {
    const u32 g = bb_flow();
    /* twice: three seconds a splash is long */
    for (int i = 0; i < 2 && HP(loadScene) && R8(loadScene + 0x61); i++) CALL(G(0x3B034), loadScene, 0, 0, 0);
    if (g) CALL(G(0x33950), g, 0, 0, 0);
    bb_yield();
}

/* Pages are laid out for the upright 240x320 screen: keep every item's
 * distance to the edge or middle it is aligned to. */
static void menu_layout(u32 pg) {
    const s32 w = (s32)R32(pg + 0x30), h = (s32)R32(pg + 0x34);
    if (w < 100 || h < 100 || w > 2048 || h > 2048 || (w == SCR_W && h == SCR_H)) return;
    for (u32 o = 0x38; o <= 0x50; o += 0xC) {           /* ornaments, items, softkeys */
        const u32 arr = R32(pg + o), n = R32(pg + o + 4);
        if (HP(arr) && n <= 64) for (u32 i = 0; i < n; i++) {
            const u32 it = R32(arr + i * 4);
            if (!HP(it)) continue;
            const u32 va = R32(it + 8), ha = R32(it + 0xC);
            if (ha == 1) R32(it + 0x20) += SCR_W / 2 - w / 2; else if (ha == 2) R32(it + 0x20) += SCR_W - w;
            if (va == 1) R32(it + 0x24) += SCR_H / 2 - h / 2; else if (va == 2) R32(it + 0x24) += SCR_H - h;
        }
    }
    R32(pg + 0x20) += SCR_W - w; R32(pg + 0x24) += SCR_H - h; R32(pg + 0x2C) += SCR_H - h;
    R32(pg + 0x30) = SCR_W; R32(pg + 0x34) = SCR_H;
}
/* 1: this scene's full-height pictures are backdrops, zoom them over the wide
 * screen; 2: the same for the end-of-level pages, with less zoom */
int bb_backdrop(void) {
    const u32 t = bb_top_scene(), vt = t ? R32(t) - G(0) : 0;
    if (vt == 0xF0844 || vt == 0xF083C) return 1;
    if (vt == 0xF0460 || vt == 0xF0458) return R32(t + 0x3C) - 2 > 4;       /* not the splashes */
    const u32 p = menu_page(), id = p ? R32(p + 0x88) : 0;
    return id == 17 || id == 18 || id == 21 ? 2 : 0;
}
u32 hook_menu(A8) {
    activeMenu = a; activeMenuFrame = bb_frame_no;
    if (HP(a) && HP(R32(a + 0x80))) menu_layout(R32(a + 0x80));
    static u32 cleaned;
    const u32 pages = HP(a) ? R32(a + 0x74) : 0;
    if (a != cleaned && HP(pages)) {
        cleaned = a;
        const u32 p18 = R32(pages + 18 * 4);    /* no "send score to N-Gage Arena?" */
        if (HP(p18) && R32(p18 + 0x88) == 18 && HP(R32(p18 + 0x50))) {
            const u32 k = R32(R32(p18 + 0x50));
            if (HP(k) && R32(k + 0x7C) == 7 && R32(k + 0x10) == 40 && R32(k + 0x14) == 19) { R32(k + 0x10) = 3; R32(k + 0x14) = ~0u; }
        }
        for (u32 pi = 0; pi < 23; pi++) {       /* Rankings, Arena; Exit stays a softkey */
            const u32 pg = R32(pages + pi * 4);
            if (!HP(pg)) continue;
            const u32 arr = R32(pg + 0x44), n = R32(pg + 0x48);
            if (!HP(arr) || n > 32) continue;
            u32 y[32], w = 0;
            for (u32 j = 0; j < n; j++) y[j] = HP(R32(arr + j * 4)) ? R32(R32(arr + j * 4) + 0x24) : 0;
            for (u32 j = 0; j < n; j++) {
                const u32 it = R32(arr + j * 4), id = HP(it) ? R32(it + 0x7C) : 0;
                if (id == 15 || id == 17 || id == 18) continue;
                if (w != j) { R32(arr + w * 4) = it; if (HP(it)) R32(it + 0x24) = y[w]; }
                w++;
            }
            if (w != n) R32(pg + 0x48) = w;
            add_smooth(pg);
        }
    }
    if (HP(a) && HP(R32(a + 0x80))) tilt_text(R32(a + 0x80));
    return ORIG(menu);
}

/* ------------------------------------------------------------- the camera */
/* Made for 3:4 upright. On 16:9 it keeps the diagonal angle and moves back,
 * so as much is seen above and below the ball as on the phone it was made for. */
static float camBack = 1;
u32 hook_projection(u32 rc, float fov, float n, float f, float asp) {
    if (n > 0.01f && f > n) draw_set_range(n, f);
    if (fov > 0.1f && fov < 3.0f) {
        asp = (float)SCR_W / SCR_H;
        const float t0 = bb_i_tanf(fov * 0.5f);
        float t = t0 * sqrtf(0.75f / asp);
        if (t > 1.28f) t = 1.28f;
        if (t < 0.1f) t = 0.1f;
        camBack = t0 / t;
        if (camBack < 1) camBack = 1;
        if (camBack > 2.5f) camBack = 2.5f;
        fov = 2 * bb_i_atanf(t);
    }
    return ((u32 (*)(u32, float, float, float, float))orig_projection)(rc, fov, n, f, asp);
}
static int inCam;
static void campos(const u8 *orig, float *out, u32 obj) {
    const int outer = !inCam;
    inCam = 1; CALL(orig, out, obj, 0, 0); if (outer) inCam = 0;
    if (!outer || camBack < 1.001f || !HP(obj)) return;
    float l[3];
    CALL(R32(R32(obj) + 0x30), l, obj, 0, 0);
    const float x = out[0] - l[0], y = out[1] - l[1], z = out[2] - l[2], q = x * x + y * y + z * z;
    if (q > 1 && q < 1e10f) { out[0] = l[0] + x * camBack; out[1] = l[1] + y * camBack; out[2] = l[2] + z * camBack; }
}
u32 hook_campos_a(float *o, u32 b) { campos(orig_campos_a, o, b); return (u32)o; }
u32 hook_campos_b(float *o, u32 b) { campos(orig_campos_b, o, b); return (u32)o; }
u32 hook_campos_c(float *o, u32 b) { campos(orig_campos_c, o, b); return (u32)o; }

/* The original chase overshoots and shakes at other frame rates: an exact
 * critically damped spring with the same lag instead. */
typedef struct { float v[3], prev[3]; int valid; } Spring;
static void spring(Spring *s, float *cur, const float *to, float w, float dt) {
    if (s->valid && (fabsf(cur[0] - s->prev[0]) > 2 || fabsf(cur[1] - s->prev[1]) > 2 || fabsf(cur[2] - s->prev[2]) > 2))
        s->v[0] = s->v[1] = s->v[2] = 0;
    const float x = w * dt, k = expf(-x);
    if (dt > 0) for (int i = 0; i < 3; i++) {
        const float e = cur[i] - to[i], t = (s->v[i] + w * e) * dt;
        s->v[i] = (s->v[i] - w * t) * k;
        cur[i] = to[i] + (e + t) * k;
    }
}
static Spring camPos, camLook; static u32 camLast;
#define pos camPos
#define look camLook
/* the endless level moved, and the ball with it: so does the camera, unseen */
void camera_shift(const float *d) {
    const u32 node = HP(camLast) ? R32(camLast + 0xE4) : 0;
    if (!HP(node)) return;
    for (int i = 0; i < 3; i++) {
        RF(node + 0x14 + i * 16) += d[i]; RF(camLast + 0xE8 + i * 4) += d[i]; RF(camLast + 0xF4 + i * 4) += d[i];
        pos.prev[i] += d[i]; look.prev[i] += d[i];
    }
}
static int camSnap;
void camera_snap(void) { camSnap = 1; }                     /* the next picture is taken from the right place at once */
u32 hook_camera(u32 cam) {
    const u32 mode = R32(cam + 0xE0), node = R32(cam + 0xE4);
    if (!mode || !node) return 0;
    static u32 lastFrame;
    if (cam != camLast || bb_frame_no > lastFrame + 2) { memset(&pos, 0, sizeof pos); memset(&look, 0, sizeof look); }
    camLast = cam; lastFrame = bb_frame_no;
    const u32 app = bb_app();
    float dt = app ? RF(app + 0x3C4) : bb_last_dt;
    if (!(dt > 0)) dt = 0;
    if (dt > 0.1f) dt = 0.1f;
    const float k = RF(cam + 0x100), dd = RF(cam + 0x104);
    float w = k > 0.01f && dd > 0.01f ? 2 * k / dd : 10;
    if (w < 2) w = 2;
    if (w > 40) w = 40;
    float to[3], c[3];
    const int snap = camSnap, smooth = R8(cam + 0x114) && !snap;
    camSnap = 0;
    if (smooth && R8(cam + 0x116)) for (int i = 0; i < 3; i++) to[i] = RF(cam + 0xF4 + i * 4);
    else CALL(R32(R32(mode) + 0x34), to, mode, 0, 0);
    if (smooth) {
        for (int i = 0; i < 3; i++) c[i] = RF(node + 0x14 + i * 16);
        spring(&pos, c, to, w, dt);
    } else { memcpy(c, to, sizeof c); memset(pos.v, 0, sizeof pos.v); }
    for (int i = 0; i < 3; i++) RF(node + 0x14 + i * 16) = pos.prev[i] = c[i];
    pos.valid = 1;
    RF(cam + 0x108) = sqrtf(pos.v[0] * pos.v[0] + pos.v[1] * pos.v[1] + pos.v[2] * pos.v[2]);
    CALL(R32(R32(mode) + 0x30), to, mode, 0, 0);
    if (R8(cam + 0x115) && !snap) {
        for (int i = 0; i < 3; i++) c[i] = RF(cam + 0xE8 + i * 4);
        spring(&look, c, to, w, dt);
    } else { memcpy(c, to, sizeof c); memset(look.v, 0, sizeof look.v); }
    for (int i = 0; i < 3; i++) RF(cam + 0xE8 + i * 4) = look.prev[i] = c[i];
    look.valid = 1;
    RF(cam + 0x10C) = sqrtf(look.v[0] * look.v[0] + look.v[1] * look.v[1] + look.v[2] * look.v[2]);
    static const float up[3] = { 0, 1, 0 };
    CALL(G(0x84C7C), node, cam + 0xE8, up, 0);
    return 0;
}
#undef pos
#undef look

/* --------------------------------------------------------- the 3D library */
/* bit 0x20: cut up near triangles so that their affine textures look right;
 * the GPU does perspective itself */
static void n3d_flags(u32 n) { draw_set_n3d(n); const u32 f = R32(n + 0x80); if (f & 0x20) R32(n + 0x80) = f & ~0x20u; }
u32 hook_n3d_viewport(A8) {
    n3d_flags(a);
    u32 *v = (u32 *)b;
    draw_set_view(SCR_W / 2, SCR_H / 2, (float)v[6]);
    v[0] = v[1] = 0; v[2] = SCR_H; v[3] = SCR_W; v[4] = SCR_W / 2; v[5] = SCR_H / 2;
    return ORIG(n3d_viewport);
}
u32 hook_n3d_matrix_a(A8) { n3d_flags(a); return ORIG(n3d_matrix_a); }
u32 hook_n3d_matrix_b(A8) { n3d_flags(a); return ORIG(n3d_matrix_b); }

/* Matrices become 16.16 with whole-number positions. On a sharper screen that
 * rounding shows as shaking, so remember what was lost and add it back later. */
static float camF[12], camErr[3]; static s32 camI[12];
static void to_fixed(const float *m, s32 *o) {
    for (int i = 0; i < 12; i++) o[i] = (i & 3) == 3 ? (s32)m[i] : (s32)(m[i] * 65536.0f);
}
void hook_camera_matrix(const float *m, s32 *o) {
    to_fixed(m, o);
    memcpy(camF, m, sizeof camF); memcpy(camI, o, sizeof camI);
    for (int r = 0; r < 3; r++) {
        /* at the camera itself, where the error is seen from */
        double e = -(double)o[r * 4 + 3];
        for (int c = 0; c < 3; c++) {
            const double p = -((double)m[c] * m[3] + (double)m[4 + c] * m[7] + (double)m[8 + c] * m[11]);
            e -= o[r * 4 + c] * (1.0 / 65536) * p;
        }
        camErr[r] = e > -4 && e < 4 ? (float)e : m[r * 4 + 3] - (float)o[r * 4 + 3];
    }
    const float l = sqrtf(m[0] * m[0] + m[2] * m[2]);
    if (l > 0.001f) { camRx = -m[0] / l; camRz = -m[2] / l; }
    draw_obj_error(camErr);
}
void hook_world_matrix(const float *m, s32 *o) {
    to_fixed(m, o);
    float e[3];
    if (m[3] == 0 && m[7] == 0 && m[11] == 0) { draw_obj_error(camErr); return; }
    for (int r = 0; r < 3; r++) {
        const double x = (double)camF[r * 4] * m[3] + (double)camF[r * 4 + 1] * m[7] + (double)camF[r * 4 + 2] * m[11] + camF[r * 4 + 3];
        s32 q = camI[r * 4 + 3];
        for (int c = 0; c < 3; c++) q += (s32)(((long long)camI[r * 4 + c] * o[c * 4 + 3] + 0x8000) >> 16);
        const float v = (float)(x - q);
        e[r] = v > -4 && v < 4 ? v : camErr[r];
    }
    draw_obj_error(e);
}

/* ------------------------------------------------------------ analog move */
/* "Up" makes the game push the ball away from the camera with the right force;
 * turn that push to where the stick points. */
static u32 game_tick(A8);
u32 hook_objects_tick(A8) { endless_awake(a, 1); const u32 r = ORIG(objects_tick); endless_awake(a, 0); return r; }
/* scripts look for objects by name, and the game doesn't expect that one isn't there: these see them all */
#define WITH_ALL(f) u32 hook_##f(A8) { const int s = endless_awake(a, 0); const u32 r = ORIG(f); if (s) endless_awake(a, 1); return r; }
WITH_ALL(object_named) WITH_ALL(object_named2) WITH_ALL(object_add)
u32 hook_game_tick(A8) {
#ifdef BB_BOT
    { float x, y; const int k = endless_bot(&x, &y, camRx, camRz); if (k) { bb_stick(x, y); if (k == 2) tap(K_JUMP); } }
#endif
    endless_before(a);
    const u32 r = game_tick(a, b, c, d, e, f, g, h);
    endless_after(a);
    return r;
}
static u32 game_tick(A8) {
    const u32 ball = HP(a) ? R32(a + 0xE4) : 0;
    if (!HP(ball) || stickMag <= 0 || R32(a + 0x110) > 1) return ORIG(game_tick);
    const float fx = RF(ball + 0xF8), fz = RF(ball + 0x100), cap = RF(ball + 0x15C), mv = RF(ball + 0x1E8);
    if (stickMag < 0.98f) { const float s = 0.22f + 0.78f * stickMag; RF(ball + 0x15C) = cap * s; RF(ball + 0x1E8) = mv * s; }
    const u32 r = ORIG(game_tick);
    const float dx = RF(ball + 0xF8) - fx, dz = RF(ball + 0x100) - fz, m = sqrtf(dx * dx + dz * dz);
    if (m > 1) {
        const float nx = dx / m, nz = dz / m;
        float x = stickY * nx + stickX * camRx, z = stickY * nz + stickX * camRz;
        const float l = sqrtf(x * x + z * z), ux = l > 0.001f ? x / l : nx, uz = l > 0.001f ? z / l : nz;
        const float top = RF(ball + 0x15C) * (stickY < 0 ? 1 + 0.5f * stickY : 1);
        const float vx = RF(ball + 0x38) - RF(ball + 0x124), vz = RF(ball + 0x40) - RF(ball + 0x12C);
        const float k = vx * ux + vz * uz > 0 && sqrtf(vx * vx + vz * vz) >= top ? 0 : m * (stickY < 0 ? 1 + 0.35f * stickY : 1);
        RF(ball + 0xF8) = fx + k * x; RF(ball + 0x100) = fz + k * z;
    }
    RF(ball + 0x15C) = cap; RF(ball + 0x1E8) = mv;
    return r;
}

/* ------------------------------------------------ texts that name the keys */
static const char *keyText(const char *t, int len) {
#define IS(s) (len == (int)sizeof(s) - 1 && !memcmp(t, s, len))
    static const char *const move[4] = { "your finger", "arrow keys", "left stick", "stick or tilt" };
    static const char *const jump[4] = { "a tap", "space", "cross", "cross" };
    static const char *const form[4] = { "a two-finger tap", "shift", "square", "square" };
    static const char *const map[4] = { "your finger", "arrow keys", "left stick", "left stick" };
    if (IS("KEYS_MOVE") || IS("KEYS_CANNON")) return move[inputKind];
    if (IS("KEY_JUMP")) return jump[inputKind];
    if (IS("KEY_FORMCHANGE")) return form[inputKind];
    if (IS("KEYS_WORLDMAP")) return map[inputKind];
    return 0;
}
static u32 key_text(u32 node) {
    const s32 id = (s32)R32(node);
    const u32 mgr = R32(D(0x400234)), tab = HP(mgr) ? R32(mgr + 0x1A4) : 0;
    const char *raw = tab && id >= 0 ? *(const char **)(tab + id * 4) : 0;
    const char *o = raw ? strstr(raw, "${") : 0, *c = o ? strchr(o, '}') : 0;
    const char *rep = c ? keyText(o + 2, (int)(c - o - 2)) : 0;
    if (!rep) return 0;
    static u32 buf;
    if (!buf) buf = (u32)bb_i_malloc(520);
    snprintf((char *)buf, 500, "%.*s%s%s", (int)(o - raw), raw, rep, c + 1);
    const u32 str = buf + 512;
    R32(str) = ~0u;
    CALL(G(0x64DD0), str, buf, 0, 0);
    CALL(G(0x65070), node + 4, str, 0, 0);
    CALL(G(0x65020), str, 0, 0, 0);
    return node + 4;
}
u32 hook_string_format(A8) { const u32 r = a ? key_text(a) : 0; return r ? r : ORIG(string_format); }
u32 hook_string_get(A8) {
    const u32 n = CALL(G(0x51B58), a + 0x90, b, 0, 0), r = n ? key_text(n) : 0;
    return r ? r : ORIG(string_get);
}
