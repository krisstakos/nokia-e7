/*
 * sm64ex on the Nokia E7: Qt 4.7 frontend.
 *
 * Owns the fullscreen GLES2 surface, the 30 Hz frame loop, multitouch and
 * QWERTY input, and audio via QAudioOutput. The game is in libsm64.a and talks
 * to us through e7_host.h.
 *
 * HDMI TV out: Symbian^3 mirrors the screen to the TV by itself (640x360 ->
 * 720p, an exact 2x) and routes the sound there too. TvWatch only tells the
 * game the cable state (the touch buttons are then hidden) and keeps the
 * screen, and so the TV picture, from timing out while the cable is in.
 */
#include "e7brightness.h"
#include "../../../common/gamestartup/gamestartup.h"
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
#include <QAudioOutput>
#include "../../../common/gamevolume/gamevolume.h"
#include <QAudioDeviceInfo>
#include <QIODevice>
#include <QByteArray>
#include <QHash>
#include <cstring>
#ifdef Q_OS_SYMBIAN
#include <e32property.h>
#include <accmonitor.h>
#include <e32math.h>
#include <hal.h>
#endif
#include <QMutex>
#include <cstdio>

#include "e7_host.h"
extern "C" {
#include "gfx_e7.h"
extern short gCurrLevelNum;
}
#include "e7pad_game.h"
#include <QThread>
#include "e7vibra.h"
#include "../../../common/e7input/e7input.h"


/* ---------------------------------------------------------------------- */
static GameVolume *gameVolume;

/* audio: the game pushes 32 kHz s16 stereo; QAudioOutput pulls on timers  */

class AudioSink : public QObject {
    Q_OBJECT
public:
    AudioSink() : out(0), dev(0), outRate(32000), phase(0) { }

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
            // DevSound always does 48k/44.1k; resample linearly if 32k is refused
            fmt.setFrequency(48000);
            if (!info.isFormatSupported(fmt)) fmt = info.nearestFormat(fmt);
        }
        inRate = rate;
        outRate = fmt.frequency();
        out = new QAudioOutput(info, fmt, this);
        out->setBufferSize(outRate * 4 / 8);   // ~125 ms
        dev = out->start();
        if (!dev) { delete out; out = 0; return false; }
        return true;
    }

    int queuedBytes() const {
        if (!out) return 0;
        const int inDevice = out->bufferSize() - out->bytesFree();
        // report in *input* (32 kHz) bytes, which is what the game reasons in
        const qint64 total = pending.size() + qMax(0, inDevice);
        return int(total * inRate / outRate);
    }

    void write(const char *buf, int len) {
        if (!out) return;
        if (outRate == inRate) {
            pending.append(buf, len);
        } else {
            resampleAppend(reinterpret_cast<const qint16 *>(buf), len / 4);
        }
        pump();
    }

    void pump() {
        if (!out || pending.isEmpty()) return;
        const int n = qMin(out->bytesFree(), pending.size()) & ~3;
        if (n <= 0) return;
        const qint64 written = gameVolume->write(dev, pending.constData(), n);
        if (written > 0) pending.remove(0, int(written));
    }

    void suspend() { if (out) out->suspend(); }
    void resume()  { if (out) out->resume(); }

    void close() {
        if (out) { out->stop(); delete out; out = 0; dev = 0; }
        pending.clear();
    }

private:
    // linear interpolation, keeps the fractional position across calls
    void resampleAppend(const qint16 *in, int frames) {
        const double step = double(inRate) / outRate;
        while (phase < frames - 1) {
            const int i = int(phase);
            const double f = phase - i;
            qint16 o[2];
            for (int c = 0; c < 2; c++)
                o[c] = qint16(in[i * 2 + c] + (in[(i + 1) * 2 + c] - in[i * 2 + c]) * f);
            pending.append(reinterpret_cast<const char *>(o), 4);
            phase += step;
        }
        phase -= frames;
        if (phase < 0) phase = 0;
    }

    QAudioOutput *out;
    QIODevice *dev;
    QByteArray pending;
    int inRate, outRate;
    double phase;
};

