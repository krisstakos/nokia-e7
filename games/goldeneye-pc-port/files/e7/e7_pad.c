/*
 * E7 gamepads (e7_pad.h): pads attached by an external driver, presented to
 * port/src/input.c through SDL's game controller API. The link wraps the
 * calls input.c makes (GoldenEye.pro / e7/prof/run.sh: --wrap=SDL_...); a
 * handle that is not one of ours goes to the real SDL function, so nothing
 * changes where SDL has pads of its own.
 *
 * A device index is the n-th attached pad; each attach gets a new instance
 * id, so input.c's seat table (keyed by instance id) sees a detach + attach
 * as a different pad, exactly as with a replugged USB pad. Handles come from
 * a static pool and are never freed while open, so a reader on the scheduler
 * thread can't touch freed memory.
 */
#include <SDL.h>
#include <string.h>
#include "e7_pad.h"

void inputRequestRescan(void);   /* port/src/input.c: rescan on the next poll */

typedef struct {
    volatile int attached;
    volatile int inst;           /* SDL_JoystickID of this attach */
    volatile int buttons[SDL_CONTROLLER_BUTTON_MAX];
    volatile int axes[SDL_CONTROLLER_AXIS_MAX];
    int type, hasRumble;
    volatile int player;
    volatile unsigned rumbleLo, rumbleHi, rumbleUntil;   /* SDL_GetTicks ms */
    char name[48];
} Pad;

typedef struct {
    int used;
    int pad;                     /* index into s_pad */
    int inst;                    /* the attach it was opened on */
} Handle;

static Pad s_pad[E7PAD_MAX];
static Handle s_h[E7PAD_MAX * 4];
static SDL_SpinLock s_lock;
static int s_nextInst = 1000;

static Handle *ours(const void *p)
{
    const uintptr_t a = (uintptr_t)p, b = (uintptr_t)s_h;
    if (a < b || a >= b + sizeof(s_h) || (a - b) % sizeof(Handle)) return NULL;
    return (Handle *)p;
}
/* the pad behind a handle, while that attach lasts */
static Pad *live(const Handle *h)
{
    Pad *p = &s_pad[h->pad];
    return (p->attached && p->inst == h->inst) ? p : NULL;
}
static int padAtIndex(int index)
{
    for (int i = 0; i < E7PAD_MAX; i++)
        if (s_pad[i].attached && index-- == 0) return i;
    return -1;
}

/* ---- driver side (e7_pad.h) ---- */

int e7_pad_attach(const char *name, int type, int rumble)
{
    int id = -1;
    SDL_AtomicLock(&s_lock);
    for (int i = 0; i < E7PAD_MAX && id < 0; i++) {
        if (s_pad[i].attached) continue;
        Pad *p = &s_pad[i];
        memset((void *)p->buttons, 0, sizeof(p->buttons));
        memset((void *)p->axes, 0, sizeof(p->axes));
        SDL_strlcpy(p->name, name && *name ? name : "Gamepad", sizeof(p->name));
        p->type = type;
        p->hasRumble = rumble ? 1 : 0;
        p->player = -1;
        p->rumbleLo = p->rumbleHi = p->rumbleUntil = 0;
        p->inst = s_nextInst++;
        SDL_MemoryBarrierRelease();
        p->attached = 1;
        id = i;
    }
    SDL_AtomicUnlock(&s_lock);
    if (id >= 0) inputRequestRescan();
    return id;
}

void e7_pad_detach(int pad)
{
    if (pad < 0 || pad >= E7PAD_MAX) return;
    SDL_AtomicLock(&s_lock);
    s_pad[pad].attached = 0;
    SDL_AtomicUnlock(&s_lock);
    inputRequestRescan();
}

void e7_pad_button(int pad, int button, int down)
{
    if (pad >= 0 && pad < E7PAD_MAX && button >= 0 && button < SDL_CONTROLLER_BUTTON_MAX)
        s_pad[pad].buttons[button] = down ? 1 : 0;
}

