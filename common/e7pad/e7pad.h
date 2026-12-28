/*
 * Bluetooth gamepads for the Nokia E7 game ports (Symbian^3, Qt 4.7).
 *
 * Symbian only has Bluetooth HID for keyboards and mice, so this module is a
 * small HID host of its own (design A in games/sm64/BLUETOOTH_GAMEPAD_PLAN.md):
 *
 *   transport  (e7pad_bt_symbian.cpp)  device picker, L2CAP PSM 0x11 control +
 *                                      0x13 interrupt, SDP query for the HID
 *                                      report descriptor and vendor/product ID
 *   parser     (e7pad_hid.cpp)         generic HID report descriptor parser,
 *                                      report decoder, normaliser, quirks
 *   core       (e7pad.cpp)             shared state, settings, demo pad, log
 *
 * Threads: e7pad_init() and the connection calls run on the thread that owns
 * the Qt event loop (the active scheduler: the transport owner thread). The read
 * calls (e7pad_poll, e7pad_debug) are safe from any thread, e.g. a game's
 * emulation thread, once per frame.
 *
 * Desktop builds and the emulator: no Bluetooth, only the demo pad.
 */
#ifndef E7PAD_H
#define E7PAD_H

#ifdef __cplusplus
extern "C" {
#endif

/* connection state */
enum {
    E7PAD_UNAVAILABLE = 0,  /* no Bluetooth on this build/device */
    E7PAD_IDLE,             /* not connected */
    E7PAD_PICKING,          /* the system device picker is open */
    E7PAD_CONNECTING,       /* opening L2CAP to the pad */
    E7PAD_LISTENING,        /* waiting for the pad to connect to us */
    E7PAD_CONNECTED,
    E7PAD_DEMO              /* fake animated pad (no hardware) */
};

/* axes[] */
enum { E7PAD_LX = 0, E7PAD_LY, E7PAD_RX, E7PAD_RY, E7PAD_AXES };
enum { E7PAD_LEFT_STICK = 0, E7PAD_RIGHT_STICK, E7PAD_STICKS };
/* triggers[] */
enum { E7PAD_LT = 0, E7PAD_RT, E7PAD_TRIGGERS };
/* dpad bits (from a hat switch or D-pad usages) */
enum { E7PAD_UP = 1, E7PAD_DOWN = 2, E7PAD_LEFT = 4, E7PAD_RIGHT = 8 };

typedef struct e7pad_state {
    int connected;              /* 1: input below is live (also in demo mode) */
    int status;                 /* E7PAD_* connection state */
    unsigned int buttons;       /* bit n = HID button n+1 (Button page usage) */
    unsigned int dpad;          /* E7PAD_UP | ... */
    int hat;                    /* -1 centred, 0..7 = N, NE, E, ... NW */
    float axes[E7PAD_AXES];     /* sticks, -1..1 (down/right positive), dead zone applied */
    float triggers[E7PAD_TRIGGERS]; /* 0..1 */
    unsigned int reports;       /* input reports received so far (changes on every report) */
    char name[64];              /* device name (UTF-8), "" if none */
    char addr[18];              /* "001122aabbcc" style Bluetooth address, "" if none */
    int motion_valid;           /* 1 when the Sixaxis sensor readings below are live */
    unsigned short accel[3];    /* raw Sixaxis accelerometer X, Y, Z counts */
    unsigned short gyro;        /* raw Sixaxis single-axis gyroscope count */
} e7pad_state;

typedef struct e7pad_stick_settings {
    int auto_deadzone;                 /* learn from steady sticks near center */
    float deadzone[E7PAD_STICKS];       /* manual radial dead zone, 0..0.5 */
    float sensitivity[E7PAD_STICKS];    /* response gain near center, 0.25..3 */
} e7pad_stick_settings;

/* transport owner thread */
void e7pad_init(void);              /* loads the remembered device; safe to call twice */
void e7pad_shutdown(void);          /* drops the connection (app exit) */
void e7pad_pick(void);              /* system device picker, then connect */
int  e7pad_reconnect(void);         /* connect to the remembered device; 0 if there is none */
void e7pad_listen(void);            /* wait for the pad to connect in (PSMs 0x11/0x13) */
void e7pad_stop_hid(void);          /* debug: stop the system HID service and remain disconnected (needs PowerMgmt) */
void e7pad_diagnose(void);          /* debug: log processes, PSM probes, 90 s link watch */
void e7pad_disconnect(void);        /* also stops auto-reconnect */
void e7pad_forget(void);            /* forget the remembered device */
void e7pad_set_autoreconnect(int on); /* retry the remembered device while disconnected */
void e7pad_set_demo(int on);        /* fake pad through the real parser */
int  e7pad_demo(void);
void e7pad_set_deadzone(float dz);  /* switch both sticks to the same manual dead zone */
void e7pad_set_log_file(const char *path); /* append the debug log there ("" = off) */

/* any thread */
int  e7pad_poll(e7pad_state *out); /* returns out->connected */
int  e7pad_has_remembered(void);
void e7pad_get_stick_settings(e7pad_stick_settings *out);
void e7pad_set_stick_settings(const e7pad_stick_settings *settings); /* restarts auto calibration */

/* Rumble and the player light: DualShock 3 and 4 only, other pads ignore it
 * (fall back to e7vibra for those). Values are 0..1; strong = big/left motor,
 * weak = small/right motor (on/off only on a DS3). ms > 0 stops it after that
 * long, 0 keeps it until the next call. Cheap to call every frame: updates
 * are coalesced and only changes go over the air. */
int  e7pad_can_rumble(void);        /* 1: the connected pad takes rumble/lights */
void e7pad_rumble(float strong, float weak, int ms);
void e7pad_set_player(int n);       /* 1..4: DS3 LED n, DS4 light bar colour (default 1) */

/* ---- debug view (padtest): raw report and every parsed field ----------- */
#define E7PAD_DEBUG_FIELDS 24
#define E7PAD_DEBUG_LOG    6

typedef struct e7pad_field {
    char name[12];              /* "X", "Rz", "Hat", "Brake", "Btn 1-12", "U2:00C5" ... */
    int  raw;                   /* last raw value */
    int  min, max;              /* logical range */
    int  kind;                  /* 0 axis, 1 hat, 2 button bits, 3 other */
} e7pad_field;

typedef struct e7pad_debug {
    unsigned char report[64];   /* last input report, without the 0xA1 header */
    int  report_len;            /* full length (may exceed 64) */
    int  descriptor_len;        /* 0: no report descriptor yet, raw dump only */
    int  vid, pid;              /* -1 if unknown */
    int  nfields;
    e7pad_field fields[E7PAD_DEBUG_FIELDS];
    float rate;                 /* input reports per second */
    char status[64];            /* human readable status line */
    char log[E7PAD_DEBUG_LOG][80]; /* newest last */
} e7pad_debug;

/* Nonblocking UI read. Pass NULL to omit debug data. Destinations stay unchanged on contention. */
int e7pad_try_snapshot(e7pad_state *state, e7pad_debug *debug);
void e7pad_get_debug(e7pad_debug *out);

#ifdef __cplusplus
}
#endif

#endif
