/*
 * Disney's Tarzan (N64) on the Nokia E7: Qt 4.7 frontend.
 *
 * The game (recompiled code + runtime, libtarzan.a) runs on this thread: a timer calls tz_run(), which
 * returns when a picture is drawn or when the game waits. Between two calls Qt handles touches and keys.
 * Here: touch stick and buttons with a layout editor, keys, Bluetooth gamepads, vibration, sound, the
 * in-game menu, 4:3 / 16:9, resolution and edge smoothing, TV out, perf.log and a sampling profiler.
 */
#include <QApplication>
#include <QGLWidget>
#include <QTimer>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QTouchEvent>
#include <QMouseEvent>
#include <QMessageBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QSettings>
#include <QAudioOutput>
#include <QAudioDeviceInfo>
#include <QIODevice>
#include <QByteArray>
#include <QHash>
#include <QSet>
#include <QVector>
#include <QThread>
#include <QMutex>
#include <QWaitCondition>
#include <qmath.h>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cstddef>
#include <GLES2/gl2.h>
#include "e7pad_game.h"
#include "gamevolume.h"
#include "e7input.h"
#include "e7brightness.h"
#include "e7vibra.h"
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#include <e32property.h>
#include <e32math.h>
#include <hal.h>
#include <accmonitor.h>
#else
#include <unistd.h>
#endif
#include "tarzan.h"
#include "gfx.h"

static GameVolume *gameVolume;
static QString g_dir;            // where the ROM is: save, settings and logs live there too
static QString g_cfgFile;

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

enum { S_UP = 1 << 16, S_DOWN = 1 << 17, S_LEFT = 1 << 18, S_RIGHT = 1 << 19 };     // the stick, next to the pad bits
struct ActionDef { const char *id; const char *title; unsigned flag; int key1; int key2; };
static const ActionDef ACTIONS[] = {
    { "up",     "Up",                  S_UP,      Qt::Key_Up,      Qt::Key_W },
    { "down",   "Down",                S_DOWN,    Qt::Key_Down,    Qt::Key_S },
    { "left",   "Left",                S_LEFT,    Qt::Key_Left,    Qt::Key_A },
    { "right",  "Right",               S_RIGHT,   Qt::Key_Right,   Qt::Key_D },
    { "a",      "Jump (A)",            TZ_A,      Qt::Key_Space,   Qt::Key_K },
    { "b",      "High throw (B)",      TZ_B,      Qt::Key_J,       Qt::Key_Control },
    { "z",      "Pound (Z)",           TZ_Z,      Qt::Key_H,       Qt::Key_Shift },
    { "cright", "Stab (C right)",      TZ_CRIGHT, Qt::Key_L,       0 },
    { "cup",    "Swipe (C up)",        TZ_CUP,    Qt::Key_I,       0 },
    { "cdown",  "Low throw (C down)",  TZ_CDOWN,  Qt::Key_M,       0 },
    { "cleft",  "C left",              TZ_CLEFT,  Qt::Key_U,       0 },
    { "l",      "Fruit back (L)",      TZ_L,      Qt::Key_Q,       0 },
    { "r",      "Fruit next (R)",      TZ_R,      Qt::Key_E,       0 },
    { "start",  "Start (pause)",       TZ_START,  Qt::Key_Return,  Qt::Key_P }
};
static const int NACT = int(sizeof(ACTIONS) / sizeof(ACTIONS[0]));

struct TouchBtn { const char *id; unsigned flag; float defX, defY, size; bool round, fixed; };   // centre in 640x360
static const TouchBtn TBTN[] = {
    { "A",      TZ_A,      556, 304, 82, true,  false },
    { "B",      TZ_B,      470, 318, 66, true,  false },
    { "Z",      TZ_Z,      398, 330, 54, true,  false },
    { "CR",     TZ_CRIGHT, 608, 226, 58, true,  false },
    { "CU",     TZ_CUP,    544, 212, 58, true,  false },
    { "CD",     TZ_CDOWN,  482, 244, 54, true,  false },
    { "L",      TZ_L,      474, 120, 48, true,  false },
    { "R",      TZ_R,      600, 120, 48, true,  false },
    { "START",  TZ_START,  600,  40, 52, false, false },
    { "GEAR",   0,          40,  40, 48, true,  true  }
};
static const int NTB = int(sizeof(TBTN) / sizeof(TBTN[0]));
static const int RES_W[] = { 640, 480, 320 }, RES_H[] = { 360, 270, 180 };
static const int VIB[] = { 0, 30, 50, 70, 100 };

struct Config {
    int key[NACT][2];
    int touchMode;          // 0 off, 1 auto (hidden while the keyboard is used), 2 always
    int tvHide;             // 1: while an HDMI cable is in, hide the touch buttons
    int opacity, size;      // 20..100, 60..140 %
    int wide, res, smooth, aa, sound, fps, vib;
    float bx[NTB], by[NTB];

    Config() { reset(); }
    void resetKeys() { for (int i = 0; i < NACT; i++) { key[i][0] = ACTIONS[i].key1; key[i][1] = ACTIONS[i].key2; } }
    void reset() {
        resetKeys();
        for (int i = 0; i < NTB; i++) { bx[i] = TBTN[i].defX; by[i] = TBTN[i].defY; }
        size = 100; opacity = 60; touchMode = 1; tvHide = 1; wide = 1; res = 0; smooth = 1; aa = 0; sound = 1; fps = 0; vib = 3;
    }
    // every value, once: load and save walk the same list
    template<class F> void each(F f) {
        for (int i = 0; i < NACT; i++) for (int j = 0; j < 2; j++) f(QString("keys/%1_%2").arg(ACTIONS[i].id).arg(j), key[i][j], 0, 0x7fffffff);
        f("touch/mode", touchMode, 0, 2); f("touch/tv_hide", tvHide, 0, 1); f("touch/opacity", opacity, 20, 100); f("touch/size", size, 60, 140);
        f("video/wide", wide, 0, 1); f("video/resolution", res, 0, 2); f("video/smooth_textures", smooth, 0, 1); f("video/edge_smoothing", aa, 0, 1); f("video/show_fps", fps, 0, 1);
        f("audio/sound", sound, 0, 1); f("system/vibration", vib, 0, 4);
    }
    struct Load { QSettings *s; void operator()(const QString &k, int &v, int lo, int hi) { v = qBound(lo, s->value(k, v).toInt(), hi); } };
    struct Save { QSettings *s; void operator()(const QString &k, int &v, int, int) { s->setValue(k, v); } };
    void load(const QString &file) {
        QSettings s(file, QSettings::IniFormat);
        Load l = { &s }; each(l);
        for (int i = 0; i < NTB; i++) {
            bx[i] = qBound(28.0, s.value(QString("layout/%1_x").arg(TBTN[i].id), bx[i]).toDouble(), 612.0);
            by[i] = qBound(28.0, s.value(QString("layout/%1_y").arg(TBTN[i].id), by[i]).toDouble(), 332.0);
        }
    }
    void save(const QString &file) {
        QSettings s(file, QSettings::IniFormat);
        Save l = { &s }; each(l);
        for (int i = 0; i < NTB; i++) { s.setValue(QString("layout/%1_x").arg(TBTN[i].id), double(bx[i])); s.setValue(QString("layout/%1_y").arg(TBTN[i].id), double(by[i])); }
        s.sync();
    }
    void apply() const { tz_gfx_opt.wide = wide; tz_gfx_opt.filter = smooth; e7vibra_config(vib > 0, VIB[vib] ? VIB[vib] : 50); }
};
static Config g_cfg;

/* ---------------------------------------------------------------------- */
/* log, clock                                                              */

