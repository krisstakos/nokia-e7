#ifndef E7_AUDIO_H
#define E7_AUDIO_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int  e7audio_init(int samplerate);
void e7audio_fini(void);
void e7audio_write_register(uint16_t addr, uint8_t data);
// ends the frame and returns the mono s16 samples it produced
int  e7audio_end_frame(int16_t *out, int max);
#ifdef __cplusplus
}
#endif
#endif