/* ---------------------------------------------------------------------- */
/* Qt key -> PC set-1 scancode, the keyspace sm64ex's key binds use.       */

static int scancodeFor(int key) {
    switch (key) {
    case Qt::Key_Escape: return 0x01;
    case Qt::Key_1: return 0x02; case Qt::Key_2: return 0x03; case Qt::Key_3: return 0x04;
    case Qt::Key_4: return 0x05; case Qt::Key_5: return 0x06; case Qt::Key_6: return 0x07;
    case Qt::Key_7: return 0x08; case Qt::Key_8: return 0x09; case Qt::Key_9: return 0x0A;
    case Qt::Key_0: return 0x0B;
    case Qt::Key_Backspace: return 0x0E;
    case Qt::Key_Tab: return 0x0F;
    case Qt::Key_Q: return 0x10; case Qt::Key_W: return 0x11; case Qt::Key_E: return 0x12;
    case Qt::Key_R: return 0x13; case Qt::Key_T: return 0x14; case Qt::Key_Y: return 0x15;
    case Qt::Key_U: return 0x16; case Qt::Key_I: return 0x17; case Qt::Key_O: return 0x18;
    case Qt::Key_P: return 0x19;
    case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Select: return 0x1C;
    case Qt::Key_A: return 0x1E; case Qt::Key_S: return 0x1F; case Qt::Key_D: return 0x20;
    case Qt::Key_F: return 0x21; case Qt::Key_G: return 0x22; case Qt::Key_H: return 0x23;
    case Qt::Key_J: return 0x24; case Qt::Key_K: return 0x25; case Qt::Key_L: return 0x26;
    case Qt::Key_Shift: return 0x2A;            // L trigger by default
    case Qt::Key_Z: return 0x2C; case Qt::Key_X: return 0x2D; case Qt::Key_C: return 0x2E;
    case Qt::Key_V: return 0x2F; case Qt::Key_B: return 0x30; case Qt::Key_N: return 0x31;
    case Qt::Key_M: return 0x32;
    case Qt::Key_Comma: return 0x33;
    case Qt::Key_Period: return 0x34;
    case Qt::Key_Control: return 0x36;          // E7 has one Shift; Ctrl = R trigger
    case Qt::Key_Space: return 0x39;
    case Qt::Key_Up: return 0x148;
    case Qt::Key_Left: return 0x14B;
    case Qt::Key_Right: return 0x14D;
    case Qt::Key_Down: return 0x150;
    default: return -1;
    }
}

static int keyOf(const QKeyEvent *e) { return e7input_key(e); }

/* ---------------------------------------------------------------------- */

// state of the slide-out QWERTY: 1 open, 0 closed, -1 unknown (HWRM grip
// status, flip status as the fallback; 1 = open, 2 = closed). A property read
// is a cheap kernel call, fine to poll from the frame loop.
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

// HDMI cable watch: event driven (accessory server notifications on the
// active scheduler), so there is no IPC inside the frame loop. Needs no
// capabilities; where the monitor is missing (emulator) the state stays -1.
#ifdef Q_OS_SYMBIAN
class TvWatch : public MAccMonitorObserver {
public:
    TvWatch() : mon(0), state(-1) {
        TRAPD(err, mon = CAccMonitor::NewL());
        if (err != KErrNone) { mon = 0; return; }
        query();
        RAccMonCapabilityArray caps;
        caps.Append(KAccMonHDMI);
        TRAP(err, mon->StartObservingL(this, caps));
        caps.Close();
    }
    ~TvWatch() { if (mon) { mon->StopObserving(); delete mon; } }
    int connected() const { return state; }