void e7_pad_axis(int pad, int axis, int value)
{
    if (pad < 0 || pad >= E7PAD_MAX || axis < 0 || axis >= SDL_CONTROLLER_AXIS_MAX) return;
    if (value < -32768) value = -32768;
    if (value > 32767) value = 32767;
    s_pad[pad].axes[axis] = value;
}

void e7_pad_rumble(int pad, uint16_t *low, uint16_t *high)
{
    *low = *high = 0;
    if (pad < 0 || pad >= E7PAD_MAX || !s_pad[pad].attached) return;
    const Pad *p = &s_pad[pad];
    if ((int)(p->rumbleUntil - SDL_GetTicks()) <= 0) return;
    *low = (uint16_t)p->rumbleLo;
    *high = (uint16_t)p->rumbleHi;
}

int e7_pad_player(int pad)
{
    return (pad >= 0 && pad < E7PAD_MAX && s_pad[pad].attached) ? s_pad[pad].player : -1;
}

/* ---- SDL side (what input.c calls) ---- */

int __real_SDL_NumJoysticks(void);
SDL_bool __real_SDL_IsGameController(int);
SDL_JoystickID __real_SDL_JoystickGetDeviceInstanceID(int);
SDL_GameController *__real_SDL_GameControllerOpen(int);
void __real_SDL_GameControllerClose(SDL_GameController *);
SDL_bool __real_SDL_GameControllerGetAttached(SDL_GameController *);
SDL_Joystick *__real_SDL_GameControllerGetJoystick(SDL_GameController *);
SDL_JoystickID __real_SDL_JoystickInstanceID(SDL_Joystick *);
Sint16 __real_SDL_GameControllerGetAxis(SDL_GameController *, SDL_GameControllerAxis);
Uint8 __real_SDL_GameControllerGetButton(SDL_GameController *, SDL_GameControllerButton);
SDL_GameControllerType __real_SDL_GameControllerGetType(SDL_GameController *);
const char *__real_SDL_GameControllerName(SDL_GameController *);
int __real_SDL_GameControllerRumble(SDL_GameController *, Uint16, Uint16, Uint32);
SDL_bool __real_SDL_GameControllerHasRumble(SDL_GameController *);
void __real_SDL_GameControllerSetPlayerIndex(SDL_GameController *, int);

static int numOurs(void)
{
    int n = 0;
    for (int i = 0; i < E7PAD_MAX; i++) n += s_pad[i].attached ? 1 : 0;
    return n;
}

/* our pads first (device indices 0..n-1), then SDL's own */
int __wrap_SDL_NumJoysticks(void)
{
    const int r = __real_SDL_NumJoysticks();
    return numOurs() + (r > 0 ? r : 0);
}

SDL_bool __wrap_SDL_IsGameController(int index)
{
    const int n = numOurs();
    if (index < n) return padAtIndex(index) >= 0 ? SDL_TRUE : SDL_FALSE;
    return __real_SDL_IsGameController(index - n);
}

SDL_JoystickID __wrap_SDL_JoystickGetDeviceInstanceID(int index)
{
    const int n = numOurs();
    if (index < n) {
        const int i = padAtIndex(index);
        return i >= 0 ? s_pad[i].inst : -1;
    }
    return __real_SDL_JoystickGetDeviceInstanceID(index - n);
}

SDL_GameController *__wrap_SDL_GameControllerOpen(int index)
{
    const int n = numOurs();
    if (index >= n) return __real_SDL_GameControllerOpen(index - n);
    SDL_GameController *r = NULL;
    SDL_AtomicLock(&s_lock);
    const int i = padAtIndex(index);
    for (unsigned k = 0; i >= 0 && k < sizeof(s_h) / sizeof(s_h[0]); k++) {
        if (s_h[k].used) continue;
        s_h[k].used = 1;
        s_h[k].pad = i;
        s_h[k].inst = s_pad[i].inst;
        r = (SDL_GameController *)&s_h[k];
        break;
    }
    SDL_AtomicUnlock(&s_lock);
    if (!r) SDL_SetError("e7_pad: no free handle");
    return r;
}

