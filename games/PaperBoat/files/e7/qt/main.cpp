/*
 * PaperBoat (Paper Mario 64) on the Nokia E7: Qt 4.7 frontend.
 *
 * Owns the fullscreen GLES2 surface, input and audio. The game (merged into
 * libpaperboat_e7.a) runs its render/service loop on this, the Qt main thread,
 * via paperboat_main(); the game logic and audio run on their own threads (the
 * port's nusys/libultra threads). libultraship's E7 backends (e7/gfx_e7.cpp,
 * e7/audio_e7.cpp) call back into the e7fe_* functions below to pump Qt
 * events, read keys, swap buffers and play sound.
 *
 * On top of the game frame: a touch overlay (floating stick + N64 buttons,
 * movable, mirrorable), rebindable QWERTY keys, an in-GL settings
 * menu (Menu / Esc / the hamburger button) with quality options, and the
 * keyboard bindings panel when the QWERTY slides open. HDMI TV out: the system
 * mirrors the screen; with the cable in, the touch buttons can hide and the
 * screen is kept from timing out. Settings: e7.ini next to the game data.
 */
#include "../../../../common/gamestartup/gamestartup.h"
#include <QApplication>
#include <QMessageBox>
#include <QGLWidget>
#include <QTimer>
#include <math.h>
#include <QElapsedTimer>
#include <cstdio>
#include <QKeyEvent>
#include <QKeySequence>
#include <QTouchEvent>
#include "e7pad_game.h"
#ifdef Q_OS_SYMBIAN
#include "e7pad_n64.h"
#endif
#include <QMouseEvent>
#include <QCloseEvent>
#include <QDir>
#include <QFileInfo>
#include <QDateTime>
#include <QLabel>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QAudioOutput>
#include <QAudioDeviceInfo>
#include <QIODevice>
#include <QByteArray>
#include <QMutex>
#include <QMutexLocker>
#include <QHash>
#include <QList>
#include <QQueue>
#include <QSet>
#include <string.h>
#include <qmath.h>
#include <unistd.h>
#include <GLES2/gl2.h>
#ifdef Q_OS_SYMBIAN
#include <e32property.h>
#include <accmonitor.h>
#endif

#include "../e7_frontend.h"
#include "e7vibra.h"

// PaperBoat's main() (src/port/Game.cpp, renamed by the E7 build)
extern "C++" int paperboat_main(int argc, char* argv[]);

void e7_backup_game_config();