    void ConnectedL(CAccMonitorInfo *)    { query(); }
    void DisconnectedL(CAccMonitorInfo *) { query(); }
    void AccMonitorObserverError(TInt)    { }

private:
    // the notification only says "an HDMI accessory changed": ask what is there now
    void query() {
        RConnectedAccessories acc;
        TInt n = 0;
        TRAPD(err, n = mon->GetConnectedAccessoriesL(acc));
        (void) n;
        int r = (err == KErrNone || err == KErrNotFound) ? 0 : -1;   // NotFound: nothing plugged in
        for (TInt i = 0; r == 0 && i < acc.Count(); i++)
            if (acc[i]->Exists(KAccMonHDMI)) r = 1;
        acc.ResetAndDestroy();
        acc.Close();
        state = r;
        e7_tv_out(r);
    }

    CAccMonitor *mon;
    int state;
};
#else
class TvWatch {
public:
    int connected() const { return -1; }
};
#endif
static TvWatch *g_tv = 0;

/* ---------------------------------------------------------------------- */
/* E:\data\SM64\perf.log, new at each start: a line every 5 s with the frame
 * rate and where the time went. A lowest-priority thread writes it, so the
 * game never waits for the memory card. A file nolog.on there: no log. */

static uint32_t nowUs() {
#ifdef Q_OS_SYMBIAN
    // the CPU's fast counter; main thread only
    static TInt freq = 0;
    static TUint last = 0;
    static TUint64 total = 0;
    if (!freq && (HAL::Get(HAL::EFastCounterFrequency, freq) != KErrNone || freq <= 0)) freq = 1000000;
    const TUint c = User::FastCounter();
    total += TUint(c - last);
    last = c;
    return uint32_t(total * 1000000 / TUint(freq));
#else
    static QElapsedTimer t;
    if (!t.isValid()) t.start();
    return uint32_t(t.nsecsElapsed() / 1000);
#endif
}

class PerfLog : public QThread {
public:
    PerfLog() : dir("E:/data/SM64"), off(QFile::exists(dir + "/nolog.on")) {
        setStackSize(32 * 1024);
        if (off || !QDir().mkpath(dir)) { off = true; return; }
        QFile::remove(dir + "/perf.log");
        text = "Super Mario 64 " SM64_APP_VERSION "\n"
               "fps: pictures/s; ticks: game speed (30 = full); ms are per tick, gl/swap/list per picture\n";
    }
    void add(const char *line) {
        if (off) return;
        QMutexLocker l(&lock);
        if (text.size() < 32 * 1024) { text += line; text += '\n'; }
        if (!isRunning()) start(QThread::LowestPriority);
    }
protected:
    void run() {
        for (;;) {
            sleep(5);
            QByteArray out;
            { QMutexLocker l(&lock); out = text; text = QByteArray(); }
            if (out.isEmpty()) continue;
            QFile f(dir + "/perf.log");
            if (f.open(QIODevice::WriteOnly | QIODevice::Append)) f.write(out);
        }
    }
private:
    QString dir;
    QMutex lock;
    QByteArray text;
    bool off;
};
static PerfLog *g_perf = 0;

