/*
 * E7 gamepads: the way in for an external pad driver (Bluetooth multipad,
 * a test pad). The phone's SDL has no joystick driver, so the SDL game
 * controller calls port/src/input.c makes are wrapped at link time
 * (--wrap=SDL_GameController*, e7/e7_pad.c) onto the pads attached here.
 * input.c then runs exactly as on the PC: pads take seats in attach order,
 * the multiplayer menu unlocks with a second controller, and in a split
 * screen match Input.MPMode (Auto) makes touch/keyboard P1 with one pad
 * (the pad is P2) and the pads P1..P4 with two or more.
 *
 * Any thread may call these. Values use SDL's game controller layout
 * (SDL_GameControllerButton / SDL_GameControllerAxis numbering, axes
 * -32768..32767, triggers 0..32767).
 */
#ifndef E7_PAD_H
#define E7_PAD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define E7PAD_MAX 4

/* type: an SDL_GameControllerType (0 = unknown, button names as Xbox);
   rumble: 1 if the pad has a motor (then poll e7_pad_rumble).
   Returns the pad id (0..E7PAD_MAX-1) or -1 when all are in use. */
int  e7_pad_attach(const char *name, int type, int rumble);
void e7_pad_detach(int pad);

void e7_pad_button(int pad, int button, int down);
void e7_pad_axis(int pad, int axis, int value);

/* the motor strength the game asks for now, 0..65535 per motor (0 = off) */
void e7_pad_rumble(int pad, uint16_t *low, uint16_t *high);
/* the player number the game shows for this pad (0-based), -1 none */
int  e7_pad_player(int pad);

#ifdef __cplusplus
}
#endif

#endif