// state of the slide-out QWERTY: 1 open, 0 closed, -1 unknown (HWRM grip status,
// flip status as the fallback; 1 = open, 2 = closed)
static int keyboardSlide() {
#ifdef Q_OS_SYMBIAN
    if (QFile::exists("noslide")) return -1;     // debugging switch (emulator)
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
/* audio: the game's audio thread queues s16 PCM; the Qt thread feeds the */
/* device (QAudioOutput isn't thread-safe)                                 */

class AudioSink {
public:
    AudioSink() : out(0), dev(0), inRate(32000), outRate(32000), deviceBytes(0), phase(0) { last[0] = last[1] = 0; }

    bool open(int rate) {
        QAudioFormat fmt;
        fmt.setFrequency(rate);
        fmt.setChannels(2);
        fmt.setSampleSize(16);
        fmt.setCodec("audio/pcm");
        fmt.setByteOrder(QAudioFormat::LittleEndian);
        fmt.setSampleType(QAudioFormat::SignedInt);

        QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
        if (!info.isFormatSupported(fmt)) {
            // DevSound does 48k/44.1k; resample linearly if the game's rate is refused
            fmt.setFrequency(48000);
            if (!info.isFormatSupported(fmt)) fmt = info.nearestFormat(fmt);
        }
        inRate = rate;
        outRate = fmt.frequency();
        out = new QAudioOutput(info, fmt);
        out->setBufferSize(outRate * 4 / 8);   // ~125 ms
        dev = out->start();
        if (!dev) { delete out; out = 0; return false; }
        return true;
    }

    // game audio thread
    void write(const char *buf, int len) {
        QMutexLocker lock(&mutex);
        if (!out) return;
        if (outRate == inRate) pending.append(buf, len);
        else resampleAppend(reinterpret_cast<const qint16 *>(buf), len / 4);
    }

    // game audio thread: in input-rate bytes, which is what the game reasons in
    int queuedBytes() {
        QMutexLocker lock(&mutex);
        const qint64 total = pending.size() + deviceBytes;
        return int(total * inRate / outRate);
    }

    // Qt thread
    void pump() {
        QMutexLocker lock(&mutex);
        if (!out) return;
        deviceBytes = qMax(0, out->bufferSize() - out->bytesFree());
        const int n = qMin(out->bytesFree(), pending.size()) & ~3;
        if (n <= 0) return;
        const qint64 written = dev->write(pending.constData(), n);
        if (written > 0) pending.remove(0, int(written));
    }

    void suspend() { QMutexLocker lock(&mutex); if (out) out->suspend(); }
    void resume()  { QMutexLocker lock(&mutex); if (out) out->resume(); }

    void close() {
        QMutexLocker lock(&mutex);
        if (out) { out->stop(); delete out; out = 0; dev = 0; }
        pending.clear();
    }

private:
    // linear interpolation, keeps the fractional position across calls. phase is
    // relative to in[0]; -1..0 interpolates from the previous call's last frame
    // (dropping that span instead clicked and ran fast at every block boundary)
    void resampleAppend(const qint16 *in, int frames) {
        if (frames <= 0) return;
        const double step = double(inRate) / outRate;
        int n = 0;
        for (double p = phase; p < frames - 1; p += step) n++;
        const int at = pending.size();
        pending.resize(at + n * 4);
        qint16 *o = reinterpret_cast<qint16 *>(pending.data() + at);
        for (int k = 0; k < n; k++, phase += step) {
            const int i = int(floor(phase));
            const double f = phase - i;
            const qint16 *a = i < 0 ? last : in + i * 2;
            const qint16 *b = in + (i + 1) * 2;
            for (int c = 0; c < 2; c++) *o++ = qint16(a[c] + (b[c] - a[c]) * f);
        }
        phase -= frames;
        if (phase < -1) phase = -1;
        last[0] = in[(frames - 1) * 2];
        last[1] = in[(frames - 1) * 2 + 1];
    }

    QMutex mutex;
    QAudioOutput *out;
    QIODevice *dev;
    QByteArray pending;
    int inRate, outRate;
    int deviceBytes;
    double phase;
    qint16 last[2];             // previous block's final frame, for resampleAppend
};

/* ---------------------------------------------------------------------- */
/* actions: what the player binds. Each one is sent to the game as the PC  */
/* set-1 scancode of PaperBoat's default keyboard mapping     */

enum {
    // PaperBoat's default keyboard mapping (libultraship ControllerDefaultMappings)
    SC_ESC = 0x01, SC_W = 0x11, SC_E = 0x12, SC_R = 0x13, SC_T = 0x14,
    SC_A = 0x1E, SC_S = 0x1F, SC_D = 0x20, SC_F = 0x21, SC_G = 0x22, SC_H = 0x23,
    SC_Z = 0x2C, SC_X = 0x2D, SC_C = 0x2E, SC_SPACE = 0x39,
    SC_UP = 0x148, SC_LEFT = 0x14B, SC_RIGHT = 0x14D, SC_DOWN = 0x150
};

struct ActionDef { const char *id; const char *title; int sc; int key1; int key2; };

// two key slots per action; defaults suit the E7 slide-out QWERTY: walk with
// the left hand (WASD) or the arrow keys, act with the right
static const ActionDef ACTIONS[] = {
    { "a",      "A (jump / talk)",     SC_X,     Qt::Key_K,      Qt::Key_Space },
    { "b",      "B (hammer / back)",   SC_C,     Qt::Key_J,      Qt::Key_Control },
    { "z",      "Z (spin dash)",       SC_Z,     Qt::Key_L,      Qt::Key_Shift },
    { "left",   "Stick left",          SC_A,     Qt::Key_A,      Qt::Key_Left },
    { "right",  "Stick right",         SC_D,     Qt::Key_D,      Qt::Key_Right },
    { "up",     "Stick up",            SC_W,     Qt::Key_W,      Qt::Key_Up },
    { "down",   "Stick down",          SC_S,     Qt::Key_S,      Qt::Key_Down },
    { "start",  "Start (menu)",        SC_SPACE, Qt::Key_Return, Qt::Key_P },
    { "cdown",  "C-Down (partner)",    SC_DOWN,  Qt::Key_N,      Qt::Key_M },
    { "cleft",  "C-Left (items)",      SC_LEFT,  Qt::Key_U,      0 },
    { "cright", "C-Right (partners)",  SC_RIGHT, Qt::Key_O,      0 },
    { "cup",    "C-Up (stats)",        SC_UP,    Qt::Key_I,      0 },
    { "r",      "R",                   SC_R,     Qt::Key_E,      0 },
    { "l",      "L",                   SC_E,     Qt::Key_Q,      0 },
    { "dup",    "D-Up",                SC_T,     Qt::Key_T,      0 },
    { "ddown",  "D-Down",              SC_G,     Qt::Key_G,      0 },
    { "dleft",  "D-Left",              SC_F,     Qt::Key_F,      0 },
    { "dright", "D-Right",             SC_H,     Qt::Key_H,      0 }
};
static const int NACT = int(sizeof(ACTIONS) / sizeof(ACTIONS[0]));
enum { A_A, A_B, A_Z, A_LEFT, A_RIGHT, A_UP, A_DOWN, A_START, A_CDOWN, A_CLEFT, A_CRIGHT, A_CUP };

struct TouchBtn {
    const char *id;       // also the icon id
    int action;           // -1: opens the menu
    float defX, defY;     // centre in the virtual 640x360 space (stick on the left)
    float size;           // diameter, virtual pixels
    bool  fixed;          // not draggable, always opaque
};

// N64 layout: big A, B down-left of it, C-down above-left (partner ability),
// Z above A; C-left/C-right (item / partner menus) and Start along the top
static const TouchBtn TBTN[] = {
    { "A",      A_A,      566, 280, 100, false },
    { "B",      A_B,      460, 316,  72, false },
    { "CDOWN",  A_CDOWN,  466, 222,  66, false },
    { "Z",      A_Z,      572, 176,  66, false },
    { "CLEFT",  A_CLEFT,  444,  44,  50, false },
    { "CRIGHT", A_CRIGHT, 508,  44,  50, false },
    { "START",  A_START,  596,  44,  52, false },
    { "GEAR",   -1,        40,  40,  48, true  }
};
static const int NTB = int(sizeof(TBTN) / sizeof(TBTN[0]));

enum { AA_OFF = 0, AA_FXAA, AA_SSAA };

struct Config {
    int key[NACT][2];
    int touchMode;          // 0 off, 1 auto (buttons hidden while the keyboard is used), 2 always,
                            // 3 hidden (stick + buttons work, only the menu gear is drawn)
    int tvHide;             // 1: while an HDMI cable is in, act like touch mode "hidden"
    int opacity;            // 20..100
    int size;               // 60..140 %
    int swap;               // 0: stick left, buttons right; 1: mirrored
    float bx[NTB], by[NTB]; // button centres (unmirrored layout)
    int res;                // 3D resolution: 0 640x360, 1 480x270, 2 320x180
    int aa;                 // AA_OFF, AA_FXAA (post-process), AA_SSAA (1.5x supersampling)
    int texFilter;          // 0 N64 three-point, 1 smooth (bilinear), 2 pixelated
    int fps;                // 30 or 60 (interpolated)
    int vibra;              // 1: phone vibration (the game's rumble)
    int vibraStrength;      // 10..100 %
    int perf;               // 1: perf meter (CPU/GPU ms per frame on screen + perf.log)

    Config() { reset(); }

    void resetKeys() {
        for (int i = 0; i < NACT; i++) { key[i][0] = ACTIONS[i].key1; key[i][1] = ACTIONS[i].key2; }
    }
    void resetLayout() {
        for (int i = 0; i < NTB; i++) { bx[i] = TBTN[i].defX; by[i] = TBTN[i].defY; }
        size = 100; opacity = 70;
    }
    void reset() {
        resetKeys(); resetLayout();
        touchMode = 1; swap = 0; tvHide = 1;
        res = 0; aa = AA_FXAA; texFilter = 0; fps = 30; perf = 0;
        vibra = 1; vibraStrength = E7VIBRA_DEFAULT_STRENGTH;
    }

    void load(const QString &file) {
        QSettings s(file, QSettings::IniFormat);
        for (int i = 0; i < NACT; i++)
            for (int j = 0; j < 2; j++)
                key[i][j] = s.value(QString("keys/%1_%2").arg(ACTIONS[i].id).arg(j), key[i][j]).toInt();
        touchMode = qBound(0, s.value("touch/mode", touchMode).toInt(), 3);
        tvHide    = s.value("touch/tv_hide", tvHide).toInt() ? 1 : 0;
        opacity   = qBound(20, s.value("touch/opacity", opacity).toInt(), 100);
        size      = qBound(60, s.value("touch/size", size).toInt(), 140);
        swap      = s.value("touch/swap", swap).toInt() ? 1 : 0;
        for (int i = 0; i < NTB; i++) {
            bx[i] = s.value(QString("layout/%1_x").arg(TBTN[i].id), bx[i]).toDouble();
            by[i] = s.value(QString("layout/%1_y").arg(TBTN[i].id), by[i]).toDouble();
        }
        res        = qBound(0, s.value("video/res", res).toInt(), 2);
        aa         = qBound(int(AA_OFF), s.value("video/aa", aa).toInt(), int(AA_SSAA));
        texFilter  = qBound(0, s.value("video/tex_filter", texFilter).toInt(), 2);
        fps        = s.value("video/fps", fps).toInt() == 60 ? 60 : 30;
        perf       = s.value("debug/perf", perf).toInt() ? 1 : 0;
        vibra      = s.value("vibra/on", vibra).toInt() ? 1 : 0;
        vibraStrength = qBound(10, s.value("vibra/strength", vibraStrength).toInt() / 10 * 10, 100);
    }
    void save(const QString &file) const {
        QSettings s(file, QSettings::IniFormat);
        for (int i = 0; i < NACT; i++)
            for (int j = 0; j < 2; j++)
                s.setValue(QString("keys/%1_%2").arg(ACTIONS[i].id).arg(j), key[i][j]);
        s.setValue("touch/mode", touchMode);
        s.setValue("touch/opacity", opacity);
        s.setValue("touch/size", size);
        s.setValue("touch/swap", swap);
        s.setValue("touch/tv_hide", tvHide);
        for (int i = 0; i < NTB; i++) {
            s.setValue(QString("layout/%1_x").arg(TBTN[i].id), bx[i]);
            s.setValue(QString("layout/%1_y").arg(TBTN[i].id), by[i]);
        }
        s.setValue("video/res", res);
        s.setValue("video/aa", aa);
        s.setValue("video/tex_filter", texFilter);
        s.setValue("video/fps", fps);
        s.setValue("debug/perf", perf);
        s.setValue("vibra/on", vibra);
        s.setValue("vibra/strength", vibraStrength);
        s.sync();
    }

    float resMul() const {
        static const float R[3] = { 1.0f, 0.75f, 0.5f };
        return R[res] * (aa == AA_SSAA ? 1.5f : 1.0f);
    }
};

static Config g_cfg;
static QString g_cfgFile;

static QString keyName(int k) {
    if (!k) return QString("-");
    switch (k) {
    case Qt::Key_Control: return "Ctrl";
    case Qt::Key_Shift:   return "Shift";
    case Qt::Key_Alt:     return "Alt";
    case Qt::Key_Return:  return "Enter";
    case Qt::Key_Enter:   return "Enter";
    case Qt::Key_Space:   return "Space";
    case Qt::Key_Up:      return "Up";
    case Qt::Key_Down:    return "Down";
    case Qt::Key_Left:    return "Left";
    case Qt::Key_Right:   return "Right";
    default: break;
    }
    const QString n = QKeySequence(k).toString();
    return n.isEmpty() ? QString("#%1").arg(k) : n;
}

// the last game input came from the keyboard: the game's button prompts show
// the bound keys (e7fe_button_label) instead of the N64 buttons
static bool g_showKeys;

/* ---------------------------------------------------------------------- */
/* key events to the game, refcounted: touch and keys can hold the same    */

struct KeyEvent { int sc; bool down; };
static QQueue<KeyEvent> g_keyQueue;
static QHash<int, int> g_keyRefs;

static void pressKey(int sc, bool down) {
    int &n = g_keyRefs[sc];
    if (down) {
        if (n++ == 0) { KeyEvent e = { sc, true }; g_keyQueue.enqueue(e); }
    } else if (n > 0) {
        if (--n == 0) { KeyEvent e = { sc, false }; g_keyQueue.enqueue(e); }
    }
}

static const char *scName(int sc) {
    for (int i = 0; i < NACT; i++)
        if (ACTIONS[i].sc == sc) return ACTIONS[i].title;
    return sc == SC_ESC ? "Esc" : "?";
}

/* ---------------------------------------------------------------------- */
/* GL helpers                                                              */

static const char *VS =
    "attribute vec2 pos; attribute vec2 uv; uniform vec2 scale; varying vec2 v;\n"
    "void main(){ v = uv; gl_Position = vec4(pos.x*scale.x-1.0, 1.0-pos.y*scale.y, 0.0, 1.0); }\n";
static const char *FS =
    "precision mediump float; varying vec2 v; uniform sampler2D tex; uniform float alpha;\n"
    "void main(){ vec4 c = texture2D(tex, v); gl_FragColor = vec4(c.rgb, c.a*alpha); }\n";

// FXAA ("FXAA 3.11 console"-style reduced filter): 4 diagonal taps + centre
// find the edge direction, 4 taps along it blend; 9 fetches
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

/* ---------------------------------------------------------------------- */
/* the game widget                                                         */

// menu pages (drawn into the GL surface: a native dialog kills the EGL context)
enum { PAGE_NONE = 0, PAGE_MAIN, PAGE_KEYS, PAGE_CAPTURE, PAGE_HELP };
enum { M_RESUME, M_TOUCH, M_OPACITY, M_SIZE, M_MOVE, M_SWAP, M_TV, M_KEYS, M_HELP,
       M_RES, M_AA, M_FILTER, M_FPS, M_PERF, M_VIBRA, M_VIBSTR, M_QUIT, M_COUNT };

static QString dataDir();

class GameWidget;
static GameWidget *g_widget = 0;
static AudioSink *g_audio = 0;
static bool g_running = true;

class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), gamepad(e7pad::TiltSteering), started(false), active(true), glReady(false), touchSeen(false),
          editing(false), keyboardUsed(false), qualityDirty(true), frames(0),
          prog(0), uAlpha(0), fxaaProg(0), uFxaaRcp(0), frameTex(0), frameTexW(0), frameTexH(0), menuTex(0),
          stickId(-1), sx(0), sy(0), kx(0), ky(0), editSel(-1),
          page(PAGE_NONE), sel(0), scroll(0), capAction(0), capSlot(0), menuDirty(true),
          menuTouchId(-1), menuDragged(false), menuLastY(0), menuStartX(0), menuStartY(0),
          helpFromMenu(false), slide(-1), slidePolledAt(-1000), tv(-1), tvPolledAt(-10000),
          perfLast(0), perfSkip(true), perfTexDirty(true), perfN(0), perfWork(0), perfGpu(0), perfSwap(0),
          perfWall(0), perfMaxWork(0), perfMaxGpu(0), perfTex(0), perfLog(0) {
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        for (int i = 0; i < 4; i++) stickKey[i] = false;
        clock.start();
    }

    bool isActive() const { return active; }

    // end of a game frame: post-process, overlay, swap; the menu runs here
    // (the game loop is blocked while it is open, i.e. paused)
    void presentFrame() {
        if (page == PAGE_NONE && active) e7vibra_tick(); else e7vibra_stop();
        const double t0 = e7_now_ms();
        if (++frames == 300) e7_backup_game_config();   // started fine: keep its config
        if (qualityDirty) {
            qualityDirty = false;
            e7g_apply_quality(g_cfg.resMul(), g_cfg.texFilter, g_cfg.fps);
        }
        pollSlide();
        pollTv();
        e7_gl_foreign_begin();
        if (!glReady) initGL();
        beginDraw();
        if (page != PAGE_NONE) {
            grabFrame();                 // the backdrop of the menu
            e7_gl_foreign_end();
            runMenu();
            perfLast = e7_now_ms();
            perfSkip = true;             // this frame's time is the menu's
            return;
        }
        if (g_cfg.aa == AA_FXAA && fxaaProg) {
            grabFrame();
            glUseProgram(fxaaProg);
            glUniform2f(uFxaaRcp, 1.0f / frameTexW, 1.0f / frameTexH);
            quadUV(0, 0, 640, 360, 0, 1, 1, 0);      // the copy is bottom-up
            glUseProgram(prog);
        }
        drawOverlay();
        if (g_cfg.perf) drawPerf();
        endDraw();
        e7_gl_foreign_end();
        if (!g_cfg.perf) {
            swapBuffers();
            perfSkip = true;
            return;
        }
        // perf meter: drain the GPU before the swap so its time is measurable
        // (this serialises CPU and GPU: the meter itself costs some fps)
        const double t1 = e7_now_ms();
        glFinish();
        const double t2 = e7_now_ms();
        swapBuffers();
        const double t3 = e7_now_ms();
        perfFrame(t0, t1, t2, t3);
    }

    /* ---- perf meter ---- */
    void perfFrame(double t0, double t1, double t2, double t3) {
        if (!perfSkip) {
            const float work = qMax(0.0f, float(t0 - perfLast) - e7_pace_sleep_ms) + float(t1 - t0);
            const float gpu = float(t2 - t1), swp = float(t3 - t2);
            perfN++;
            perfWork += work; perfGpu += gpu; perfSwap += swp; perfWall += float(t3 - perfLast);
            perfMaxWork = qMax(perfMaxWork, work); perfMaxGpu = qMax(perfMaxGpu, gpu);
            if (perfN == 30) {
                const float n = perfN;
                const float fps = perfWall > 0 ? 1000.0f * n / perfWall : 0;
                perfText = QString("%1 fps  CPU %2  GPU %3  swap %4 ms")
                               .arg(fps, 0, 'f', 1).arg(perfWork / n, 0, 'f', 1)
                               .arg(perfGpu / n, 0, 'f', 1).arg(perfSwap / n, 0, 'f', 1);
                perfTexDirty = true;
                if (!perfLog) perfLog = fopen((dataDir() + "/perf.log").toLocal8Bit().constData(), "a");
                if (perfLog) {
                    fprintf(perfLog, "res %d aa %d fps %.1f cpu %.1f (max %.1f) gpu %.1f (max %.1f) swap %.1f\n",
                            g_cfg.res, g_cfg.aa, fps, perfWork / n, perfMaxWork,
                            perfGpu / n, perfMaxGpu, perfSwap / n);
                    fflush(perfLog);
                }
                perfN = 0;
                perfWork = perfGpu = perfSwap = perfWall = perfMaxWork = perfMaxGpu = 0;
            }
        }
        perfSkip = false;
        perfLast = t3;
    }

    void drawPerf() {
        if (!perfTex) {
            glGenTextures(1, &perfTex);
            glBindTexture(GL_TEXTURE_2D, perfTex);
            setTexParams(GL_LINEAR);
            perfTexDirty = true;
        }
        if (perfTexDirty) {
            QImage img(320, 20, QImage::Format_ARGB32_Premultiplied);
            img.fill(0);
            QPainter p(&img);
            p.fillRect(0, 0, 320, 20, QColor(0, 0, 0, 170));
            QFont f = p.font();
            f.setPixelSize(13);
            f.setBold(true);
            p.setFont(f);
            p.setPen(QColor(255, 255, 120));
            p.drawText(QRect(4, 0, 316, 20), Qt::AlignVCenter | Qt::AlignLeft,
                       perfText.isEmpty() ? QString("perf meter: measuring...") : perfText);
            p.end();
            const QImage gl = QGLWidget::convertToGLFormat(img.convertToFormat(QImage::Format_ARGB32)).mirrored(false, true);
            glBindTexture(GL_TEXTURE_2D, perfTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 320, 20, 0, GL_RGBA, GL_UNSIGNED_BYTE, gl.constBits());
            perfTexDirty = false;
        }
        glEnable(GL_BLEND);
        glUniform1f(uAlpha, 1.0f);
        quadTex(perfTex, 0, 0, 320, 20, false);
        glDisable(GL_BLEND);
    }

    void pollPad() {
        const bool wasConnected = gamepad.connected();
        const e7pad_state &pad = gamepad.sample();
        e7N64Tilt.update(gamepad, active && page == PAGE_NONE && !editing && !QApplication::activeModalWidget());
        if (pad.connected && !wasConnected && page == PAGE_NONE && !editing) releaseAll();
    }