/* called once per game tick */
static void perfTick(uint32_t start, uint32_t end, bool overlay, bool touched) {
    static uint32_t since = 0, busy = 0, worst = 0, ticks = 0, withOverlay = 0, withTouch = 0;
    static int hist[5];                 // tick time: <20, <33, <40, <50, more ms
    const uint32_t d = end - start;
    if (!ticks && !since) since = start;
    ticks++;
    busy += d;
    if (d > worst) worst = d;
    hist[d < 20000 ? 0 : d < 33334 ? 1 : d < 40000 ? 2 : d < 50000 ? 3 : 4]++;
    withOverlay += overlay;
    withTouch += touched;
    const uint32_t span = end - since;
    if (span < 5000000) return;

    GfxE7Stats g;
    Sm64Times t;
    gfx_e7_take_stats(&g);
    sm64_take_times(&t);
    const float n = 1000.0f * ticks, f = g.frames ? g.frames : 1, s = span / 1000000.0f;
    int cpu = -1;
#ifdef Q_OS_SYMBIAN
    static TInt64 lastCpu = 0;
    TTimeIntervalMicroSeconds used;
    if (RThread().GetCpuTime(used) == KErrNone) {
        if (lastCpu) cpu = int((used.Int64() - lastCpu) * 100 / TInt64(span));
        lastCpu = used.Int64();
    }
#endif
    char b[400];
    snprintf(b, sizeof(b),
        "%6.1fs level %2d fps %4.1f ticks %4.1f | tick %4.1f worst %4.0f ms: game+draw %4.1f audio %3.1f | list %4.1f gl %4.1f swap %4.1f"
        " | draws %3.0f tris %4.0f verts %4.0f uploads %u shaders %u | overlay %3u%% touch %3u%% | hist %d %d %d %d %d | audio+ %u cpu %d%%",
        end / 1000000.0f, gCurrLevelNum, g.frames / s, ticks / s, busy / n, worst / 1000.0f, t.us_game / n, t.us_audio / n,
        g.us_list / f / 1000, g.us_submit / f / 1000, t.us_swap / f / 1000,
        g.draws / f, g.tris / f, g.verts / f, unsigned(g.uploads), unsigned(g.shaders),
        unsigned(withOverlay * 100 / ticks), unsigned(withTouch * 100 / ticks),
        hist[0], hist[1], hist[2], hist[3], hist[4], unsigned(t.audio_extra), cpu);
    if (g_perf) g_perf->add(b);
    since = end;
    busy = worst = ticks = withOverlay = withTouch = 0;
    memset(hist, 0, sizeof(hist));
}

static bool g_skipDrawing = false;      // e7host_skip_drawing()

class GameWidget;
static GameWidget *g_widget = 0;
static AudioSink *g_audio = 0;
static QElapsedTimer g_clock;
static QByteArray g_userPath, g_dataPath;
static bool g_quitting = false;     // set once teardown starts: no more dialogs

class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), started(false), active(true), frameNo(0), keyboardMode(false),
          padConnected(false), gamepad(e7pad::TiltSteering),
          tvAwakeMs(0), slide(-2), slidePolledAt(-1000), touchSeen(false), touching(false) {
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        timer.setSingleShot(true);
        connect(&timer, SIGNAL(timeout()), this, SLOT(tick()));
    }

    void swap() { swapBuffers(); if (active) e7vibra_tick(); else e7vibra_stop(); }

public slots:
    void startGame() {
        GameStartup::write("SM64", "Entering game startup");
        if (started) return;
        makeCurrent();
        static char arg0[] = "sm64";
        static char *argv[] = { arg0, 0 };
        sm64_init(1, argv);
        started = true;
#ifdef Q_OS_SYMBIAN
        gamepad.start();
#endif
        nextFrameAt = g_clock.elapsed();
        timer.start(0);
    }

    // runs from aboutToQuit: the window and GL context still exist here
    void stopGame() {
        timer.stop();
        if (!started) return;
        started = false;
        gamepad.quit();
        gamepad.wait();
        g_quitting = true;
        makeCurrent();
        sm64_shutdown();
    }

