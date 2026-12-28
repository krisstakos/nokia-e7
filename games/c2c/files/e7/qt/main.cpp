/*
 * Crash Bandicoot 2 (c2c static recompilation) on the Nokia E7: Qt 4.7 frontend.
 *
 * The game (recompiled code + PCSX core + gpulib/gpu_unai + dfsound, libc2c.a)
 * runs in its own thread inside c2c_run() and talks to us through c2c_port.h:
 *   c2c_port_frame  - the finished PSX frame: converted to RGBA5551 here (game thread)
 *   c2c_port_audio  - 44.1 kHz stereo into a ring buffer, QAudioOutput pulls it
 *   c2c_port_vsync  - once per PAL vblank: 50 Hz pacing, pause, returns the pad
 * The GUI thread uploads the frame into a GLES2 texture and draws it (4:3,
 * widescreen GTE hack or stretched; optional FXAA) with the touch overlay
 * (floating D-pad stick + PSX buttons, layout editor) and the in-GL menu.
 */
#include <QApplication>
#include <QGLWidget>
#include <QTimer>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QTouchEvent>
#include "e7pad_game.h"
#include <QMouseEvent>
#include <QMessageBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include "../../../../common/gamevolume/gamevolume.h"
#include "../../../../common/e7input/e7input.h"
#include "e7brightness.h"
#include <QAudioOutput>
#include <QAudioDeviceInfo>
#include <QIODevice>
#include <QByteArray>
#include <QHash>
#include <QSet>
#include <QMutex>
#include <QThread>
#include <QAtomicInt>
#include <qmath.h>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <GLES2/gl2.h>

static GameVolume *gameVolume;
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#include <e32property.h>
#include <hal.h>
#include <accmonitor.h>
#else
#include <unistd.h>
#endif

#include "c2c_port.h"
#include "c2c_hwgpu.h"
#include "c2c_hwgl.h"

// state of the slide-out QWERTY: 1 open, 0 closed, -1 unknown (HWRM grip / flip status)
static int keyboardSlide() {
#ifdef Q_OS_SYMBIAN
    const TUid KPSUidHWRM = TUid::Uid(0x10205047);
    const TUint keys[2] = { 0x101 /* KHWRMGripStatus */, 0x102 /* KHWRMFlipStatus */ };
    for (int i = 0; i < 2; i++) {
        TInt v = 0;
        if (RProperty::Get(KPSUidHWRM, keys[i], v) == KErrNone && (v == 1 || v == 2)) return v == 1;
    }
#endif
    return -1;
}

// HDMI cable (TV out): 1 connected, 0 not, -1 unknown. Symbian^3 mirrors the
// screen to the TV by itself (640x360 -> 720p, an exact 2x); the game only
// adapts to it (touch buttons, screen timeout). The accessory monitor needs
// no capabilities; if it isn't there (emulator) this stays -1.
static int hdmiConnected() {
#ifdef Q_OS_SYMBIAN
    if (QFile::exists("nohdmi")) return -1;      // debugging switch (emulator)
    static CAccMonitor *mon = 0;
    static bool failed = false;
    if (failed) return -1;
    if (!mon) {
        TRAPD(err, mon = CAccMonitor::NewL());
        if (err != KErrNone || !mon) { failed = true; mon = 0; return -1; }
    }
    RConnectedAccessories acc;
    TRAPD(err, mon->GetConnectedAccessoriesL(acc));
    int r = err == KErrNone ? 0 : -1;
    for (TInt i = 0; r == 0 && i < acc.Count(); i++)
        if (acc[i]->Exists(KAccMonHDMI)) r = 1;
    acc.ResetAndDestroy();
    acc.Close();
    return r;
#else
    return -1;
#endif
}

// keep the phone screen (and so the TV picture) from timing out
static void keepScreenOn() {
#ifdef Q_OS_SYMBIAN
    User::ResetInactivityTime();
#endif
}

/* ---------------------------------------------------------------------- */
/* actions and settings                                                    */

struct ActionDef { const char *id; const char *title; unsigned flag; int key1; int key2; };

static const ActionDef ACTIONS[] = {
    { "up",     "Up",                C2C_PAD_UP,       Qt::Key_Up,        Qt::Key_W },
    { "down",   "Down",              C2C_PAD_DOWN,     Qt::Key_Down,      Qt::Key_S },
    { "left",   "Left",              C2C_PAD_LEFT,     Qt::Key_Left,      Qt::Key_A },
    { "right",  "Right",             C2C_PAD_RIGHT,    Qt::Key_Right,     Qt::Key_D },
    { "cross",  "Cross (jump)",      C2C_PAD_CROSS,    Qt::Key_Space,     Qt::Key_K },
    { "square", "Square (spin)",     C2C_PAD_SQUARE,   Qt::Key_Control,   Qt::Key_J },
    { "circle", "Circle (crouch)",   C2C_PAD_CIRCLE,   Qt::Key_Shift,     Qt::Key_L },
    { "tri",    "Triangle (status)", C2C_PAD_TRIANGLE, Qt::Key_I,         Qt::Key_Tab },
    { "l1",     "L1",                C2C_PAD_L1,       Qt::Key_Q,         0 },
    { "r1",     "R1 (crouch)",       C2C_PAD_R1,       Qt::Key_E,         0 },
    { "l2",     "L2",                C2C_PAD_L2,       Qt::Key_Z,         0 },
    { "r2",     "R2",                C2C_PAD_R2,       Qt::Key_C,         0 },
    { "start",  "Start (pause)",     C2C_PAD_START,    Qt::Key_Return,    Qt::Key_P },
    { "select", "Select",            C2C_PAD_SELECT,   Qt::Key_Backspace, Qt::Key_O }
};
static const int NACT = int(sizeof(ACTIONS) / sizeof(ACTIONS[0]));

struct TouchBtn {
    const char *id;       // also the icon id
    unsigned flag;
    float defX, defY;     // centre in the virtual 640x360 space
    float size;           // diameter, virtual pixels
    bool  round;
    bool  fixed;
};

static const TouchBtn TBTN[] = {
    { "CROSS",    C2C_PAD_CROSS,    544, 306, 78, true,  false },
    { "SQUARE",   C2C_PAD_SQUARE,   476, 244, 72, true,  false },
    { "CIRCLE",   C2C_PAD_CIRCLE,   598, 236, 66, true,  false },
    { "TRIANGLE", C2C_PAD_TRIANGLE, 546, 172, 60, true,  false },
    { "L1",       C2C_PAD_L1,       470, 124, 52, true,  false },
    { "R1",       C2C_PAD_R1,       600, 124, 52, true,  false },
    { "START",    C2C_PAD_START,    596,  40, 52, false, false },
    { "SELECT",   C2C_PAD_SELECT,   530,  40, 52, false, false },
    { "GEAR",     0,                 40,  40, 48, true,  true  }
};
static const int NTB = int(sizeof(TBTN) / sizeof(TBTN[0]));

enum { ASPECT_43 = 0, ASPECT_WIDE, ASPECT_STRETCH, ASPECT_COUNT };
static const int FSKIP_VALUES[] = { 0, -1, 1, 2, 3 };
static const int NFSKIP = 5;

struct Config {
    int key[NACT][2];
    int touchMode;          // 0 off, 1 auto (hidden while the keyboard is used), 2 always
    int tvHide;             // 1: while an HDMI cable is in, hide the touch buttons
    int opacity;            // 20..100
    int size;               // 60..140 %
    int aspect;             // ASPECT_*
    int smooth;             // bilinear upscaling
    int fxaa;
    int renderer;           // 0 software (gpu_unai), 1 GPU, 2 GPU at 2x resolution
    int fskip;              // index into FSKIP_VALUES
    int lighting, blending; // gpu_unai
    int sound;
    int limit;              // 50 Hz speed limit
    int fps;                // show the frame rate
    float bx[NTB], by[NTB]; // button centres

    Config() { reset(); }

    void resetKeys() {
        for (int i = 0; i < NACT; i++) { key[i][0] = ACTIONS[i].key1; key[i][1] = ACTIONS[i].key2; }
    }
    void resetLayout() {
        for (int i = 0; i < NTB; i++) { bx[i] = TBTN[i].defX; by[i] = TBTN[i].defY; }
        size = 100; opacity = 60;
    }
    void reset() {
        resetKeys(); resetLayout();
        touchMode = 1; tvHide = 1; aspect = ASPECT_WIDE; smooth = 1; fxaa = 0; renderer = 1; fskip = 1;
        lighting = 1; blending = 1; sound = 1; limit = 1; fps = 0;
    }

    void load(const QString &file) {
        QSettings s(file, QSettings::IniFormat);
        for (int i = 0; i < NACT; i++)
            for (int j = 0; j < 2; j++)
                key[i][j] = s.value(QString("keys/%1_%2").arg(ACTIONS[i].id).arg(j), key[i][j]).toInt();
        touchMode = qBound(0, s.value("touch/mode", touchMode).toInt(), 2);
        tvHide    = s.value("touch/tv_hide", tvHide).toInt() ? 1 : 0;
        opacity   = qBound(20, s.value("touch/opacity", opacity).toInt(), 100);
        size      = qBound(60, s.value("touch/size", size).toInt(), 140);
        for (int i = 0; i < NTB; i++) {
            bx[i] = s.value(QString("layout/%1_x").arg(TBTN[i].id), bx[i]).toDouble();
            by[i] = s.value(QString("layout/%1_y").arg(TBTN[i].id), by[i]).toDouble();
        }
        aspect   = qBound(0, s.value("video/aspect", aspect).toInt(), ASPECT_COUNT - 1);
        smooth   = s.value("video/smooth", smooth).toInt() ? 1 : 0;
        fxaa     = s.value("video/fxaa", fxaa).toInt() ? 1 : 0;
        renderer = qBound(0, s.value("video/renderer", renderer).toInt(), 2);
        fskip    = qBound(0, s.value("video/frameskip", fskip).toInt(), NFSKIP - 1);
        lighting = s.value("video/lighting", lighting).toInt() ? 1 : 0;
        blending = s.value("video/blending", blending).toInt() ? 1 : 0;
        fps      = s.value("video/show_fps", fps).toInt() ? 1 : 0;
        sound    = s.value("audio/sound", sound).toInt() ? 1 : 0;
        limit    = s.value("system/speed_limit", limit).toInt() ? 1 : 0;
    }
    void save(const QString &file) const {
        QSettings s(file, QSettings::IniFormat);
        for (int i = 0; i < NACT; i++)
            for (int j = 0; j < 2; j++)
                s.setValue(QString("keys/%1_%2").arg(ACTIONS[i].id).arg(j), key[i][j]);
        s.setValue("touch/mode", touchMode);
        s.setValue("touch/tv_hide", tvHide);
        s.setValue("touch/opacity", opacity);
        s.setValue("touch/size", size);
        for (int i = 0; i < NTB; i++) {
            s.setValue(QString("layout/%1_x").arg(TBTN[i].id), bx[i]);
            s.setValue(QString("layout/%1_y").arg(TBTN[i].id), by[i]);
        }
        s.setValue("video/aspect", aspect);
        s.setValue("video/smooth", smooth);
        s.setValue("video/fxaa", fxaa);
        s.setValue("video/renderer", renderer);
        s.setValue("video/frameskip", fskip);
        s.setValue("video/lighting", lighting);
        s.setValue("video/blending", blending);
        s.setValue("video/show_fps", fps);
        s.setValue("audio/sound", sound);
        s.setValue("system/speed_limit", limit);
        s.sync();
    }

