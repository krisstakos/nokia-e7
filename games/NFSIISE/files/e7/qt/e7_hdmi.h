/*
 * HDMI cable detection (Symbian Accessory Monitoring API, accmonitor.dll).
 *
 * Symbian^3 mirrors the phone's screen to the TV by itself; the app can't render a separate
 * picture there (the TV-out config API is not public). What the frontend does with this: a
 * cleaner picture on the TV (faint touch buttons) and the phone as a steering wheel (tilt).
 */
#ifndef E7_HDMI_H
#define E7_HDMI_H

/* GUI thread only. 1: an HDMI (or other video-out) accessory is connected, 0: none,
 * -1: the API is unavailable (it failed once: logged, not asked again). An IPC call: poll
 * about once a second, not per frame. */
int e7hdmi_connected();

/* the last error code from the API (0: none), for the log */
int e7hdmi_error();

#endif
