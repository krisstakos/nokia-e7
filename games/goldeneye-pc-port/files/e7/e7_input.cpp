/*
 * E7 input: the Qt frontend hands key events here and they are fed to SDL's
 * keyboard state, which port/src/input.c polls (SDL_GetKeyboardState) exactly
 * as on the PC. No SDL video subsystem exists on the phone, so SDL_Send* is
 * called directly (it only needs SDL's static keyboard struct).
 */
#include <SDL.h>
#include <string.h>
#include "e7_frontend.h"

extern "C" int SDL_SendKeyboardKey(Uint8 state, SDL_Scancode scancode);

namespace {
// Qt::Key values (Qt 4.7), numerically, so the library needs no Qt headers
SDL_Scancode map(int k) {
    if (k >= 0x41 && k <= 0x5a) return (SDL_Scancode)(SDL_SCANCODE_A + (k - 0x41));
    if (k >= 0x30 && k <= 0x39) return k == 0x30 ? SDL_SCANCODE_0 : (SDL_Scancode)(SDL_SCANCODE_1 + (k - 0x31));
    switch (k) {
    case 0x20:       return SDL_SCANCODE_SPACE;
    case 0x2c:       return SDL_SCANCODE_COMMA;
    case 0x2e:       return SDL_SCANCODE_PERIOD;
    case 0x01000000: return SDL_SCANCODE_ESCAPE;
    case 0x01000003: return SDL_SCANCODE_BACKSPACE;
    case 0x01000001: return SDL_SCANCODE_TAB;
    case 0x01000004: case 0x01000005: case 0x01010000: return SDL_SCANCODE_RETURN;  // Return, Enter, Select
    case 0x01000012: return SDL_SCANCODE_LEFT;
    case 0x01000013: return SDL_SCANCODE_UP;
    case 0x01000014: return SDL_SCANCODE_RIGHT;
    case 0x01000015: return SDL_SCANCODE_DOWN;
    case 0x01000020: return SDL_SCANCODE_LSHIFT;
    case 0x01000021: return SDL_SCANCODE_LCTRL;
    case 0x01000023: return SDL_SCANCODE_LALT;
    }
    return SDL_SCANCODE_UNKNOWN;
}
}

namespace { bool g_overlayShown; }   // Auto: touch buttons shown from the first touch until a key press

/* the port's options overlay (port/src/optionsoverlay.c): F10 on the PC,
   called from the host thread (videoPumpEvents), which is this one here */
extern "C" void optionsOverlayToggle(void);
extern "C" int optionsOverlayIsOpen(void);

extern "C" void e7_key(int qtKey, int down) {
    g_overlayShown = false;   // Auto: a key press hides the touch buttons
    // Backspace opens the settings menu (F10); while it is open it is the
    // menu's own Back key, as on the PC
    if (qtKey == 0x01000003 && !optionsOverlayIsOpen()) {
        if (down) optionsOverlayToggle();
        return;
    }
    const SDL_Scancode sc = map(qtKey);
    if (sc != SDL_SCANCODE_UNKNOWN)
        SDL_SendKeyboardKey(down ? SDL_PRESSED : SDL_RELEASED, sc);
}


/*
 * Touch controls, laid out like the other E7 ports (Shipwright, SpaghettiKart):
 * round buttons in a virtual 640x360 space, movable, sizable and mirrorable
 * from the settings menu (Touch page), drawn antialiased by the Qt frontend
 * (e7fe_touch_draw). Default layout, stick on the left:
 *   left half          : floating stick; the first touch there anchors it,
 *                        drag past a dead zone = the move binds (8-way)
 *   right half         : FIRE, AIM, A (weapon / OK), B (use / back),
 *                        RELOAD, CROUCH; a drag anywhere else there = look
 *   top corners        : menu (the port's options overlay) and START
 * A button presses whatever its action is bound to in ge007.ini
 * (port/src/input.c): a key or "Mouse N" (Fire is Mouse 1 by default).
 * While the options overlay is open, only the menu button stays (it closes
 * the menu); any other touch is the mouse pointer (absolute position + left button), so
 * rows, dropdowns and sliders take taps as they take PC mouse clicks.
 * Keys go through the same SDL keyboard state as e7_key.
 */
extern "C" int SDL_SendMouseMotion(SDL_Window *, Uint32, int relative, int x, int y);
/* port/src/input.c reads mouse deltas only once "captured": on the PC a click
   in the window arms it (video.c); a look touch is that click here */
