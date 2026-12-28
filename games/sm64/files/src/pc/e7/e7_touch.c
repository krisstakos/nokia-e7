#include <stddef.h>
/*
 * Nokia E7 port: multitouch controls + their GLES2 overlay.
 *
 * Layout (reference 640x360, scaled to the real drawable):
 *   left 45% of the screen: floating analog stick (touch to set its centre)
 *   right side: A, B, Z, R, Start and a C-button diamond
 * Keyboard input goes through the stock controller_keyboard backend.
 *
 * Options > Controls > Edit Touch Layout opens an on-screen editor: drag a
 * button to move it, SIZE -/+ and HIDE/SHOW for the selected one, OPACITY
 * -/+ for all, SWAP STICK / SWAP BUTTONS to change sides. Saved in
 * sm64config.txt (touch_btn_*, touch_opacity, touch_swap_sides,
 * touch_buttons_left).
 */
#ifdef CAPI_E7

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#ifdef RAPI_GL
#include <GLES2/gl2.h>
#endif

#include <ultra64.h>
#include "../controller/controller_api.h"
#include "../configfile.h"
#include "e7_host.h"
#include "e7_touch.h"
#include "e7_ui.h"
#ifdef E7_RENDERER
#include <stdlib.h>
#include "gfx_e7.h"
#endif

#define REF_W 640.0f
#define REF_H 360.0f
#define MAX_TOUCH 10

#define STICK_ZONE_X 0.45f   /* fraction of width */
#define STICK_RADIUS 56.0f   /* ref px for full deflection */
#define STICK_MAX    80      /* N64 stick range is about +-80 */

enum ShapeKind {
    SHAPE_CIRCLE, SHAPE_ARROW_UP, SHAPE_ARROW_DOWN, SHAPE_ARROW_LEFT, SHAPE_ARROW_RIGHT,
    SHAPE_A, SHAPE_B, SHAPE_Z, SHAPE_R, SHAPE_PAUSE,   /* button labels */
};

struct TouchButton {
    float x, y, r;          /* ref coordinates, centre + hit radius */
    u16 mask;
    float rgb[3];
    enum ShapeKind glyph;   /* drawn inside the circle */
};

/* Default layout. N64-ish colours: A blue, B green, Start red, C yellow,
 * Z/R grey. R sits under the star counter, not on it. */
static const struct TouchButton buttons[] = {
    { 588, 300, 36, A_BUTTON,     { 0.25f, 0.45f, 1.00f }, SHAPE_A },
    { 520, 330, 28, B_BUTTON,     { 0.20f, 0.80f, 0.35f }, SHAPE_B },
    { 512, 262, 26, Z_TRIG,       { 0.70f, 0.70f, 0.70f }, SHAPE_Z },
    { 610,  76, 22, R_TRIG,       { 0.70f, 0.70f, 0.70f }, SHAPE_R },
    { 320,  28, 22, START_BUTTON, { 0.90f, 0.20f, 0.20f }, SHAPE_PAUSE },
    { 560, 110, 20, U_CBUTTONS,   { 1.00f, 0.85f, 0.10f }, SHAPE_ARROW_UP },
    { 560, 190, 20, D_CBUTTONS,   { 1.00f, 0.85f, 0.10f }, SHAPE_ARROW_DOWN },
    { 520, 150, 20, L_CBUTTONS,   { 1.00f, 0.85f, 0.10f }, SHAPE_ARROW_LEFT },
    { 600, 150, 20, R_CBUTTONS,   { 1.00f, 0.85f, 0.10f }, SHAPE_ARROW_RIGHT },
};
#define NUM_BUTTONS (int)(sizeof(buttons) / sizeof(buttons[0]))
_Static_assert(sizeof(buttons) / sizeof(buttons[0]) == E7_TOUCH_BUTTONS, "touch_btn_* config entries");

/* ---- user layout: position + size per button, global opacity ------------
 * configTouchLayout[i] packs x | y << 10 | size% << 20 | hidden << 30 (ref
 * px, as on the unmirrored layout); 0 = default. touch_swap_sides puts the
 * stick on the right and the look area on the left; touch_buttons_left
 * mirrors the buttons. The two are independent. */
#define LAY_HIDDEN (1u << 30)
#define BTN_SIZE_MIN 50
#define BTN_SIZE_MAX 200
static float lay_x[NUM_BUTTONS], lay_y[NUM_BUTTONS];
static int   lay_size[NUM_BUTTONS];          /* percent of buttons[i].r */
static bool  lay_hidden[NUM_BUTTONS];
static bool  lay_loaded;

static void layout_load(void) {
    for (int i = 0; i < NUM_BUTTONS; i++) {
        const unsigned v = configTouchLayout[i];
        const unsigned x = v & 1023, y = (v >> 10) & 1023, s = (v >> 20) & 1023;
        const bool ok = v && x <= REF_W && y <= REF_H && s >= BTN_SIZE_MIN && s <= BTN_SIZE_MAX;
        lay_x[i] = ok ? x : buttons[i].x;
        lay_y[i] = ok ? y : buttons[i].y;
        lay_size[i] = ok ? (int)s : 100;
        lay_hidden[i] = ok && (v & LAY_HIDDEN);
    }
    lay_loaded = true;
}

static void layout_store(void) {
    for (int i = 0; i < NUM_BUTTONS; i++) {
        const bool dflt = lay_size[i] == 100 && lay_x[i] == buttons[i].x && lay_y[i] == buttons[i].y
                          && !lay_hidden[i];
        configTouchLayout[i] = dflt ? 0 : ((unsigned)(lay_x[i] + 0.5f) & 1023)
                                        | (((unsigned)(lay_y[i] + 0.5f) & 1023) << 10)
                                        | ((unsigned)lay_size[i] << 20)
                                        | (lay_hidden[i] ? LAY_HIDDEN : 0);
    }
}

static inline bool stick_right(void)  { return configTouchSwap != 0; }
static inline bool buttons_left(void) { return configTouchButtonsLeft != 0; }
static inline float mirror_if(bool m, float x) { return m ? REF_W - x : x; }
/* Mirroring the C diamond puts the C-left slot on the right and vice versa:
 * those two trade jobs (mask, arrow, name) so left still points left. */
#define C_LEFT_INDEX  7
#define C_RIGHT_INDEX 8
static inline int func_of(int i) {
    if (buttons_left() && (i == C_LEFT_INDEX || i == C_RIGHT_INDEX))
        return i == C_LEFT_INDEX ? C_RIGHT_INDEX : C_LEFT_INDEX;
    return i;
}
static inline float btn_x(int i) {
    if (!lay_loaded) layout_load();
    return mirror_if(buttons_left(), lay_x[i]);
}
static inline float btn_y(int i) { if (!lay_loaded) layout_load(); return lay_y[i]; }
static inline float btn_r(int i) { if (!lay_loaded) layout_load(); return buttons[i].r * lay_size[i] * 0.01f; }

