/*
 * Nokia E7 platform glue: init/kill, the pad and the settings the renderer
 * reads. Replaces pc/init.c and pc/pad.c.
 *
 * Input, the on-screen touch controls, key bindings and the options menu
 * live in the Qt frontend (qt/main.cpp, same frontend as c2c): it turns keys
 * and touches into PSX pad bits (e7_pad_set) and draws its overlay and menu
 * on top of each frame in e7host_swap_buffers().
 */
#include <stdarg.h>
#include <math.h>
#include "common.h"
#include "ns.h"
#include "../math.h"
#include "pc/init.h"
#include "pc/pad.h"
#include "pc/card.h"
#include "pc/time.h"
#include "pc/gfx/gl.h"
#include "e7_host.h"
#include "e7_gles.h"
#include "gool.h"

extern ns_struct ns;
extern int done;
extern eid_t insts[8];
extern page_struct texture_pages[16];
extern int c1_main(void);

/* ---- log: <private dir>/c1.log ---------------------------------------- */

void e7_log(const char *fmt, ...) {
  static FILE *fp = 0;
  va_list ap;
  char path[256];

  if (!fp) {
    snprintf(path, sizeof(path), "%s/c1.log", e7host_user_path());
    fp = fopen(path, "w");
    if (!fp) return;
  }
  va_start(ap, fmt);
  vfprintf(fp, fmt, ap);
  va_end(ap);
  fputc('\n', fp);
  fflush(fp);
}

/* ---- settings (set by the frontend from c1.ini before c1_run) ---------- */

int e7_gfx_aa = 0;            /* 4x MSAA (surface: restart) */
int e7_gfx_color32 = 0;       /* 32-bit surface instead of RGB565 (restart) */
int e7_gfx_dither = 1;        /* GL dithering of the 16-bit surface */
int e7_gfx_wide = 1;          /* 0 = 4:3, 1 = wide, 2 = wider (more ragged edges) */
int e7_gfx_fps60 = 0;         /* 60 fps pacing instead of 30 (experimental) */
int e7_gfx_aa_failed = 0;     /* the last MSAA launch never showed a frame */

/* phone vibration (common/e7vibra, configured by the frontend) */
void e7vibra_pulse(int ms, int level);

/* ---- pad ------------------------------------------------------------ */

static uint32_t key_bits;
/* buttons pressed and released between two game frames still count for a few frames */
#ifndef E7_TAP_FRAMES
#define E7_TAP_FRAMES 2
#endif
static uint32_t latch_bits;
static int latch_ttl;

void e7_pad_set(uint32_t bits, int down) {
  if (down) { key_bits |= bits; latch_bits |= bits; latch_ttl = E7_TAP_FRAMES; }
  else key_bits &= ~bits;
}
void e7_pad_clear(void) { key_bits = 0; latch_bits = 0; latch_ttl = 0; }

uint32_t SwPadRead(int idx) {
  uint32_t bits;
  if (idx != 0) return 0; /* pad 1 only */
  bits = key_bits | latch_bits;
  if (latch_ttl > 0 && --latch_ttl == 0) latch_bits = 0;
  return bits << 16;
}

/* called by the title menu when OPTIONS is chosen (its own screen is broken
   upstream): the frontend's options menu instead */
int e7_options_hook(void) {
  e7host_open_menu();
  return 1;
}

/* ---- vibration events (gool.c GoolSendEvent) --------------------------- */

extern gool_object *crash;

void e7_vibra_event(gool_object *sender, gool_object *recipient, uint32_t event) {
  if (!crash) return;
  if (recipient == crash) {
    switch (event) {
    case GOOL_EVENT_HIT: case GOOL_EVENT_PLAYER_DAMAGE:
      e7vibra_pulse(300, 80); break;
    case GOOL_EVENT_SQUASH: case GOOL_EVENT_EXPLODE: case GOOL_EVENT_BURN:
    case GOOL_EVENT_SHOCK: case GOOL_EVENT_BOULDER_SQUASH: case GOOL_EVENT_FLING:
      e7vibra_pulse(500, 100); break;
    case GOOL_EVENT_DROWN: case GOOL_EVENT_FALL_KILL:
      e7vibra_pulse(300, 60); break;
    default: break;
    }
  }
  else if (sender == crash && recipient) {
    if (event == GOOL_EVENT_SPIN_HIT) e7vibra_pulse(60, 40);
    else if (event == GOOL_EVENT_JUMPED_ON) e7vibra_pulse(60, 35);
  }
}

/* ---- init / kill ---------------------------------------------------- */

extern void SwAudioPump(void);

static void PreUpdate(void) {
  e7host_pump_events();
  SwAudioPump();
}

static void PostUpdate(void) {
  e7host_swap_buffers();   /* the frontend draws its overlay first */
}

static void Input(gl_input *input) {
  memset(input, 0, sizeof(*input));
}

int init() {
  gl_callbacks callbacks;
  int i;

  CardPcInit(); /* read the save file so the load/save screens see it */
  PadInit(2); /* initialize 2 joypad structs */
  SetTicksElapsed(0);
  callbacks.pre_update = PreUpdate;
  callbacks.post_update = PostUpdate;
  callbacks.ext_supported = 0;
  callbacks.proc_addr = 0;
  callbacks.input = Input;
  GLInit(&callbacks);
  sranda2();
  for (i=1;i<4;i++)
    insts[i] = EID_NONE;
  for (i=0;i<16;i++)
    texture_pages[i].eid = EID_NONE;
  ns.draw_skip_counter = 0;
  return SUCCESS;
}

int _kill() {
  GLKill();
  GLFreePrims();
  return 0;
}

int c1_run(void) {
  done = 0;
  return c1_main();
}

void c1_request_quit(void) { done = 1; }

/* the frontend pauses the game inside a swap (menu): hold the game clock */
int  c1_ticks(void) { return GetTicksElapsed(); }
void c1_set_ticks(int t) { SetTicksElapsed(t); }