// Kept in memory and written when the menu opens, the game leaves the screen or ends, and once a
// minute: every write to the memory card costs tens of milliseconds.
static QByteArray g_logBuf; static bool g_logNew = true;
static void logFlush() {
    if (g_logBuf.isEmpty() || g_dir.isEmpty()) return;
    QFile f(g_dir + "/perf.log");
    if (f.open(QIODevice::WriteOnly | (g_logNew ? QIODevice::Truncate : QIODevice::Append))) { f.write(g_logBuf); g_logBuf.clear(); g_logNew = false; }
}
static void logLine(const QByteArray &l) { if (g_logBuf.size() < 128 * 1024) { g_logBuf += l; g_logBuf += '\n'; } }

static qint64 usNow() {
#ifdef Q_OS_SYMBIAN
    static TInt freq = -1, up = 1; static TUint32 last; static quint64 acc;
    if (freq < 0) {
        if (HAL::Get(HAL::EFastCounterFrequency, freq) != KErrNone || freq < 1000) freq = 0;
        HAL::Get(HAL::EFastCounterCountsUp, up);
        last = User::FastCounter();
    }
    if (freq) {
        const TUint32 c = User::FastCounter(), d = up ? TUint32(c - last) : TUint32(last - c);
        if (d < 0x80000000u) { acc += d; last = c; }
        return qint64(acc * 1000000ULL / TUint32(freq));
    }
#endif
    static QElapsedTimer t; if (!t.isValid()) t.start();
    return t.elapsed() * 1000;
}
static qint64 g_pausedUs, g_pausedAt = -1;      // the game's clock stands still in the menu and in the background
static quint64 gameTime() { const qint64 t = (g_pausedAt >= 0 ? g_pausedAt : usNow()) - g_pausedUs; return 1 + quint64(t) * 375 / 8; }
static void clockStop() { if (g_pausedAt < 0) g_pausedAt = usNow(); }
static void clockGo() { if (g_pausedAt >= 0) { g_pausedUs += usNow() - g_pausedAt; g_pausedAt = -1; } }

/* ---------------------------------------------------------------------- */
/* what the game calls                                                     */

enum { RING = 16384 };                          // stereo frames, 740 ms; the game's thread moves W, the sound thread R
static qint16 g_ring[RING * 2]; static volatile unsigned g_ringW, g_ringR, g_dry; static volatile int g_cushion = 1600, g_ringLow = RING;
#define ORDER() __asm__ __volatile__("" : : : "memory")     /* one core: only the compiler may not reorder */

extern "C" uint64_t tzp_time(void) { return gameTime(); }
extern "C" void tzp_log(const char *f, ...) { char b[400]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); logLine(b); }
extern "C" void tzp_audio(const int16_t *s, int n, int) {
    if (!g_cfg.sound) return;
    unsigned w = g_ringW; if (w - g_ringR + n > RING) return;       // nobody drains it
    for (int i = 0; i < n; i++, w++) { const int k = (w & (RING - 1)) * 2; g_ring[k] = s[i * 2]; g_ring[k + 1] = s[i * 2 + 1]; }
    ORDER(); g_ringW = w;
}
extern "C" void tzp_rumble(int on) {
    if (g_cfg.vib && e7pad_can_rumble()) { e7pad_rumble(on ? VIB[g_cfg.vib] / 100.0f : 0, 0, on ? 1000 : 0); on = 0; }
    e7vibra_motor(on);
}
enum { BY_TOUCH, BY_KEYS, BY_PAD }; static int g_input = BY_TOUCH;      // what was used last: names in the game's own prompts
static QString keyName(int k);
extern "C" const char *tzp_button_name(int bit) {
    static QByteArray n;
    if (g_input == BY_PAD) return bit == TZ_A ? "CROSS" : bit == TZ_B ? "SQUARE" : 0;
    if (g_input == BY_KEYS) for (int i = 0; i < NACT; i++) if (ACTIONS[i].flag == unsigned(bit) && g_cfg.key[i][0]) { n = keyName(g_cfg.key[i][0]).toUpper().toLatin1(); return n.constData(); }
    return 0;
}
extern "C" void tzp_fatal(const char *m) {
    logLine(QByteArray("FATAL: ") + m); logFlush();
#ifdef Q_OS_SYMBIAN
    for (;;) User::Panic(_L("TARZAN"), 1);
#else
    _exit(3);
#endif
}

/* ---------------------------------------------------------------------- */
/* sound out                                                               */

// The sound has a thread of its own (QAudioOutput lives in one thread only): with a slow picture, or while the GPU is
// waited for, the phone's buffer of 120 ms ran dry when it was fed between pictures. Same as in the GoldenEye port.
class AudioSink : public QObject {
    Q_OBJECT
public:
    AudioSink() : out(0), dev(0), rate(0), size(0), pos(0), playing(false), wantOpen(false), wantClose(false), wantRun(-1), result(0) { last[0] = last[1] = 0; }
    /* ---- the game's thread ---- */
    bool open() {
        QMutexLocker l(&m); wantOpen = true; result = -1;
        for (int i = 0; result < 0 && i < 30; i++) done.wait(&m, 100);
        logLine(QString("sound: %1 Hz, buffer %2 bytes%3").arg(rate).arg(size).arg(result == 1 ? "" : " - failed").toLatin1());
        return result == 1;
    }
    void suspend() { QMutexLocker l(&m); wantRun = 0; }
    void resume()  { QMutexLocker l(&m); wantRun = 1; }
    void close()   { QMutexLocker l(&m); wantClose = true; for (int i = 0; wantClose && i < 10; i++) done.wait(&m, 100); }
public slots:
    /* ---- the sound thread, every 10 ms ---- */
    void service() {
        QMutexLocker l(&m);
        if (wantOpen) { wantOpen = false; result = start() ? 1 : 0; done.wakeAll(); }
        if (wantRun == 0) stop(); else if (wantRun == 1 && !out && result == 1) start();     // after suspend() and resume() it stayed silent
        wantRun = -1;
        if (wantClose) { stop(); wantClose = false; done.wakeAll(); }
        pump();
    }
private:
    void stop() { playing = false; if (out) { out->stop(); delete out; out = 0; dev = 0; } }
    bool start() {
        QAudioFormat f; f.setChannels(2); f.setSampleSize(16); f.setCodec("audio/pcm"); f.setByteOrder(QAudioFormat::LittleEndian); f.setSampleType(QAudioFormat::SignedInt);
        const QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
        static const int rates[] = { 22050, 44100, 48000 }; int i = 0;
        for (; i < 3; i++) { f.setFrequency(rates[i]); if (info.isFormatSupported(f)) break; }
        if (i == 3) f = info.nearestFormat(f);
        rate = f.frequency();
        out = new QAudioOutput(info, f); out->setBufferSize(rate * 4 * 12 / 100); dev = out->start(); size = out->bufferSize();
        if (!dev || f.channels() != 2) { stop(); return false; }
        return true;
    }
    // Symbian's Qt hands out one hardware buffer at a time (1024 frames, 46 ms, in the emulator): bytesFree() is 0 or
    // that whole buffer and says nothing about what still plays. So: whole buffers only, and the cushion is the
    // game's own ring. If it can't fill one, a silent buffer goes out, and from then on the cushion is larger.
    void pump() {
        if (!out) return;
        enum { BLOCK = 1024, FADE = 128 };
        for (int guard = 0; guard < 4; guard++) {
            const int n = qMin(int(BLOCK), out->bytesFree() / 4); if (n < 64) return;
            unsigned r = g_ringR; int fill = int(g_ringW - r); ORDER();
            unsigned step = unsigned(22047.0 * 65536 / rate); const int need = int((qint64(n) * step) >> 16) + 3, f = qMin(n, int(FADE));
            if (!playing && fill > need + g_cushion) { r = g_ringW - (need + g_cushion); g_ringR = r; fill = need + g_cushion; }     // what piled up meanwhile would only be lag
            if (fill < (playing ? need : need + g_cushion / 2)) {
                memset(block, 0, n * 4);
                if (playing) {                  // no click: the last value fades out
                    g_dry++; g_cushion = qMin(3200, g_cushion + 400);
                    for (int i = 0; i < f; i++) { block[i * 2] = qint16(last[0] * (f - i) / f); block[i * 2 + 1] = qint16(last[1] * (f - i) / f); }
                }
                playing = false;
            } else {
                if (playing && fill - need < g_ringLow) g_ringLow = fill - need;
                // toward the cushion left over after this buffer; at most 2 % slower or 5 % faster
                step += int(step / 50) * qBound(-1000, fill - need - g_cushion, 2500) / 1000;
                for (int i = 0; i < n; i++) {
                    const int a = (r & (RING - 1)) * 2, b = ((r + 1) & (RING - 1)) * 2, t = pos >> 1;    // 15 bits: the product fits
                    block[i * 2] = qint16(g_ring[a] + ((g_ring[b] - g_ring[a]) * t >> 15)); block[i * 2 + 1] = qint16(g_ring[a + 1] + ((g_ring[b + 1] - g_ring[a + 1]) * t >> 15));
                    pos += step; r += pos >> 16; pos &= 0xffff;
                }
                if (!playing) for (int i = 0; i < f; i++) { block[i * 2] = qint16(block[i * 2] * i / f); block[i * 2 + 1] = qint16(block[i * 2 + 1] * i / f); }
                last[0] = block[n * 2 - 2]; last[1] = block[n * 2 - 1];
                playing = true; ORDER(); g_ringR = r;
            }
            if (gameVolume->write(dev, reinterpret_cast<const char *>(block), n * 4) <= 0) return;
        }
    }
    QAudioOutput *out; QIODevice *dev; int rate, size; unsigned pos; bool playing; qint16 block[2048], last[2];
    QMutex m; QWaitCondition done; bool wantOpen, wantClose; int wantRun, result;
};
class AudioThread : public QThread {
public:
    AudioSink sink;                 // its slots run in this thread: direct connection, timer created here
protected:
    void run() {
#ifdef Q_OS_SYMBIAN
        User::SetFloatingPointMode(EFpModeRunFast);
#endif
        QTimer t; QObject::connect(&t, SIGNAL(timeout()), &sink, SLOT(service()), Qt::DirectConnection); t.start(10);
        exec();
    }
};
static AudioThread *g_audioThread;
#define g_audio (g_audioThread->sink)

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