public slots:
    void startGame() {
        GameStartup::write("PaperBoat", "Entering game startup");
        if (started) return;
        started = true;
        makeCurrent();
        static char arg0[] = "PaperBoat";
        static char *argv[] = { arg0, 0 };
        gamepad.start();
        paperboat_main(1, argv);
        gamepad.stop();
        g_cfg.save(g_cfgFile);
        qApp->quit();
    }

protected:
    // the game draws everything; keep Qt from painting over it
    void initializeGL() { }
    void resizeGL(int, int) { }
    void paintGL() { }
    void paintEvent(QPaintEvent *) { }

    void closeEvent(QCloseEvent *e) { g_running = false; g_cfg.save(g_cfgFile); e->accept(); }

    bool event(QEvent *e) {
        switch (e->type()) {
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd: {
            QTouchEvent *te = static_cast<QTouchEvent *>(e);
            touchSeen = true;       // Qt also synthesizes mouse events from touches: ignore those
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
        case QEvent::WindowActivate:
        case QEvent::ApplicationActivate:
            setActive(true);
            break;
        case QEvent::WindowDeactivate:
        case QEvent::ApplicationDeactivate:
            setActive(false);
            break;
        default:
            break;
        }
        return QGLWidget::event(e);
    }

    // single-touch fallback (EKA2L1); id 100 never collides with real touches
    void mousePressEvent(QMouseEvent *e)   { if (!touchSeen) touchDown(100, e->x(), e->y()); }
    void mouseMoveEvent(QMouseEvent *e)    { if (!touchSeen) touchMove(100, e->x(), e->y()); }
    void mouseReleaseEvent(QMouseEvent *)  { if (!touchSeen) touchUp(100); }

    static bool isMenuKey(int k) {
        return k == Qt::Key_Escape || k == Qt::Key_Back || k == Qt::Key_Menu ||
               k == Qt::Key_Context1 || k == Qt::Key_F1;
    }

    // the keypad/emulator Enter is the QWERTY Return
    static int normKey(int k) { return k == Qt::Key_Enter ? Qt::Key_Return : k; }

    void keyPressEvent(QKeyEvent *e) {
        const int k = normKey(e->key());
        if (page != PAGE_NONE) { menuKey(k); e->accept(); return; }
        if (e->isAutoRepeat()) { e->accept(); return; }
        if (isMenuKey(k)) {
            if (editing) endEdit(); else openMenu();
            e->accept();
            return;
        }
        if (g_cfg.touchMode == 1) keyboardUsed = true;
        g_showKeys = true;
        if (!heldKeys.contains(k)) {
            QList<int> scs;
            for (int i = 0; i < NACT; i++)
                if (g_cfg.key[i][0] == k || g_cfg.key[i][1] == k) scs << ACTIONS[i].sc;
            foreach (int sc, scs) pressKey(sc, true);
            heldKeys.insert(k, scs);
        }
        e->accept();
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) { e->accept(); return; }
        QHash<int, QList<int> >::iterator it = heldKeys.find(normKey(e->key()));
        if (it != heldKeys.end()) {
            foreach (int sc, it.value()) pressKey(sc, false);
            heldKeys.erase(it);
        }
        e->accept();
    }