/* touch_opacity is 20..200 (% of the stock look) */
static float opacity(void) {
    unsigned o = configTouchOpacity;
    if (o < 20) o = 20;
    if (o > 200) o = 200;
    return o * 0.01f;
}
static float fade(float a) { a *= opacity(); return a > 1.0f ? 1.0f : a; }

/* ---- editor state ---- */
static bool edit_mode;
static int  edit_sel = -1;      /* selected button */
enum { TOOL_SIZE_DN, TOOL_SIZE_UP, TOOL_OPAC_DN, TOOL_OPAC_UP, TOOL_HIDE, TOOL_RESET,
       TOOL_SWAP_STICK, TOOL_SWAP_BTNS, TOOL_DONE, NUM_TOOLS };
static const char *const tool_label[NUM_TOOLS] = {
    "SIZE -", "SIZE +", "OPACITY -", "OPACITY +", "HIDE", "RESET",
    "SWAP STICK", "SWAP BUTTONS", "DONE" };
#define START_INDEX 4           /* never hidden: it is the way back to this editor */
#define TOOL_W 150.0f
#define TOOL_H 32.0f
#define TOOL_X0 (REF_W * 0.5f - TOOL_W - 4.0f)
/* top-left + width; 2 columns x 4 rows, DONE across the bottom */
static float tool_rect(int t, float *x, float *y) {
    *x = TOOL_X0 + (t & 1) * (TOOL_W + 8.0f);
    *y = 122.0f + (t >> 1) * (TOOL_H + 6.0f);
    return t == TOOL_DONE ? TOOL_W * 2 + 8.0f : TOOL_W;
}
static int hit_tool(float x, float y) {
    for (int t = 0; t < NUM_TOOLS; t++) {
        float tx, ty;
        const float tw = tool_rect(t, &tx, &ty);
        if (x >= tx - 3 && x < tx + tw + 3 && y >= ty - 3 && y < ty + TOOL_H + 3) return t;
    }
    return -1;
}

struct TouchPoint {
    bool active;
    int id;
    float x, y;        /* ref coordinates */
    float x0, y0;      /* where it went down */
    double t0;         /* when it went down */
    bool moved;        /* went further than TAP_SLOP from (x0, y0) */
    int button;        /* index into buttons[], or one of the TOUCH_* roles */
    int drag;          /* editor: button this finger is moving, or -1 */
    bool seen;         /* a controller read has reported this button */
};

#define TOUCH_NONE   -1  /* menus: only a tap candidate */
#define TOUCH_STICK  -2  /* left side: floating analog stick */
#define TOUCH_CAMERA -3  /* right side, not on a button: drag to look around */
#define TOUCH_EDIT   -4  /* editor: dragging edit_sel, or nothing */

#define TAP_SLOP     14.0f   /* ref px a tap may wander */
#define TAP_TIME     0.35    /* s */
#define CAMERA_GAIN  2.0f    /* mouse units per ref px (newcam turns 16 per unit) */

/* Options > Camera > X/Y Sensitivity (1..100, default 50) scale the drag */
static float camera_gain(unsigned int sens) { return CAMERA_GAIN * sens / 50.0f; }
#ifndef BETTERCAMERA
#define configCameraXSens 50u
#define configCameraYSens 50u
#endif

static struct TouchPoint touches[MAX_TOUCH];
static float stick_cx, stick_cy;    /* ref coords of the floating stick centre */
static float stick_dx, stick_dy;    /* current offset, ref px */
static float cam_acc_x, cam_acc_y;  /* camera drag not yet handed to the game */
static bool keyboard_in_use = false;   /* set by the frontend on key / touch */
static int  tv_out = -1;               /* HDMI cable: 1 in, 0 out, -1 unknown */
static int  slide_open = -1;           /* QWERTY slide: 1 open, 0 closed, -1 unknown */

/* where the stick hint sits while no finger is on the left side */
#define STICK_HOME_X 104.0f
#define STICK_HOME_Y 262.0f

/* pending tap in menu space (see e7_ui.h) */
static bool  tap_pending;
static int   tap_age;
static float tap_mx, tap_my;
static u16   press_next;

/* game state the touch layer looks at */
extern s16 gDialogID, gMenuMode;
extern struct Object *gMarioObject;
#ifdef EXT_OPTIONS_MENU
extern u8 optmenu_open;
#endif

/* newcam (BETTERCAMERA) reads these as mouse motion since the last frame */
int mouse_x, mouse_y;

/* Title screen, file select, dialogs and the pause screen: the overlay is
 * hidden and the whole screen takes taps instead. */
static bool in_menu(void) {
    return gDialogID != -1 || gMenuMode != -1 || gMarioObject == NULL;
}

/* configTouchControls: 0 auto, 1 always, 2 off. Auto hides the buttons while
 * the QWERTY is slid out or was just used, and while an HDMI cable is in (a
 * clean TV picture). Hidden buttons still work: touch input is never dropped
 * unless the option is off. */
static bool touch_enabled(void) { return configTouchControls != 2; }
static bool gamepad_connected;
static int gamepad_x, gamepad_y, gamepad_camera_x, gamepad_camera_y;
static u16 gamepad_buttons;

static bool overlay_shown(void) {
    if (gamepad_connected) return false;
    if (edit_mode) return true;
    if (in_menu()) return false;
    if (configTouchControls == 1) return true;
    return configTouchControls == 0 && !keyboard_in_use && slide_open != 1 && tv_out != 1;
}

static float scale_x(void) { uint32_t w, h; e7host_get_size(&w, &h); return w / REF_W; }
static float scale_y(void) { uint32_t w, h; e7host_get_size(&w, &h); return h / REF_H; }

static int hit_button(float x, float y) {
    if (!lay_loaded) layout_load();
    int best = -1;
    float bestd = 1e9f;
    for (int i = 0; i < NUM_BUTTONS; i++) {
        if (lay_hidden[i] && !edit_mode) continue;
        /* generous hit area: 1.35x the drawn radius, nearest wins */
        const float dx = x - btn_x(i), dy = y - btn_y(i);
        const float d = dx * dx + dy * dy;
        const float r = btn_r(i) * 1.35f;
        if (d < r * r && d < bestd) { best = i; bestd = d; }
    }
    return best;
}

static struct TouchPoint *find_touch(int id) {
    for (int i = 0; i < MAX_TOUCH; i++)
        if (touches[i].active && touches[i].id == id) return &touches[i];
    return NULL;
}

static bool stick_owned(void) {
    for (int i = 0; i < MAX_TOUCH; i++)
        if (touches[i].active && touches[i].button == -2) return true;
    return false;
}