static const char *VS = "attribute vec2 pos; attribute vec2 uv; attribute float al; varying mediump vec2 v; varying lowp float a;\n"
    "void main(){ v = uv; a = al; gl_Position = vec4(pos.x*(2.0/640.0)-1.0, 1.0-pos.y*(2.0/360.0), 0.0, 1.0); }\n";
static const char *FS = "precision mediump float; varying mediump vec2 v; varying lowp float a; uniform sampler2D tex;\n"
    "void main(){ lowp vec4 c = texture2D(tex, v); gl_FragColor = vec4(c.rgb, c.a*a); }\n";
// The game's picture from its own framebuffer: plain, or with the edge filter of the Bounce and Zelda ports
// (four taps half a pixel off on the diagonals, mixed in where the contrast is high)
static const char *HPDEF = "#ifdef GL_FRAGMENT_PRECISION_HIGH\n#define HP highp\n#else\n#define HP mediump\n#endif\n";
static const char *PVS = "attribute vec2 pos; varying HP vec2 v; varying HP vec4 d0; varying HP vec4 d1; uniform vec2 rcp;\n"
    "void main(){ v = pos*0.5+0.5; d0 = vec4(v-rcp, v+vec2(rcp.x,-rcp.y)); d1 = vec4(v+vec2(-rcp.x,rcp.y), v+rcp); gl_Position = vec4(pos,0.0,1.0); }\n";
static const char *PFS = "precision mediump float; varying HP vec2 v; uniform sampler2D tex; void main(){ gl_FragColor = vec4(texture2D(tex, v).rgb, 1.0); }\n";
static const char *AFS = "precision mediump float; uniform sampler2D tex; varying HP vec2 v; varying HP vec4 d0; varying HP vec4 d1;\nvoid main(){\n"
    "  vec3 m = texture2D(tex, v).rgb; vec3 a = texture2D(tex, d0.xy).rgb; vec3 b = texture2D(tex, d0.zw).rgb;\n"
    "  vec3 c = texture2D(tex, d1.xy).rgb; vec3 d = texture2D(tex, d1.zw).rgb;\n"
    "  float hi = max(m.g, max(max(a.g, b.g), max(c.g, d.g))); float lo = min(m.g, min(min(a.g, b.g), min(c.g, d.g)));\n"
    "  gl_FragColor = vec4(mix(m, (a + b + c + d) * 0.25, clamp((hi - lo) * 4.0 - 0.15, 0.0, 1.0)), 1.0); }\n";

enum { PAGE_NONE = 0, PAGE_MAIN, PAGE_KEYS, PAGE_CAPTURE, PAGE_HELP };
enum { M_RESUME, M_TOUCH, M_OPACITY, M_SIZE, M_MOVE, M_TV, M_KEYS, M_HELP, M_PAD, M_VIB, M_ASPECT, M_RES, M_SMOOTH, M_AA, M_SOUND, M_BRIGHT, M_FPS, M_QUIT, M_COUNT };

#ifdef Q_OS_SYMBIAN
// Sampling profiler, only when a file "profile" lies next to the ROM: 30 s into a level a second thread reads this
// thread's registers every 3 ms and writes samples.bin (read it with games/SpaghettiKart/files/e7/prof/samples.py).
static TThreadId g_mainTid;
class Sampler : public QThread {
    void run() {
        enum { WORDS = 12, MAX = 6000 };
        RThread().SetPriority(EPriorityMuchMore);
        while (!tz_in_level_now()) User::After(500000);
        User::After(30000000);
        RThread t; if (t.Open(g_mainTid) != KErrNone) return;
        TModuleMemoryInfo mi; RProcess().GetMemoryInfo(mi); const TUint32 lo = mi.iCodeBase, hi = lo + mi.iCodeSize;
        TUint32 *s = (TUint32 *)malloc(MAX * WORDS * 4); if (!s) return;
        TInt freq = 1000; HAL::Get(HALData::EFastCounterFrequency, freq);
        TTimeIntervalMicroSeconds c0, c1; t.GetCpuTime(c0); TUint32 f0 = User::FastCounter(); int n = 0;
        while (n < MAX) {
            User::AfterHighRes(3000); t.GetCpuTime(c1);
            const TUint32 f1 = User::FastCounter(); TUint32 r[32]; TPtr8 d((TUint8 *)r, sizeof r); t.Context(d); if (d.Length() < 64) continue;
            TUint32 *q = s + n++ * WORDS; memset(q, 0, WORDS * 4);
            q[0] = TUint32(TUint64(f1 - f0) * 1000000 / freq); q[1] = TUint32(c1.Int64() - c0.Int64()); q[2] = r[15]; q[3] = r[14]; c0 = c1; f0 = f1;
            // the game's threads have stacks of their own on the heap: look a little way up, all of it is mapped
            const TUint32 *w = (const TUint32 *)r[13]; for (int i = 0, k = 4; i < 64 && k < WORDS; i++) if (w[i] >= lo && w[i] < hi && !(w[i] & 3)) q[k++] = w[i];
        }
        t.Close();
        QFile f(g_dir + "/samples.bin"); if (f.open(QIODevice::WriteOnly)) { const TUint32 h[4] = { 0x31504d53, lo, mi.iCodeSize, TUint32(n) }; f.write((const char *)h, 16); f.write((const char *)s, n * WORDS * 4); }
        free(s);
    }
    static bool tz_in_level_now() { extern int tz_in_level_flag(); return tz_in_level_flag(); }
};
#endif
extern "C" int tz_in_level;
int tz_in_level_flag() { return tz_in_level; }

