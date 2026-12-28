/*
 * Fixed screen brightness while the app is in front, so the phone's light
 * sensor doesn't dim the screen (a hand over the sensor in landscape does).
 *
 * Phone (Nokia E7, Symbian^3): the display light is reserved through the HW
 * Resource Manager (CHWRMLight). The phone releases it whenever another app
 * comes to the front and gives it back when this one returns. The light is
 * set for a few seconds at a time and renewed only while the phone saw user
 * activity in the last minute (keys, touches, or the game's own
 * User::ResetInactivityTime), so the screen still times out when idle.
 * Elsewhere (desktop, Simulator) it only remembers the setting.
 *
 * Levels: 0 = Auto (the phone decides), else 1..100 %. The presets are
 * Auto, Low 30, Mid 60 (default), High 100. Main (GUI) thread only; needs
 * a running Qt event loop (exec or processEvents).
 */
#ifndef E7BRIGHTNESS_H
#define E7BRIGHTNESS_H

#ifdef __cplusplus
extern "C" {
#endif

#define E7BRIGHTNESS_DEFAULT 60

/* Start with the level saved by e7brightness_set (default Mid). */
void e7brightness_init(void);
/* Set, apply and save the level (the app's own brightness.ini). */
void e7brightness_set(int percent);
/* Apply without saving (the app stores the level itself). */
void e7brightness_apply(int percent);
int  e7brightness_level(void);
/* Next preset: Auto -> Low -> Mid -> High -> Auto; applies and saves. */
int  e7brightness_cycle(void);
/* "Auto", "Low", "Mid", "High" (or "NN%") for a level. */
const char *e7brightness_name(int percent);
/* Optional: where to write diagnostics (one line, no newline). */
void e7brightness_set_logger(void (*log)(const char *line));

#ifdef __cplusplus
}
#endif

#endif