static void update_stick(struct TouchPoint *t) {
    float dx = t->x - stick_cx, dy = t->y - stick_cy;
    const float len = sqrtf(dx * dx + dy * dy);
    if (len > STICK_RADIUS) {
        /* drag the centre along so reversing direction is instant */
        const float k = (len - STICK_RADIUS) / len;
        stick_cx += dx * k; stick_cy += dy * k;
        dx = t->x - stick_cx; dy = t->y - stick_cy;
    }
    stick_dx = dx; stick_dy = dy;
}

/* ---- pause screen: big OPTIONS / TOUCH LAYOUT buttons (drawn below) ---- */
#define PAUSE_X 16.0f
#define PAUSE_W 164.0f
#define PAUSE_H 44.0f
static float pause_btn_y(int i) { return 140.0f + i * (PAUSE_H + 12.0f); }

static bool pause_buttons_shown(void) {
    if (edit_mode || !touch_enabled() || gDialogID != -1) return false;
    if (gMenuMode != 0 && gMenuMode != 1) return false;     /* pause screens */
#ifdef EXT_OPTIONS_MENU
    if (optmenu_open) return false;
#endif
    return true;
}

static int hit_pause_button(float x, float y) {
    for (int i = 0; i < 2; i++)
        if (x >= PAUSE_X - 6 && x < PAUSE_X + PAUSE_W + 6 &&
            y >= pause_btn_y(i) - 6 && y < pause_btn_y(i) + PAUSE_H + 6) return i;
    return -1;
}

/* ---- editor ---- */

void e7_touch_edit_begin(void) {
    if (!lay_loaded) layout_load();
    e7_touch_all_up();
    tap_pending = false;
    edit_sel = -1;
    edit_mode = true;
}

static void edit_end(void) {
    layout_store();
    configfile_save(configfile_name());
    edit_mode = false;
    edit_sel = -1;
    e7_touch_all_up();          /* the finger on DONE must not become a tap */
    tap_pending = false;
}

int e7_touch_editing(void) { return edit_mode; }

static void edit_touch_down(struct TouchPoint *t) {
    const int tool = hit_tool(t->x, t->y);
    if (tool >= 0) {
        unsigned o = configTouchOpacity;
        switch (tool) {
            case TOOL_SIZE_DN: if (edit_sel >= 0 && lay_size[edit_sel] > BTN_SIZE_MIN) lay_size[edit_sel] -= 10; break;
            case TOOL_SIZE_UP: if (edit_sel >= 0 && lay_size[edit_sel] < BTN_SIZE_MAX) lay_size[edit_sel] += 10; break;
            case TOOL_OPAC_DN: configTouchOpacity = o > 30 ? o - 10 : 20; break;
            case TOOL_OPAC_UP: configTouchOpacity = o < 190 ? o + 10 : 200; break;
            case TOOL_HIDE:
                if (edit_sel >= 0 && edit_sel != START_INDEX) lay_hidden[edit_sel] = !lay_hidden[edit_sel];
                break;
            case TOOL_SWAP_STICK: configTouchSwap = !configTouchSwap; break;
            case TOOL_SWAP_BTNS:  configTouchButtonsLeft = !configTouchButtonsLeft; break;
            case TOOL_RESET:     /* positions, sizes, hidden, opacity; the side swaps stay */
                for (int i = 0; i < NUM_BUTTONS; i++) configTouchLayout[i] = 0;
                configTouchOpacity = 100;
                layout_load();
                edit_sel = -1;
                break;
            case TOOL_DONE: edit_end(); return;
        }
        if (edit_sel >= 0) {    /* a bigger button may now poke off the screen */
            const float r = btn_r(edit_sel);
            lay_x[edit_sel] = fminf(fmaxf(lay_x[edit_sel], r), REF_W - r);
            lay_y[edit_sel] = fminf(fmaxf(lay_y[edit_sel], r), REF_H - r);
        }
        return;
    }
    edit_sel = t->drag = hit_button(t->x, t->y);    /* empty space: deselect */
}

void e7_touch_down(int id, int px, int py) {
    if (!touch_enabled() && !edit_mode) return;   /* the editor works even with touch off */
    const float x = px / scale_x(), y = py / scale_y();
    struct TouchPoint *t = find_touch(id);
    if (!t) {
        for (int i = 0; i < MAX_TOUCH && !t; i++)
            if (!touches[i].active) t = &touches[i];
        if (!t) return;
    }
    t->active = true; t->id = id; t->x = x; t->y = y;
    t->x0 = x; t->y0 = y; t->t0 = e7host_time(); t->moved = false; t->drag = -1; t->seen = false;
    if (edit_mode) {
        t->button = TOUCH_EDIT;
        edit_touch_down(t);
        return;
    }
    if (pause_buttons_shown()) {
        const int pb = hit_pause_button(x, y);
        if (pb >= 0) {
            t->button = TOUCH_EDIT;     /* not a menu tap */
            if (pb == 0) press_next |= R_TRIG;     /* R opens the options menu */
            else e7_touch_edit_begin();
            return;
        }
    }
    if (in_menu()) {
        t->button = TOUCH_NONE;     /* menus hit-test taps themselves */
        return;
    }
    t->button = hit_button(x, y);
    if (t->button < 0) {
        const bool stick_side = mirror_if(stick_right(), x) < REF_W * STICK_ZONE_X;
        if (stick_side && !stick_owned()) {
            t->button = TOUCH_STICK;
            stick_cx = x; stick_cy = y; stick_dx = stick_dy = 0;
        } else if (!stick_side) {
            t->button = TOUCH_CAMERA;
        }
    }
}

void e7_touch_move(int id, int px, int py) {
    struct TouchPoint *t = find_touch(id);
    if (!t) { e7_touch_down(id, px, py); return; }
    const float x = px / scale_x(), y = py / scale_y();
    if (t->button == TOUCH_CAMERA) {
        cam_acc_x += (x - t->x) * camera_gain(configCameraXSens);
        cam_acc_y += (y - t->y) * camera_gain(configCameraYSens);
    }
    if (t->drag >= 0) {
        /* editor: move the button with the finger, kept fully on screen */
        const int i = t->drag;
        const float r = btn_r(i);
        const float dx = buttons_left() ? t->x - x : x - t->x;   /* stored unmirrored */
        lay_x[i] = fminf(fmaxf(lay_x[i] + dx, r), REF_W - r);
        lay_y[i] = fminf(fmaxf(lay_y[i] + y - t->y, r), REF_H - r);
    }
    t->x = x; t->y = y;
    if (fabsf(x - t->x0) > TAP_SLOP || fabsf(y - t->y0) > TAP_SLOP) t->moved = true;
    if (t->button == TOUCH_STICK) {
        update_stick(t);
    } else if (t->button >= 0) {
        /* sliding between buttons (e.g. A -> B) follows the finger */
        const int b = hit_button(t->x, t->y);
        if (b >= 0) t->button = b;
    }
}