void __wrap_SDL_GameControllerClose(SDL_GameController *gc)
{
    Handle *h = ours(gc);
    if (!h) { __real_SDL_GameControllerClose(gc); return; }
    SDL_AtomicLock(&s_lock);
    h->used = 0;
    SDL_AtomicUnlock(&s_lock);
}

SDL_bool __wrap_SDL_GameControllerGetAttached(SDL_GameController *gc)
{
    Handle *h = ours(gc);
    if (!h) return __real_SDL_GameControllerGetAttached(gc);
    return live(h) ? SDL_TRUE : SDL_FALSE;
}

/* the joystick of one of our pads is the handle itself */
SDL_Joystick *__wrap_SDL_GameControllerGetJoystick(SDL_GameController *gc)
{
    Handle *h = ours(gc);
    return h ? (SDL_Joystick *)h : __real_SDL_GameControllerGetJoystick(gc);
}

SDL_JoystickID __wrap_SDL_JoystickInstanceID(SDL_Joystick *js)
{
    Handle *h = ours(js);
    return h ? h->inst : __real_SDL_JoystickInstanceID(js);
}

Sint16 __wrap_SDL_GameControllerGetAxis(SDL_GameController *gc, SDL_GameControllerAxis a)
{
    Handle *h = ours(gc);
    if (!h) return __real_SDL_GameControllerGetAxis(gc, a);
    const Pad *p = live(h);
    return (p && a >= 0 && a < SDL_CONTROLLER_AXIS_MAX) ? (Sint16)p->axes[a] : 0;
}

Uint8 __wrap_SDL_GameControllerGetButton(SDL_GameController *gc, SDL_GameControllerButton b)
{
    Handle *h = ours(gc);
    if (!h) return __real_SDL_GameControllerGetButton(gc, b);
    const Pad *p = live(h);
    return (p && b >= 0 && b < SDL_CONTROLLER_BUTTON_MAX) ? (Uint8)p->buttons[b] : 0;
}

SDL_GameControllerType __wrap_SDL_GameControllerGetType(SDL_GameController *gc)
{
    Handle *h = ours(gc);
    return h ? (SDL_GameControllerType)s_pad[h->pad].type : __real_SDL_GameControllerGetType(gc);
}

const char *__wrap_SDL_GameControllerName(SDL_GameController *gc)
{
    Handle *h = ours(gc);
    return h ? s_pad[h->pad].name : __real_SDL_GameControllerName(gc);
}

int __wrap_SDL_GameControllerRumble(SDL_GameController *gc, Uint16 lo, Uint16 hi, Uint32 ms)
{
    Handle *h = ours(gc);
    if (!h) return __real_SDL_GameControllerRumble(gc, lo, hi, ms);
    Pad *p = live(h);
    if (!p || !p->hasRumble) return SDL_Unsupported();
    p->rumbleLo = lo;
    p->rumbleHi = hi;
    p->rumbleUntil = SDL_GetTicks() + ((lo || hi) ? ms : 0);
    return 0;
}

SDL_bool __wrap_SDL_GameControllerHasRumble(SDL_GameController *gc)
{
    Handle *h = ours(gc);
    if (!h) return __real_SDL_GameControllerHasRumble(gc);
    return s_pad[h->pad].hasRumble ? SDL_TRUE : SDL_FALSE;
}

void __wrap_SDL_GameControllerSetPlayerIndex(SDL_GameController *gc, int player)
{
    Handle *h = ours(gc);
    if (!h) { __real_SDL_GameControllerSetPlayerIndex(gc, player); return; }
    Pad *p = live(h);
    if (p) p->player = player;
}
