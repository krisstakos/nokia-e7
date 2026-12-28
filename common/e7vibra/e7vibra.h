/*
 * Phone vibration for the game ports (Nokia E7, Symbian^3: CHWRMVibra).
 *
 * The games feed it two kinds of input from any thread:
 *   - e7vibra_motor(on): an N64 Rumble Pak style motor. Games set the
 *     strength by switching it on and off in a pattern (OoT, Paper Mario,
 *     sm64 Shindou), so the module measures the share of time the motor was
 *     on and uses that as the level.
 *   - e7vibra_pulse(ms, level): a one-shot buzz (hits, shots, crashes) for
 *     games that had no rumble.
 * The frontend calls e7vibra_tick() once per presented frame on its main
 * thread; only that thread talks to the vibra hardware.
 * The user's settings: e7vibra_config(enabled, strength 10..100 %).
 * Elsewhere (desktop builds, the profiler) it does nothing.
 */
#ifndef E7VIBRA_H
#define E7VIBRA_H

#ifdef __cplusplus
extern "C" {
#endif

#define E7VIBRA_DEFAULT_STRENGTH 70

void e7vibra_config(int enabled, int strength);
int  e7vibra_enabled(void);
int  e7vibra_strength(void);

/* any thread */
void e7vibra_motor(int on);
void e7vibra_pulse(int ms, int level);      /* level 1..100, before the strength setting */

/* main thread */
void e7vibra_tick(void);                    /* once per presented frame */
void e7vibra_stop(void);                    /* menu opened, app in background: stop now and forget queued pulses */
void e7vibra_preview(void);                 /* a short buzz at the current strength (when the setting changes) */

/* the level last sent to the hardware (0 = off), for perf/debug overlays */
int  e7vibra_debug_level(void);

#ifdef __cplusplus
}
#endif

#endif