void e7_touch_up(int id) {
    struct TouchPoint *t = find_touch(id);
    if (!t) return;
    if (t->button == TOUCH_STICK) stick_dx = stick_dy = 0;
    /* a quick tap can start and end between two 30 Hz frames: press it once */
    if (t->button >= 0 && !t->seen) press_next |= buttons[func_of(t->button)].mask;
    if (t->button < 0 && t->button != TOUCH_EDIT && !t->moved && e7host_time() - t->t0 < TAP_TIME) {
        /* ref 640x360 -> menu 320x240 (4:3 area centred, 1.5x, y up) */
        tap_mx = (t->x - (REF_W - REF_H * 4.0f / 3.0f) * 0.5f) * (240.0f / REF_H);
        tap_my = 240.0f - t->y * (240.0f / REF_H);
        tap_pending = true;
        tap_age = 0;
    }
    t->active = false;
}

void e7_touch_all_up(void) {
    memset(touches, 0, sizeof(touches));
    stick_dx = stick_dy = 0;
    cam_acc_x = cam_acc_y = 0;
}

int e7_touch_peek_tap(f32 *x, f32 *y) {
    if (!tap_pending) return 0;
    *x = tap_mx; *y = tap_my;
    return 1;
}

void e7_touch_consume_tap(void) { tap_pending = false; }

void e7_touch_press_next(u16 mask) { press_next |= mask; }

void e7_touch_set_overlay(int visible) { keyboard_in_use = !visible; }

/* the game's button prompts name the bound keys while the keyboard is the
 * input: a key was pressed last, touch is off, or (Auto) the QWERTY is out */
int e7_keys_in_use(void) {
    return keyboard_in_use || configTouchControls == 2 || (configTouchControls == 0 && slide_open == 1);
}

void e7_tv_out(int connected) { tv_out = connected; }

void e7_keyboard_slide(int open) { slide_open = open; }

/* ---- ControllerAPI --------------------------------------------------- */

static void tc_init(void) { e7_touch_all_up(); }

void e7_gamepad_state(int connected, float x, float y, float camera_x, float camera_y, unsigned int controller_buttons) {
    if (connected && !gamepad_connected) {
        e7_touch_all_up();
        tap_pending = false;
        press_next = 0;
    }
    gamepad_connected = connected != 0;
    gamepad_x = (int)(x * STICK_MAX);
    gamepad_y = (int)(-y * STICK_MAX);
    /* Keep Newcam's existing stick threshold and reduce its range above it. */
    const float camera_range = 62.0f;
    gamepad_camera_x = (int)(-camera_x * camera_range);
    gamepad_camera_y = (int)(camera_y * camera_range);

    /* DualShock 3 Button page order from its HID descriptor. */
    static const u16 mapping[] = {
        0, 0, 0, START_BUTTON,
        U_CBUTTONS, R_CBUTTONS, D_CBUTTONS, L_CBUTTONS,
        Z_TRIG, Z_TRIG, L_TRIG, R_TRIG,
        U_CBUTTONS, A_BUTTON, A_BUTTON, B_BUTTON,
    };
    gamepad_buttons = 0;
    for (unsigned int i = 0; i < sizeof(mapping) / sizeof(mapping[0]); ++i)
        if (controller_buttons & (1u << i)) gamepad_buttons |= mapping[i];
}

static void tc_read(OSContPad *pad) {
    if (gamepad_connected) {
        if (gamepad_x || gamepad_y) {
            pad->stick_x = gamepad_x;
            pad->stick_y = gamepad_y;
        }
        pad->ext_stick_x = gamepad_camera_x;
        pad->ext_stick_y = gamepad_camera_y;
        mouse_x = mouse_y = 0;
        pad->button |= gamepad_buttons;
        return;
    }
    if (edit_mode) { mouse_x = mouse_y = 0; cam_acc_x = cam_acc_y = 0; return; }
    for (int i = 0; i < MAX_TOUCH; i++)
        if (touches[i].active && touches[i].button >= 0) {
            pad->button |= buttons[func_of(touches[i].button)].mask;
            touches[i].seen = true;
        }

    if (stick_owned()) {
        int sx = (int)( stick_dx / STICK_RADIUS * STICK_MAX);
        int sy = (int)(-stick_dy / STICK_RADIUS * STICK_MAX);
        if (sx >  STICK_MAX) sx =  STICK_MAX;
        if (sx < -STICK_MAX) sx = -STICK_MAX;
        if (sy >  STICK_MAX) sy =  STICK_MAX;
        if (sy < -STICK_MAX) sy = -STICK_MAX;
        /* the touch stick wins over keyboard WASD while held */
        if (sx || sy) { pad->stick_x = sx; pad->stick_y = sy; }
    }

    /* camera drag -> newcam "mouse" motion, keeping the fraction */
    mouse_x = (int)cam_acc_x; cam_acc_x -= mouse_x;
    mouse_y = (int)cam_acc_y; cam_acc_y -= mouse_y;

    pad->button |= press_next;
    press_next = 0;

    /* A tap the menus had one game frame to claim and didn't: press the
     * button that moves this screen along. */
    if (tap_pending && tap_age++ >= 1) {
        tap_pending = false;
#ifdef EXT_OPTIONS_MENU
        if (optmenu_open) return;
#endif
        if (gDialogID != -1 || gMenuMode != -1) pad->button |= A_BUTTON;
        else if (gMarioObject == NULL)          pad->button |= START_BUTTON; /* title screen */
    }
}

static u32 tc_rawkey(void) { return VK_INVALID; }

struct ControllerAPI controller_e7touch = {
    0x2000, /* vkbase: unused, we never report raw keys */
    tc_init,
    tc_read,
    tc_rawkey,
    NULL, NULL, NULL, NULL
};

/* ---- overlay --------------------------------------------------------- */
#ifdef RAPI_GL

static GLuint ov_prog, ov_vbo, ov_vbo_stick;
static GLint ov_loc_scale;

struct OverlayVertex {
    GLfloat pos[2];
    GLfloat color[4];
};

/* Queue triangles in painter order. The pixel-font labels use non-overlapping quads. */
static struct OverlayVertex ov_batch[6144];
static int ov_count;
static bool ov_split;
static GLfloat ov_color[4];

static void ov_flush(void) {
    if (!ov_count) return;
    glBufferData(GL_ARRAY_BUFFER, ov_count * sizeof(ov_batch[0]), ov_batch, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, ov_count);
    ov_count = 0;
}