extern "C" void inputNotifyClick(void);
extern "C" int SDL_SendMouseButton(SDL_Window *, Uint32, Uint8 state, Uint8 button);
extern "C" const char *inputBindingSlot(const char *key, int slot);
extern "C" void configRegisterInt(const char *key, int *value, int min, int max);
extern "C" void configSave(void);

namespace {
struct Press { int code; };    // > 0 scancode, < 0 mouse button -N, 0 nothing
Press resolve(const char *action) {
    for (int slot = 0; slot < 2; slot++) {
        const char *n = inputBindingSlot(action, slot);
        if (!n || !SDL_strcasecmp(n, "NONE")) continue;
        if (!SDL_strncasecmp(n, "Mouse ", 6) && n[6] >= '1' && n[6] <= '5' && !n[7])
            return Press{ -(n[6] - '0') };
        const SDL_Scancode sc = SDL_GetScancodeFromName(n);
        if (sc != SDL_SCANCODE_UNKNOWN) return Press{ (int)sc };
    }
    return Press{ 0 };
}
void send(Press p, bool down) {
    if (p.code > 0)
        SDL_SendKeyboardKey(down ? SDL_PRESSED : SDL_RELEASED, (SDL_Scancode)p.code);
    else if (p.code < 0)
        SDL_SendMouseButton(0, 0, down ? SDL_PRESSED : SDL_RELEASED, (Uint8)-p.code);
}

/* the buttons; positions are centres in the 640x360 space, stick on the left */
enum { B_MENU, B_START, B_FIRE, B_AIM, B_A, B_B, B_RELOAD, B_CROUCH, NB };
struct BtnDef { const char *id; int icon; const char *action; int x, y, size; };
const BtnDef kBtn[NB] = {
    { "Menu",   E7TI_MENU,   0,                    36,  36, 46 },
    { "Start",  E7TI_START,  "Input.Bind.Start",  604,  36, 46 },
    { "Fire",   E7TI_FIRE,   "Input.Bind.Fire",   568, 222, 92 },
    { "Aim",    E7TI_AIM,    "Input.Bind.Aim",    474, 266, 64 },
    { "A",      E7TI_A,      "Input.Bind.Action", 596, 126, 58 },
    { "B",      E7TI_B,      "Input.Bind.Cancel", 504, 150, 62 },
    { "Reload", E7TI_RELOAD, "Input.Bind.Reload", 406, 322, 50 },
    { "Crouch", E7TI_CROUCH, "Input.Bind.Crouch", 466, 330, 50 },
};
const float kStickR = 56, kKnobR = 24, kDead = 0.3f * 56;

/* settings (ge007.ini, the menu's Touch page) */
int g_mode = 1;            // 0 off (menu button only), 1 auto, 2 always
int g_opacity = 70;        // %
int g_size = 100;          // %
int g_mirror = 0;          // 1: stick on the right, buttons on the left
int g_lookSpeed = 200;     // % of the base drag-to-look speed
int g_pos[NB][2];          // unmirrored centres; -1 = the default
char g_keys[NB][2][32];

struct Init {
    Init() {
        configRegisterInt("E7.Touch.Mode", &g_mode, 0, 2);
        configRegisterInt("E7.Touch.Opacity", &g_opacity, 20, 100);
        configRegisterInt("E7.Touch.Size", &g_size, 50, 150);
        configRegisterInt("E7.Touch.Mirror", &g_mirror, 0, 1);
        configRegisterInt("E7.Touch.LookSpeed", &g_lookSpeed, 25, 800);
        for (int i = 0; i < NB; i++) {
            g_pos[i][0] = g_pos[i][1] = -1;
            SDL_snprintf(g_keys[i][0], sizeof(g_keys[i][0]), "E7.Touch.%s.X", kBtn[i].id);
            SDL_snprintf(g_keys[i][1], sizeof(g_keys[i][1]), "E7.Touch.%s.Y", kBtn[i].id);
            configRegisterInt(g_keys[i][0], &g_pos[i][0], -1, 640);
            configRegisterInt(g_keys[i][1], &g_pos[i][1], -1, 360);
        }
    }
} s_init;   // before main: config.c loads the ini later and fills these

float bSize(int i) { return kBtn[i].size * g_size / 100.0f; }
float bX(int i) { const float x = g_pos[i][0] >= 0 ? g_pos[i][0] : kBtn[i].x; return g_mirror ? 640 - x : x; }
float bY(int i) { return g_pos[i][1] >= 0 ? g_pos[i][1] : kBtn[i].y; }
bool stickSide(float vx) { return (vx < 320) != (g_mirror != 0); }

volatile int g_editReq;        // the menu asked for button editing (any thread)
bool g_edit;                   // dragging buttons around
int g_editSel = -1;

/* kind: 1 stick, 2 button, 3 look, 4 menu pointer, 5 edit drag */
struct Touch { int id, kind, btn; float ax, ay, lx, ly, offx, offy; int px, py; Press press; bool used; double t0; };
Touch g_t[8];
int g_sw = 640, g_sh = 360;
float toVX(int x) { return x * 640.0f / g_sw; }
float toVY(int y) { return y * 360.0f / g_sh; }

/* The overlay sees a click as an edge between two of its polls (scheduler
 * thread, every VI retrace): a release is held back until the press has been
 * down kMinTapMs, then sent from the frontend's tick (e7_input_tick). */
const double kMinTapMs = 60.0;
double g_ptrUpAt = -1.0;   // >= 0: a pointer release is pending at this time
Press g_dir[4];  // what the stick holds: Forward, StrafeLeft, Back, StrafeRight
const char *const kDirAction[4] = { "Input.Bind.Forward", "Input.Bind.StrafeLeft",
                                    "Input.Bind.Back", "Input.Bind.StrafeRight" };
/* the options overlay reads raw keys (arrows, Return, Backspace) */
const SDL_Scancode kDirMenu[4] = { SDL_SCANCODE_UP, SDL_SCANCODE_LEFT, SDL_SCANCODE_DOWN, SDL_SCANCODE_RIGHT };

bool menuOpen() { return optionsOverlayIsOpen() != 0; }
bool g_padHides = false;   // a gamepad is in use: only the menu button stays
bool buttonsShown() { return g_edit || (!g_padHides && (g_mode == 2 || (g_mode == 1 && g_overlayShown))); }
/* is button i live right now (drawn and hit-testable) */
bool btnLive(int i) {
    if (g_edit) return true;
    if (i == B_MENU) return true;
    if (menuOpen()) return false;   // the menu takes taps itself (its Back row)
    return buttonsShown();
}
int hitButton(float vx, float vy) {
    for (int i = NB - 1; i >= 0; i--) {
        if (!btnLive(i)) continue;
        const float r = bSize(i) / 2 + 6, dx = vx - bX(i), dy = vy - bY(i);
        if (dx * dx + dy * dy <= r * r) return i;
    }
    return -1;
}
Press btnPress(int b) {
    if (menuOpen()) return Press{ 0 };
    return kBtn[b].action ? resolve(kBtn[b].action) : Press{ 0 };
}

// 8-way digital stick: a dead zone, then the nearest of 8 directions
void stickUpdate(Touch &t) {
    float dx = t.lx - t.ax, dy = t.ly - t.ay;
    const float len = SDL_sqrtf(dx * dx + dy * dy);
    bool want[4] = { false, false, false, false };   // up, left, down, right
    if (len > kDead) {
        const float ax = SDL_fabsf(dx), ay = SDL_fabsf(dy);
        const bool diag = ax > 0.414f * ay && ay > 0.414f * ax;   // tan(22.5)
        const bool horiz = diag || ax >= ay, vert = diag || ay > ax;
        want[0] = vert && dy < 0; want[1] = horiz && dx < 0;
        want[2] = vert && dy > 0; want[3] = horiz && dx > 0;
    }
    for (int i = 0; i < 4; i++) {
        const bool held = g_dir[i].code != 0;
        if (want[i] && !held) {
            g_dir[i] = menuOpen() ? Press{ (int)kDirMenu[i] } : resolve(kDirAction[i]);
            send(g_dir[i], true);
        } else if (!want[i] && held) { send(g_dir[i], false); g_dir[i].code = 0; }
    }
}
void stickRelease() {
    for (int i = 0; i < 4; i++)
        if (g_dir[i].code) { send(g_dir[i], false); g_dir[i].code = 0; }
}
Touch *find(int id) {
    for (int i = 0; i < 8; i++) if (g_t[i].used && g_t[i].id == id) return &g_t[i];
    return 0;
}
void ptrRelease() {
    SDL_SendMouseButton(0, 0, SDL_RELEASED, SDL_BUTTON_LEFT);
    g_ptrUpAt = -1.0;
}
void releaseAll() {
    for (int i = 0; i < 8; i++) {
        Touch &t = g_t[i];
        if (!t.used) continue;
        if (t.kind == 2) send(t.press, false);
        else if (t.kind == 4) ptrRelease();
        t.used = false;
    }
    stickRelease();
}
void endEdit() {
    g_edit = false; g_editSel = -1;
    for (int i = 0; i < 8; i++) g_t[i].used = false;
    configSave();
}
}