    // the part the game thread reads (plain ints: a torn read is harmless)
    void apply() const {
        c2c_options.frameskip = FSKIP_VALUES[fskip];
        c2c_options.widescreen = (aspect == ASPECT_WIDE);
        c2c_options.sound = sound;
        c2c_options.limit_speed = limit;
        c2c_options.unai_lighting = lighting;
        c2c_options.unai_blending = blending;
    }
};

static Config g_cfg;
static QString g_cfgFile;
static QString g_userDir;

/* ---------------------------------------------------------------------- */
/* game thread <-> GUI thread                                              */

enum { FB_W = 1024, FB_H = 512 };       // texture size; PSX frames are <= 640x512

static QMutex g_fbLock;
static quint16 g_fb[640 * 512];         // the last frame, RGBA5551, tightly packed
static int g_fbW = 320, g_fbH = 240;
static volatile int g_fbNew;            // a frame not uploaded yet
static QAtomicInt g_framePosted;        // a frameReady() call is queued
static QObject *g_widget;

static volatile int g_paused = 1;       // menu, background, startup
static volatile int g_quit;
static E7TiltSteering g_padTilt;
extern "C" float e7_pad_steering(float stick) { return g_padTilt.axis(stick); }
static volatile unsigned g_padHeld;     // pad bits held (keys + touch)
static QAtomicInt g_padTap;             // pressed since the last vblank (taps shorter than a frame)
static volatile unsigned g_drawn;       // frames drawn (not skipped), for the fps counter
// GUI thread time for the perf line in c2c.log (microseconds, summed)
static volatile unsigned g_perfGlUs, g_perfSwapUs, g_perfPresents;

// audio ring: stereo s16 frames, single producer (game) / single consumer (GUI)
enum { RING = 16384 };                  // frames, ~370 ms
static qint16 g_ring[RING * 2];
static QAtomicInt g_ringW, g_ringR;     // free-running frame counters

// Qt 4.7's QAtomicInt has no fetch-and-or
static void padTap(unsigned bits) {
    int o;
    do { o = g_padTap; } while (!g_padTap.testAndSetOrdered(o, o | int(bits)));
}

static int ringFill() { return int(g_ringW) - int(g_ringR); }

static QFile *g_log;
static QMutex g_logLock;

static void logLine(const QByteArray &line) {
    QMutexLocker l(&g_logLock);
    if (!g_log) {
        g_log = new QFile(g_userDir + "/c2c.log");
        if (!g_log->open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            delete g_log; g_log = 0; return;
        }
    }
    if (g_log->size() > 256 * 1024) return;
    g_log->write(line);
    g_log->write("\n");
    // a flush to the memory card can take tens of ms: at most every 2 s
    // (key presses were dropping frames), and the perf lines come every 5 s
    static QElapsedTimer flushed;
    if (!flushed.isValid() || flushed.elapsed() >= 2000) {
        g_log->flush();
        flushed.start();
    }
}

static void logFlush() {
    QMutexLocker l(&g_logLock);
    if (g_log) g_log->flush();
}

// moves c2c.log next to the disc image (E:\c2c, reachable over USB), with
// what was written so far; stays in the private folder if that fails
static void logMoveTo(const QString &dir) {
    QMutexLocker l(&g_logLock);
    const QString path = dir + "/c2c.log";
    if (g_log && QFileInfo(g_log->fileName()).absoluteFilePath() == QFileInfo(path).absoluteFilePath()) return;
    QFile *n = new QFile(path);
    if (!n->open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) { delete n; return; }
    if (g_log) {
        const QString old = g_log->fileName();
        g_log->close();
        QFile o(old);
        if (o.open(QIODevice::ReadOnly)) { n->write(o.readAll()); o.close(); }
        QFile::remove(old);
        delete g_log;
    }
    n->flush();
    g_log = n;
}

static void sleepUs(int us) {
#ifdef Q_OS_SYMBIAN
    User::AfterHighRes(us);
#else
    usleep(us);
#endif
}

// microseconds, monotonic; only called from the game thread
// periodic perf lines in c2c.log: only when a file named "perf" sits next to
// the disc image (E:\c2c\perf), checked at start
static bool g_perfLog;

static qint64 usNow() {
#ifdef Q_OS_SYMBIAN
    static TInt freq = -1, up = 1;
    static TUint32 last;
    static quint64 acc;
    if (freq < 0) {
        if (HAL::Get(HAL::EFastCounterFrequency, freq) != KErrNone || freq < 1000) freq = 0;
        HAL::Get(HAL::EFastCounterCountsUp, up);
        last = User::FastCounter();
    }
    if (freq) {
        // called from the game and the GUI thread: one lock, or a thread that
        // read the counter just before the other one stored a later value
        // adds a 2^32-tick "jump" (131072 s at 32 kHz, seen in c2c.log)
        static QMutex m;
        QMutexLocker lock(&m);
        const TUint32 c = User::FastCounter();
        const TUint32 d = up ? TUint32(c - last) : TUint32(last - c);
        if (d < 0x80000000u) {      // a backwards step is a race the lock missed: ignore
            acc += d;
            last = c;
        }
        return qint64(acc * 1000000ULL / TUint32(freq));
    }
#endif
    static QElapsedTimer t;
    if (!t.isValid()) t.start();
    return qint64(t.elapsed()) * 1000;
}

extern "C" void c2c_port_log(int level, const char *level_name, int category, const char *msg) {
    Q_UNUSED(level); Q_UNUSED(category);
    logLine(QByteArray("[") + level_name + "] " + msg);
}

// PSX 15-bit BGR (bit 15 = mask) -> GL RGBA5551, two pixels per word
static void conv15(quint16 *d, const quint16 *s, int n) {
    int i = 0;
    if (!(quintptr(s) & 2) && !(quintptr(d) & 2)) {
        const quint32 *s2 = reinterpret_cast<const quint32 *>(s);
        quint32 *d2 = reinterpret_cast<quint32 *>(d);
        for (; i + 2 <= n; i += 2) {
            const quint32 x = *s2++;
            *d2++ = ((x & 0x001f001f) << 11) | ((x & 0x03e003e0) << 1) | ((x >> 9) & 0x003e003e) | 0x00010001;
        }
    }
    for (; i < n; i++) {
        const quint32 p = s[i];
        d[i] = quint16(((p & 0x1f) << 11) | ((p & 0x3e0) << 1) | ((p >> 9) & 0x3e) | 1);
    }
}

static void conv24(quint16 *d, const quint8 *s, int n) {
    for (int i = 0; i < n; i++, s += 3)
        d[i] = quint16(((s[0] >> 3) << 11) | ((s[1] >> 3) << 6) | ((s[2] >> 3) << 1) | 1);
}

extern "C" void c2c_port_frame(const uint16_t *vram, int w, int h, int bgr24) {
    if (w > 640) w = 640;
    if (h > 512) h = 512;
    if (w < 1 || h < 1) return;
    {
        QMutexLocker l(&g_fbLock);
        g_fbW = w; g_fbH = h;
        if (!vram) {
            memset(g_fb, 0, w * h * 2);
        } else {
            for (int y = 0; y < h; y++) {
                const quint16 *s = reinterpret_cast<const quint16 *>(vram) + y * 1024;
                if (bgr24) conv24(g_fb + y * w, reinterpret_cast<const quint8 *>(s), w);
                else       conv15(g_fb + y * w, s, w);
            }
        }
        g_fbNew = 1;
    }
    g_drawn++;
    if (g_framePosted.testAndSetOrdered(0, 1))
        QMetaObject::invokeMethod(g_widget, "frameReady", Qt::QueuedConnection);
}

// a frame recorded for the GPU renderer (c2c_hwgpu.c) is queued: replayed on
// the GUI thread, which owns the GL context
extern "C" void c2c_port_hwframe(void) {
    g_drawn++;
    if (g_framePosted.testAndSetOrdered(0, 1))
        QMetaObject::invokeMethod(g_widget, "frameReady", Qt::QueuedConnection);
}

extern "C" void c2c_port_audio(const int16_t *samples, int frames) {
    int w = g_ringW;
    const int r = g_ringR;
    if (w - r + frames > RING) return;          // GUI not draining (fast forward): drop
    for (int i = 0; i < frames; i++, w++) {
        const int k = (w & (RING - 1)) * 2;
        g_ring[k] = samples[i * 2];
        g_ring[k + 1] = samples[i * 2 + 1];
    }
    g_ringW = w;
}