static void ov_vertex(const GLfloat *pos) {
    struct OverlayVertex *out = &ov_batch[ov_count++];
    out->pos[0] = pos[0];
    out->pos[1] = pos[1];
    memcpy(out->color, ov_color, sizeof(out->color));
}

static void ov_draw(GLenum mode, const GLfloat *v, int verts) {
    const int triangles = mode == GL_TRIANGLES ? verts / 3 : verts - 2;
    for (int i = 0; i < triangles; i++) {
        if (ov_count + 3 > (int)(sizeof(ov_batch) / sizeof(ov_batch[0]))) {
            ov_flush();
            ov_split = true;
        }
        if (mode == GL_TRIANGLES) {
            ov_vertex(v + i * 6);
            ov_vertex(v + i * 6 + 2);
            ov_vertex(v + i * 6 + 4);
        } else if (mode == GL_TRIANGLE_FAN) {
            ov_vertex(v);
            ov_vertex(v + (i + 1) * 2);
            ov_vertex(v + (i + 2) * 2);
        } else {
            const int flip = i & 1;
            ov_vertex(v + (i + flip) * 2);
            ov_vertex(v + (i + 1 - flip) * 2);
            ov_vertex(v + (i + 2) * 2);
        }
    }
}

static void ov_set_color(float r, float g, float b, float a) {
    ov_color[0] = r;
    ov_color[1] = g;
    ov_color[2] = b;
    ov_color[3] = a;
}

static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    return s;
}

#define SEGS 28
static GLfloat circle[SEGS + 1][2];

static void init_circle(GLfloat (*points)[2], int segments) {
    for (int i = 0; i <= segments; i++) {
        const float angle = i * (6.2831853f / segments);
        points[i][0] = cosf(angle);
        points[i][1] = sinf(angle);
    }
}

static bool ov_init(void) {
    if (ov_prog) return true;
    static const char *vs =
        "attribute vec2 a_pos;\n"
        "attribute vec4 a_color;\n"
        "varying lowp vec4 v_color;\n"
        "uniform vec2 u_scale;\n"            /* 2/REF_W, -2/REF_H */
        "void main() { v_color = a_color; gl_Position = vec4(a_pos * u_scale + vec2(-1.0, 1.0), 0.0, 1.0); }\n";
    static const char *fs =
        "precision mediump float;\n"
        "varying lowp vec4 v_color;\n"
        "void main() { gl_FragColor = v_color; }\n";
    ov_prog = glCreateProgram();
    glAttachShader(ov_prog, compile(GL_VERTEX_SHADER, vs));
    glAttachShader(ov_prog, compile(GL_FRAGMENT_SHADER, fs));
    glBindAttribLocation(ov_prog, 0, "a_pos");
    glBindAttribLocation(ov_prog, 1, "a_color");
    glLinkProgram(ov_prog);
    GLint ok = 0;
    glGetProgramiv(ov_prog, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(ov_prog); ov_prog = 0; return false; }
    glGenBuffers(1, &ov_vbo);
    glGenBuffers(1, &ov_vbo_stick);
    init_circle(circle, SEGS);
    ov_loc_scale = glGetUniformLocation(ov_prog, "u_scale");
    return true;
}

static void draw_disc(float cx, float cy, float r, const float rgb[3], float a) {
    GLfloat v[(SEGS + 2) * 2];
    v[0] = cx; v[1] = cy;
    for (int i = 0; i <= SEGS; i++) {
        v[2 + i * 2] = cx + circle[i][0] * r;
        v[3 + i * 2] = cy + circle[i][1] * r;
    }
    ov_set_color(rgb[0] * a, rgb[1] * a, rgb[2] * a, a);
    ov_draw(GL_TRIANGLE_FAN, v, SEGS + 2);
}

static void draw_ring(float cx, float cy, float r, float w, const float rgb[3], float a) {
    GLfloat v[(SEGS + 1) * 4];
    for (int i = 0; i <= SEGS; i++) {
        const float c = circle[i][0], s = circle[i][1];
        v[i * 4 + 0] = cx + c * r;       v[i * 4 + 1] = cy + s * r;
        v[i * 4 + 2] = cx + c * (r - w); v[i * 4 + 3] = cy + s * (r - w);
    }
    ov_set_color(rgb[0] * a, rgb[1] * a, rgb[2] * a, a);
    ov_draw(GL_TRIANGLE_STRIP, v, (SEGS + 1) * 2);
}

static void draw_text_centred(const char *s, float cx, float y, float px, float a);

static void draw_arrow(float cx, float cy, float r, enum ShapeKind k, float a) {
    static const float ink[3] = { 0.1f, 0.1f, 0.1f };
    if (k >= SHAPE_A) {
        static const char *const labels[] = { "A", "B", "Z", "R", NULL };
        if (k == SHAPE_PAUSE) {
            const GLfloat bars[] = {
                cx-r*.25f, cy-r*.4f, cx-r*.12f, cy-r*.4f, cx-r*.25f, cy+r*.4f,
                cx-r*.25f, cy+r*.4f, cx-r*.12f, cy-r*.4f, cx-r*.12f, cy+r*.4f,
                cx+r*.12f, cy-r*.4f, cx+r*.25f, cy-r*.4f, cx+r*.12f, cy+r*.4f,
                cx+r*.12f, cy+r*.4f, cx+r*.25f, cy-r*.4f, cx+r*.25f, cy+r*.4f,
            };
            ov_set_color(a, a, a, a);
            ov_draw(GL_TRIANGLES, bars, 12);
        } else {
            const float px = r * 0.11f;
            draw_text_centred(labels[k - SHAPE_A], cx, cy - 3.5f * px, px, a);
        }
        return;
    }
    const float s = r * 0.5f;
    GLfloat v[6];
    switch (k) {
        case SHAPE_ARROW_UP:    v[0]=cx; v[1]=cy-s; v[2]=cx-s; v[3]=cy+s*0.6f; v[4]=cx+s; v[5]=cy+s*0.6f; break;
        case SHAPE_ARROW_DOWN:  v[0]=cx; v[1]=cy+s; v[2]=cx-s; v[3]=cy-s*0.6f; v[4]=cx+s; v[5]=cy-s*0.6f; break;
        case SHAPE_ARROW_LEFT:  v[0]=cx-s; v[1]=cy; v[2]=cx+s*0.6f; v[3]=cy-s; v[4]=cx+s*0.6f; v[5]=cy+s; break;
        case SHAPE_ARROW_RIGHT: v[0]=cx+s; v[1]=cy; v[2]=cx-s*0.6f; v[3]=cy-s; v[4]=cx-s*0.6f; v[5]=cy+s; break;
        default: return;
    }
    ov_set_color(ink[0] * a, ink[1] * a, ink[2] * a, a);
    ov_draw(GL_TRIANGLES, v, 3);
}

