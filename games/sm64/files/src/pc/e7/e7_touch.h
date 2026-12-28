#ifndef E7_TOUCH_H
#define E7_TOUCH_H

#include <stdint.h>
#include "../controller/controller_api.h"

extern struct ControllerAPI controller_e7touch;

void e7_touch_draw_overlay(uint32_t w, uint32_t h);

#endif