// called once per emulated vblank (PAL 50 Hz) on the game thread
extern "C" uint16_t c2c_port_vsync(void) {
    static qint64 next;
    static int behind;
    if (g_paused || g_quit) {
        while (g_paused || g_quit) sleepUs(20000);
        next = 0;
    }
    qint64 now = usNow();
    if (!next) next = now;
    if (c2c_options.limit_speed) {
        int period = 20000;
        // keep the audio ring at 50..130 ms: the PSX and the DAC clocks differ slightly
        // ... but only while the device is actually draining it (a stalled or
        // missing output would otherwise keep the ring full and slow the game)
        static int lastR, stalled;
        const int r = g_ringR;
        stalled = (r == lastR) ? stalled + 1 : 0;
        lastR = r;
        if (c2c_options.sound && stalled < 25) {
            const int fill = ringFill();
            if (fill > 44100 * 13 / 100) period += 500;
            else if (fill < 44100 * 5 / 100) period -= 500;
        }
        next += period;
        if (next > now) {
            sleepUs(int(next - now));
            behind = 0;
        } else if (now - next > 200000) {
            next = now;                         // way behind (loading, suspend): resync
        } else {
            behind = now - next > 15000;
        }
    } else {
        next = 0;
        behind = 0;
    }
    c2c_fskip_advice = behind;
    {   // perf: c2c.log every 5 s; emu = game thread time between vblanks
        // (includes the GUI thread's slices: one core)
        static qint64 lastRet, emuSum, emuMax;
        static unsigned n, nBehind, drawn0, gl0, swap0, pres0;
        nBehind += behind != 0;
        static qint64 periodAt;
        if (!periodAt) periodAt = now;
        if (lastRet && now - lastRet >= 0 && now - lastRet < 10000000) {
            const qint64 e = now - lastRet;
            emuSum += e;
            if (e > emuMax) emuMax = e;
        }
        if (++n == 250 && g_perfLog) {
            const unsigned pres = g_perfPresents - pres0;
            const qint64 span = now - periodAt;
            periodAt = now;
            logLine(QString("perf: %8 vblanks/s (50 = full speed), emu %1 ms/frame (max %2), drawn %3/s, late frames %4/250, gl replay %5 ms, swap %6 ms per present (%7)")
                    .arg(emuSum / 250000.0, 0, 'f', 1).arg(emuMax / 1000.0, 0, 'f', 1)
                    .arg(span > 0 && span < 60000000 ? (g_drawn - drawn0) * 1e6 / span : 0.0, 0, 'f', 1).arg(nBehind)
                    .arg(pres ? (g_perfGlUs - gl0) / 1000.0 / pres : 0.0, 0, 'f', 1)
                    .arg(pres ? (g_perfSwapUs - swap0) / 1000.0 / pres : 0.0, 0, 'f', 1)
                    .arg(c2c_options.renderer ? "gpu" : "software")
                    .arg(span > 0 && span < 60000000 ? 250 * 1e6 / span : 0.0, 0, 'f', 1).toLocal8Bit());
            if (c2c_options.renderer) {
                unsigned dec, res, fb;
                c2c_hwgl_cache_stats(&dec, &res, &fb);
                logLine(QString("texture cache: %1 decodes, %2 atlas restarts, %3 frames without it (totals)")
                        .arg(dec).arg(res).arg(fb).toLocal8Bit());
                char tm[200];
                c2c_hwgl_timing(tm, sizeof(tm));
                logLine(tm);
            }
        }
        if (n >= 250) {
            n = nBehind = 0; emuSum = emuMax = 0;
            drawn0 = g_drawn; gl0 = g_perfGlUs; swap0 = g_perfSwapUs; pres0 = g_perfPresents;
        }
        lastRet = usNow();
    }
    {   // heartbeat: c2c.log shows whether the game thread keeps running
        static unsigned hb;
        if (++hb % 500 == 0 && g_perfLog)
            logLine(QString("hb vsync %1 drawn %2 t %3 ms ring %4").arg(hb).arg(g_drawn)
                    .arg(int(now / 1000)).arg(ringFill()).toLocal8Bit());
    }
    return quint16(g_padHeld | unsigned(g_padTap.fetchAndStoreOrdered(0)));
}

class GameThread : public QThread {
protected:
    void run() {
#ifdef Q_OS_SYMBIAN
        User::RenameThread(_L("c2c-game"));
#endif
        c2c_run();
    }
};

/* ---------------------------------------------------------------------- */
/* audio                                                                   */

class AudioSink {
public:
    AudioSink() : out(0), dev(0), outRate(44100), phase(0) { }

    bool open() {
        QAudioFormat fmt;
        fmt.setFrequency(44100);
        fmt.setChannels(2);
        fmt.setSampleSize(16);
        fmt.setCodec("audio/pcm");
        fmt.setByteOrder(QAudioFormat::LittleEndian);
        fmt.setSampleType(QAudioFormat::SignedInt);
        QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
        if (!info.isFormatSupported(fmt)) {
            fmt.setFrequency(48000);
            if (!info.isFormatSupported(fmt)) fmt = info.nearestFormat(fmt);
        }
        outRate = fmt.frequency();
        phase = 0;
        out = new QAudioOutput(info, fmt);
        out->setBufferSize(outRate * 4 / 10);        // 100 ms
        dev = out->start();
        if (!dev) { delete out; out = 0; return false; }
        return true;
    }

    // pull what the device can take; silence when the ring runs dry
    void pump() {
        if (!out) return;
        const int freeOut = out->bytesFree() & ~3;
        if (freeOut < 1024) return;
        const int frames = freeOut / 4;
        QByteArray o(frames * 4, 0);
        qint16 *d = reinterpret_cast<qint16 *>(o.data());
        int r = g_ringR;
        const int avail = int(g_ringW) - r;
        if (outRate == 44100) {
            const int n = qMin(frames, avail);
            for (int i = 0; i < n; i++, r++) {
                const int k = (r & (RING - 1)) * 2;
                d[i * 2] = g_ring[k]; d[i * 2 + 1] = g_ring[k + 1];
            }
        } else {
            // linear resample; the fractional position carries over
            const double step = 44100.0 / outRate;
            int used = 0;
            for (int i = 0; i < frames; i++) {
                const int k0 = int(phase);
                if (k0 + 1 >= avail) break;
                const double f = phase - k0;
                const int a = ((r + k0) & (RING - 1)) * 2, b = ((r + k0 + 1) & (RING - 1)) * 2;
                d[i * 2]     = qint16(g_ring[a] + (g_ring[b] - g_ring[a]) * f);
                d[i * 2 + 1] = qint16(g_ring[a + 1] + (g_ring[b + 1] - g_ring[a + 1]) * f);
                phase += step;
                used = int(phase);
            }
            r += used;
            phase -= used;
        }
        g_ringR = r;
        gameVolume->write(dev, o.constData(), o.size());
    }

    void suspend() { if (out) out->suspend(); }
    void resume()  { if (out) out->resume(); }
    void close()   { if (out) { out->stop(); delete out; out = 0; dev = 0; } }

private:
    QAudioOutput *out;
    QIODevice *dev;
    int outRate;
    double phase;
};

static AudioSink *g_audio = 0;

static QString keyName(int k) {
    if (!k) return QString("-");
    switch (k) {
    case Qt::Key_Control:   return "Ctrl";
    case Qt::Key_Shift:     return "Shift";
    case Qt::Key_Alt:       return "Alt";
    case Qt::Key_Return:    return "Enter";
    case Qt::Key_Enter:     return "Enter";
    case Qt::Key_Space:     return "Space";
    case Qt::Key_Backspace: return "Bksp";
    case Qt::Key_Tab:       return "Tab";
    default: break;
    }
    const QString n = QKeySequence(k).toString();
    return n.isEmpty() ? QString("#%1").arg(k) : n;
}

/* ---------------------------------------------------------------------- */
/* the game widget                                                         */

static const char *VS =
    "attribute vec2 pos; attribute vec2 uv; uniform vec2 scale; varying vec2 v;\n"
    "void main(){ v = uv; gl_Position = vec4(pos.x*scale.x-1.0, 1.0-pos.y*scale.y, 0.0, 1.0); }\n";
static const char *FS =
    "precision mediump float; varying vec2 v; uniform sampler2D tex; uniform float alpha;\n"
    "void main(){ vec4 c = texture2D(tex, v); gl_FragColor = vec4(c.rgb, c.a*alpha); }\n";
// the game frame: ignore the PSX mask bit in alpha
static const char *FS_OPAQUE =
    "precision mediump float; varying vec2 v; uniform sampler2D tex;\n"
    "void main(){ gl_FragColor = vec4(texture2D(tex, v).rgb, 1.0); }\n";

// reduced FXAA (see OpenLara's frontend): 4 diagonal taps + centre find the edge,
// 4 taps along it blend
static const char *FXAA_VS =
    "attribute vec2 pos; attribute vec2 uv; uniform vec2 scale; uniform vec2 rcp;\n"
    "varying vec2 v; varying vec4 d0; varying vec4 d1;\n"
    "void main(){ v = uv;\n"
    "  d0 = vec4(uv - rcp, uv + vec2(rcp.x, -rcp.y));\n"
    "  d1 = vec4(uv + vec2(-rcp.x, rcp.y), uv + rcp);\n"
    "  gl_Position = vec4(pos.x*scale.x-1.0, 1.0-pos.y*scale.y, 0.0, 1.0); }\n";
static const char *FXAA_FS =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "#define HP highp\n"
    "#else\n"
    "#define HP mediump\n"
    "#endif\n"
    "precision mediump float;\n"
    "uniform sampler2D tex; uniform HP vec2 rcp;\n"
    "varying HP vec2 v; varying HP vec4 d0; varying HP vec4 d1;\n"
    "const vec3 L = vec3(0.299, 0.587, 0.114);\n"
    "void main(){\n"
    "  vec3 m = texture2D(tex, v).rgb;\n"
    "  float lNW = dot(texture2D(tex, d0.xy).rgb, L);\n"
    "  float lNE = dot(texture2D(tex, d0.zw).rgb, L);\n"
    "  float lSW = dot(texture2D(tex, d1.xy).rgb, L);\n"
    "  float lSE = dot(texture2D(tex, d1.zw).rgb, L);\n"
    "  float lM = dot(m, L);\n"
    "  float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));\n"
    "  float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));\n"
    "  vec2 dir = vec2((lSW + lSE) - (lNW + lNE), (lNW + lSW) - (lNE + lSE));\n"
    "  float red = max((lNW + lNE + lSW + lSE) * 0.03125, 0.0078125);\n"
    "  dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + red), -8.0, 8.0);\n"
    "  HP vec2 o = dir * rcp;\n"
    "  vec3 a = 0.5 * (texture2D(tex, v - o * 0.1666667).rgb + texture2D(tex, v + o * 0.1666667).rgb);\n"
    "  vec3 b = a * 0.5 + 0.25 * (texture2D(tex, v - o * 0.5).rgb + texture2D(tex, v + o * 0.5).rgb);\n"
    "  float lB = dot(b, L);\n"
    "  gl_FragColor = vec4((lB < lMin || lB > lMax) ? a : b, 1.0);\n"
    "}\n";