extern "C" void (*tz_gl_before)(void);
class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), started(false), active(true), glReady(false), touchSeen(false), editing(false), keyboardUsed(false), redraw(true), touchMask(0), held(0), tapped(0),
          menuTex(0), prog(0), plainProg(0), aaProg(0), fbo(0), fboTex(0), fboDepth(0), fboW(0), fboH(0), atlas(0), atX(0), atY(0), atRow(0), ringAt(0),
          stickId(-1), stickDx(0), stickDy(0), sx(0), sy(0), kx(0), ky(0), editSel(-1),
          page(PAGE_NONE), sel(0), scroll(0), capAction(0), capSlot(0), menuDirty(true), menuTouchId(-1), menuDragged(false), menuLastY(0), menuStartX(0), menuStartY(0),
          helpFromMenu(false), slide(-1), slidePolledAt(-1000), tv(-1), tvPolledAt(-10000), fpsShown(0), perfAt(0), logAt(0), worstUs(0), lastPic(0), swapUs(0), overUs(0), runUs(0), postUs(0), hookUs(0), pendingAt(0), gpuMs(10), pending(false), savedAt(0), ovCount(0) {
        self = this; tz_gl_before = beforeDrawing; memset(&ovKey, 0, sizeof ovKey);
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        memset(quadBuf, 0, sizeof quadBuf); memset(&perf0, 0, sizeof perf0);
        loop.setSingleShot(true);
        connect(&loop, SIGNAL(timeout()), this, SLOT(step()));
        connect(&timer, SIGNAL(timeout()), this, SLOT(tick()));
        rebuildKeyMap();
    }
    QElapsedTimer &clk() { return clock; }

public slots:
    void startGame() {
        if (started) return;
        QStringList dirs; const QByteArray env = qgetenv("TARZAN_BASE");
        if (!env.isEmpty()) dirs << QString::fromLocal8Bit(env);
        dirs << "E:/data/Tarzan" << "F:/data/Tarzan" << "C:/data/Tarzan" << QDir::homePath() + "/Tarzan";
        QString rom, why = "Copy your own Tarzan (USA) Nintendo 64 ROM (.z64, .n64 or .v64, 16 MB) to\nE:\\data\\Tarzan\\ and start the game again.";
        foreach (const QString &d, dirs) {
            const QFileInfoList l = QDir(d).entryInfoList(QStringList() << "*.z64" << "*.n64" << "*.v64", QDir::Files, QDir::Name);
            foreach (const QFileInfo &i, l) if (rom.isEmpty() && i.size() == 16777216) { rom = i.absoluteFilePath(); g_dir = i.absolutePath(); }
            if (!rom.isEmpty()) break;
        }
        if (!rom.isEmpty()) {
            g_cfgFile = g_dir + "/tarzan.ini"; g_cfg.load(g_cfgFile); gameVolume->start(g_cfgFile); g_cfg.apply(); rebuildKeyMap();
            makeCurrent(); initGL();
            const QByteArray r = QDir::toNativeSeparators(rom).toLocal8Bit(), s = QDir::toNativeSeparators(g_dir + "/tarzan.sav").toLocal8Bit();
            const char *e = tz_init(r.constData(), s.constData());
            if (e) { why = QString("This ROM can't be used: %1").arg(e); rom.clear(); }
        }
        if (rom.isEmpty()) {
            logFlush();
            QMessageBox::critical(0, "Tarzan", why);
            QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection);
            return;
        }
        started = true;
        g_audioThread = new AudioThread; g_audioThread->start(QThread::HighPriority); g_audio.open();
#ifdef Q_OS_SYMBIAN
        if (QFile::exists(g_dir + "/profile")) { g_mainTid = RThread().Id(); sampler.setStackSize(16384); sampler.start(); }
#endif
        gamepad.start();
        timer.start(20);
        loop.start(0);
    }
    void stopGame() {
        timer.stop(); loop.stop();
        if (!started) return;
        started = false;
        gamepad.stop(); e7vibra_stop();
        tz_save_flush(); g_cfg.save(g_cfgFile); g_audio.close(); g_audioThread->quit(); g_audioThread->wait(1000);
        logLine("end"); logFlush();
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
        g_input = BY_KEYS;
        if (g_cfg.touchMode == 1) keyboardUsed = true;
        heldKeys.insert(k); tapped |= keyMap.value(k, 0); updatePad();
        e->accept();
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        heldKeys.remove(keyOf(e)); updatePad();
        e->accept();
    }

private slots:
    // the game's turn: until it has drawn a picture or waits for a later time
    void step() {
        if (!started || !active || page != PAGE_NONE || editing) return;
        makeCurrent();
        if (pending) {                          // the GPU works on a picture: show it when it is likely done
            const quint64 n = tz_next_event(), g = gameTime(); const int due = n > g ? int((n - g) / 46875) : 0;
            const qint64 left = pendingAt + qint64(gpuMs * 1000) - usNow();
            if (left <= 500 || (!due && left < 4000)) { present(); loop.start(0); return; }
            if (due) { loop.start(qMin(due, int(left / 1000) + 1)); return; }
        }
        sendPad();
        const int r = g_cfg.res, w = r ? RES_W[r] : width(), h = r ? RES_H[r] : height();
        const bool off = (r || g_cfg.aa) && target(w, h);
        tz_gfx_opt.w = off ? w : width(); tz_gfx_opt.h = off ? h : height(); tz_gfx_opt.fbo = off ? int(fbo) : 0;
        const qint64 t0 = usNow();
        const int pic = tz_run(gameTime());
        runUs += usNow() - t0;
        if (tz_autosave()) savedAt = int(clock.elapsed());
        if (pic) {
            tapped = 0;
            // Filtering or scaling it now would wait for the GPU to finish it (15 ms on a real E7). So the GPU is only
            // started; the game goes on meanwhile, and the picture is shown from here or before the next one is drawn.
            if (off) { glFlush(); pending = true; pendingAt = usNow(); } else present();
            loop.start(1);                  // let touches and keys in, even when the game is late
            return;
        }
        const quint64 n = tz_next_event(), g = gameTime();
        loop.start(n > g ? int((n - g) / 46875) : 0);
    }

    void tick() {
        if (!started || !active) return;
        const bool was = gamepad.connected();
        const e7pad_state &p = gamepad.sample();
        if (p.connected != int(was)) { if (p.connected) releaseAll(); redraw = true; }
        const int now = int(clock.elapsed());
        if (now - slidePolledAt >= 500) {       // keyboard slid open: show the bindings
            slidePolledAt = now;
            const int s = keyboardSlide();
            if (s >= 0 && s != slide) {
                const bool opened = (slide == 0 && s == 1);
                slide = s; keyboardUsed = (s == 1); redraw = true;
                if (opened && page == PAGE_NONE && !editing) openMenu(PAGE_HELP);
            }
        }
        pollTv();
        if (page != PAGE_NONE) { if (menuDirty || redraw) presentMenu(); return; }
        if (editing) { if (redraw) presentStill(); return; }
        tz_save_flush();                        // the game's own save, soon after it was written
        if (now - perfAt >= 5000) perfLine(now);
    }

