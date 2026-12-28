/*
 * E7 audio: port/src/audio.c drives SDL's queued-audio API, and the phone's
 * SDL has no output driver ("No available audio device"). The link wraps
 * those SDL calls (GoldenEye.pro, --wrap=SDL_*) onto the Qt frontend's
 * QAudioOutput sink (e7fe_audio_*), so audio.c runs unchanged: same queue
 * limit, same AI-length regulator, same master volume. One device, s16
 * stereo; the frontend resamples if DevSound refuses GE's 22050 Hz.
 * Runs on the game's audio thread; the frontend locks.
 */
#include <SDL.h>
#include "e7_frontend.h"

int __real_SDL_InitSubSystem(Uint32 flags);
Uint32 __real_SDL_WasInit(Uint32 flags);

static int s_init, s_open, s_rate;

int __wrap_SDL_InitSubSystem(Uint32 flags)
{
    if (flags & SDL_INIT_AUDIO) {
        s_init = 1;
        flags &= ~SDL_INIT_AUDIO;
        if (!flags) return 0;
    }
    return __real_SDL_InitSubSystem(flags);
}

Uint32 __wrap_SDL_WasInit(Uint32 flags)
{
    Uint32 r = __real_SDL_WasInit(flags & ~SDL_INIT_AUDIO);
    if ((flags & SDL_INIT_AUDIO) && s_init) r |= SDL_INIT_AUDIO;
    return r;
}

const char *__wrap_SDL_GetCurrentAudioDriver(void) { return s_init ? "qt" : NULL; }
int __wrap_SDL_GetNumAudioDevices(int iscapture) { return (!iscapture && s_init) ? 1 : 0; }
const char *__wrap_SDL_GetAudioDeviceName(int i, int iscapture)
{
    return (!iscapture && i == 0) ? "Phone" : NULL;
}

SDL_AudioDeviceID __wrap_SDL_OpenAudioDevice(const char *name, int iscapture,
                                             const SDL_AudioSpec *want, SDL_AudioSpec *have,
                                             int allowed)
{
    (void)name; (void)allowed;
    if (iscapture || !want || want->channels != 2 || want->format != AUDIO_S16SYS) {
        SDL_SetError("E7: s16 stereo output only");
        return 0;
    }
    if (s_open) e7fe_audio_close();
    if (!e7fe_audio_open(want->freq, 2)) {
        SDL_SetError("E7: QAudioOutput refused the format");
        s_open = 0;
        return 0;
    }
    s_open = 1;
    s_rate = want->freq;
    if (have) *have = *want;   /* the frontend resamples, so the game gets its rate */
    return 1;
}

void __wrap_SDL_PauseAudioDevice(SDL_AudioDeviceID dev, int pause_on) { (void)dev; (void)pause_on; }

void __wrap_SDL_CloseAudioDevice(SDL_AudioDeviceID dev)
{
    if (dev == 1 && s_open) { e7fe_audio_close(); s_open = 0; }
}

int __wrap_SDL_QueueAudio(SDL_AudioDeviceID dev, const void *data, Uint32 len)
{
    if (dev != 1 || !s_open) return SDL_SetError("E7: audio device not open");
    e7fe_audio_write(data, (int)len);
    return 0;
}

Uint32 __wrap_SDL_GetQueuedAudioSize(SDL_AudioDeviceID dev)
{
    return (dev == 1 && s_open) ? (Uint32)e7fe_audio_queued_bytes() : 0;
}