/* perf line: does the phone deliver two fingers (stick + look) at once */
static int s_maxFingers, s_lookWithStick, s_lookMoves, s_stickUpWithLook, s_stickDowns;
extern "C" void e7_touch_stats(char *buf, int len) {
    SDL_snprintf(buf, len, "touch: most fingers down %d, look moves %d (%d with the stick held), "
                 "stick touches %d (%d lifted while a look finger was down)",
                 s_maxFingers, s_lookMoves, s_lookWithStick, s_stickDowns, s_stickUpWithLook);
    s_maxFingers = s_lookWithStick = s_lookMoves = s_stickUpWithLook = s_stickDowns = 0;
}

extern "C" void e7_touch_size(int w, int h) { if (w > 0 && h > 0) { g_sw = w; g_sh = h; } }

/* the menu's "Move touch buttons" row (port/src/optionsoverlay.c, any thread):
   the frontend tick closes the menu and starts editing */
extern "C" void e7_touch_edit(void) { g_editReq = 1; }
/* the menu's "Reset touch layout" row */
extern "C" void e7_touch_reset_layout(void) {
    for (int i = 0; i < NB; i++) g_pos[i][0] = g_pos[i][1] = -1;
    g_size = 100; g_opacity = 70; g_mirror = 0;
}

extern "C" void e7_input_tick(void) {
    if (g_ptrUpAt >= 0.0 && e7fe_now_ms() >= g_ptrUpAt) ptrRelease();
    if (g_editReq) {
        g_editReq = 0;
        releaseAll();
        if (menuOpen()) optionsOverlayToggle();
        g_edit = true; g_editSel = -1;
    }
}

