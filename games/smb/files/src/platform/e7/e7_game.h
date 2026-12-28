// C ABI between the Qt frontend (qt/main.cpp) and the game (libsmb.a).
#ifndef E7_GAME_H
#define E7_GAME_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define E7_W 256
#define E7_H 240

// Button bits for e7game_set_buttons()
#define E7_BTN_A      0x01
#define E7_BTN_B      0x02
#define E7_BTN_SELECT 0x04
#define E7_BTN_START  0x08
#define E7_BTN_UP     0x10
#define E7_BTN_DOWN   0x20
#define E7_BTN_LEFT   0x40
#define E7_BTN_RIGHT  0x80

// Lost Levels remembers how many times the game was beaten. The frontend gives
// the stored value and a callback that stores a new one (call before e7game_init).
void e7game_set_progress(int games_beaten, void (*save)(int games_beaten));

// Load the ROM (smb.nes or smb2j.fds image; the buffer is copied). 0 on success.
int  e7game_init(const unsigned char *rom, size_t len, int audio_rate);
void e7game_fini(void);

void e7game_set_buttons(unsigned buttons);

// Run one 60 Hz frame. Rendering is skipped when `render` is 0 (frame skipping),
// but game logic and audio always advance.
void e7game_frame(int render);

// 256x240 RGB24 picture of the last rendered frame
const uint8_t *e7game_pixels(void);

// Mono s16 samples made by the last e7game_frame(); returns the count (<= max).
int  e7game_audio(int16_t *out, int max);

#ifdef __cplusplus
}
#endif

#endif