private:
    /* ---- lifecycle ---- */
    E7Gamepad gamepad;

    void setActive(bool on) {
        if (on == active) return;
        active = on;
        if (!active) e7N64Tilt.update(gamepad, false);
        if (on) {
            if (g_audio && page == PAGE_NONE) g_audio->resume();
        } else {
            releaseAll();
            e7vibra_stop();
            if (g_audio) g_audio->suspend();
            g_cfg.save(g_cfgFile);       // Symbian may close a background app at any time
            e7_backup_game_config();
        }
    }

    void releaseAll() {
        for (QHash<int, QList<int> >::const_iterator it = heldKeys.constBegin(); it != heldKeys.constEnd(); ++it)
            foreach (int sc, it.value()) pressKey(sc, false);
        heldKeys.clear();
        foreach (int id, touches.keys()) touchUp(id);
        touches.clear();
        stickId = -1;
        setStick(0, 0);
        foreach (int sc, g_keyRefs.keys())
            if (g_keyRefs.value(sc) > 0) { g_keyRefs[sc] = 1; pressKey(sc, false); }
    }

    void pollSlide() {
        const int now = int(clock.elapsed());
        if (now - slidePolledAt < 500) return;
        slidePolledAt = now;
        const int s = keyboardSlide();
        if (s < 0 || s == slide) return;
        const bool opened = (slide == 0 && s == 1);
        slide = s;
        keyboardUsed = (s == 1);            // "Auto" touch buttons follow the slide
        if (opened && page == PAGE_NONE && !editing) openMenu(PAGE_HELP);   // show the bindings
    }

    // the cable is looked for every few seconds and when the settings menu
    // opens (an accessory-server round trip: kept rare)
    void pollTv(bool now_ = false) {
        const int now = int(clock.elapsed());
        if (!now_ && now - tvPolledAt < 4000) return;
        tvPolledAt = now;
        const int t = hdmiConnected();
        if (t != tv) { tv = t; menuDirty = true; }
        if (tv == 1) keepScreenOn();
    }

    /* ---- menu ---- */
    void openMenu(int pg = PAGE_MAIN) {
        releaseAll();
        e7vibra_stop();
        page = pg;
        pollTv(true);
        helpFromMenu = false;
        sel = 0;
        menuDirty = true;
        if (g_audio) g_audio->suspend();
    }

    void closeMenu() {
        page = PAGE_NONE;
        g_cfg.save(g_cfgFile);
        e7_backup_game_config();
        qualityDirty = true;
        if (g_audio) g_audio->resume();
    }

    // called from presentFrame with the frame grabbed: blocks (the game is
    // paused) until the menu is closed
    void runMenu() {
        menuDirty = true;
        while (page != PAGE_NONE && g_running) {
            if (menuDirty) presentMenu();
            QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
        }
        if (g_running && editing) {
            // "Move touch buttons" closed the menu: show the frame + the layout
            e7_gl_foreign_begin();
            beginDraw();
            quadTex(frameTex, 0, 0, 640, 360, true);
            drawOverlay();
            endDraw();
            e7_gl_foreign_end();
            swapBuffers();
        }
    }

    QString mainLabel(int i) const {
        static const char *tm[] = { "Off", "Auto", "Always", "Hidden" };
        static const char *res[] = { "640x360 (native)", "480x270", "320x180" };
        static const char *aa[] = { "Off", "Fast (FXAA)", "Supersample 1.5x" };
        static const char *flt[] = { "N64 (3-point)", "Smooth", "Pixelated" };
        switch (i) {
        case M_RESUME:  return "Resume";
        case M_TOUCH:   return QString("Touch buttons: %1").arg(tm[g_cfg.touchMode]);
        case M_OPACITY: return QString("Touch opacity: %1%").arg(g_cfg.opacity);
        case M_SIZE:    return QString("Touch size: %1%").arg(g_cfg.size);
        case M_MOVE:    return "Move touch buttons";
        case M_TV:      return QString("On TV%1: %2").arg(tv == 1 ? " (on)" : "")
                                                     .arg(g_cfg.tvHide ? "Hide buttons" : "Show buttons");
        case M_SWAP:    return g_cfg.swap ? "Stick right / Buttons left" : "Stick left / Buttons right";
        case M_KEYS:    return "Key bindings";
        case M_HELP:    return "Show keyboard controls";
        case M_RES:     return QString("Resolution: %1").arg(res[g_cfg.res]);
        case M_AA:      return QString("Anti-aliasing: %1").arg(aa[g_cfg.aa]);
        case M_FILTER:  return QString("Textures: %1").arg(flt[g_cfg.texFilter]);
        case M_FPS:     return QString("Frame rate: %1").arg(g_cfg.fps == 60 ? "60 (interpolated)" : "30");
        case M_PERF:    return QString("Perf meter: %1").arg(g_cfg.perf ? "On" : "Off");
        case M_VIBRA:   return QString("Vibration: %1").arg(g_cfg.vibra ? "On" : "Off");
        case M_VIBSTR:  return QString("Vibration strength: %1%").arg(g_cfg.vibraStrength);
        case M_QUIT:    return "Quit game";
        }
        return QString();
    }

    void mainAdjust(int i, int dir) {          // dir: +1 / -1 (taps use +1)
        switch (i) {
        case M_TOUCH:   g_cfg.touchMode = (g_cfg.touchMode + dir + 4) % 4; break;
        case M_TV:      g_cfg.tvHide ^= 1; break;
        case M_OPACITY: g_cfg.opacity += dir * 10; if (g_cfg.opacity > 100) g_cfg.opacity = 20; if (g_cfg.opacity < 20) g_cfg.opacity = 100; break;
        case M_SIZE:    g_cfg.size += dir * 10; if (g_cfg.size > 140) g_cfg.size = 60; if (g_cfg.size < 60) g_cfg.size = 140; break;
        case M_SWAP:    g_cfg.swap ^= 1; break;
        case M_RES:     g_cfg.res = (g_cfg.res + dir + 3) % 3; break;
        case M_AA:      g_cfg.aa = (g_cfg.aa + dir + 3) % 3; break;
        case M_FILTER:  g_cfg.texFilter = (g_cfg.texFilter + dir + 3) % 3; break;
        case M_FPS:     g_cfg.fps = g_cfg.fps == 60 ? 30 : 60; break;
        case M_PERF:    g_cfg.perf ^= 1; break;
        case M_VIBRA:   g_cfg.vibra ^= 1;
                        e7vibra_config(g_cfg.vibra, g_cfg.vibraStrength); e7vibra_preview(); break;
        case M_VIBSTR:  g_cfg.vibraStrength += dir * 10;
                        if (g_cfg.vibraStrength > 100) g_cfg.vibraStrength = 10;
                        if (g_cfg.vibraStrength < 10) g_cfg.vibraStrength = 100;
                        e7vibra_config(g_cfg.vibra, g_cfg.vibraStrength); e7vibra_preview(); break;
        }
        menuDirty = true;
    }

    void mainActivate(int i) {
        switch (i) {
        case M_RESUME: closeMenu(); break;
        case M_MOVE:   editing = true; editSel = -1; closeMenu(); break;
        case M_KEYS:   page = PAGE_KEYS; sel = 0; scroll = 0; menuDirty = true; break;
        case M_HELP:   page = PAGE_HELP; helpFromMenu = true; menuDirty = true; break;
        case M_QUIT:   g_cfg.save(g_cfgFile); g_running = false; page = PAGE_NONE; break;
        default:       mainAdjust(i, 1); break;
        }
    }

    // geometry of the pages (virtual 640x360)
    enum { ROW_H = 36, KEYS_TOP = 44, KEYS_VISIBLE = 8 };
    QRect mainCell(int i) const { return QRect(10 + (i % 2) * 315, 22 + (i / 2) * 37, 305, 34); }
    QRect keysSlot(int row, int slot) const { return QRect(340 + slot * 150, KEYS_TOP + row * ROW_H - scroll + 2, 140, ROW_H - 4); }
    int keysMaxScroll() const { return qMax(0, NACT * ROW_H - KEYS_VISIBLE * ROW_H); }
    QRect backBtn() const { return QRect(10, 4, 150, 36); }
    QRect defBtn()  const { return QRect(480, 4, 150, 36); }
    QRect helpPanel()   const { return QRect(16, 6, 608, 348); }
    QRect helpEditBtn() const { return QRect(40, 304, 260, 40); }
    QRect helpOkBtn()   const { return QRect(340, 304, 260, 40); }

    void closeHelp() {
        if (helpFromMenu) { page = PAGE_MAIN; sel = M_HELP; menuDirty = true; }
        else closeMenu();
    }
    void helpToKeys() { page = PAGE_KEYS; sel = 0; scroll = 0; menuDirty = true; }

    void menuKey(int k) {
        if (page == PAGE_HELP) {        // any key continues; Backspace jumps to rebinding
            if (k == Qt::Key_Backspace) helpToKeys(); else closeHelp();
            return;
        }
        if (page == PAGE_CAPTURE) {
            if (isMenuKey(k) || k == Qt::Key_Context2) { page = PAGE_KEYS; menuDirty = true; return; }
            const int key = (k == Qt::Key_Backspace) ? 0 : k;
            if (key > 0)   // a key belongs to one slot only
                for (int i = 0; i < NACT; i++)
                    for (int j = 0; j < 2; j++)
                        if (g_cfg.key[i][j] == key) g_cfg.key[i][j] = 0;
            g_cfg.key[capAction][capSlot] = key;
            page = PAGE_KEYS;
            menuDirty = true;
            return;
        }
        const bool back = isMenuKey(k);
        const bool ok = (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Space || k == Qt::Key_Select);
        if (page == PAGE_MAIN) {
            if (back) { closeMenu(); return; }
            if (k == Qt::Key_Up)    sel = (sel + M_COUNT - 2) % M_COUNT;
            if (k == Qt::Key_Down)  sel = (sel + 2) % M_COUNT;
            if (k == Qt::Key_Left)  { if (sel % 2) sel--; else mainAdjust(sel, -1); }
            if (k == Qt::Key_Right) { if (!(sel % 2) && sel + 1 < M_COUNT) sel++; else mainAdjust(sel, 1); }
            if (ok) mainActivate(sel);
            menuDirty = true;
        } else if (page == PAGE_KEYS) {
            // sel = action * 2 + slot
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

    void renderMenu(QImage &img) {
        img = QImage(640, 360, QImage::Format_ARGB32_Premultiplied);
        img.fill(0);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.fillRect(0, 0, 640, 360, QColor(8, 8, 14, 215));
        QFont f = p.font();
        f.setPixelSize(17);
        f.setBold(true);
        p.setFont(f);
        const QColor face(52, 58, 74, 235), hot(210, 120, 30, 240), line(255, 255, 255, 120);
        const QColor gold(255, 210, 140);

        if (page == PAGE_HELP) {
            const QRect pr = helpPanel();
            p.setPen(QPen(gold, 2));
            p.setBrush(QColor(22, 26, 36, 240));
            p.drawRoundedRect(pr, 12, 12);
            p.setPen(gold);
            p.drawText(QRect(pr.x(), pr.y() + 4, pr.width(), 26), Qt::AlignCenter, "Keyboard controls");
            QFont fs = f; fs.setPixelSize(14); fs.setBold(false);
            const int rows = (NACT + 1) / 2, top = pr.y() + 34, rh = 37;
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
            p.setPen(QPen(gold, 2)); p.setBrush(hot);
            p.drawRoundedRect(helpOkBtn(), 8, 8);
            p.setPen(QColor(255, 255, 255));
            p.drawText(helpEditBtn(), Qt::AlignCenter, "Change keys (Backspace)");
            p.drawText(helpOkBtn(), Qt::AlignCenter, "Play (any key)");
        } else if (page == PAGE_MAIN) {
            QFont fs = f; fs.setPixelSize(13); fs.setBold(false);
            p.setFont(fs);
            p.setPen(QColor(200, 205, 215));
            p.drawText(QRect(0, 2, 640, 18), Qt::AlignCenter, "PaperBoat  -  paused");
            p.setFont(f);
            for (int i = 0; i < M_COUNT; i++) {
                const QRect r = mainCell(i);
                p.setPen(QPen(i == sel ? gold : line, 2));
                p.setBrush(i == sel ? hot : face);
                p.drawRoundedRect(r, 8, 8);
                p.setPen(QColor(255, 255, 255));
                p.drawText(r, Qt::AlignCenter, mainLabel(i));
            }
        } else if (page == PAGE_KEYS || page == PAGE_CAPTURE) {
            p.setPen(QPen(line, 2)); p.setBrush(face);
            p.drawRoundedRect(backBtn(), 8, 8);
            p.drawRoundedRect(defBtn(), 8, 8);
            p.setPen(QColor(255, 255, 255));
            p.drawText(backBtn(), Qt::AlignCenter, "< Back");
            p.drawText(defBtn(), Qt::AlignCenter, "Defaults");
            p.drawText(QRect(170, 4, 300, 36), Qt::AlignCenter, "Tap a key slot to rebind");
            p.setClipRect(0, KEYS_TOP, 640, KEYS_VISIBLE * ROW_H + 4);
            for (int r = 0; r < NACT; r++) {
                const int y = KEYS_TOP + r * ROW_H - scroll;
                if (y + ROW_H < KEYS_TOP || y > KEYS_TOP + KEYS_VISIBLE * ROW_H) continue;
                p.setPen(QColor(255, 255, 255));
                p.drawText(QRect(16, y, 310, ROW_H), Qt::AlignVCenter | Qt::AlignLeft, ACTIONS[r].title);
                for (int sl = 0; sl < 2; sl++) {
                    const QRect b = keysSlot(r, sl);
                    const bool hi = (sel == r * 2 + sl);
                    p.setPen(QPen(hi ? gold : line, 2));
                    p.setBrush(hi ? hot : face);
                    p.drawRoundedRect(b, 6, 6);
                    p.setPen(QColor(255, 255, 255));
                    p.drawText(b, Qt::AlignCenter, keyName(g_cfg.key[r][sl]));
                }
            }
            p.setClipping(false);
            if (keysMaxScroll() > 0) {                              // scroll bar
                const int th = KEYS_VISIBLE * ROW_H;
                const int bh = th * KEYS_VISIBLE / NACT;
                const int by = KEYS_TOP + (th - bh) * scroll / keysMaxScroll();
                p.setPen(Qt::NoPen); p.setBrush(QColor(255, 255, 255, 120));
                p.drawRoundedRect(QRect(630, by, 6, bh), 3, 3);
            }
            if (page == PAGE_CAPTURE) {
                p.fillRect(0, 0, 640, 360, QColor(0, 0, 0, 170));
                p.setPen(QPen(gold, 2)); p.setBrush(QColor(30, 34, 46, 245));
                p.drawRoundedRect(QRect(90, 100, 460, 160), 12, 12);
                p.setPen(QColor(255, 255, 255));
                p.drawText(QRect(90, 110, 460, 70), Qt::AlignCenter,
                           QString("Press a key for\n%1 (%2)").arg(ACTIONS[capAction].title).arg(capSlot + 1));
                f.setPixelSize(14); f.setBold(false); p.setFont(f);
                p.drawText(QRect(90, 190, 460, 60), Qt::AlignCenter, "Backspace: clear     Menu / Esc: cancel\n(tap anywhere to cancel)");
            }
        }
        p.end();
    }

    void presentMenu() {
        QImage img;
        renderMenu(img);
        const QImage gl = QGLWidget::convertToGLFormat(img.convertToFormat(QImage::Format_ARGB32)).mirrored(false, true);
        e7_gl_foreign_begin();
        beginDraw();
        glBindTexture(GL_TEXTURE_2D, menuTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 640, 360, 0, GL_RGBA, GL_UNSIGNED_BYTE, gl.constBits());
        quadTex(frameTex, 0, 0, 640, 360, true);
        glEnable(GL_BLEND);
        quadTex(menuTex, 0, 0, 640, 360, false);
        glDisable(GL_BLEND);
        endDraw();
        e7_gl_foreign_end();
        swapBuffers();
        menuDirty = false;
    }

    /* ---- geometry in the virtual 640x360 space ---- */
    // the buttons take touches...
    bool buttonsVisible() const {
        if (g_cfg.touchMode == 0) return false;
        if (g_cfg.touchMode == 1 && (keyboardUsed || slide == 1)) return false;
        return true;
    }
    // ...and are drawn (hidden: only the menu gear, so a touch-only player can open the menu)
    bool buttonsHidden() const { return g_cfg.touchMode == 3 || (tv == 1 && g_cfg.tvHide); }
    bool stickActive() const { return g_cfg.touchMode != 0; }
    bool stickHalf(float x) const { return (x < 320) != (g_cfg.swap != 0); }

    float btnSize(int i) const { return TBTN[i].size * g_cfg.size / 100.0f; }
    // mirrored layout: everything flips, the menu button included (it would
    // sit under Start otherwise)
    float btnX(int i) const { return g_cfg.swap ? 640 - g_cfg.bx[i] : g_cfg.bx[i]; }
    float btnY(int i) const { return g_cfg.by[i]; }

    QPointF toVirtual(float x, float y) const { return QPointF(x * 640.0 / width(), y * 360.0 / height()); }

    int hitButton(const QPointF &p) const {
        for (int i = NTB - 1; i >= 0; i--) {
            const float r = btnSize(i) / 2 + 8;
            const float dx = p.x() - btnX(i), dy = p.y() - btnY(i);
            if (dx * dx + dy * dy <= r * r) return i;
        }
        return -1;
    }

    /* ---- touch ---- */
    struct Touch { int role; int btn; };    // 0 stick, 1 button, 2 edit drag

    // 8-way digital stick (the game reads the keys as full deflection): a dead
    // zone, then the nearest of 8 directions (45-degree sectors)
    void setStick(float dx, float dy) {
        const float T = 0.28f * 64;
        bool want[4] = { false, false, false, false };
        if (dx * dx + dy * dy > T * T) {
            const float ax = qAbs(dx), ay = qAbs(dy);
            const bool diag = ax > 0.414f * ay && ay > 0.414f * ax;   // tan(22.5)
            const bool horiz = diag || ax >= ay, vert = diag || ay > ax;
            want[0] = horiz && dx < 0; want[1] = horiz && dx > 0;
            want[2] = vert && dy < 0;  want[3] = vert && dy > 0;
        }
        static const int SC[4] = { SC_A, SC_D, SC_W, SC_S };
        for (int i = 0; i < 4; i++)
            if (want[i] != stickKey[i]) { stickKey[i] = want[i]; pressKey(SC[i], want[i]); }
    }

    void touchDown(int id, float x, float y) {
        const QPointF p = toVirtual(x, y);
        if (page != PAGE_NONE) {
            if (menuTouchId < 0) { menuTouchId = id; menuDragged = false; menuStartX = p.x(); menuStartY = menuLastY = p.y(); }
            return;
        }
        keyboardUsed = false;
        g_showKeys = false;
        const int b = hitButton(p);
        if (editing) {
            editSel = b;
            if (b >= 0 && !TBTN[b].fixed) {
                Touch t = { 2, b }; touches.insert(id, t);
                dragOff = QPointF(btnX(b) - p.x(), btnY(b) - p.y());
            } else if (b >= 0) {
                endEdit();              // the menu button ends editing
            }
            return;
        }
        if (gamepad.connected() || !stickActive()) return;
        if (b >= 0 && buttonsVisible()) {
            if (TBTN[b].action < 0) { releaseAll(); openMenu(); return; }
            Touch t = { 1, b }; touches.insert(id, t);
            pressKey(ACTIONS[TBTN[b].action].sc, true);
        } else if (stickHalf(p.x()) && stickId < 0) {
            Touch t = { 0, -1 }; touches.insert(id, t);
            stickId = id; sx = kx = p.x(); sy = ky = p.y();
        }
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
            const float len = qSqrt(dx * dx + dy * dy), R = 64;
            if (len > R) { dx *= R / len; dy *= R / len; }
            kx = sx + dx; ky = sy + dy;
            setStick(dx, dy);
        } else if (it.value().role == 2) {
            const int b = it.value().btn;
            const float vx = qBound<float>(28, float(p.x() + dragOff.x()), 612);
            g_cfg.bx[b] = g_cfg.swap ? 640 - vx : vx;
            g_cfg.by[b] = qBound<float>(28, float(p.y() + dragOff.y()), 332);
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
        if (it.value().role == 0) { stickId = -1; setStick(0, 0); }
        if (it.value().role == 1) pressKey(ACTIONS[TBTN[it.value().btn].action].sc, false);
        touches.erase(it);
    }

    void endEdit() { editing = false; editSel = -1; touches.clear(); g_cfg.save(g_cfgFile); }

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
    static void setTexParams(GLint filter) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    void initGL() {
        fxaaProg = link(FXAA_VS, FXAA_FS);      // no AA rather than no picture
        if (fxaaProg) uFxaaRcp = glGetUniformLocation(fxaaProg, "rcp");
        prog = link(VS, FS);
        uAlpha = glGetUniformLocation(prog, "alpha");
        glGenTextures(1, &menuTex);
        glBindTexture(GL_TEXTURE_2D, menuTex);
        setTexParams(GL_LINEAR);
        glGenTextures(1, &frameTex);
        glBindTexture(GL_TEXTURE_2D, frameTex);
        setTexParams(GL_LINEAR);
        glReady = true;
    }

    // inside e7_gl_foreign_begin/end: our program, window viewport, client arrays
    void beginDraw() {
        glViewport(0, 0, width(), height());
        glDisable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(prog);
        glUniform1f(uAlpha, 1.0f);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
    }
    void endDraw() {
        glDisableVertexAttribArray(0);
        glDisableVertexAttribArray(1);
        glDisable(GL_BLEND);
    }

    // the window's back buffer (the finished game frame) into frameTex
    void grabFrame() {
        const int w = width(), h = height();
        glBindTexture(GL_TEXTURE_2D, frameTex);
        if (w != frameTexW || h != frameTexH) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 0);
            frameTexW = w; frameTexH = h;
        }
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
    }

    void quadUV(float x, float y, float w, float h, float u0, float v0, float u1, float v1) {
        const GLfloat v[] = { x, y, u0, v0,  x + w, y, u1, v0,  x, y + h, u0, v1,  x + w, y + h, u1, v1 };
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, v);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, v + 2);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    void quad(float x, float y, float w, float h) { quadUV(x, y, w, h, 0, 0, 1, 1); }
    void quadTex(GLuint t, float x, float y, float w, float h, bool bottomUp) {
        glBindTexture(GL_TEXTURE_2D, t);
        if (bottomUp) quadUV(x, y, w, h, 0, 1, 1, 0); else quad(x, y, w, h);
    }

    // white line icons with a soft shadow, drawn in a 100x100 box around the centre
    static void drawIcon(QPainter &p, const QString &id, const QRectF &r) {
        const qreal u = qMin(r.width(), r.height());
        p.save();
        p.translate(r.center());
        p.scale(u / 100.0, u / 100.0);
        const QColor ink(255, 255, 255, 255), shade(0, 0, 0, 150);
        for (int pass = 0; pass < 2; pass++) {
            p.save();
            if (pass == 0) p.translate(2.5, 2.5);
            const QColor c = pass ? ink : shade;
            p.setPen(QPen(c, 8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            if (id == "A" || id == "B" || id == "Z") {    // the button's letter
                QFont fnt = p.font();
                fnt.setBold(true);
                fnt.setPixelSize(id == "Z" ? 64 : 72);
                p.setFont(fnt);
                p.setPen(c);
                p.drawText(QRectF(-50, -50, 100, 100), Qt::AlignCenter, id);
            } else if (id.startsWith("C")) {             // C buttons: a triangle
                const qreal a = id == "CDOWN" ? 90 : id == "CLEFT" ? 180 : id == "CRIGHT" ? 0 : 270;
                p.save();
                p.rotate(a);
                QPolygonF t;
                t << QPointF(36, 0) << QPointF(-22, -34) << QPointF(-22, 34);
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawPolygon(t);
                p.restore();
            } else if (id == "START") {                  // pause / start
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawRoundedRect(QRectF(-26, -32, 18, 64), 4, 4);
                p.drawRoundedRect(QRectF(8, -32, 18, 64), 4, 4);
            } else if (id == "GEAR") {                   // menu
                p.drawLine(QPointF(-34, -26), QPointF(34, -26));
                p.drawLine(QPointF(-34, 0), QPointF(34, 0));
                p.drawLine(QPointF(-34, 26), QPointF(34, 26));
            }
            p.restore();
        }
        p.restore();
    }

    GLuint shapeTex(const QString &label, int w, int h, bool pressed, bool selected) {
        const QString key = QString("%1|%2x%3|%4|%5").arg(label).arg(w).arg(h).arg(pressed).arg(selected);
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
            p.drawEllipse(r);
            QColor edge = pressed ? QColor(255, 200, 120, 255) : QColor(255, 255, 255, 210);
            if (selected) edge = QColor(120, 220, 255, 255);
            p.setPen(QPen(edge, 3));
            QColor fill(60, 66, 80, 150);
            if (label == "A") fill = QColor(40, 80, 200, 170);
            else if (label == "B") fill = QColor(30, 150, 60, 170);
            else if (label.startsWith("C")) fill = QColor(200, 160, 20, 160);
            else if (label == "START") fill = QColor(190, 40, 40, 160);
            p.setBrush(pressed ? QColor(230, 110, 20, 200) : fill);
            const QRectF f = r.adjusted(2, 2, -2, -2);
            p.drawEllipse(f);
            if (!label.isEmpty()) {
                const qreal pad = f.width() * 0.2;
                drawIcon(p, label, f.adjusted(pad, pad, -pad, -pad));
            }
        }
        p.end();
        QImage gl = QGLWidget::convertToGLFormat(img.convertToFormat(QImage::Format_ARGB32)).mirrored(false, true);
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        setTexParams(GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, gl.constBits());
        texCache.insert(key, t);
        return t;
    }

    void drawOverlay() {
        if (gamepad.connected() && !editing) return;
        const bool buttons = editing || buttonsVisible();
        const bool stick = !editing && stickActive() && stickId >= 0 && !buttonsHidden();
        if (!buttons && !stick) return;
        glEnable(GL_BLEND);
        const float op = g_cfg.opacity / 100.0f;
        if (editing) {
            glUniform1f(uAlpha, 1.0f);
            quadTex(shapeTex("#Drag the buttons.  Menu = done", 320, 32, false, false), 160, 6, 320, 32, false);
        }
        if (stick) {
            glUniform1f(uAlpha, op);
            quadTex(shapeTex("", 128, 128, false, false), sx - 64, sy - 64, 128, 128, false);
            quadTex(shapeTex("", 56, 56, true, false), kx - 28, ky - 28, 56, 56, false);
        }
        if (buttons) {
            for (int i = 0; i < NTB; i++) {
                if (!editing && buttonsHidden() && !TBTN[i].fixed) continue;
                const int s = int(btnSize(i) + 0.5f);
                bool pressed = false;
                if (!editing && TBTN[i].action >= 0)
                    pressed = g_keyRefs.value(ACTIONS[TBTN[i].action].sc, 0) > 0;
                // hidden / on TV the menu gear is the only thing drawn: keep it faint
                const float fixedAlpha = (!editing && buttonsHidden()) ? 0.25f : 1.0f;
                glUniform1f(uAlpha, TBTN[i].fixed ? fixedAlpha : op);
                quadTex(shapeTex(QString::fromLatin1(TBTN[i].id), s, s, pressed, editing && i == editSel),
                        btnX(i) - s / 2.0f, btnY(i) - s / 2.0f, s, s, false);
            }
        }
        glUniform1f(uAlpha, 1.0f);
        glDisable(GL_BLEND);
    }

    QElapsedTimer clock;
    bool started, active, glReady, touchSeen, editing, keyboardUsed, qualityDirty;
    int frames;
    GLuint prog;
    GLint uAlpha;
    GLuint fxaaProg;
    GLint uFxaaRcp;
    GLuint frameTex;            // grabbed game frame (FXAA source, menu backdrop)
    int frameTexW, frameTexH;
    GLuint menuTex;
    QHash<int, QList<int> > heldKeys;   // Qt key -> scancodes it pressed
    QHash<int, Touch> touches;
    int stickId;
    float sx, sy, kx, ky;
    bool stickKey[4];
    int editSel;
    QPointF dragOff;
    QHash<QString, GLuint> texCache;
    // menu
    int page, sel, scroll, capAction, capSlot;
    bool menuDirty;
    int menuTouchId;
    bool menuDragged;
    float menuLastY, menuStartX, menuStartY;
    bool helpFromMenu;      // the controls panel returns to the menu, not the game
    int slide, slidePolledAt;
    int tv, tvPolledAt;         // HDMI cable: 1 in, 0 out, -1 unknown
    // perf meter
    double perfLast;
    bool perfSkip, perfTexDirty;
    int perfN;
    float perfWork, perfGpu, perfSwap, perfWall, perfMaxWork, perfMaxGpu;
    QString perfText;
    GLuint perfTex;
    FILE *perfLog;
};