extern "C" void e7_touch_pad(int on) { g_padHides = on != 0; }
/* with a gamepad in use: may this touch act (the menu button, or moving the buttons)? */
extern "C" int e7_touch_with_pad(int x, int y) { return g_edit || hitButton(toVX(x), toVY(y)) >= 0; }

extern "C" void e7_touch_down(int id, int x, int y) {
    if (find(id)) return;
    Touch *t = 0;
    for (int i = 0; i < 8 && !t; i++) if (!g_t[i].used) t = &g_t[i];
    if (!t) return;
    const float vx = toVX(x), vy = toVY(y);
    const int b = hitButton(vx, vy);
    if (g_edit) {
        g_editSel = b;
        if (b == B_MENU) { endEdit(); return; }       // the menu button ends editing
        if (b < 0) return;
        t->used = true; t->id = id; t->kind = 5; t->btn = b;
        t->offx = bX(b) - vx; t->offy = bY(b) - vy;
        return;
    }
    const bool wasShown = buttonsShown();
    g_overlayShown = true;
    t->used = true; t->id = id; t->btn = -1; t->press.code = 0;
    t->ax = t->lx = vx; t->ay = t->ly = vy; t->px = x; t->py = y;
    t->t0 = e7fe_now_ms();
    {
        int n = 0;
        for (int i = 0; i < 8; i++) n += g_t[i].used;
        if (n > s_maxFingers) s_maxFingers = n;
    }
    if (b >= 0 && (wasShown || b == B_MENU || menuOpen())) {
        t->kind = 2; t->btn = b;
        if (b == B_MENU) { t->used = false; releaseAll(); optionsOverlayToggle(); return; }
        t->press = btnPress(b);
        if (t->press.code < 0) inputNotifyClick();    // mouse binds read only when captured
        send(t->press, true);
    } else if (menuOpen()) {
        t->kind = 4;                                  // menu pointer
        if (g_ptrUpAt >= 0.0) ptrRelease();           // a held-back release goes first
        SDL_SendMouseMotion(0, 0, 0, x, y);
        SDL_SendMouseButton(0, 0, SDL_PRESSED, SDL_BUTTON_LEFT);
    } else if (stickSide(vx) && g_mode != 0) {
        bool other = false;                           // one stick at a time
        for (int i = 0; i < 8; i++) if (g_t[i].used && &g_t[i] != t && g_t[i].kind == 1) other = true;
        t->kind = other ? 3 : 1;
        if (!other) s_stickDowns++;
        if (other) inputNotifyClick();
    } else {
        t->kind = 3;                                  // look
        inputNotifyClick();
    }
}