enum { PAGE_NONE = 0, PAGE_MAIN, PAGE_KEYS, PAGE_CAPTURE, PAGE_HELP };
enum { M_RESUME, M_TOUCH, M_OPACITY, M_SIZE, M_MOVE, M_TV, M_KEYS, M_HELP, M_RENDER, M_ASPECT, M_SMOOTH, M_AA,
       M_FSKIP, M_LIGHT, M_BLEND, M_SOUND, M_BRIGHT, M_SPEED, M_FPS, M_QUIT, M_COUNT };

class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), gamepad(e7pad::TiltSteering), started(false), active(true), glReady(false), touchSeen(false),
          editing(false), keyboardUsed(false), redraw(true), touchMask(0),
          frameTex(0), menuTex(0), prog(0), uAlpha(0), opaqueProg(0), fxaaProg(0), uFxaaRcp(0),
          fw(320), fh(240), haveFrame(false), showHw(false),
          stickId(-1), stickDx(0), stickDy(0), sx(0), sy(0), kx(0), ky(0), editSel(-1),
          page(PAGE_NONE), sel(0), scroll(0), capAction(0), capSlot(0), menuDirty(true),
          menuTouchId(-1), menuDragged(false), menuLastY(0), menuStartX(0), menuStartY(0),
          helpFromMenu(false), slide(-1), slidePolledAt(-1000), tv(-1), tvPolledAt(-10000),
          fpsAt(0), fpsVsync(0), fpsDrawn(0), fpsShown(0), drawnShown(0), thread(0) {
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        connect(&timer, SIGNAL(timeout()), this, SLOT(tick()));
        rebuildKeyMap();
    }

    QElapsedTimer &clk() { return clock; }

public slots:
    void startGame() {
        if (started) return;
        QStringList dirs;
        const QByteArray env = qgetenv("C2C_BASE");
        if (!env.isEmpty()) dirs << QString::fromLocal8Bit(env);
        dirs << "E:/c2c" << "F:/c2c" << "C:/data/c2c" << "D:/c2c"
             << QDir::fromNativeSeparators(QApplication::applicationDirPath())
             << QDir::homePath() + "/c2c";
        QString disc;
        foreach (const QString &d, dirs) {
            disc = findDisc(d);
            if (!disc.isEmpty()) break;
        }
        if (disc.isEmpty()) {
            QMessageBox::critical(0, "Crash Bandicoot 2",
                "Game disc not found.\n\nCopy your PAL Crash Bandicoot 2 disc image\n"
                "(SCES-00967: .cue + .bin, or a single .bin/.iso)\nto one of:\n" +
                QStringList(dirs.mid(0, 4)).join("\n"));
            QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection);
            return;
        }
        // the memory card lives next to the disc (kept across reinstalls)
        QString mcd = QFileInfo(disc).absolutePath() + "/c2c.mcd";
        {
            QFile f(mcd);
            if (!f.exists() && !f.open(QIODevice::WriteOnly)) mcd = g_userDir + "/c2c.mcd";
            else if (f.isOpen()) { f.close(); f.remove(); }     // LoadMcd formats a new card
        }
        logMoveTo(QFileInfo(disc).absolutePath());
        g_perfLog = QFile::exists(QFileInfo(disc).absolutePath() + "/perf");
        logLine(QString("disc %1, memory card %2").arg(disc, mcd).toLocal8Bit());
        discPath = QDir::toNativeSeparators(disc).toLocal8Bit();
        mcdPath = QDir::toNativeSeparators(mcd).toLocal8Bit();
        c2c_set_paths(discPath.constData(), mcdPath.constData());

        g_cfg.apply();
        started = true;
        g_widget = this;
        if (!g_audio) g_audio = new AudioSink;
        g_audio->open();
        g_paused = 0;
        thread = new GameThread;
        thread->setStackSize(0x100000);
        gamepad.start();
        thread->start();
        timer.start(10);
    }

    void stopGame() {
        gamepad.stop();
        timer.stop();
        if (!started) return;
        started = false;
        g_cfg.save(g_cfgFile);
        g_quit = 1;
        if (g_audio) g_audio->close();
    }

    // queued from the game thread when a new frame is in g_fb
    void frameReady() {
        g_framePosted = 0;
        if (!started || !active) { c2c_hwgl_drop(); return; }   // no GL in the background
        if (page == PAGE_NONE) present();
        else if (glReady) takeHwFrames();       // keep the game thread's frame ring moving
    }

protected:
    void initializeGL() { }
    void resizeGL(int, int) { }
    void paintGL() { }
    void paintEvent(QPaintEvent *) { }

    bool event(QEvent *e) {
        switch (e->type()) {
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd: {
            QTouchEvent *te = static_cast<QTouchEvent *>(e);
            touchSeen = true;
            foreach (const QTouchEvent::TouchPoint &p, te->touchPoints()) {
                const QPointF pos = p.pos();
                switch (p.state()) {
                case Qt::TouchPointPressed:  touchDown(p.id(), pos.x(), pos.y()); break;
                case Qt::TouchPointMoved:    touchMove(p.id(), pos.x(), pos.y()); break;
                case Qt::TouchPointReleased: touchUp(p.id()); break;
                default: break;
                }
            }
            e->accept();
            return true;
        }
        case QEvent::ApplicationActivate:   setActive(true);  break;
        case QEvent::ApplicationDeactivate: setActive(false); break;
        default: break;
        }
        return QGLWidget::event(e);
    }

    // single-touch fallback (EKA2L1); id 100 never collides
    void mousePressEvent(QMouseEvent *e)   { if (!touchSeen) touchDown(100, e->x(), e->y()); }
    void mouseMoveEvent(QMouseEvent *e)    { if (!touchSeen) touchMove(100, e->x(), e->y()); }
    void mouseReleaseEvent(QMouseEvent *)  { if (!touchSeen) touchUp(100); }

    static int normKey(int k) { return k == Qt::Key_Enter ? Qt::Key_Return : k; }

    static int keyOf(const QKeyEvent *e) { return normKey(e7input_key(e)); }  // common/e7input

    void keyPressEvent(QKeyEvent *e) {
        if (e->isAutoRepeat() && page == PAGE_NONE) return;
        const int k = keyOf(e);
        if (page != PAGE_NONE) { menuKey(k); e->accept(); return; }
        if (k == Qt::Key_Escape || k == Qt::Key_Back || k == Qt::Key_Menu || k == Qt::Key_Context1 || k == Qt::Key_F1) {
            if (editing) { endEdit(); return; }
            openMenu();
            return;
        }
        if (g_cfg.touchMode == 1) keyboardUsed = true;
        heldKeys.insert(k);
        padTap(keyMap.value(k, 0));
        updatePad();
        e->accept();
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        heldKeys.remove(keyOf(e));
        updatePad();
        e->accept();
    }

private slots:
    void tick() {
        if (!started) return;
        if (!active) return;
        const bool wasConnected = gamepad.connected();
        const e7pad_state &pad = gamepad.sample();
        g_padTilt.update(gamepad, page == PAGE_NONE && !editing && !QApplication::activeModalWidget());
        if (pad.connected != wasConnected) {
            if (pad.connected) releaseAll();
            redraw = true;
        }
        const int now = int(clock.elapsed());
        if (now - slidePolledAt >= 500) {       // keyboard slid open: show the bindings
            slidePolledAt = now;
            const int s = keyboardSlide();
            if (s >= 0 && s != slide) {
                const bool opened = (slide == 0 && s == 1);
                slide = s;
                keyboardUsed = (s == 1);
                redraw = true;
                if (opened && page == PAGE_NONE && !editing) openMenu(PAGE_HELP);
            }
        }
        pollTv();
        if (g_audio && page == PAGE_NONE) g_audio->pump();
        if (page != PAGE_NONE) {
            if (menuDirty || redraw) presentMenu();
        } else if (redraw && g_paused) {
            present();
        }
        if (g_cfg.fps && now - fpsAt >= 1000) {
            const unsigned v = c2c_frame_counter, d = g_drawn;
            fpsShown = int((v - fpsVsync) * 1000 / qMax(1, now - fpsAt));
            drawnShown = int((d - fpsDrawn) * 1000 / qMax(1, now - fpsAt));
            fpsVsync = v; fpsDrawn = d; fpsAt = now;
        }
    }

