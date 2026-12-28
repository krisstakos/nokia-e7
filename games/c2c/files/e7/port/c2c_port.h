/* Interface between the c2c game thread (recompiled game + PCSX core +
   gpulib/gpu_unai + dfsound) and a frontend (e7/host test, e7/qt). */
#ifndef C2C_PORT_H
#define C2C_PORT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* PSX pad bits (active high here; the core inverts them) */
enum {
	C2C_PAD_SELECT = 1 << 0, C2C_PAD_L3 = 1 << 1, C2C_PAD_R3 = 1 << 2, C2C_PAD_START = 1 << 3,
	C2C_PAD_UP = 1 << 4, C2C_PAD_RIGHT = 1 << 5, C2C_PAD_DOWN = 1 << 6, C2C_PAD_LEFT = 1 << 7,
	C2C_PAD_L2 = 1 << 8, C2C_PAD_R2 = 1 << 9, C2C_PAD_L1 = 1 << 10, C2C_PAD_R1 = 1 << 11,
	C2C_PAD_TRIANGLE = 1 << 12, C2C_PAD_CIRCLE = 1 << 13, C2C_PAD_CROSS = 1 << 14, C2C_PAD_SQUARE = 1 << 15
};

/* options the frontend may change at any time (read by the game thread) */
typedef struct {
	int frameskip;       /* 0 = off, n = skip up to n frames per drawn one, -1 = auto */
	int widescreen;      /* 0 = off (4:3), 1 = GTE hack for 16:9 */
	int sound;           /* 0 = off */
	int limit_speed;     /* 1 = 50 Hz PAL pacing in the game thread */
	int unai_lighting;
	int unai_blending;
	int dithering;
	int renderer;        /* 0 = gpu_unai (software), 1 = GLES2 (c2c_hwgpu.h) */
} c2c_options_t;

extern c2c_options_t c2c_options;

/* ---- provided by the core (game thread side) */

void c2c_set_paths(const char *disc, const char *memcard);
/* runs the game; never returns (call from the game thread) */
void c2c_run(void);
/* auto frameskip (frameskip == -1): the frontend sets 1 while behind */
extern volatile int c2c_fskip_advice;
/* frames emitted so far */
extern volatile uint32_t c2c_frame_counter;

/* ---- provided by the frontend */

void c2c_port_log(int level, const char *level_name, int category, const char *msg);
/* a finished PSX frame: 1024-pixel stride VRAM rectangle, 15-bit BGR
   (bit 15 = mask) or 24-bit packed when bgr24; vram == NULL means blank */
void c2c_port_frame(const uint16_t *vram, int w, int h, int bgr24);
/* stereo s16 44100 Hz */
void c2c_port_audio(const int16_t *samples, int frames);
/* called once per emulated vblank (50 Hz) after the frame/audio; the
   frontend paces, pauses or exits here. Returns the pad state. */
uint16_t c2c_port_vsync(void);

#ifdef __cplusplus
}
#endif

#endif