extern "C" void e7_touch_move(int id, int x, int y) {
    Touch *t = find(id);
    if (!t) return;
    const float vx = toVX(x), vy = toVY(y);
    if (t->kind == 1) {
        float dx = vx - t->ax, dy = vy - t->ay;
        const float len = SDL_sqrtf(dx * dx + dy * dy);
        if (len > kStickR) { dx *= kStickR / len; dy *= kStickR / len; }
        t->lx = t->ax + dx; t->ly = t->ay + dy;
        stickUpdate(*t);
    } else if (t->kind == 4) {
        SDL_SendMouseMotion(0, 0, 0, x, y);
    } else if (t->kind == 3) {
        s_lookMoves++;
        for (int i = 0; i < 8; i++) if (g_t[i].used && g_t[i].kind == 1) { s_lookWithStick++; break; }
        SDL_SendMouseMotion(0, 0, 1, (x - t->px) * 2 * g_lookSpeed / 100, (y - t->py) * 2 * g_lookSpeed / 100);
        t->px = x; t->py = y;
    } else if (t->kind == 5) {
        const float h = bSize(t->btn) / 2;
        float nx = vx + t->offx, ny = vy + t->offy;
        nx = nx < h ? h : nx > 640 - h ? 640 - h : nx;
        ny = ny < h ? h : ny > 360 - h ? 360 - h : ny;
        g_pos[t->btn][0] = (int)(g_mirror ? 640 - nx : nx);
        g_pos[t->btn][1] = (int)ny;
    }
}

extern "C" void e7_touch_up(int id) {
    Touch *t = find(id);
    if (!t) return;
    if (t->kind == 1) {
        for (int i = 0; i < 8; i++) if (g_t[i].used && g_t[i].kind == 3) { s_stickUpWithLook++; break; }
        stickRelease();
    }
    else if (t->kind == 2) send(t->press, false);
    else if (t->kind == 4) {
        const double at = t->t0 + kMinTapMs;
        if (e7fe_now_ms() >= at) ptrRelease(); else g_ptrUpAt = at;
    }
    t->used = false;
}

/* The overlay, on the presented frame just before the swap (gfx_e7.cpp): a
 * list of sprites in the 640x360 space; the frontend draws them antialiased
 * and puts fast3d's GL state back. */
extern "C" void e7_touch_overlay(int fbw, int fbh) {
    (void)fbw; (void)fbh;
    E7TouchSprite s[NB + 3];
    int n = 0;
    const float op = g_opacity / 100.0f;
    const bool shown = buttonsShown();
    for (int i = 0; i < NB; i++) {
        if (!btnLive(i)) continue;
        bool held = false;
        for (int k = 0; k < 8; k++)
            if (g_t[k].used && (g_t[k].kind == 2 || g_t[k].kind == 5) && g_t[k].btn == i) held = true;
        E7TouchSprite &p = s[n++];
        p.icon = kBtn[i].icon; p.x = bX(i); p.y = bY(i); p.size = bSize(i);
        p.pressed = held && !g_edit; p.selected = g_edit && i == g_editSel;
        // alone (buttons hidden, or the menu is open) the menu button stays faint
        p.alpha = g_edit ? 1.0f : (i == B_MENU && !shown && !menuOpen()) ? 0.5f : op;
    }
    if (!g_edit && !menuOpen() && g_mode != 0) {
        const Touch *st = 0;
        for (int i = 0; i < 8; i++) if (g_t[i].used && g_t[i].kind == 1) st = &g_t[i];
        if (st) {
            E7TouchSprite &b = s[n++];
            b.icon = E7TI_STICK; b.x = st->ax; b.y = st->ay; b.size = 2 * kStickR; b.pressed = b.selected = 0; b.alpha = op;
            E7TouchSprite &k = s[n++];
            k.icon = E7TI_KNOB; k.x = st->lx; k.y = st->ly; k.size = 2 * kKnobR; k.pressed = 0; k.selected = 0; k.alpha = op;
        } else if (shown) {
            E7TouchSprite &b = s[n++];      // where the stick lives
            b.icon = E7TI_STICK; b.x = g_mirror ? 640 - 110 : 110; b.y = 262; b.size = 2 * kStickR;
            b.pressed = b.selected = 0; b.alpha = op * 0.45f;
        }
    }
    if (n) e7fe_touch_draw(s, n, g_edit ? "Drag the buttons.  Menu button = done" : 0);
}
