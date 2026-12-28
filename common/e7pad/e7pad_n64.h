#ifndef E7PAD_N64_H
#define E7PAD_N64_H

#include "e7pad_game.h"
#include <libultraship/libultra/controller.h>

extern "C" void __real_osContGetReadData(OSContPad *pads);
static E7TiltSteering e7N64Tilt;

/* Linked once into each port. Preserve the engine's keyboard and other ports,
 * and use the physical stick positions for player one while they are live. */
extern "C" void __wrap_osContGetReadData(OSContPad *pads)
{
    __real_osContGetReadData(pads);

    static e7pad_state pad;
    e7pad_try_snapshot(&pad, 0);
    if (!pad.connected) return;

    static const unsigned buttons[] = {
        0, 0, 0, BTN_START, BTN_CUP, BTN_CRIGHT, BTN_CDOWN, BTN_CLEFT,
        BTN_Z, BTN_Z, BTN_L, BTN_R, BTN_CUP, BTN_B, BTN_A, BTN_B
    };
    for (unsigned i = 0; i < sizeof(buttons) / sizeof(buttons[0]); ++i)
        if (pad.buttons & (1u << i)) pads[0].button |= buttons[i];

    const float steer = e7N64Tilt.axis(pad.axes[E7PAD_LX]);
    if (steer || pad.axes[E7PAD_LY]) {
        pads[0].stick_x = int(steer * 80);
        pads[0].stick_y = int(-pad.axes[E7PAD_LY] * 80);
    }
    pads[0].right_stick_x = int(pad.axes[E7PAD_RX] * 62);
    pads[0].right_stick_y = int(-pad.axes[E7PAD_RY] * 62);
}

#endif