/* ---- editor drawing: rectangles + a 5x7 pixel font ---- */

static void draw_rect(float x, float y, float w, float h, const float rgb[3], float a) {
    const GLfloat v[12] = { x, y, x + w, y, x, y + h,  x, y + h, x + w, y, x + w, y + h };
    ov_set_color(rgb[0] * a, rgb[1] * a, rgb[2] * a, a);
    ov_draw(GL_TRIANGLES, v, 6);
}

static void draw_frame(float x, float y, float w, float h, float t, const float rgb[3], float a) {
    draw_rect(x, y, w, t, rgb, a);
    draw_rect(x, y + h - t, w, t, rgb, a);
    draw_rect(x, y + t, t, h - 2 * t, rgb, a);
    draw_rect(x + w - t, y + t, t, h - 2 * t, rgb, a);
}

/* rows top to bottom, bit 4 = leftmost column */
static const unsigned char font5x7[][7] = {
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* A B */
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, /* C D */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* E F */
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* G H */
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, /* I J */
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* K L */
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, /* M N */
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* O P */
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* Q R */
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* S T */
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* U V */
    {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* W X */
    {0x11,0x11,0x11,0x0A,0x04,0x04,0x04}, {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* Y Z */
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 0 1 */
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, /* 2 3 */
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 4 5 */
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 6 7 */
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 8 9 */
    {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, /* % + */
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}, /* - . */
};
static const unsigned char *glyph5x7(char c) {
    if (c >= 'A' && c <= 'Z') return font5x7[c - 'A'];
    if (c >= '0' && c <= '9') return font5x7[26 + c - '0'];
    switch (c) { case '%': return font5x7[36]; case '+': return font5x7[37];
                 case '-': return font5x7[38]; case '.': return font5x7[39]; }
    return NULL;
}

static float text_width(const char *s, float px) { return (strlen(s) * 6.0f - 1.0f) * px; }

/* one quad per lit pixel, flushed in batches */
static void draw_text(const char *s, float x, float y, float px, float a) {
    enum { BATCH = 160 };
    GLfloat v[BATCH * 12];
    int n = 0;
    ov_set_color(a, a, a, a);
    for (; *s; s++, x += 6.0f * px) {
        const unsigned char *g = glyph5x7(*s);
        if (!g) continue;
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 5; c++) {
                if (!(g[r] & (0x10 >> c))) continue;
                const float x0 = x + c * px, y0 = y + r * px, x1 = x0 + px, y1 = y0 + px;
                GLfloat *q = v + n * 12;
                q[0] = x0; q[1] = y0; q[2] = x1; q[3]  = y0; q[4]  = x0; q[5]  = y1;
                q[6] = x0; q[7] = y1; q[8] = x1; q[9]  = y0; q[10] = x1; q[11] = y1;
                if (++n == BATCH) { ov_draw(GL_TRIANGLES, v, n * 6); n = 0; }
            }
    }
    if (n) ov_draw(GL_TRIANGLES, v, n * 6);
}

static void draw_text_centred(const char *s, float cx, float y, float px, float a) {
    draw_text(s, cx - text_width(s, px) * 0.5f, y, px, a);
}

static const char *const button_name[] = {
    "A", "B", "Z", "R", "START", "C UP", "C DOWN", "C LEFT", "C RIGHT" };

static void draw_pause_buttons(void) {
    static const float bg[3] = { 0.12f, 0.16f, 0.30f }, white[3] = { 1, 1, 1 };
    static const char *const label[2] = { "OPTIONS", "TOUCH LAYOUT" };
    for (int i = 0; i < 2; i++) {
        const float y = pause_btn_y(i);
        draw_rect(PAUSE_X, y, PAUSE_W, PAUSE_H, bg, 0.85f);
        draw_frame(PAUSE_X, y, PAUSE_W, PAUSE_H, 2.0f, white, 0.8f);
        draw_text_centred(label[i], PAUSE_X + PAUSE_W * 0.5f, y + (PAUSE_H - 14.0f) * 0.5f, 2.0f, 1.0f);
    }
}

static void draw_editor(void) {
    static const float black[3] = { 0, 0, 0 }, white[3] = { 1, 1, 1 };
    static const float tool_bg[3] = { 0.12f, 0.16f, 0.30f }, done_bg[3] = { 0.10f, 0.45f, 0.20f };
    char line[64];

    draw_rect(0, 0, REF_W, REF_H, black, 0.45f);    /* dim the paused game */

    if (edit_sel >= 0 && lay_hidden[edit_sel])
        snprintf(line, sizeof(line), "%s  HIDDEN", button_name[func_of(edit_sel)]);
    else if (edit_sel >= 0)
        snprintf(line, sizeof(line), "%s  SIZE %d%%  OPACITY %u%%",
                 button_name[func_of(edit_sel)], lay_size[edit_sel], (unsigned)(opacity() * 100 + 0.5f));
    else
        snprintf(line, sizeof(line), "STICK %s  BUTTONS %s  OPACITY %u%%",
                 stick_right() ? "RIGHT" : "LEFT", buttons_left() ? "LEFT" : "RIGHT",
                 (unsigned)(opacity() * 100 + 0.5f));
    draw_text_centred("TOUCH LAYOUT", REF_W * 0.5f, 62.0f, 3.0f, 1.0f);
    draw_text_centred(line, REF_W * 0.5f, 96.0f, 2.0f, 0.9f);

    for (int t = 0; t < NUM_TOOLS; t++) {
        float x, y;
        const float tw = tool_rect(t, &x, &y);
        const bool off = (edit_sel < 0 && (t == TOOL_SIZE_DN || t == TOOL_SIZE_UP || t == TOOL_HIDE))
                         || (t == TOOL_HIDE && edit_sel == START_INDEX);
        const char *label = t == TOOL_HIDE && edit_sel >= 0 && lay_hidden[edit_sel] ? "SHOW" : tool_label[t];
        draw_rect(x, y, tw, TOOL_H, t == TOOL_DONE ? done_bg : tool_bg, 0.9f);
        draw_frame(x, y, tw, TOOL_H, 1.5f, white, off ? 0.25f : 0.7f);
        draw_text_centred(label, x + tw * 0.5f, y + (TOOL_H - 14.0f) * 0.5f, 2.0f,
                          off ? 0.35f : 1.0f);
    }
}

static bool button_held(int b) {
    for (int i = 0; i < MAX_TOUCH; i++)
        if (touches[i].active && touches[i].button == b) return true;
    return false;
}

struct OverlayState {
    float x[NUM_BUTTONS], y[NUM_BUTTONS], radius[NUM_BUTTONS];
    int glyph[NUM_BUTTONS];
    unsigned visible, held;
    float opacity;
};

static struct OverlayState ov_last;
static int ov_cached_count;

static void overlay_state(struct OverlayState *state) {
    memset(state, 0, sizeof(*state));
    state->opacity = opacity();
    for (int i = 0; i < NUM_BUTTONS; i++) {
        if (lay_hidden[i]) continue;
        state->visible |= 1u << i;
        if (button_held(i)) state->held |= 1u << i;
        state->x[i] = btn_x(i);
        state->y[i] = btn_y(i);
        state->radius[i] = btn_r(i);
        state->glyph[i] = func_of(i);
    }
}

static void ov_bind(GLuint buf) {
    glBindBuffer(GL_ARRAY_BUFFER, buf);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(struct OverlayVertex), (const void *)0);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(struct OverlayVertex),
                          (const void *)offsetof(struct OverlayVertex, color));
}