/* ---------------------------------------------------------------------- */
/* e7_frontend.h                                                            */

extern "C" {

void e7fe_render_size(uint32_t *w, uint32_t *h) {
    *w = g_widget ? g_widget->width() : 640;
    *h = g_widget ? g_widget->height() : 360;
}

void e7fe_name_thread(const char *prefix) {
#ifdef Q_OS_SYMBIAN
    static volatile int counter = 0;
    TBuf<32> name;
    name.Copy(TPtrC8((const TUint8 *)prefix));
    name.AppendNum(++counter);
    User::RenameThread(name);
#else
    Q_UNUSED(prefix);
#endif
}

// scancodes pressed in the current frame's drain: their release waits for the
// next frame, so a tap shorter than a frame still reaches the game
static QSet<int> g_downThisFrame;

void e7fe_poll_events(void) {
    g_downThisFrame.clear();
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    // in the background: sleep in the event loop instead of rendering
    while (g_running && g_widget && !g_widget->isActive()) {
        QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
    }
    if (g_widget) g_widget->pollPad();
    if (g_audio) g_audio->pump();
}

int e7fe_next_key(int *scancode, int *down) {
    if (g_keyQueue.isEmpty()) return 0;
    if (!g_keyQueue.head().down && g_downThisFrame.contains(g_keyQueue.head().sc)) return 0;
    const KeyEvent e = g_keyQueue.dequeue();
    if (e.down) g_downThisFrame.insert(e.sc);
    *scancode = e.sc;
    *down = e.down ? 1 : 0;
    return 1;
}

// the game's text and prompts: the first key bound to an action, as a short
// label for the game font (ASCII); 0 keeps the N64 button (touch in use)
int e7fe_button_label(const char *action, char *out, int max) {
    if (!out || max < 2) return 0;
    const bool keys = g_showKeys || g_cfg.touchMode == 0 || g_cfg.touchMode == 3;
    if (!keys) return 0;
    for (int i = 0; i < NACT; i++) {
        if (strcmp(ACTIONS[i].id, action) != 0) continue;
        const int k = g_cfg.key[i][0] ? g_cfg.key[i][0] : g_cfg.key[i][1];
        if (!k) return 0;
        const QByteArray n = keyName(k).toLatin1();
        int len = 0;
        for (; len < n.size() && len < max - 1; len++) {
            const char c = n[len];
            out[len] = (c >= ' ' && c <= '~') ? c : '?';
        }
        out[len] = 0;
        return len;
    }
    return 0;
}

// libultraship shows these in its own input editor
const char *e7fe_key_name(int scancode) { return scName(scancode); }

void e7fe_swap_buffers(void) {
    if (g_widget) g_widget->presentFrame();
    if (g_audio) g_audio->pump();
}

int e7fe_running(void) { return g_running ? 1 : 0; }

int e7fe_audio_open(int rate, int channels) {
    if (channels != 2) return 0;
    if (!g_audio) g_audio = new AudioSink;
    return g_audio->open(rate) ? 1 : 0;
}
void e7fe_audio_close(void) { if (g_audio) g_audio->close(); }
void e7fe_audio_write(const void *buf, int len) {
    if (g_audio) g_audio->write(static_cast<const char *>(buf), len);
}
int e7fe_audio_queued_bytes(void) { return g_audio ? g_audio->queuedBytes() : 0; }

} // extern "C"

