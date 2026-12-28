/* E7 replacement for src/libultra/audio/cspgetstate.c (swapped in by
 * e7/CMakeLists.txt). Same result; it yields the CPU while the player is not
 * stopped.
 *
 * Why: music.c's musicTrackNPlay() busy-waits with
 * `while (alCSPGetState(seqp)) ;` for the audio thread to stop the old track.
 * On the N64 the audio thread preempts it within a frame. On the phone's one
 * core the spin takes the CPU from the scheduler and audio threads, the
 * retrace messages fill the main thread's queue (32), the scheduler then
 * blocks sending a task-done message into it, the audio thread waits on the
 * scheduler, and the stop never happens: the game hangs with the music
 * stuttering. A short sleep here lets those threads run. */
#include <stdint.h>
#include <libaudio.h>

void sysSleep(uint32_t micros);   /* port/src/system.c */

s32 alCSPGetState(ALCSPlayer *seqp)
{
    s32 state = seqp->state;
    if (state)
        sysSleep(1000);
    return state;
}