#ifdef E7_RENDERER
/* ---- the buttons in play, as ready-made pictures ------------------------
 * Drawn from triangles they were ~900 small blended ones a frame, as many as
 * the whole scene. Now each button is one quad of a texture, and all of them
 * are one draw in the frame's own buffer. Painted once, and again only when a
 * size, the opacity or what is hidden changes. */
enum { ATLAS_W = 512, ATLAS_H = 256, SPR_STICK = E7_TOUCH_BUTTONS * 2, SPR_KNOB, NUM_SPRITES };
#define KNOB_RADIUS 24.0f
static struct { short x, y, size; } sprite[NUM_SPRITES];
static float sprite_scale;              /* atlas pixels per ref pixel */

static float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

static bool in_glyph(enum ShapeKind k, float x, float y, float r) {
    const float s = r * 0.5f;
    float t;
    switch (k) {
        case SHAPE_A: case SHAPE_B: case SHAPE_Z: case SHAPE_R: {
            static const char label[] = "ABZR";
            const float px = r * 0.11f, gx = x / px + 2.5f, gy = y / px + 3.5f;
            if (gx < 0 || gy < 0 || gx >= 5 || gy >= 7) return false;
            return glyph5x7(label[k - SHAPE_A])[(int)gy] & (0x10 >> (int)gx);
        }
        case SHAPE_PAUSE:
            return fabsf(y) < r * 0.4f && fabsf(x) > r * 0.12f && fabsf(x) < r * 0.25f;
        case SHAPE_ARROW_UP:    t = y; break;
        case SHAPE_ARROW_DOWN:  t = -y; break;
        case SHAPE_ARROW_LEFT:  t = x; x = y; break;
        case SHAPE_ARROW_RIGHT: t = -x; x = y; break;
        default: return false;
    }
    /* tip at -s, base at 0.6 s with half width s */
    return t > -s && t < s * 0.6f && fabsf(x) < (t + s) / 1.6f;
}

struct Paint { float r, g, b, a; };     /* premultiplied */
static void paint(struct Paint *p, float r, float g, float b, float a) {
    p->r = r * a + p->r * (1.0f - a);
    p->g = g * a + p->g * (1.0f - a);
    p->b = b * a + p->b * (1.0f - a);
    p->a = a + p->a * (1.0f - a);
}

static void paint_sprite(uint32_t *out, int size, float radius, const float rgb[3], float disc_a, float ring_w, float ring_a,
                         enum ShapeKind glyph, float glyph_a) {
    const float mid = size * 0.5f, k = sprite_scale, R = radius * k, W = ring_w * k;
    const float ink = glyph < SHAPE_A ? 0.1f : 1.0f;    /* arrows are dark */
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const float dx = x + 0.5f - mid, dy = y + 0.5f - mid;
            const float d = sqrtf(dx * dx + dy * dy);
            const float disc = clamp01(R - d + 0.5f);
            if (disc <= 0.0f) continue;
            struct Paint p = { 0, 0, 0, 0 };
            paint(&p, rgb[0], rgb[1], rgb[2], disc * disc_a);
            paint(&p, 1, 1, 1, disc * clamp01(d - (R - W) + 0.5f) * ring_a);
            if (glyph != SHAPE_CIRCLE && d < R * 0.75f + 1.0f) {
                int hits = 0;
                for (int s = 0; s < 9; s++)
                    hits += in_glyph(glyph, dx + (s % 3 - 1) * 0.333f, dy + (s / 3 - 1) * 0.333f, R);
                if (hits) paint(&p, ink, ink, ink, hits * glyph_a / 9.0f);
            }
            if (p.a <= 0.0f) continue;
            const float q = 255.0f / p.a;
            out[y * ATLAS_W + x] = (uint32_t)(p.r * q + 0.5f)
                | (uint32_t)(p.g * q + 0.5f) << 8 | (uint32_t)(p.b * q + 0.5f) << 16
                | (uint32_t)(p.a * 255.0f + 0.5f) << 24;
        }
}

static float sprite_radius(const struct OverlayState *st, int i) {
    if (i == SPR_STICK) return STICK_RADIUS;
    if (i == SPR_KNOB) return KNOB_RADIUS;
    return st->visible >> (i / 2) & 1 ? st->radius[i / 2] : 0.0f;
}

/* rows of sprites, tall ones first by nature; smaller until they fit */
static void place_sprites(const struct OverlayState *st, float scale) {
    for (;; scale *= 0.9f) {
        int x = 0, y = 0, row = 0;
        for (int i = NUM_SPRITES - 1; i >= 0; i--) {
            const float r = sprite_radius(st, i);
            const int size = r > 0.0f ? ((int)ceilf(r * scale) + 1) * 2 : 0;
            if (x + size > ATLAS_W) { x = 0; y += row; row = 0; }
            sprite[i].x = x;
            sprite[i].y = y;
            sprite[i].size = size;
            x += size;
            if (size > row) row = size;
        }
        if (y + row <= ATLAS_H) break;
    }
    sprite_scale = scale;
}

static bool paint_buttons(const struct OverlayState *st, float scale) {
    static const float grey[3] = { 0.8f, 0.8f, 0.8f };
    uint32_t *px = calloc(ATLAS_W * ATLAS_H, 4);
    if (!px) return false;
    place_sprites(st, scale);
    for (int i = 0; i < NUM_SPRITES; i++) {
        uint32_t *out = px + sprite[i].y * ATLAS_W + sprite[i].x;
        const float r = sprite_radius(st, i);
        if (!sprite[i].size) continue;
        if (i == SPR_STICK) paint_sprite(out, sprite[i].size, r, grey, fade(0.12f), 2.5f, fade(0.5f), SHAPE_CIRCLE, 0);
        else if (i == SPR_KNOB) paint_sprite(out, sprite[i].size, r, grey, fade(0.6f), 2.0f, fade(0.7f), SHAPE_CIRCLE, 0);
        else {
            const struct TouchButton *b = &buttons[st->glyph[i / 2]];
            const bool held = i & 1;
            paint_sprite(out, sprite[i].size, r, b->rgb, fade(held ? 0.75f : 0.35f), 2.0f, fade(held ? 0.9f : 0.45f),
                         b->glyph, fade(held ? 0.9f : 0.6f));
        }
    }
    gfx_e7_overlay_texture(px, ATLAS_W, ATLAS_H);
    free(px);
    return true;
}