/* ---------------------------------------------------------------------- */

class QuitOnTap : public QObject {
public:
    explicit QuitOnTap(QObject *parent) : QObject(parent) { }
protected:
    bool eventFilter(QObject *o, QEvent *e) {
        if (e->type() == QEvent::MouseButtonRelease || e->type() == QEvent::KeyRelease) qApp->quit();
        return QObject::eventFilter(o, e);
    }
};

// pm64.o2r (made on a PC from your ROM), the config and the saves live here
static QString dataDir() {
    const char *candidates[] = { "E:/data/PaperBoat", "F:/data/PaperBoat", "C:/data/PaperBoat" };
    for (unsigned i = 0; i < sizeof(candidates) / sizeof(*candidates); i++) {
        if (QFile::exists(QString(candidates[i]) + "/pm64.o2r")) return candidates[i];
    }
    return "E:/data/PaperBoat";
}

// paperboat.o2r (the port's fonts and shaders, no game data) is installed into
// the app's private folder; libultraship looks for it in the data folder
static bool installPortArchive(const QString &dir) {
    const QString src = QCoreApplication::applicationDirPath() + "/paperboat.o2r";
    const QString dst = dir + "/paperboat.o2r";
    if (!QFile::exists(src)) return QFileInfo(dst).size() > 0;
    if (QFileInfo(dst).size() == QFileInfo(src).size() &&
        QFileInfo(dst).lastModified() >= QFileInfo(src).lastModified())
        return QFileInfo(dst).size() > 0;
    if (QFile::exists(dst) && !QFile::remove(dst)) return false;
    return QFileInfo(src).size() > 0 && QFile::copy(src, dst);
}

