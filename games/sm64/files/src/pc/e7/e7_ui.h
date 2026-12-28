/*
 * Nokia E7 port: touch-friendly 2D menus.
 *
 * The N64 menus are laid out on a 320x240 grid, which the E7's 640x360
 * screen shows at 1.5x: menu text ends up ~1.5 mm tall. On TARGET_SYMBIAN
 * the options menu, dialogs and pause screen are drawn larger by wrapping
 * them in a "scale and move" matrix, and taps on the screen are handed to
 * the menus in the same 320x240 space so they can hit-test their items.
 *
 * Menu space: x 0..320 left to right (the 4:3 area is centred, so the
 * widescreen edges are x < 0 and x > 320), y 0..240 BOTTOM to top (the
 * space print_generic_string uses). Scissor rectangles are top-down.
 */
#ifndef E7_UI_H
#define E7_UI_H

#ifdef TARGET_SYMBIAN

#include <PR/ultratypes.h>

#define E7_UI_SCALE_OPTIONS 1.5f    /* options menu rows */
#define E7_UI_SCALE_DIALOG  1.4f    /* signs, NPC text */
#define E7_UI_SCALE_PAUSE   1.4f    /* pause screen course options */

/* Multiply the current modelview so that whatever is drawn after it at
 * (sx, sy) lands at (dx, dy), s times larger. pushOp: MENU_MTX_PUSH/NOPUSH */
void e7_ui_scale_map(s8 pushOp, f32 sx, f32 sy, f32 dx, f32 dy, f32 s);

/* gDPSetScissor through the same mapping (rectangle is top-down) */
void e7_ui_scissor_mapped(s32 x1, s32 y1, s32 x2, s32 y2,
                          f32 sx, f32 sy, f32 dx, f32 dy, f32 s);

/* map a drawn (menu-space) point back to layout space: inverse of the above */
static inline f32 e7_ui_unmap(f32 v, f32 src, f32 dst, f32 s) { return src + (v - dst) / s; }

/* A tap is a short touch that barely moved and did not start on an overlay
 * button. e7_touch_peek_tap() returns 1 and its menu-space position while
 * one is pending; the menu that acts on it calls e7_touch_consume_tap().
 * Taps nobody consumed are turned into a button press by the touch
 * controller (A in dialogs and pause screens, Start on the title screen),
 * then dropped. */
int  e7_touch_peek_tap(f32 *x, f32 *y);
void e7_touch_consume_tap(void);

/* hold these N64 buttons for the next controller read (one frame) */
void e7_touch_press_next(u16 mask);

/* on-screen touch layout editor (Options > Controls > Edit Touch Layout):
 * takes over all touches until DONE, then saves the config */
void e7_touch_edit_begin(void);
int  e7_touch_editing(void);

/* Button prompts (e7_touch.c, options_menu.c). While the keyboard is in use
 * (e7_keys_in_use) the N64 button glyphs in dialogs and menu text show the
 * first key bound to that button instead.
 * e7_button_label: action "a" "b" "z" "l" "r" "start" "cup" "cdown" "cleft"
 * "cright" -> the key's name in ASCII; returns its length, 0 = keep the glyph.
 * e7_button_glyph_label: the dialog-font glyph at s ([A] [B] [Z] [R], or [C]
 * followed by an arrow) -> the label in dialog font at out (not terminated);
 * *skip = glyph bytes it replaces. Returns the label length, 0 = keep. */
int e7_keys_in_use(void);
int e7_button_label(const char *action, char *out, int max);
int e7_button_glyph_label(const u8 *s, u8 *out, int max, int *skip);

#endif /* TARGET_SYMBIAN */
#endif /* E7_UI_H */