protected:
    // the game draws everything; keep Qt from painting over it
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
            touching = e->type() != QEvent::TouchEnd;
            touchSeen = true;       // Qt also synthesizes mouse events from touches: ignore those
            if (padConnected) { e->accept(); return true; }
            if (keyboardMode) { keyboardMode = false; e7_touch_set_overlay(1); }
            foreach (const QTouchEvent::TouchPoint &p, te->touchPoints()) {
                const QPointF pos = p.pos();
                switch (p.state()) {
                case Qt::TouchPointPressed:  e7_touch_down(p.id(), int(pos.x()), int(pos.y())); break;
                case Qt::TouchPointMoved:    e7_touch_move(p.id(), int(pos.x()), int(pos.y())); break;
                case Qt::TouchPointReleased: e7_touch_up(p.id()); break;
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

    // single-touch fallback (EKA2L1, Qt Simulator); id 100 never collides
    // (only until the first real touch event: after that they are duplicates)
    void mousePressEvent(QMouseEvent *e)   { if (!touchSeen && !padConnected) e7_touch_down(100, e->x(), e->y()); }
    void mouseMoveEvent(QMouseEvent *e)    { if (!touchSeen && !padConnected) e7_touch_move(100, e->x(), e->y()); }
    void mouseReleaseEvent(QMouseEvent *)  { if (!touchSeen && !padConnected) e7_touch_up(100); }

    void keyPressEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        const int sc = scancodeFor(keyOf(e));
        if (sc < 0) { QGLWidget::keyPressEvent(e); return; }
        // using the QWERTY keyboard hides the touch controls until next touch
        if (!keyboardMode) { keyboardMode = true; e7_touch_set_overlay(0); }
        e7_key_down(sc);
    }

    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        const int sc = scancodeFor(keyOf(e));
        if (sc < 0) { QGLWidget::keyReleaseEvent(e); return; }
        e7_key_up(sc);
    }

private slots:
    void tick() {
        if (!active || !started) return;
        const qint64 frameMs = 1000 / 30;       // the game runs at 30 Hz
        qint64 now = g_clock.elapsed();
#ifdef Q_OS_SYMBIAN
        // the timer below wakes up early (it is coarse): wait out the rest exactly
        if (nextFrameAt > now) {
            User::AfterHighRes(int(qMin<qint64>(nextFrameAt - now, 16)) * 1000);
            now = g_clock.elapsed();
        }
#endif
        if (now - nextFrameAt > 250) nextFrameAt = now;   // came back from a stall
        // A whole tick behind: play this one without drawing it, so the game
        // keeps its speed. Never two in a row.
        g_skipDrawing = !g_skipDrawing && now - nextFrameAt >= frameMs;
        const uint32_t tickStart = nowUs();

        const e7pad_state &pad = gamepad.sample();
        padConnected = pad.connected != 0;
        const float steer = QApplication::activeModalWidget() ? pad.axes[E7PAD_LX]
                                                             : gamepad.motion().steering(pad.axes[E7PAD_LX]);
        e7_gamepad_state(padConnected, steer, pad.axes[E7PAD_LY],
                         pad.axes[E7PAD_RX], pad.axes[E7PAD_RY], pad.buttons);
        sm64_frame();
        if (g_audio) g_audio->pump();
        frameNo++;
        perfTick(tickStart, nowUs(), e7_touch_overlay_visible() != 0, touching);
        if (now - slidePolledAt >= 500) {
            slidePolledAt = now;
            const int s = keyboardSlide();
            if (s != slide) { slide = s; e7_keyboard_slide(s); }
        }
#ifdef Q_OS_SYMBIAN
        // on the TV the phone screen isn't touched for minutes: keep it (and the mirror) on
        if (g_tv && g_tv->connected() == 1 && now - tvAwakeMs > 5000) {
            tvAwakeMs = now;
            User::ResetInactivityTime();
        }
#endif

        nextFrameAt += frameMs + ((frameNo % 3) ? 0 : 1); // 33,33,34 -> 30.0 Hz
        now = g_clock.elapsed();
        timer.start(int(qMax<qint64>(0, nextFrameAt - now - 16)));
    }

private:
    void setActive(bool on) {
        if (on == active || !started) { active = on; return; }
        active = on;
        if (on) {
            if (g_audio) g_audio->resume();
            nextFrameAt = g_clock.elapsed();
            timer.start(0);
        } else {
            timer.stop();
            e7vibra_stop();
            e7_touch_all_up();
            e7_all_keys_up();

            if (g_audio) g_audio->suspend();
        }
    }

    QTimer timer;
    bool started, active;
    qint64 nextFrameAt;
    quint32 frameNo;
    bool keyboardMode, padConnected;
    E7Gamepad gamepad;
    qint64 tvAwakeMs;
    int slide;
    qint64 slidePolledAt;
    bool touchSeen, touching;
};