// no game data: a plain screen that says how to get it (no GL needed)
static int showMissingData(QApplication &app, const QString &dir) {
    QLabel l;
    l.setWordWrap(true);
    l.setAlignment(Qt::AlignCenter);
    l.setStyleSheet("QLabel { background: #10121a; color: white; font-size: 18px; padding: 24px; }");
    l.setText(QString("<b>PaperBoat: game data missing</b><br><br>"
                      "Make <b>pm64.o2r</b> on a PC from your own Paper Mario (USA) ROM "
                      "and copy it to<br><b>%1</b><br><br>(see the README). Tap to exit.")
                  .arg(QDir::toNativeSeparators(dir)));
    l.showFullScreen();
    QObject::connect(&app, SIGNAL(lastWindowClosed()), &app, SLOT(quit()));
    QTimer::singleShot(30000, &app, SLOT(quit()));
    l.installEventFilter(new QuitOnTap(&app));
    return app.exec();
}

// libultraship's JSON config: a write cut short (the app killed in the
// background) leaves it empty or truncated, and parsing it throws, which can't
// be caught here (no unwinder into the game's frames) and kills the start-up.
// Check it before the game reads it; keep the last good copy as .bak.
static bool jsonLooksComplete(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QByteArray b = f.readAll().trimmed();
    return b.size() >= 2 && b.startsWith('{') && b.endsWith('}');
}