private:
    static QString findDisc(const QString &dir) {
        QDir d(dir);
        if (!d.exists()) return QString();
        static const char *pref[] = { "c2c.cue", "c2c.bin", "c2c.iso", "c2c.img" };
        for (int i = 0; i < 4; i++)
            if (d.exists(pref[i])) return d.absoluteFilePath(pref[i]);
        QStringList l = d.entryList(QStringList() << "*.cue" << "*.CUE", QDir::Files, QDir::Name);
        if (l.isEmpty()) l = d.entryList(QStringList() << "*.bin" << "*.BIN" << "*.iso" << "*.ISO" << "*.img" << "*.IMG", QDir::Files, QDir::Name);
        return l.isEmpty() ? QString() : d.absoluteFilePath(l.first());
    }

    // the cable is looked for every few seconds and when the menu opens
    // (an accessory-server round trip: kept rare)
    void pollTv(bool now_ = false) {
        const int now = int(clock.elapsed());
        if (!now_ && now - tvPolledAt < 4000) return;
        tvPolledAt = now;
        const int t = hdmiConnected();
        if (t != tv) {
            if (t >= 0) logLine(t ? "hdmi connected" : "hdmi disconnected");
            tv = t; menuDirty = true; redraw = true;
        }
        if (tv == 1) keepScreenOn();
    }

    /* ---- menu ---- */
    void openMenu(int pg = PAGE_MAIN) {
        if (!started) return;
        releaseAll();
        pollTv(true);
        logLine("menu open"); logFlush();
        g_paused = 1;
        page = pg;
        helpFromMenu = false;
        sel = 0;
        menuDirty = true;
        if (g_audio) g_audio->suspend();
    }

    void closeMenu() {
        logLine("menu close");
        page = PAGE_NONE;
        g_cfg.save(g_cfgFile);
        g_cfg.apply();
        rebuildKeyMap();
        redraw = true;
        if (g_audio) g_audio->resume();
        g_paused = 0;
    }

    QString mainLabel(int i) const {
        static const char *tm[] = { "Off", "Auto", "Always" };
        static const char *asp[] = { "4:3", "16:9 widescreen", "Stretched" };
        static const char *fsk[] = { "Off", "Auto", "1", "2", "3" };
        static const char *rnd[] = { "Software", "GPU", "GPU 2x" };
        switch (i) {
        case M_RESUME:  return "Resume";
        case M_TOUCH:   return QString("Touch controls: %1").arg(tm[g_cfg.touchMode]);
        case M_OPACITY: return QString("Touch opacity: %1%").arg(g_cfg.opacity);
        case M_SIZE:    return QString("Touch size: %1%").arg(g_cfg.size);
        case M_MOVE:    return "Move touch buttons";
        case M_TV:      return QString("On TV%1: %2").arg(tv == 1 ? " (on)" : "")
                                                     .arg(g_cfg.tvHide ? "Hide buttons" : "Show buttons");
        case M_KEYS:    return "Key bindings";
        case M_HELP:    return "Show keyboard controls";
        case M_RENDER:  return QString("Renderer: %1").arg(rnd[g_cfg.renderer]);
        case M_ASPECT:  return QString("Screen: %1").arg(asp[g_cfg.aspect]);
        case M_SMOOTH:  return QString("Smooth scaling: %1").arg(g_cfg.smooth ? "On" : "Off");
        case M_AA:      return QString("Anti-aliasing: %1").arg(g_cfg.fxaa ? "FXAA" : "Off");
        case M_FSKIP:   return QString("Frame skip: %1").arg(fsk[g_cfg.fskip]);
        // software renderer speed switches; the GPU always does both
        case M_LIGHT:   return QString("Lighting: %1").arg(mainDisabled(i) ? "On (GPU)" : g_cfg.lighting ? "On" : "Off (faster)");
        case M_BLEND:   return QString("Transparency: %1").arg(mainDisabled(i) ? "On (GPU)" : g_cfg.blending ? "On" : "Off (faster)");
        case M_SOUND:   return QString("Sound: %1").arg(g_cfg.sound ? "On" : "Off");
        case M_BRIGHT:  return QString("Brightness: %1").arg(e7brightness_name(e7brightness_level()));
        case M_SPEED:   return QString("Speed limit: %1").arg(g_cfg.limit ? "50 Hz" : "Off");
        case M_FPS:     return QString("Show FPS: %1").arg(g_cfg.fps ? "On" : "Off");
        case M_QUIT:    return "Quit game";
        }
        return QString();
    }

    static void cycle(int &v, int dir, int n) { v = (v + dir + n) % n; }

    void mainAdjust(int i, int dir) {
        switch (i) {
        case M_TOUCH:   cycle(g_cfg.touchMode, dir, 3); break;
        case M_OPACITY: g_cfg.opacity += dir * 10; if (g_cfg.opacity > 100) g_cfg.opacity = 20; if (g_cfg.opacity < 20) g_cfg.opacity = 100; break;
        case M_SIZE:    g_cfg.size += dir * 10; if (g_cfg.size > 140) g_cfg.size = 60; if (g_cfg.size < 60) g_cfg.size = 140; break;
        case M_RENDER:  cycle(g_cfg.renderer, dir, 3); applyRenderer(); break;
        case M_ASPECT:  cycle(g_cfg.aspect, dir, ASPECT_COUNT); break;
        case M_SMOOTH:  g_cfg.smooth ^= 1; break;
        case M_TV:      g_cfg.tvHide ^= 1; break;
        case M_AA:      g_cfg.fxaa ^= 1; break;
        case M_FSKIP:   cycle(g_cfg.fskip, dir, NFSKIP); break;
        case M_LIGHT:   if (!mainDisabled(i)) g_cfg.lighting ^= 1; break;
        case M_BLEND:   if (!mainDisabled(i)) g_cfg.blending ^= 1; break;
        case M_SOUND:   g_cfg.sound ^= 1; break;
        case M_BRIGHT:  e7brightness_cycle(); break;
        case M_SPEED:   g_cfg.limit ^= 1; break;
        case M_FPS:     g_cfg.fps ^= 1; break;
        }
        menuDirty = true;
    }

    // items that do nothing with the current renderer (shown greyed out)
    static bool mainDisabled(int i) { return (i == M_LIGHT || i == M_BLEND) && c2c_options.renderer; }

    void mainActivate(int i) {
        switch (i) {
        case M_RESUME: closeMenu(); break;
        case M_MOVE:   closeMenu(); editing = true; editSel = -1; updatePad(); break;
        case M_KEYS:   page = PAGE_KEYS; sel = 0; scroll = 0; menuDirty = true; break;
        case M_HELP:   page = PAGE_HELP; helpFromMenu = true; menuDirty = true; break;
        case M_QUIT:   g_cfg.save(g_cfgFile); logFlush(); QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection); break;
        default:       mainAdjust(i, 1); break;
        }
    }

    enum { ROW_H = 36, KEYS_TOP = 44, KEYS_VISIBLE = 8 };
    // two columns; the row pitch shrinks so every row fits the 360 px screen
    enum { MAIN_ROWS = (M_COUNT + 2) / 2 };     // + the memory card note's cell
    static int mainPitch() { return qMin(39, (360 - 4) / MAIN_ROWS); }
    QRect mainCell(int i) const { return QRect(10 + (i % 2) * 315, 4 + (i / 2) * mainPitch(), 305, mainPitch() - 3); }
    QRect keysSlot(int row, int slot) const { return QRect(340 + slot * 150, KEYS_TOP + row * ROW_H - scroll + 2, 140, ROW_H - 4); }
    int keysMaxScroll() const { return qMax(0, NACT * ROW_H - KEYS_VISIBLE * ROW_H); }
    QRect backBtn() const { return QRect(10, 4, 150, 36); }
    QRect defBtn()  const { return QRect(480, 4, 150, 36); }
    QRect helpPanel()   const { return QRect(16, 10, 608, 340); }
    QRect helpEditBtn() const { return QRect(40, 298, 260, 40); }
    QRect helpOkBtn()   const { return QRect(340, 298, 260, 40); }

    void closeHelp() {
        if (helpFromMenu) { page = PAGE_MAIN; sel = M_HELP; menuDirty = true; }
        else closeMenu();
    }
    void helpToKeys() { page = PAGE_KEYS; sel = 0; scroll = 0; menuDirty = true; }

    void menuKey(int k) {
        if (page == PAGE_HELP) {
            if (k == Qt::Key_Backspace) helpToKeys(); else closeHelp();
            return;
        }
        if (page == PAGE_CAPTURE) {
            if (k == Qt::Key_Escape || k == Qt::Key_Back || k == Qt::Key_Context2) { page = PAGE_KEYS; menuDirty = true; return; }
            const int key = (k == Qt::Key_Backspace && capSlot == 1) ? 0 : k;
            if (key > 0)
                for (int i = 0; i < NACT; i++)
                    for (int j = 0; j < 2; j++)
                        if (g_cfg.key[i][j] == key) g_cfg.key[i][j] = 0;
            g_cfg.key[capAction][capSlot] = key;
            page = PAGE_KEYS;
            menuDirty = true;
            return;
        }
        const bool back = (k == Qt::Key_Escape || k == Qt::Key_Back || k == Qt::Key_Menu || k == Qt::Key_Context1 || k == Qt::Key_F1);
        const bool ok = (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Space || k == Qt::Key_Select || k == Qt::Key_Control);
        if (page == PAGE_MAIN) {
            if (back) { closeMenu(); return; }
            if (k == Qt::Key_Up)    sel = (sel + M_COUNT - 2) % M_COUNT;
            if (k == Qt::Key_Down)  sel = (sel + 2) % M_COUNT;
            if (k == Qt::Key_Left)  { if (sel % 2) sel--; else mainAdjust(sel, -1); }
            if (k == Qt::Key_Right) { if (!(sel % 2) && sel + 1 < M_COUNT) sel++; else mainAdjust(sel, 1); }
            if (sel >= M_COUNT) sel = M_COUNT - 1;
            if (ok) mainActivate(sel);
            menuDirty = true;
        } else if (page == PAGE_KEYS) {
            if (back) { page = PAGE_MAIN; sel = M_KEYS; menuDirty = true; return; }
            if (k == Qt::Key_Up)    sel = qMax(0, sel - 2);
            if (k == Qt::Key_Down)  sel = qMin(NACT * 2 - 1, sel + 2);
            if (k == Qt::Key_Left)  sel &= ~1;
            if (k == Qt::Key_Right) sel |= 1;
            if (ok) { startCapture(sel / 2, sel % 2); return; }
            const int row = sel / 2;
            if (row * ROW_H < scroll) scroll = row * ROW_H;
            if ((row + 1) * ROW_H > scroll + KEYS_VISIBLE * ROW_H) scroll = (row + 1) * ROW_H - KEYS_VISIBLE * ROW_H;
            menuDirty = true;
        }
    }

    void startCapture(int a, int s) { capAction = a; capSlot = s; page = PAGE_CAPTURE; menuDirty = true; }

    void menuTap(int x, int y) {
        const QPoint p(x, y);
        if (page == PAGE_MAIN) {
            for (int i = 0; i < M_COUNT; i++)
                if (mainCell(i).contains(p)) { sel = i; mainActivate(i); menuDirty = true; return; }
        } else if (page == PAGE_KEYS) {
            if (backBtn().contains(p)) { page = PAGE_MAIN; sel = M_KEYS; menuDirty = true; return; }
            if (defBtn().contains(p))  { g_cfg.resetKeys(); menuDirty = true; return; }
            for (int r = 0; r < NACT; r++)
                for (int sl = 0; sl < 2; sl++)
                    if (y >= KEYS_TOP && keysSlot(r, sl).contains(p)) { sel = r * 2 + sl; startCapture(r, sl); return; }
        } else if (page == PAGE_CAPTURE) {
            page = PAGE_KEYS; menuDirty = true;
        } else if (page == PAGE_HELP) {
            if (helpEditBtn().contains(p)) helpToKeys(); else closeHelp();
        }
    }

    void renderMenu() {
        QImage img(640, 360, QImage::Format_ARGB32_Premultiplied);
        img.fill(0);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.fillRect(0, 0, 640, 360, QColor(8, 8, 14, 215));
        QFont f = p.font();
        f.setPixelSize(18);
        f.setBold(true);
        p.setFont(f);
        const QColor face(52, 58, 74, 235), hot(210, 120, 30, 240), line(255, 255, 255, 120);

        if (page == PAGE_HELP) {
            const QRect pr = helpPanel();
            p.setPen(QPen(QColor(255, 210, 140), 2));
            p.setBrush(QColor(22, 26, 36, 240));
            p.drawRoundedRect(pr, 12, 12);
            p.setPen(QColor(255, 210, 140));
            p.drawText(QRect(pr.x(), pr.y() + 6, pr.width(), 28), Qt::AlignCenter, "Keyboard controls");
            QFont fs = f; fs.setPixelSize(15); fs.setBold(false);
            const int rows = (NACT + 1) / 2, top = pr.y() + 40, rh = 34;
            for (int i = 0; i < NACT; i++) {
                const int x = pr.x() + 16 + (i / rows) * 300, y = top + (i % rows) * rh;
                p.setFont(fs);
                p.setPen(QColor(200, 205, 215));
                p.drawText(QRect(x, y, 150, rh), Qt::AlignVCenter | Qt::AlignLeft, ACTIONS[i].title);
                QString keys = keyName(g_cfg.key[i][0]);
                if (g_cfg.key[i][1]) keys += "  /  " + keyName(g_cfg.key[i][1]);
                if (!g_cfg.key[i][0] && !g_cfg.key[i][1]) keys = "(none)";
                p.setFont(f);
                p.setPen(QColor(255, 255, 255));
                p.drawText(QRect(x + 150, y, 130, rh), Qt::AlignVCenter | Qt::AlignLeft, keys);
            }
            p.setFont(f);
            p.setPen(QPen(line, 2)); p.setBrush(face);
            p.drawRoundedRect(helpEditBtn(), 8, 8);
            p.setPen(QPen(QColor(255, 210, 140), 2)); p.setBrush(hot);
            p.drawRoundedRect(helpOkBtn(), 8, 8);
            p.setPen(QColor(255, 255, 255));
            p.drawText(helpEditBtn(), Qt::AlignCenter, "Change keys (Bksp)");
            p.drawText(helpOkBtn(), Qt::AlignCenter, "Play (any key)");
        } else if (page == PAGE_MAIN) {
            for (int i = 0; i < M_COUNT; i++) {
                const QRect r = mainCell(i);
                p.setPen(QPen(i == sel ? QColor(255, 210, 140) : line, 2));
                p.setBrush(i == sel ? hot : face);
                p.drawRoundedRect(r, 8, 8);
                p.setPen(mainDisabled(i) ? QColor(255, 255, 255, 90) : QColor(255, 255, 255));
                p.drawText(r, Qt::AlignCenter, mainLabel(i));
            }
            QFont fs = f; fs.setPixelSize(13); fs.setBold(false);
            p.setFont(fs);
            p.setPen(QColor(255, 255, 255, 150));
            p.drawText(mainCell(M_COUNT | 1), Qt::AlignCenter,
                       "Saves: the game's own memory card\n(c2c.mcd next to the disc image)");
        } else if (page == PAGE_KEYS || page == PAGE_CAPTURE) {
            p.setPen(QPen(line, 2)); p.setBrush(face);
            p.drawRoundedRect(backBtn(), 8, 8);
            p.drawRoundedRect(defBtn(), 8, 8);
            p.setPen(QColor(255, 255, 255));
            p.drawText(backBtn(), Qt::AlignCenter, "< Back");
            p.drawText(defBtn(), Qt::AlignCenter, "Defaults");
            p.drawText(QRect(170, 4, 300, 36), Qt::AlignCenter, "Tap a key slot to rebind");
            p.setClipRect(0, KEYS_TOP, 640, KEYS_VISIBLE * ROW_H);
            for (int r = 0; r < NACT; r++) {
                const int y = KEYS_TOP + r * ROW_H - scroll;
                if (y + ROW_H < KEYS_TOP || y > KEYS_TOP + KEYS_VISIBLE * ROW_H) continue;
                p.setPen(QColor(255, 255, 255));
                p.drawText(QRect(16, y, 310, ROW_H), Qt::AlignVCenter | Qt::AlignLeft, ACTIONS[r].title);
                for (int sl = 0; sl < 2; sl++) {
                    const QRect b = keysSlot(r, sl);
                    const bool hi = (sel == r * 2 + sl);
                    p.setPen(QPen(hi ? QColor(255, 210, 140) : line, 2));
                    p.setBrush(hi ? hot : face);
                    p.drawRoundedRect(b, 6, 6);
                    p.setPen(QColor(255, 255, 255));
                    p.drawText(b, Qt::AlignCenter, keyName(g_cfg.key[r][sl]));
                }
            }
            p.setClipping(false);
            if (keysMaxScroll() > 0) {
                const int th = KEYS_VISIBLE * ROW_H;
                const int bh = th * KEYS_VISIBLE / NACT;
                const int by = KEYS_TOP + (th - bh) * scroll / keysMaxScroll();
                p.setPen(Qt::NoPen); p.setBrush(QColor(255, 255, 255, 120));
                p.drawRoundedRect(QRect(630, by, 6, bh), 3, 3);
            }
            if (page == PAGE_CAPTURE) {
                p.fillRect(0, 0, 640, 360, QColor(0, 0, 0, 170));
                p.setPen(QPen(QColor(255, 210, 140), 2)); p.setBrush(QColor(30, 34, 46, 245));
                p.drawRoundedRect(QRect(90, 100, 460, 160), 12, 12);
                p.setPen(QColor(255, 255, 255));
                p.drawText(QRect(90, 110, 460, 70), Qt::AlignCenter,
                           QString("Press a key for\n%1 (%2)").arg(ACTIONS[capAction].title).arg(capSlot + 1));
                f.setPixelSize(15); f.setBold(false); p.setFont(f);
                p.drawText(QRect(90, 190, 460, 60), Qt::AlignCenter,
                           capSlot ? "Backspace: clear     Esc: cancel\n(tap anywhere to cancel)"
                                   : "Esc: cancel\n(tap anywhere to cancel)");
            }
        }
        p.end();
        menuImg = QGLWidget::convertToGLFormat(img.convertToFormat(QImage::Format_ARGB32)).mirrored(false, true);
    }

    void presentMenu() {
        if (!glReady) initGL();
        if (menuDirty || menuImg.isNull()) {
            renderMenu();
            glBindTexture(GL_TEXTURE_2D, menuTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 640, 360, 0, GL_RGBA, GL_UNSIGNED_BYTE, menuImg.constBits());
            menuDirty = false;
        }
        redraw = false;
        drawFrame(false);
        glUseProgram(prog);
        glUniform1f(uAlpha, 1.0f);
        glEnable(GL_BLEND);
        glBindTexture(GL_TEXTURE_2D, menuTex);
        quad(0, 0, 640, 360);
        glDisable(GL_BLEND);
        swapBuffers();
    }

    /* ---- state ---- */
    void setActive(bool on) {
        logLine(on ? "activate" : "deactivate");
        if (on == active || !started) { active = on; return; }
        active = on;
        if (!active) g_padTilt.update(gamepad, false);
        if (on) {
            redraw = true;
            if (page == PAGE_NONE) {
                if (g_audio) g_audio->resume();
                g_paused = 0;
            }
        } else {
            releaseAll();
            g_paused = 1;
            if (g_audio) g_audio->suspend();
            g_cfg.save(g_cfgFile);
        }
    }

    E7Gamepad gamepad;

    void releaseAll() {
        heldKeys.clear();
        touches.clear();
        stickId = -1; stickDx = stickDy = 0;
        touchMask = 0;
        g_padTap = 0;
        updatePad();
        redraw = true;
    }

    void rebuildKeyMap() {
        keyMap.clear();
        for (int i = 0; i < NACT; i++)
            for (int j = 0; j < 2; j++)
                if (g_cfg.key[i][j]) { const int k = normKey(g_cfg.key[i][j]); keyMap.insert(k, keyMap.value(k, 0) | ACTIONS[i].flag); }
    }

    void updatePad() {
        unsigned m = 0;
        if (!editing && page == PAGE_NONE) {
            foreach (int k, heldKeys) m |= keyMap.value(k, 0);
            m |= touchMask;
        }
        g_padHeld = m;
    }

    /* ---- geometry in the virtual 640x360 space ---- */
    bool buttonsVisible() const {
        if (g_cfg.touchMode == 0) return false;
        if (tv == 1 && g_cfg.tvHide) return false;
        if (g_cfg.touchMode == 1 && (keyboardUsed || slide == 1)) return false;
        return true;
    }
    bool stickActive() const { return !gamepad.connected() && g_cfg.touchMode != 0; }

    float btnSize(int i) const { return TBTN[i].size * g_cfg.size / 100.0f; }
    QPointF toVirtual(float x, float y) const { return QPointF(x * 640.0 / width(), y * 360.0 / height()); }

    int hitButton(const QPointF &p) const {
        int best = -1;
        float bestD = 0;
        for (int i = NTB - 1; i >= 0; i--) {
            const float r = btnSize(i) / 2 + 8;
            const float dx = p.x() - g_cfg.bx[i], dy = p.y() - g_cfg.by[i];
            const float d = dx * dx + dy * dy;
            if (d <= r * r && (best < 0 || d < bestD)) { best = i; bestD = d; }
        }
        return best;
    }

    /* ---- touch ---- */
    struct Touch { int role; int btn; };    // 0 stick, 1 button, 2 edit drag
    static unsigned stickDirs(float dx, float dy) {
        // 8-way with a dead zone; diagonals get 45-degree sectors
        const float len = qSqrt(dx * dx + dy * dy);
        if (len < 14) return 0;
        const float a = qAtan2(dy, dx) * 57.2957795f;   // 0 = right, 90 = down
        const int sector = (int(qFloor((a + 360.0f + 22.5f) / 45.0f))) % 8;
        static const unsigned dirs[8] = {
            C2C_PAD_RIGHT, C2C_PAD_RIGHT | C2C_PAD_DOWN, C2C_PAD_DOWN, C2C_PAD_DOWN | C2C_PAD_LEFT,
            C2C_PAD_LEFT, C2C_PAD_LEFT | C2C_PAD_UP, C2C_PAD_UP, C2C_PAD_UP | C2C_PAD_RIGHT };
        return dirs[sector];
    }
    void recompute() {
        unsigned m = 0;
        for (QHash<int, Touch>::const_iterator it = touches.constBegin(); it != touches.constEnd(); ++it)
            if (it.value().role == 1 && it.value().btn >= 0) m |= TBTN[it.value().btn].flag;
        if (stickId >= 0) m |= stickDirs(stickDx, stickDy);
        const unsigned pressed = m & ~touchMask;
        touchMask = m;
        if (pressed) padTap(pressed);
        updatePad();
        redraw = true;
    }

    void touchDown(int id, float x, float y) {
        const QPointF p = toVirtual(x, y);
        if (page != PAGE_NONE) {
            if (menuTouchId < 0) { menuTouchId = id; menuDragged = false; menuStartX = p.x(); menuStartY = menuLastY = p.y(); }
            return;
        }
        keyboardUsed = false;
        const int b = hitButton(p);
        if (editing) {
            editSel = b;
            if (b >= 0) { Touch t = { 2, b }; touches.insert(id, t); dragOff = QPointF(g_cfg.bx[b] - p.x(), g_cfg.by[b] - p.y()); }
            redraw = true;
            return;
        }
        if (gamepad.connected()) return;
        if (b >= 0 && TBTN[b].fixed) { releaseAll(); openMenu(); return; }   // the menu button always works
        if (!stickActive()) { redraw = true; return; }
        if (b >= 0 && buttonsVisible()) {
            Touch t = { 1, b }; touches.insert(id, t);
        } else if (p.x() < 320 && stickId < 0) {      // left half: floating D-pad stick
            Touch t = { 0, -1 }; touches.insert(id, t);
            stickId = id; sx = kx = p.x(); sy = ky = p.y(); stickDx = stickDy = 0;
        } else if (p.x() >= 320 && buttonsVisible()) {
            // right half outside the buttons: slide onto them
            Touch t = { 1, -1 }; touches.insert(id, t);
        }
        recompute();
    }

    void touchMove(int id, float x, float y) {
        const QPointF p = toVirtual(x, y);
        if (id == menuTouchId) {
            if (qAbs(p.y() - menuStartY) > 10 || qAbs(p.x() - menuStartX) > 10) menuDragged = true;
            if (menuDragged && page == PAGE_KEYS) {
                scroll = qBound(0, scroll - int(p.y() - menuLastY), keysMaxScroll());
                menuDirty = true;
            }
            menuLastY = p.y();
            return;
        }
        QHash<int, Touch>::iterator it = touches.find(id);
        if (it == touches.end()) return;
        if (it.value().role == 0) {
            float dx = p.x() - sx, dy = p.y() - sy;
            const float len = qSqrt(dx * dx + dy * dy), R = 56;
            if (len > R) {
                // drag the base along: the stick never needs re-centring
                sx += dx * (1 - R / len); sy += dy * (1 - R / len);
                dx *= R / len; dy *= R / len;
            }
            stickDx = dx; stickDy = dy; kx = sx + dx; ky = sy + dy;
            recompute();
        } else if (it.value().role == 1) {
            // a finger sliding between face buttons (e.g. Cross -> Square)
            const int b = hitButton(p);
            const int nb = (b >= 0 && !TBTN[b].fixed) ? b : -1;
            if (nb != it.value().btn) {
                it.value().btn = nb;
                recompute();
            }
        } else if (it.value().role == 2) {
            const int b = it.value().btn;
            g_cfg.bx[b] = qBound<float>(28, float(p.x() + dragOff.x()), 612);
            g_cfg.by[b] = qBound<float>(28, float(p.y() + dragOff.y()), 332);
            redraw = true;
            if (g_paused) present();
        }
    }

    void touchUp(int id) {
        if (id == menuTouchId) {
            menuTouchId = -1;
            if (!menuDragged) menuTap(int(menuStartX), int(menuStartY));
            return;
        }
        QHash<int, Touch>::iterator it = touches.find(id);
        if (it == touches.end()) return;
        if (it.value().role == 0) { stickId = -1; stickDx = stickDy = 0; }
        touches.erase(it);
        recompute();
    }

    void endEdit() { editing = false; editSel = -1; g_cfg.save(g_cfgFile); releaseAll(); }

    /* ---- drawing ---- */
    static GLuint compile(GLenum type, const char *src) {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, 0);
        glCompileShader(s);
        return s;
    }
    static GLuint link(const char *vs, const char *fs) {
        GLuint pr = glCreateProgram();
        glAttachShader(pr, compile(GL_VERTEX_SHADER, vs));
        glAttachShader(pr, compile(GL_FRAGMENT_SHADER, fs));
        glBindAttribLocation(pr, 0, "pos");
        glBindAttribLocation(pr, 1, "uv");
        glLinkProgram(pr);
        GLint ok = 0;
        glGetProgramiv(pr, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(pr); return 0; }
        glUseProgram(pr);
        glUniform1i(glGetUniformLocation(pr, "tex"), 0);
        glUniform2f(glGetUniformLocation(pr, "scale"), 2.0f / 640, 2.0f / 360);
        return pr;
    }

    void initGL() {
        prog = link(VS, FS);
        uAlpha = glGetUniformLocation(prog, "alpha");
        opaqueProg = link(VS, FS_OPAQUE);
        if (!opaqueProg) opaqueProg = prog;
        fxaaProg = link(FXAA_VS, FXAA_FS);      // 0: no AA rather than no picture
        if (fxaaProg) {
            uFxaaRcp = glGetUniformLocation(fxaaProg, "rcp");
            glUniform2f(uFxaaRcp, 1.0f / FB_W, 1.0f / FB_H);
        }
        glGenTextures(1, &menuTex);
        glBindTexture(GL_TEXTURE_2D, menuTex);
        setTexParams(GL_LINEAR);
        glGenTextures(1, &frameTex);
        glBindTexture(GL_TEXTURE_2D, frameTex);
        setTexParams(GL_LINEAR);
        {
            QByteArray black(FB_W * FB_H * 2, 0);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, FB_W, FB_H, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, black.constData());
        }
        glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glDisable(GL_DEPTH_TEST);
        glClearColor(0, 0, 0, 1);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glReady = true;
        applyRenderer();
    }

    // GPU renderer: make its GL objects first, then tell the game thread
    // (it switches at the next frame); software when they cannot be made
    void applyRenderer() {
        if (!glReady) return;
        int want = g_cfg.renderer;
        if (want && !c2c_hwgl_init(want)) {
            logLine(QString("gpu renderer %1x: no framebuffer object, software").arg(want).toLocal8Bit());
            if (want == 2 && c2c_hwgl_init(1)) want = 1;
            else want = 0;
        }
        if (want) logLine(QByteArray("gpu self-test: ") + c2c_hwgl_diag());
        if (want) logLine(QString("renderer gpu %1x, viewport fix %2 (probe %3)").arg(c2c_hwgl_scale())
                          .arg(c2c_hwgl_viewport_fix(), 0, 'f', 3).arg(c2c_hwgl_probe()).toLocal8Bit());
        else logLine("renderer software");
        c2c_options.renderer = want ? 1 : 0;
    }

    // replay the queued GPU frames into the VRAM framebuffer object
    bool takeHwFrames() {
        int cpu = 0;
        const qint64 t0 = usNow();
        const int took = c2c_hwgl_update(&cpu);
        g_perfGlUs += unsigned(usNow() - t0);
        if (!took) return false;
        showHw = !cpu;
        haveFrame = true;
        return true;
    }

    static void setTexParams(GLint filter) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    void quad(float x, float y, float w, float h, float u1 = 1, float v1 = 1, float u0 = 0, float v0 = 0) {
        const GLfloat v[] = { x, y, u0, v0,  x + w, y, u1, v0,  x, y + h, u0, v1,  x + w, y + h, u1, v1 };
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, v);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, v + 2);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    // take the newest game frame, then draw it into the window
    void drawFrame(bool upload) {
        const bool tookHw = upload && takeHwFrames();
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, width(), height());
        glDisable(GL_BLEND);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, frameTex);
        if (upload && g_fbNew) {
            QMutexLocker l(&g_fbLock);
            fw = g_fbW; fh = g_fbH;
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, fw, fh, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, g_fb);
            g_fbNew = 0;
            haveFrame = true;
            if (!tookHw) showHw = false;        // software renderer, or a 24-bit/blank frame
        }
        glClear(GL_COLOR_BUFFER_BIT);
        if (!haveFrame) return;
        float x = 0, w = 640;
        if (g_cfg.aspect == ASPECT_43) { w = 480; x = 80; }
        // half a texel in: no bleeding of the unused texture area under bilinear
        float u0 = 0, v0 = 0, u1 = (fw - 0.5f) / FB_W, v1 = (fh - 0.5f) / FB_H;
        float tw = FB_W, th = FB_H;
        if (showHw && c2c_hwgl_scale()) {
            // the display area of the GPU-rendered VRAM
            struct c2c_hwgl_view hv;
            c2c_hwgl_view(&hv);
            const float s = float(hv.tex_w) / 1024;
            tw = hv.tex_w; th = hv.tex_h;
            u0 = (hv.x * s + 0.5f) / tw; v0 = (hv.y * s + 0.5f) / th;
            u1 = ((hv.x + hv.w) * s - 0.5f) / tw; v1 = ((hv.y + hv.h) * s - 0.5f) / th;
            glBindTexture(GL_TEXTURE_2D, hv.tex);
        }
        if (g_cfg.fxaa && fxaaProg) {
            setTexParams(GL_LINEAR);
            glUseProgram(fxaaProg);
            glUniform2f(uFxaaRcp, 1.0f / tw, 1.0f / th);
        } else {
            setTexParams(g_cfg.smooth ? GL_LINEAR : GL_NEAREST);
            glUseProgram(opaqueProg);
        }
        quad(x, 0, w, 360, u1, v1, u0, v0);
    }

    void present() {
        if (!glReady) initGL();
        redraw = false;
        drawFrame(true);
        glUseProgram(prog);
        drawOverlay();
        const qint64 t0 = usNow();
        swapBuffers();
        g_perfSwapUs += unsigned(usNow() - t0);
        g_perfPresents++;
    }

    static void drawIcon(QPainter &p, const QString &id, const QRectF &r) {
        const qreal u = qMin(r.width(), r.height());
        p.save();
        p.translate(r.center());
        p.scale(u / 100.0, u / 100.0);
        const QColor shade(0, 0, 0, 150);
        QColor ink(255, 255, 255);
        if (id == "CROSS")    ink = QColor(150, 190, 255);
        if (id == "CIRCLE")   ink = QColor(255, 120, 120);
        if (id == "SQUARE")   ink = QColor(255, 160, 220);
        if (id == "TRIANGLE") ink = QColor(110, 225, 190);
        for (int pass = 0; pass < 2; pass++) {
            p.save();
            if (pass == 0) p.translate(2.5, 2.5);
            const QColor c = pass ? ink : shade;
            p.setPen(QPen(c, 9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            if (id == "CROSS") {
                p.drawLine(QPointF(-28, -28), QPointF(28, 28));
                p.drawLine(QPointF(-28, 28), QPointF(28, -28));
            } else if (id == "CIRCLE") {
                p.drawEllipse(QPointF(0, 0), 30, 30);
            } else if (id == "SQUARE") {
                p.drawRect(QRectF(-27, -27, 54, 54));
            } else if (id == "TRIANGLE") {
                QPolygonF t;
                t << QPointF(0, -32) << QPointF(32, 24) << QPointF(-32, 24);
                p.drawPolygon(t);
            } else if (id == "GEAR") {
                p.drawLine(QPointF(-34, -26), QPointF(34, -26));
                p.drawLine(QPointF(-34, 0), QPointF(34, 0));
                p.drawLine(QPointF(-34, 26), QPointF(34, 26));
            } else {                                    // shoulder / start / select: text
                QFont f = p.font();
                f.setBold(true);
                f.setPixelSize(id.length() > 2 ? 26 : 48);
                p.setFont(f);
                p.setPen(c);
                p.drawText(QRectF(-60, -40, 120, 80), Qt::AlignCenter, id);
            }
            p.restore();
        }
        p.restore();
    }

    GLuint shapeTex(const QString &label, int w, int h, bool round, bool pressed, bool sel) {
        const QString key = QString("%1|%2x%3|%4|%5|%6").arg(label).arg(w).arg(h).arg(round).arg(pressed).arg(sel);
        QHash<QString, GLuint>::const_iterator it = texCache.constFind(key);
        if (it != texCache.constEnd()) return it.value();

        QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
        img.fill(0);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        if (label.startsWith('#')) {                        // text panel
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 190));
            p.drawRoundedRect(QRectF(1, 1, w - 2, h - 2), 8, 8);
            QFont fnt = p.font();
            fnt.setBold(true);
            fnt.setPixelSize(qMax(10, h * 4 / 10));
            p.setFont(fnt);
            p.setPen(QColor(255, 255, 255));
            p.drawText(QRectF(0, 0, w, h), Qt::AlignCenter, label.mid(1));
        } else {
            const QRectF r(2, 2, w - 4, h - 4);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 90));
            if (round) p.drawEllipse(r); else p.drawRoundedRect(r, 9, 9);
            QColor edge = pressed ? QColor(255, 200, 120, 255) : QColor(255, 255, 255, 210);
            if (sel) edge = QColor(120, 220, 255, 255);
            p.setPen(QPen(edge, 3));
            p.setBrush(pressed ? QColor(230, 110, 20, 200) : QColor(60, 66, 80, 150));
            const QRectF f = r.adjusted(2, 2, -2, -2);
            if (round) p.drawEllipse(f); else p.drawRoundedRect(f, 8, 8);
            if (!label.isEmpty()) {
                const qreal pad = f.width() * 0.15;
                drawIcon(p, label, f.adjusted(pad, pad, -pad, -pad));
            }
        }
        p.end();
        QImage gl = QGLWidget::convertToGLFormat(img.convertToFormat(QImage::Format_ARGB32)).mirrored(false, true);
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        setTexParams(GL_LINEAR);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, gl.constBits());
        glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
        texCache.insert(key, t);
        return t;
    }

    void drawStick(float cx, float cy, float knobX, float knobY) {
        glBindTexture(GL_TEXTURE_2D, shapeTex("", 112, 112, true, false, false));
        quad(cx - 56, cy - 56, 112, 112);
        glBindTexture(GL_TEXTURE_2D, shapeTex("", 52, 52, true, true, false));
        quad(knobX - 26, knobY - 26, 52, 52);
    }

    void drawOverlay() {
        glUniform1f(uAlpha, 1.0f);
        glEnable(GL_BLEND);
        if (g_cfg.fps) {
            glBindTexture(GL_TEXTURE_2D, shapeTex(QString("#%1/%2").arg(drawnShown).arg(fpsShown), 72, 24, false, false, false));
            quad(284, 330, 72, 24);
        }
        if (gamepad.connected() && !editing) { glDisable(GL_BLEND); return; }
        const bool buttons = editing || buttonsVisible();
        const bool stick = !editing && stickActive() && stickId >= 0;
        const float op = g_cfg.opacity / 100.0f;
        if (editing) {
            glBindTexture(GL_TEXTURE_2D, shapeTex("#Drag the buttons.  Esc / menu = done", 340, 32, false, false, false));
            quad(150, 6, 340, 32);
        }
        if (stick) {
            glUniform1f(uAlpha, op);
            drawStick(sx, sy, kx, ky);
        }
        for (int i = 0; i < NTB; i++) {
            if (!buttons && !TBTN[i].fixed) continue;      // the menu button always shows
            const int s = int(btnSize(i) + 0.5f);
            const bool pressed = !editing && TBTN[i].flag && (touchMask & TBTN[i].flag);
            glUniform1f(uAlpha, TBTN[i].fixed ? qMin(1.0f, op + 0.2f) : op);
            glBindTexture(GL_TEXTURE_2D, shapeTex(QString::fromLatin1(TBTN[i].id), s, s, TBTN[i].round, pressed, editing && i == editSel));
            quad(g_cfg.bx[i] - s / 2.0f, g_cfg.by[i] - s / 2.0f, s, s);
        }
        glDisable(GL_BLEND);
    }

    QTimer timer;
    QElapsedTimer clock;
    bool started, active, glReady, touchSeen, editing, keyboardUsed;
    bool redraw;
    unsigned touchMask;
    GLuint frameTex, menuTex;
    GLuint prog;
    GLint uAlpha;
    GLuint opaqueProg, fxaaProg;
    GLint uFxaaRcp;
    int fw, fh;
    bool haveFrame, showHw;      // showHw: the last frame is in the GPU renderer's VRAM
    QSet<int> heldKeys;
    QHash<int, unsigned> keyMap;
    QHash<int, Touch> touches;
    int stickId;
    float stickDx, stickDy, sx, sy, kx, ky;
    int editSel;
    QPointF dragOff;
    QHash<QString, GLuint> texCache;
    // menu
    int page, sel, scroll, capAction, capSlot;
    bool menuDirty;
    int menuTouchId;
    bool menuDragged;
    float menuLastY, menuStartX, menuStartY;
    QImage menuImg;
    bool helpFromMenu;
    int slide, slidePolledAt;
    int tv, tvPolledAt;         // HDMI cable: 1 in, 0 out, -1 unknown
    // fps counter
    int fpsAt;
    unsigned fpsVsync, fpsDrawn;
    int fpsShown, drawnShown;
    GameThread *thread;
    QByteArray discPath, mcdPath;
};