/* ---------------------------------------------------------------------- */
/* e7_host.h implementation                                                */

extern "C" {

void e7host_get_size(uint32_t *w, uint32_t *h) {
    *w = g_widget ? g_widget->width() : 640;
    *h = g_widget ? g_widget->height() : 360;
}

void e7host_swap_buffers(void) { if (g_widget) g_widget->swap(); }

uint32_t e7host_time_us(void) { return nowUs(); }
int e7host_skip_drawing(void) { return g_skipDrawing; }

double e7host_time(void) { return g_clock.elapsed() / 1000.0; } // Qt 4.7: ms only

const char *e7host_user_path(void) { return g_userPath.constData(); }
const char *e7host_data_path(void) { return g_dataPath.constData(); }

void e7host_fatal(const char *msg) {
    // always leave a trace in the private dir (no console on the phone)
    QFile f(QString::fromLocal8Bit(g_userPath.constData()) + QDir::separator() + "fatal.txt");
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        f.write(msg);
        f.write("\n");
    }
    // a dialog during teardown would touch a half-destroyed Avkon UI
    if (!g_quitting)
        QMessageBox::critical(0, "sm64", QString::fromLocal8Bit(msg));
}

void e7host_quit(void) {
    g_quitting = true;
    QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection);
}

int e7host_audio_open(int rate) {
    if (!g_audio) g_audio = new AudioSink;
    return g_audio->open(rate) ? 1 : 0;
}
int  e7host_audio_queued(void) { return g_audio ? g_audio->queuedBytes() : 0; }
void e7host_audio_write(const void *buf, int len) {
    if (g_audio) g_audio->write(static_cast<const char *>(buf), len);
}
void e7host_audio_close(void) { if (g_audio) g_audio->close(); }

} // extern "C"

/* ---------------------------------------------------------------------- */

int main(int argc, char *argv[]) {
    GameStartup::write("SM64", "Entered main", QIODevice::Truncate);
#ifdef Q_OS_SYMBIAN
    // threads start in full IEEE mode, where tiny numbers trap into the kernel
    User::SetFloatingPointMode(EFpModeRunFast);
#endif
    QApplication app(argc, argv);
    e7brightness_init();        // fixed brightness while in front, Mid (common/e7brightness)
    e7input_allow_parallel();   // several keys at once (common/e7input)
    GameVolume volume;
    gameVolume = &volume;
    volume.start(QDir::fromNativeSeparators(QApplication::applicationDirPath()) + "/sm64-volume.ini");
    GameStartup::write("SM64", "QApplication created");
    g_clock.start();

    // Saves + sm64config.txt live in the app's private dir (C:\private\E1A57010)
    QString dir = QApplication::applicationDirPath();
    QDir().mkpath(dir);
    g_userPath = QDir::toNativeSeparators(dir).toLocal8Bit();
    g_dataPath = g_userPath;

    QGLFormat fmt;
    fmt.setDepth(true);
    fmt.setDepthBufferSize(16);     // BCM2727: 16-bit depth is the fast path
    fmt.setAlpha(false);
    fmt.setDoubleBuffer(true);
    fmt.setSwapInterval(0);         // we pace frames ourselves
    g_perf = new PerfLog;           // lives as long as the process

    TvWatch tv;                     // before the game starts: it reports the cable at once
    g_tv = &tv;
    GameStartup::write("SM64", "Creating OpenGL widget");
    GameWidget w(fmt);
    g_widget = &w;
    w.showFullScreen();
    GameStartup::window("SM64", w);
    w.setFocus();

    // start once the native window exists and has its landscape size
    QTimer::singleShot(0, &w, SLOT(startGame()));
    QObject::connect(&app, SIGNAL(aboutToQuit()), &w, SLOT(stopGame()));
    const int rc = app.exec();
    w.stopGame();                   // no-op if aboutToQuit already ran
    g_widget = 0;
    g_tv = 0;
    return rc;
}


#include "main.moc"