// absolute: Qt resolves relative paths against its own session path, not chdir()
static QString g_gameCfg;

static void checkGameConfig() {
    const QString cfg = g_gameCfg, bak = cfg + ".bak";
    if (!QFile::exists(cfg) || jsonLooksComplete(cfg)) return;
    QFile::remove(cfg);
    if (jsonLooksComplete(bak)) QFile::copy(bak, cfg);   // else the game writes defaults
}

void e7_backup_game_config() {
    const QString cfg = g_gameCfg, bak = cfg + ".bak";
    if (cfg.isEmpty() || !jsonLooksComplete(cfg)) return;
    QFile::remove(bak);
    QFile::copy(cfg, bak);
}

int main(int argc, char *argv[]) {
    GameStartup::write("PaperBoat", "Entered main", QIODevice::Truncate);
    QApplication app(argc, argv);
    GameStartup::write("PaperBoat", "QApplication created");

    // libultraship resolves its archives and config relative to the cwd here
    const QString dir = dataDir();
    QDir().mkpath(dir);
    if (!QFile::exists(dir + "/pm64.o2r")) return showMissingData(app, dir);
    if (!installPortArchive(dir)) {
        GameStartup::write("PaperBoat", "Could not install paperboat.o2r into " + dir.toLocal8Bit());
        QMessageBox::critical(0, "PaperBoat",
            "Could not prepare paperboat.o2r in " + QDir::toNativeSeparators(dir)
            + ". Check available space and reinstall the game.");
        return 1;
    }
    GameStartup::write("PaperBoat", "Data folder: " + dir.toLocal8Bit());
    if (chdir(QDir::toNativeSeparators(dir).toLocal8Bit().constData()) != 0) {
        GameStartup::write("PaperBoat", "Could not set game working directory");
        return 1;
    }
    g_cfgFile = dir + "/e7.ini";
    g_cfg.load(g_cfgFile);
    e7vibra_config(g_cfg.vibra, g_cfg.vibraStrength);
    g_gameCfg = dir + "/paperboat.cfg.json";
    checkGameConfig();

    QGLFormat fmt;
    fmt.setDepth(true);
    fmt.setDepthBufferSize(16);
    fmt.setAlpha(false);
    fmt.setDoubleBuffer(true);
    fmt.setSwapInterval(0);         // the game paces frames itself

    GameStartup::write("PaperBoat", "Creating OpenGL widget");
    GameWidget w(fmt);
    g_widget = &w;
    w.showFullScreen();
    GameStartup::window("PaperBoat", w);
    w.setFocus();

    // start once the native window exists and has its landscape size
    QTimer::singleShot(0, &w, SLOT(startGame()));
    QObject::connect(&app, SIGNAL(lastWindowClosed()), &app, SLOT(quit()));
    const int rc = app.exec();
    g_widget = 0;
    return rc;
}

#include "main.moc"