static void draw_sprite(int i, float cx, float cy, float scale) {
    const float size = sprite[i].size * scale / sprite_scale;
    gfx_e7_overlay_quad(cx * scale - size * 0.5f, cy * scale - size * 0.5f, size, size,
                        sprite[i].x, sprite[i].y, sprite[i].size, sprite[i].size);
}

static void draw_buttons(uint32_t w) {
    static struct OverlayState painted;
    static uint32_t painted_w;
    const float scale = w / REF_W;
    struct OverlayState st, look;
    overlay_state(&st);
    look = st;                          /* where they are does not change the pictures */
    look.held = 0;
    memset(look.x, 0, sizeof(look.x));
    memset(look.y, 0, sizeof(look.y));
    if (painted_w != w || memcmp(&look, &painted, sizeof(look))) {
        if (!paint_buttons(&look, scale)) return;
        painted = look;
        painted_w = w;
    }
    for (int i = 0; i < NUM_BUTTONS; i++)
        if (st.visible >> i & 1) draw_sprite(i * 2 + (st.held >> i & 1), st.x[i], st.y[i], scale);
    if (stick_owned()) {
        draw_sprite(SPR_STICK, stick_cx, stick_cy, scale);
        draw_sprite(SPR_KNOB, stick_cx + stick_dx, stick_cy + stick_dy, scale);
    }
}
#endif /* E7_RENDERER */

static bool overlay_visible;
int e7_touch_overlay_visible(void) { return overlay_visible; }

/* Called after the game frame, before the swap. Leaves GL in the state that
 * gfx_reset_rendering_state() describes (see gfx_e7.c). */
void e7_touch_draw_overlay(uint32_t w, uint32_t h) {
    overlay_visible = false;
    if (gamepad_connected) return;
    const bool pause = pause_buttons_shown();
    overlay_visible = overlay_shown();
    if (!overlay_visible && !pause) return;
#ifdef E7_RENDERER
    if (overlay_visible && !edit_mode) { draw_buttons(w); return; }
    gfx_e7_foreign_begin();     /* the editor and the pause buttons: own GL below */
#endif
    if (!ov_init()) return;
    /* no glGetIntegerv for the buffer binding: a glGet is a blocking round
     * trip to the VideoCore every frame; gfx_opengl rebinds its own VBO */

    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); /* premultiplied colours */
    glUseProgram(ov_prog);
    glUniform2f(ov_loc_scale, 2.0f / REF_W, -2.0f / REF_H);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    ov_bind(ov_vbo);

    /* The buttons stay in ov_vbo while nothing about them changes; the stick
     * moves every frame while held, so it has its own small buffer (it used
     * to invalidate the whole overlay: ~3000 vertices rebuilt per frame). */
    static const float white[3] = { 1, 1, 1 }, grey[3] = { 0.8f, 0.8f, 0.8f };
    const bool cacheable = !edit_mode && overlay_shown();
    struct OverlayState state;
    if (cacheable) {
        overlay_state(&state);
        if (ov_cached_count && !memcmp(&state, &ov_last, sizeof(state))) {
            glDrawArrays(GL_TRIANGLES, 0, ov_cached_count);
            goto stick;
        }
    }
    ov_cached_count = 0;
    if (pause && !overlay_shown()) {
        draw_pause_buttons();
        goto done;
    }
    if (edit_mode) draw_editor();
    for (int i = 0; i < NUM_BUTTONS; i++) {
        const struct TouchButton *b = &buttons[func_of(i)];   /* colour, arrow */
        const float x = btn_x(i), y = btn_y(i), r = btn_r(i);
        const bool held = edit_mode ? i == edit_sel : button_held(i);
        if (lay_hidden[i]) {
            if (!edit_mode) continue;
            /* editor: a hidden button is a faint outline, tap it to SHOW it again */
            draw_ring(x, y, r, 2.0f, white, 0.3f);
            draw_arrow(x, y, r, b->glyph, 0.3f);
            if (i == edit_sel) draw_ring(x, y, r + 5.0f, 2.0f, white, 1.0f);
            continue;
        }
        draw_disc(x, y, r, b->rgb, fade(held ? 0.75f : 0.35f));
        draw_ring(x, y, r, 2.0f, white, fade(held ? 0.9f : 0.45f));
        draw_arrow(x, y, r, b->glyph, fade(held ? 0.9f : 0.6f));
        if (edit_mode && i == edit_sel)
            draw_ring(x, y, r + 5.0f, 2.0f, white, 1.0f);   /* selection */
    }

    const float home_x = mirror_if(stick_right(), STICK_HOME_X);
    if (edit_mode) {
        /* the stick floats to wherever the finger lands on its side */
        draw_ring(home_x, STICK_HOME_Y, STICK_RADIUS, 2.0f, white, 0.6f);
        draw_text_centred("STICK", home_x, STICK_HOME_Y - 7.0f, 2.0f, 0.8f);
    }

    if (cacheable && !ov_split) {
        memcpy(&ov_last, &state, sizeof(state));
        ov_cached_count = ov_count;
    }
    ov_flush();
stick:
    if (!edit_mode && stick_owned()) {
        /* idle: nothing drawn, the stick appears where the thumb lands */
        ov_bind(ov_vbo_stick);
        draw_disc(stick_cx, stick_cy, STICK_RADIUS, grey, fade(0.12f));
        draw_ring(stick_cx, stick_cy, STICK_RADIUS, 2.5f, white, fade(0.5f));
        draw_disc(stick_cx + stick_dx, stick_cy + stick_dy, 24.0f, grey, fade(0.6f));
        draw_ring(stick_cx + stick_dx, stick_cy + stick_dy, 24.0f, 2.0f, white, fade(0.7f));
    }
done:
    ov_flush();
    ov_split = false;
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); /* gfx_opengl's func */
    glBindBuffer(GL_ARRAY_BUFFER, 0);
#ifdef E7_RENDERER
    gfx_e7_foreign_end();
#endif
}

#else /* no GL (profiling build): no overlay */
void e7_touch_draw_overlay(uint32_t w, uint32_t h) { (void)w; (void)h; }
int e7_touch_overlay_visible(void) { return 0; }
#endif /* RAPI_GL */

#endif /* CAPI_E7 */