/* ---------------------------------------------------------------------- */

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    e7brightness_init();        // fixed brightness while in front (common/e7brightness)
    e7input_allow_parallel();   // several keys at once (common/e7input)
    GameVolume volume;
    gameVolume = &volume;

    QString dir = QDir::fromNativeSeparators(QApplication::applicationDirPath());
    QDir().mkpath(dir);
    g_userDir = dir;
    g_cfgFile = dir + "/c2c.ini";
    g_cfg.load(g_cfgFile);
    volume.start(g_cfgFile);
    g_cfg.apply();

    QGLFormat fmt;
    fmt.setDepth(false);
    fmt.setAlpha(false);
    fmt.setDoubleBuffer(true);
    fmt.setSwapInterval(1);

    GameWidget w(fmt);
    w.clk().start();
    w.showFullScreen();
    w.setFocus();

    QTimer::singleShot(0, &w, SLOT(startGame()));
    QObject::connect(&app, SIGNAL(aboutToQuit()), &w, SLOT(stopGame()));
    const int rc = app.exec();
    w.stopGame();
    // the game thread never returns from c2c_run(): end the whole process
    fflush(0);
#ifdef Q_OS_SYMBIAN
    RProcess().Terminate(rc);
#else
    _exit(rc);
#endif
    return rc;
}

#include "main.moc"