private:
    static GameWidget *self;
    static void beforeDrawing() {               // from the renderer, before its first GL call of a picture
        if (!self->pending) return;
        const qint64 t = usNow(); self->present(); self->hookUs += usNow() - t;
    }
    void present() {
        const qint64 t0 = usNow();
        if (pending) {
            pending = false; post();
            const qint64 w = usNow() - t0; postUs += w;
            if (w > 3000) gpuMs = qMin(25.0f, gpuMs + qMin(2.0f, w / 2000.0f)); else gpuMs = qMax(0.0f, gpuMs - 0.25f);     // how long the GPU takes
        }
        const qint64 t1 = usNow(); drawOverlay();
        const qint64 t2 = usNow(); swapBuffers(); const qint64 t3 = usNow();
        overUs += t2 - t1; swapUs += t3 - t2;
        if (lastPic && t3 - lastPic > worstUs) worstUs = t3 - lastPic;
        lastPic = t3;
        e7vibra_tick();
    }
    void perfLine(int now) {
        const tz_stats_t s = tz_stats; const int ms = now - perfAt; const unsigned f = s.frames - perf0.frames;
        if (perfAt && f) {
            const double n = f * 1000.0;
            fpsShown = int((f * 1000.0) / ms + 0.5);
            logLine(QString("%1 s %2 %3 fps worst %4 ms | per picture: game %5 draw %6 gl %7 sound %8 overlay %9").arg(now / 1000).arg(tz_in_level ? "level" : "menu").arg(f * 1000.0 / ms, 0, 'f', 1).arg(worstUs / 1000)
                .arg((runUs - hookUs - double(s.gfx_us - perf0.gfx_us) - double(s.audio_us - perf0.audio_us)) / n, 0, 'f', 1).arg((double(s.gfx_us - perf0.gfx_us) - hookUs - double(s.gl_us - perf0.gl_us)) / n, 0, 'f', 1)
                .arg(double(s.gl_us - perf0.gl_us) / n, 0, 'f', 1).arg(double(s.audio_us - perf0.audio_us) / n, 0, 'f', 1).arg(overUs / n, 0, 'f', 1).toLatin1()
                + QString(" swap %1 ms | sound %10/s ring %11 | draws %2 tris %3 verts %4 textures %5 | vi/s %6 dry %7 res %8 aa %9").arg(swapUs / n, 0, 'f', 1).arg((s.draws - perf0.draws) / f).arg((s.tris - perf0.tris) / f).arg((s.verts - perf0.verts) / f)
                .arg(s.texloads - perf0.texloads).arg((s.vis - perf0.vis) * 1000 / ms).arg(g_dry).arg(g_cfg.res).arg(g_cfg.aa).arg(qint64(s.audio_frames - perf0.audio_frames) * 1000 / ms).arg(g_ringW - g_ringR).toLatin1()
                + QString(" cushion %1 low %2 wait %3 gpu %4").arg(g_cushion).arg(g_ringLow).arg(postUs / n, 0, 'f', 1).arg(gpuMs, 0, 'f', 1).toLatin1());
        }
        perf0 = s; perfAt = now; worstUs = 0; runUs = swapUs = overUs = postUs = hookUs = 0; g_ringLow = RING;
        if (now - logAt > 60000) { logAt = now; logFlush(); }
    }
    void perfRestart() { perfAt = 0; lastPic = 0; }

    void sendPad() {
        unsigned m = held | tapped; int x = (m & S_RIGHT ? 80 : 0) - (m & S_LEFT ? 80 : 0), y = (m & S_UP ? 80 : 0) - (m & S_DOWN ? 80 : 0);
        if (stickId >= 0) {
            const float len = qSqrt(stickDx * stickDx + stickDy * stickDy);
            if (len > 8) { const float k = qMin(1.0f, (len - 8) / 40) * 80 / len; x = int(stickDx * k); y = int(-stickDy * k); }
        }
        e7pad_state p; e7pad_poll(&p);
        if (p.connected) {
            if (p.buttons) g_input = BY_PAD;
            static const unsigned b[16] = { 0, 0, 0, TZ_START, TZ_DUP, TZ_DRIGHT, TZ_DDOWN, TZ_DLEFT, TZ_CDOWN, TZ_Z, TZ_L, TZ_R, TZ_CUP, TZ_CRIGHT, TZ_A, TZ_B };
            for (int i = 0; i < 16; i++) if (p.buttons & (1u << i)) m |= b[i];
            if (p.dpad & E7PAD_UP) m |= TZ_DUP; if (p.dpad & E7PAD_DOWN) m |= TZ_DDOWN; if (p.dpad & E7PAD_LEFT) m |= TZ_DLEFT; if (p.dpad & E7PAD_RIGHT) m |= TZ_DRIGHT;
            if (p.axes[E7PAD_RX] > .6f) m |= TZ_CRIGHT; if (p.axes[E7PAD_RX] < -.6f) m |= TZ_CLEFT; if (p.axes[E7PAD_RY] > .6f) m |= TZ_CDOWN; if (p.axes[E7PAD_RY] < -.6f) m |= TZ_CUP;
            if (p.axes[E7PAD_LX] || p.axes[E7PAD_LY]) { x = int(p.axes[E7PAD_LX] * 80); y = int(-p.axes[E7PAD_LY] * 80); }
        }
        tz_set_pad(0, quint16(m), x, y);
    }

    // the cable is looked for every few seconds and when the menu opens (a round trip to a server: kept rare)
    void pollTv(bool now_ = false) {
        const int now = int(clock.elapsed());
        if (!now_ && now - tvPolledAt < 4000) return;
        tvPolledAt = now;
        const int t = hdmiConnected();
        if (t != tv) { if (t >= 0) logLine(t ? "hdmi connected" : "hdmi disconnected"); tv = t; menuDirty = true; redraw = true; }
        if (tv == 1) keepScreenOn();
    }

    /* ---- menu ---- */
    void hold() { pending = false; clockStop(); releaseAll(); e7vibra_stop(); g_audio.suspend(); loop.stop(); tz_save_flush(); }
    void go()   { ovKey.flags = 0; clockGo(); g_audio.resume(); perfRestart(); loop.start(0); }
    void openMenu(int pg = PAGE_MAIN) {
        if (!started) return;
        hold(); pollTv(true); logFlush();
        page = pg; helpFromMenu = false; sel = 0; menuDirty = true;
    }
    void closeMenu() {
        page = PAGE_NONE; g_cfg.save(g_cfgFile); g_cfg.apply(); rebuildKeyMap(); redraw = true;
        logLine(QString("settings: wide %1 resolution %2 smooth %3 edges %4 sound %5 touch %6 vibration %7").arg(g_cfg.wide).arg(g_cfg.res).arg(g_cfg.smooth).arg(g_cfg.aa).arg(g_cfg.sound).arg(g_cfg.touchMode).arg(g_cfg.vib).toLatin1());
        go();
    }
    QString mainLabel(int i) const {
        static const char *tm[] = { "Off", "Auto", "Always" };
        switch (i) {
        case M_RESUME:  return "Resume";
        case M_TOUCH:   return QString("Touch controls: %1").arg(tm[g_cfg.touchMode]);
        case M_OPACITY: return QString("Touch opacity: %1%").arg(g_cfg.opacity);
        case M_SIZE:    return QString("Touch size: %1%").arg(g_cfg.size);
        case M_MOVE:    return "Move touch buttons";
        case M_TV:      return QString("On TV%1: %2").arg(tv == 1 ? " (on)" : "").arg(g_cfg.tvHide ? "Hide buttons" : "Show buttons");
        case M_KEYS:    return "Key bindings";
        case M_HELP:    return "Show keyboard controls";
        case M_PAD:     return "Bluetooth gamepad...";
        case M_VIB:     return QString("Vibration: %1").arg(g_cfg.vib ? QString("%1%").arg(VIB[g_cfg.vib]) : QString("Off"));
        case M_ASPECT:  return QString("Screen: %1").arg(g_cfg.wide ? "16:9 widescreen" : "4:3 original");
        case M_RES:     return QString("Resolution: %1 x %2").arg(RES_W[g_cfg.res]).arg(RES_H[g_cfg.res]);
        case M_SMOOTH:  return QString("Smooth textures: %1").arg(g_cfg.smooth ? "On" : "Off");
        case M_AA:      return QString("Edge smoothing: %1").arg(g_cfg.aa ? "On" : "Off");
        case M_SOUND:   return QString("Sound: %1").arg(g_cfg.sound ? "On" : "Off");
        case M_BRIGHT:  return QString("Brightness: %1").arg(e7brightness_name(e7brightness_level()));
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
        case M_SIZE:    g_cfg.size += dir * 10; if (g_cfg.size > 140) g_cfg.size = 60; if (g_cfg.size < 60) g_cfg.size = 140; clearAtlas(); break;
        case M_TV:      g_cfg.tvHide ^= 1; break;
        case M_VIB:     cycle(g_cfg.vib, dir, 5); g_cfg.apply(); if (g_cfg.vib) e7vibra_preview(); break;
        case M_ASPECT:  g_cfg.wide ^= 1; g_cfg.apply(); redraw = true; break;
        case M_RES:     cycle(g_cfg.res, dir, 3); redraw = true; break;
        case M_SMOOTH:  g_cfg.smooth ^= 1; g_cfg.apply(); redraw = true; break;
        case M_AA:      g_cfg.aa ^= 1; redraw = true; break;
        case M_SOUND:   g_cfg.sound ^= 1; break;
        case M_BRIGHT:  e7brightness_cycle(); break;
        case M_FPS:     g_cfg.fps ^= 1; break;
        }
        menuDirty = true;
    }
    static bool mainDisabled(int) { return false; }
    void mainActivate(int i) {
        switch (i) {
        case M_RESUME: closeMenu(); break;
        case M_MOVE:   page = PAGE_NONE; editing = true; editSel = -1; redraw = true; break;       // the game stays paused
        case M_KEYS:   page = PAGE_KEYS; sel = 0; scroll = 0; menuDirty = true; break;
        case M_HELP:   page = PAGE_HELP; helpFromMenu = true; menuDirty = true; break;
        case M_PAD:    gamepad.showSettings(this); break;
        case M_QUIT:   QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection); break;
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
                       "Saves: the game's own Controller Pak\n(tarzan.sav next to the ROM)");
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

    // what lies under the menu: the paused game drawn once more
    void drawStill() {
        makeCurrent();
        const int r = g_cfg.res, W = r ? RES_W[r] : width(), H = r ? RES_H[r] : height(); const bool off = (r || g_cfg.aa) && target(W, H);
        tz_gfx_opt.w = off ? W : width(); tz_gfx_opt.h = off ? H : height(); tz_gfx_opt.fbo = off ? int(fbo) : 0;
        if (!tz_redraw()) { glBindFramebuffer(GL_FRAMEBUFFER, 0); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); }
        else if (off) post();
    }
    void presentMenu() {
        makeCurrent();
        if (menuDirty || menuImg.isNull()) {
            renderMenu();
            glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, menuTex); glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 640, 360, 0, GL_RGBA, GL_UNSIGNED_BYTE, menuImg.constBits());
            menuDirty = false;
        }
        redraw = false;
        drawStill();
        verts.clear(); addQuad(QRectF(0, 0, 640, 360), QRectF(0, 0, 1, 1), 1); flushQuads(menuTex);
        swapBuffers();
    }
    void presentStill() { redraw = false; drawStill(); drawOverlay(); swapBuffers(); }

    /* ---- state ---- */
    void setActive(bool on) {
        if (on == active || !started) { active = on; return; }
        active = on; redraw = true;
        logLine(on ? "activate" : "deactivate");
        if (page != PAGE_NONE || editing) { if (!on) logFlush(); return; }
        if (on) go(); else { hold(); g_cfg.save(g_cfgFile); logFlush(); }
    }
    void releaseAll() { heldKeys.clear(); touches.clear(); stickId = -1; stickDx = stickDy = 0; touchMask = 0; tapped = 0; updatePad(); redraw = true; }
    void rebuildKeyMap() {
        keyMap.clear();
        for (int i = 0; i < NACT; i++) for (int j = 0; j < 2; j++)
            if (g_cfg.key[i][j]) { const int k = normKey(g_cfg.key[i][j]); keyMap.insert(k, keyMap.value(k, 0) | ACTIONS[i].flag); }
    }
    void updatePad() {
        unsigned m = 0;
        if (!editing && page == PAGE_NONE) { foreach (int k, heldKeys) m |= keyMap.value(k, 0); m |= touchMask; }
        held = m;
    }

    /* ---- geometry in the virtual 640x360 space ---- */
    bool buttonsVisible() const {
        if (g_cfg.touchMode == 0) return false;
        if (tv == 1 && g_cfg.tvHide) return false;
        if (g_cfg.touchMode == 1 && (keyboardUsed || slide == 1)) return false;
        return true;
    }
    bool tvClean() const { return tv == 1 && g_cfg.tvHide && !editing; }      // on the television: only the menu button, faint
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
    void recompute() {
        unsigned m = 0;
        for (QHash<int, Touch>::const_iterator it = touches.constBegin(); it != touches.constEnd(); ++it)
            if (it.value().role == 1 && it.value().btn >= 0) m |= TBTN[it.value().btn].flag;
        const unsigned pressed = m & ~touchMask;
        touchMask = m;
        tapped |= pressed;
        updatePad();
        redraw = true;
    }

    void touchDown(int id, float x, float y) {
        const QPointF p = toVirtual(x, y);
        if (page != PAGE_NONE) {
            if (menuTouchId < 0) { menuTouchId = id; menuDragged = false; menuStartX = p.x(); menuStartY = menuLastY = p.y(); }
            return;
        }
        keyboardUsed = false; g_input = BY_TOUCH;
        const int b = hitButton(p);
        if (editing) {
            if (b >= 0 && TBTN[b].fixed) { endEdit(); return; }
            editSel = b;
            if (b >= 0) { Touch t = { 2, b }; touches.insert(id, t); dragOff = QPointF(g_cfg.bx[b] - p.x(), g_cfg.by[b] - p.y()); }
            redraw = true;
            return;
        }
        if (b >= 0 && TBTN[b].fixed) { releaseAll(); openMenu(); return; }   // the menu button always works
        if (gamepad.connected()) return;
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
            redraw = true; presentStill();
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

    void endEdit() { editing = false; editSel = -1; g_cfg.save(g_cfgFile); releaseAll(); go(); }

    /* ---- drawing ---- */
    static GLuint link(const QByteArray &vs, const QByteArray &fs) {
        GLuint p = glCreateProgram(); const QByteArray src[2] = { vs, fs };
        for (int i = 0; i < 2; i++) { const char *c = src[i].constData(); GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER); glShaderSource(s, 1, &c, 0); glCompileShader(s); glAttachShader(p, s); glDeleteShader(s); }
        glBindAttribLocation(p, 0, "pos"); glBindAttribLocation(p, 1, "uv"); glBindAttribLocation(p, 2, "al");
        glLinkProgram(p); GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) { char b[300] = ""; glGetProgramInfoLog(p, sizeof b, 0, b); logLine(QByteArray("gl: overlay program: ") + b); glDeleteProgram(p); return 0; }
        glUseProgram(p); glUniform1i(glGetUniformLocation(p, "tex"), 0);
        return p;
    }
    void initGL() {
        if (glReady) return;
        logLine(QByteArray("GL: ") + (const char *)glGetString(GL_RENDERER) + " / " + (const char *)glGetString(GL_VERSION) + ", depth " + QByteArray::number(format().depthBufferSize()) + ", window " + QByteArray::number(width()) + "x" + QByteArray::number(height()));
        prog = link(VS, FS); plainProg = link(QByteArray(HPDEF) + PVS, QByteArray(HPDEF) + PFS); aaProg = link(QByteArray(HPDEF) + PVS, QByteArray(HPDEF) + AFS);
        glGenTextures(1, &menuTex); glBindTexture(GL_TEXTURE_2D, menuTex); setTexParams();
        glGenBuffers(4, quadBuf);
        gl_init(); glReady = true;
    }
    static void setTexParams() {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    // the framebuffer for lower resolutions and the edge filter; false: draw straight into the window
    bool target(int w, int h) {
        if (fboW == w && fboH == h) return fbo != 0;
        if (fbo) { glDeleteFramebuffers(1, &fbo); glDeleteTextures(1, &fboTex); glDeleteRenderbuffers(1, &fboDepth); }
        fboW = w; fboH = h;
        glGenTextures(1, &fboTex); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, fboTex); setTexParams();
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 0);
        const char *ext = (const char *)glGetString(GL_EXTENSIONS); const bool d24 = ext && strstr(ext, "GL_OES_depth24");
        glGenRenderbuffers(1, &fboDepth); glBindRenderbuffer(GL_RENDERBUFFER, fboDepth); glRenderbufferStorage(GL_RENDERBUFFER, d24 ? 0x81A6 : GL_DEPTH_COMPONENT16, w, h); glBindRenderbuffer(GL_RENDERBUFFER, 0);
        glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fboTex, 0); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, fboDepth);
        const GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER); glBindFramebuffer(GL_FRAMEBUFFER, 0);
        logLine(QString("framebuffer %1x%2 depth %3: %4").arg(w).arg(h).arg(d24 ? 24 : 16).arg(st == GL_FRAMEBUFFER_COMPLETE ? "ok" : "refused").toLatin1());
        if (st != GL_FRAMEBUFFER_COMPLETE) { glDeleteFramebuffers(1, &fbo); fbo = 0; }
        return fbo != 0;
    }
    void state2d() {
        glBindFramebuffer(GL_FRAMEBUFFER, 0); glViewport(0, 0, width(), height());
        glDisable(GL_DEPTH_TEST); glDisable(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE); glActiveTexture(GL_TEXTURE0);
        for (int i = 3; i < 8; i++) glDisableVertexAttribArray(i);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
    void post() {
        static const GLfloat tri[6] = { -1, -1, 3, -1, -1, 3 }; static GLuint b;
        state2d(); glDisable(GL_BLEND); glDisableVertexAttribArray(1); glDisableVertexAttribArray(2); glEnableVertexAttribArray(0);
        glDepthMask(GL_TRUE); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);      // so that the GPU doesn't fetch the window's old picture
        const GLuint p = g_cfg.aa && aaProg ? aaProg : plainProg;
        glUseProgram(p); glUniform2f(glGetUniformLocation(p, "rcp"), 0.5f / fboW, 0.5f / fboH);
        glBindTexture(GL_TEXTURE_2D, fboTex);
        if (!b) { glGenBuffers(1, &b); glBindBuffer(GL_ARRAY_BUFFER, b); glBufferData(GL_ARRAY_BUFFER, sizeof tri, tri, GL_STATIC_DRAW); } else glBindBuffer(GL_ARRAY_BUFFER, b);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0); glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }

    // everything on top of the picture in one call: one texture with all shapes, one buffer
    struct V { GLfloat x, y, u, v, a; };
    void addQuad(const QRectF &r, const QRectF &t, float a) {
        const V q[4] = { { GLfloat(r.left()), GLfloat(r.top()), GLfloat(t.left()), GLfloat(t.top()), a }, { GLfloat(r.right()), GLfloat(r.top()), GLfloat(t.right()), GLfloat(t.top()), a },
                         { GLfloat(r.left()), GLfloat(r.bottom()), GLfloat(t.left()), GLfloat(t.bottom()), a }, { GLfloat(r.right()), GLfloat(r.bottom()), GLfloat(t.right()), GLfloat(t.bottom()), a } };
        verts << q[0] << q[1] << q[2] << q[2] << q[1] << q[3];
    }
    void flushQuads(GLuint tex, bool again = false) {
        if (!again && verts.isEmpty()) return;
        state2d(); glUseProgram(prog); glBindTexture(GL_TEXTURE_2D, tex);
        glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        if (!again) {
            ringAt = (ringAt + 1) & 3; glBindBuffer(GL_ARRAY_BUFFER, quadBuf[ringAt]); ovCount = verts.size();
            glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(V), verts.constData(), GL_STREAM_DRAW);
        } else glBindBuffer(GL_ARRAY_BUFFER, quadBuf[ringAt]);
        for (int i = 0; i < 3; i++) glEnableVertexAttribArray(i);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(V), 0); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(V), (const void *)8); glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(V), (const void *)16);
        glDrawArrays(GL_TRIANGLES, 0, ovCount);
        glBindBuffer(GL_ARRAY_BUFFER, 0); glDisable(GL_BLEND); verts.clear();
    }

    static void drawIcon(QPainter &p, const QString &id, const QRectF &r) {
        const qreal u = qMin(r.width(), r.height());
        p.save(); p.translate(r.center()); p.scale(u / 100.0, u / 100.0);
        QColor ink(255, 255, 255);
        if (id == "A") ink = QColor(140, 180, 255);
        if (id == "B") ink = QColor(130, 230, 130);
        if (id.startsWith('C')) ink = QColor(255, 220, 90);
        for (int pass = 0; pass < 2; pass++) {
            p.save();
            if (pass == 0) p.translate(2.5, 2.5);
            const QColor c = pass ? ink : QColor(0, 0, 0, 150);
            p.setPen(QPen(c, 9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush);
            if (id == "GEAR") for (int y = -26; y <= 26; y += 26) p.drawLine(QPointF(-34, y), QPointF(34, y));
            else if (id.length() == 2 && id[0] == 'C') {                // C buttons: an arrow
                QPolygonF t; t << QPointF(30, 0) << QPointF(-18, 30) << QPointF(-18, -30);
                p.rotate(id == "CU" ? -90 : id == "CD" ? 90 : id == "CL" ? 180 : 0); p.setBrush(c); p.drawPolygon(t);
            } else {
                QFont f = p.font(); f.setBold(true); f.setPixelSize(id.length() > 2 ? 38 : 64); p.setFont(f);
                p.drawText(QRectF(-60, -44, 120, 88), Qt::AlignCenter, id);
            }
            p.restore();
        }
        p.restore();
    }
    enum { ATLAS = 512 };
    void clearAtlas() { shapes.clear(); atX = atY = atRow = 0; }
    // a shape's place in the shared texture; drawn there at its first use
    QRectF shape(const QString &label, int w, int h, bool round, bool pressed, bool picked) {
        const QString key = QString("%1|%2x%3|%4%5%6").arg(label).arg(w).arg(h).arg(round).arg(pressed).arg(picked);
        QHash<QString, QRectF>::const_iterator it = shapes.constFind(key);
        if (it != shapes.constEnd()) return it.value();
        if (atX + w + 2 > ATLAS) { atX = 0; atY += atRow; atRow = 0; }
        if (atY + h + 2 > ATLAS) { clearAtlas(); verts.clear(); redraw = true; }        // full: the next picture is right again
        QImage img(w, h, QImage::Format_ARGB32_Premultiplied); img.fill(0);
        QPainter p(&img); p.setRenderHint(QPainter::Antialiasing); p.setRenderHint(QPainter::TextAntialiasing);
        if (label.startsWith('#')) {                        // text panel
            p.setPen(Qt::NoPen); p.setBrush(QColor(0, 0, 0, 190)); p.drawRoundedRect(QRectF(0, 0, w, h), w > 40 ? 8 : 2, w > 40 ? 8 : 2);
            QFont f = p.font(); f.setBold(true); f.setPixelSize(qMax(10, h * (w > 40 ? 4 : 7) / 10)); p.setFont(f);
            p.setPen(QColor(255, 255, 255)); p.drawText(QRectF(0, 0, w, h), Qt::AlignCenter, label.mid(1));
        } else {
            const QRectF r(2, 2, w - 4, h - 4);
            p.setPen(Qt::NoPen); p.setBrush(QColor(0, 0, 0, 90));
            if (round) p.drawEllipse(r); else p.drawRoundedRect(r, 9, 9);
            p.setPen(QPen(picked ? QColor(120, 220, 255) : pressed ? QColor(255, 200, 120) : QColor(255, 255, 255, 210), 3));
            p.setBrush(pressed ? QColor(70, 150, 40, 200) : QColor(50, 72, 52, 150));
            const QRectF f = r.adjusted(2, 2, -2, -2);
            if (round) p.drawEllipse(f); else p.drawRoundedRect(f, 8, 8);
            if (!label.isEmpty()) { const qreal pad = f.width() * (label.length() > 2 ? 0.02 : 0.15); drawIcon(p, label, f.adjusted(pad, pad, -pad, -pad)); }
        }
        p.end();
        const QImage g = img.convertToFormat(QImage::Format_ARGB32);
        QVector<quint16> px(w * h);                         // RGBA 4444
        for (int y = 0; y < h; y++) { const QRgb *s = reinterpret_cast<const QRgb *>(g.constScanLine(y)); for (int x = 0; x < w; x++) px[y * w + x] = quint16((qRed(s[x]) >> 4) << 12 | (qGreen(s[x]) >> 4) << 8 | (qBlue(s[x]) >> 4) << 4 | qAlpha(s[x]) >> 4); }
        glActiveTexture(GL_TEXTURE0);
        if (!atlas) {
            glGenTextures(1, &atlas); glBindTexture(GL_TEXTURE_2D, atlas); setTexParams();
            const QByteArray z(ATLAS * ATLAS * 2, 0); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ATLAS, ATLAS, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, z.constData());
        }
        glBindTexture(GL_TEXTURE_2D, atlas); glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
        glTexSubImage2D(GL_TEXTURE_2D, 0, atX, atY, w, h, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, px.constData());
        const QRectF t(atX / qreal(ATLAS), atY / qreal(ATLAS), w / qreal(ATLAS), h / qreal(ATLAS));
        atX += w + 2; atRow = qMax(atRow, h + 2);
        shapes.insert(key, t);
        return t;
    }
    void drawOverlay() {
        {
            OvKey k; memset(&k, 0, sizeof k); const bool stick = !editing && !tvClean() && stickActive() && stickId >= 0;
            k.fps = g_cfg.fps ? fpsShown + 1 : 0; k.sel = editSel; k.saved = !editing && savedAt && int(clock.elapsed()) - savedAt < 4000; k.mask = touchMask;
            k.flags = (gamepad.connected() ? 1 : 0) | (editing ? 2 : 0) | (buttonsVisible() ? 4 : 0) | (tvClean() ? 8 : 0) | (stick ? 16 : 0) | 32;
            if (stick) { k.sx = sx; k.sy = sy; k.kx = kx; k.ky = ky; }
            if (!editing && !redraw && !memcmp(&k, &ovKey, sizeof k)) { if (ovCount) flushQuads(atlas, true); return; }
            ovKey = k; ovCount = 0; if (!editing) redraw = false;
        }
        verts.clear();
        if (g_cfg.fps) {
            const QString n = QString::number(fpsShown).rightJustified(2, ' ');
            for (int i = 0; i < n.length(); i++) addQuad(QRectF(304 + i * 16, 332, 16, 24), shape(QString("#") + n[i], 16, 24, false, false, false), 1);
        }
        {
            const bool pad = gamepad.connected() && !editing, buttons = editing || (!pad && buttonsVisible()), faint = pad || tvClean();
            const float op = g_cfg.opacity / 100.0f;
            if (ovKey.saved && !editing) addQuad(QRectF(250, 6, 140, 28), shape("#Auto saved", 140, 28, false, false, false), 1);
            if (editing) addQuad(QRectF(150, 6, 340, 32), shape("#Drag the buttons.  Esc / menu = done", 340, 32, false, false, false), 1);
            if (!editing && !tvClean() && stickActive() && stickId >= 0) {
                addQuad(QRectF(sx - 56, sy - 56, 112, 112), shape("", 112, 112, true, false, false), op);
                addQuad(QRectF(kx - 26, ky - 26, 52, 52), shape("", 52, 52, true, true, false), op);
            }
            for (int i = 0; i < NTB; i++) {
                if (!buttons && !TBTN[i].fixed) continue;      // the menu button always shows, faint with a gamepad or on TV
                const int s = int(btnSize(i) + 0.5f); const bool pressed = !editing && TBTN[i].flag && (touchMask & TBTN[i].flag);
                addQuad(QRectF(g_cfg.bx[i] - s / 2.0f, g_cfg.by[i] - s / 2.0f, s, s), shape(QString::fromLatin1(TBTN[i].id), s, s, TBTN[i].round, pressed, editing && i == editSel), TBTN[i].fixed ? (faint ? 0.25f : qMin(1.0f, op + 0.2f)) : op);
            }
        }
        flushQuads(atlas);
    }

    E7Gamepad gamepad;
