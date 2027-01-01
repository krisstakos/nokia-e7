/* Interface between the game (recompiled code + runtime) and a frontend (host/, qt/). */
#ifndef TARZAN_H
#define TARZAN_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* N64 pad bits */
enum {
	TZ_A = 0x8000, TZ_B = 0x4000, TZ_Z = 0x2000, TZ_START = 0x1000, TZ_DUP = 0x800, TZ_DDOWN = 0x400, TZ_DLEFT = 0x200,
	TZ_DRIGHT = 0x100, TZ_L = 0x20, TZ_R = 0x10, TZ_CUP = 8, TZ_CDOWN = 4, TZ_CLEFT = 2, TZ_CRIGHT = 1
};

#define TZ_HZ 46875000u          /* the N64's clock counts this often a second */
#define TZ_VI (TZ_HZ / 60)

/* ---- the game side ---- */
/* loads the ROM (your own .z64, 16 MB) and the save file; 0 = fine, otherwise a message */
const char *tz_init(const char *rom_path, const char *save_path);
/* Runs the game up to time `now` (TZ_HZ units). Returns 1 as soon as a picture is ready (call again for
   the rest of the time), 0 when the game waits for a later time: see tz_next_event(). */
int tz_run(uint64_t now);
uint64_t tz_next_event(void);
int tz_redraw(void);              /* draws the last picture again (menu over a paused game); 0: there is none */
void tz_set_pad(int port, uint16_t buttons, int x, int y);      /* stick -80..80 */
void tz_save_flush(void);
int tz_autosave(void);            /* after tz_run(): 1 when a level was just finished and its progress is in the save file */
/* mono/stereo s16 at tz_audio_rate() Hz, interleaved stereo; returns frames copied */
int tz_audio_rate(void);

typedef struct tz_stats_s {
	uint32_t frames, vis, tris, verts, draws, texloads, texbytes, dlcmds;
	uint32_t gfx_us, gl_us, audio_us, audio_tasks, audio_frames;
} tz_stats_t;
extern tz_stats_t tz_stats;

/* ---- the frontend side ---- */
void tzp_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
uint64_t tzp_time(void);                                       /* TZ_HZ units, same clock as tz_run's `now` */
void tzp_audio(const int16_t *stereo, int frames, int rate);
void tzp_rumble(int on);
const char *tzp_button_name(int bit);            /* what the player presses for TZ_A, TZ_B, TZ_START, in capitals; 0: the N64's letter */
void tzp_fatal(const char *msg) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif
#endif