#ifdef Q_OS_SYMBIAN
    Sampler sampler;
#endif
    QTimer timer, loop;
    QElapsedTimer clock;
    bool started, active, glReady, touchSeen, editing, keyboardUsed, redraw;
    unsigned touchMask, held, tapped;
    qint64 postUs, hookUs, pendingAt; float gpuMs; bool pending; int savedAt;
    struct OvKey { int fps, flags, sel, saved; float sx, sy, kx, ky; unsigned mask; } ovKey; int ovCount;
    GLuint menuTex, prog, plainProg, aaProg, fbo, fboTex, fboDepth; int fboW, fboH;
    GLuint atlas; int atX, atY, atRow; GLuint quadBuf[4]; int ringAt;
    QHash<QString, QRectF> shapes; QVector<V> verts;
    QSet<int> heldKeys; QHash<int, unsigned> keyMap; QHash<int, Touch> touches;
    int stickId; float stickDx, stickDy, sx, sy, kx, ky;
    int editSel; QPointF dragOff;
    int page, sel, scroll, capAction, capSlot;
    bool menuDirty; int menuTouchId; bool menuDragged; float menuLastY, menuStartX, menuStartY;
    QImage menuImg; bool helpFromMenu;
    int slide, slidePolledAt, tv, tvPolledAt;      // HDMI cable: 1 in, 0 out, -1 unknown
    int fpsShown, perfAt, logAt; tz_stats_t perf0; qint64 worstUs, lastPic; double swapUs, overUs, runUs;
};

GameWidget *GameWidget::self;

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
#ifdef Q_OS_SYMBIAN
    User::SetFloatingPointMode(EFpModeRunFast);     // tiny numbers become 0 in hardware, as on the N64, instead of trapping
#endif
    e7brightness_init();        // fixed brightness while in front (common/e7brightness)
    e7input_allow_parallel();   // several keys at once (common/e7input)
    GameVolume volume; gameVolume = &volume;
    logLine("Tarzan " TARZAN_VERSION);
    QGLFormat fmt; fmt.setDepth(true); fmt.setAlpha(false); fmt.setDoubleBuffer(true); fmt.setSwapInterval(1);
    GameWidget w(fmt);
    w.clk().start(); w.showFullScreen(); w.setFocus();
    QTimer::singleShot(0, &w, SLOT(startGame()));
    QObject::connect(&app, SIGNAL(aboutToQuit()), &w, SLOT(stopGame()));
    const int rc = app.exec();
    w.stopGame();
    fflush(0);
#ifdef Q_OS_SYMBIAN
    RProcess().Terminate(rc);
#endif
    return rc;
}

#include "main.moc"
