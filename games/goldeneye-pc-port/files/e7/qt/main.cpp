/*
 * GoldenEye 007 on the Nokia E7: Qt 4.7 frontend.
 *
 * Owns the full-screen GLES2 surface (QGLWidget) and the main thread's frame
 * loop. The game itself runs on its own N64 threads (pthreads, port/src/
 * libultra.c); each finished display list is queued for us and rendered here,
 * on the thread that owns the GL context (portRenderWorkerPoll), so the game
 * keeps its own pacing exactly as on the PC.
 *
 * Input: Qt key and touch events go to e7/e7_input.cpp. Audio: the game's
 * SDL queued-audio calls are wrapped (e7/e7_audio.c) onto AudioSink below.
 * HDMI: the phone mirrors its screen to the TV by itself; TvWatch only keeps
 * the screen from timing out while the cable is in (Shipwright's E7 port).
 * Vibration: common/e7vibra is player 1's Rumble Pak (port/src/input.c).
 * Settings: the port's own options overlay (OPTS / Backspace).
 */
#include "../../../../common/gamestartup/gamestartup.h"
#include "../../../../common/gamevolume/gamevolume.h"

// phone volume keys (common/gamevolume, as in halflife, c1 and sm64): scales
// what AudioSink::pump() writes to the device
static GameVolume *gameVolume;

#include <hal.h>
// microseconds from the CPU's fast counter (the libc clock moves in 125 us
// steps): the GL call timing in e7/e7_glproc.c. Render thread only.
extern "C" unsigned long long e7_now_us()
{
    static TInt freq = 0;
    if (!freq) HAL::Get(HAL::EFastCounterFrequency, freq);
    static TUint32 last = 0;
    static unsigned long long high = 0;
    const TUint32 c = User::FastCounter();
    if (c < last) high += 0x100000000ULL;
    last = c;
    return (high + c) * 1000000ULL / (unsigned long long)(freq > 0 ? freq : 1000000);
}
#include <QApplication>
#include <QGLWidget>
#include <QTimer>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QTouchEvent>
#include <QSet>
#include <SDL_gamecontroller.h>
#include "e7pad_game.h"
#include <QMouseEvent>
#include <QMessageBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include "../e7_diag.h"
#include <QAudioOutput>
#include <QAudioDeviceInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>
#include <QWaitCondition>
#include <QByteArray>
#include <QImage>
#include <QPainter>
#include <QHash>
#include <GLES2/gl2.h>
#include <SDL_mouse.h>
#include <math.h>
#include <unistd.h>
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#include <accmonitor.h>
#endif

#include "../e7_frontend.h"
#include "../e7_pad.h"
#include "e7vibra.h"
#include "e7brightness.h"
#include "../e7_mem.h"

extern "C" int SDL_SendMouseMotion(SDL_Window *, Uint32, int relative, int x, int y);
extern "C" void inputNotifyClick(void);
extern "C" int inputE7RelativeMouseActive(void);

/* Screen brightness (common/e7brightness): the options menu's Touch & mouse
 * page sets E7.Brightness in ge007.ini, 0 Auto (the phone's light sensor),
 * 1 Low, 2 Mid (default), 3 High; applied on the main thread each loop. */
extern "C" void configRegisterInt(const char *key, int *value, int min, int max);
int g_e7Brightness = 2;
static struct BrightnessSetting {
    BrightnessSetting() { configRegisterInt("E7.Brightness", &g_e7Brightness, 0, 3); }
} s_brightnessSetting;
static void applyBrightness()
{
    static const int kLevels[4] = { 0, 30, 60, 100 };
    const int want = kLevels[qBound(0, g_e7Brightness, 3)];
    if (want != e7brightness_level()) e7brightness_apply(want);
}

/* ---------------------------------------------------------------------- */
/* audio: the game's audio thread queues s16 PCM; AudioThread owns the     */
/* QAudioOutput (it isn't thread-safe) and feeds it every 10 ms. On the    */
/* phone a level frame takes 70-150 ms on the Qt thread: fed from there,   */
/* the 125 ms device buffer ran dry and the sound broke up.                */

class AudioSink {
public:
    AudioSink() : out(0), dev(0), inRate(22050), outRate(22050), deviceBytes(0), phase(0),
                  reqRate(0), reqClose(false), reqSuspend(-1), openResult(0),
                  statIn(0), statLow(0), statMin(1 << 30), wasLow(false) { last[0] = last[1] = 0; statClock.start(); }

    // perf line (port/src/libultra.c): the game's output against real time,
    // and how close the device came to running dry, since the last call
    void stats(char *buf, int len) {
        QMutexLocker lock(&mutex);
        const qint64 ms = statClock.restart();
        const double made = ms > 0 ? statIn / 4.0 / inRate * 1000.0 / ms * 100.0 : 0;
        qsnprintf(buf, len, "audio: game made %d%% of real time, device buffer min %d ms, ran low %d times",
                  int(made + 0.5), statMin == (1 << 30) ? -1 : statMin, statLow);
        statIn = 0; statLow = 0; statMin = 1 << 30;
    }

    // game audio thread: AudioThread opens the device; wait for the result
    bool open(int rate) {
        QMutexLocker lock(&mutex);
        reqRate = rate;
        openResult = -1;
        while (openResult < 0)
            if (!opened.wait(&mutex, 3000)) { reqRate = 0; return false; }
        return openResult == 1;
    }

    // AudioThread, every 10 ms: the requests, then feed the device
    void service() {
        QMutexLocker lock(&mutex);
        if (reqClose) {
            if (out) { out->stop(); delete out; out = 0; dev = 0; }
            reqClose = false;
        }
        if (reqRate) {
            openResult = openDevice(reqRate) ? 1 : 0;
            reqRate = 0;
            opened.wakeAll();
        }
        if (reqSuspend >= 0 && out) {
            if (reqSuspend) out->suspend(); else out->resume();
        }
        reqSuspend = -1;
        pumpLocked();
    }

private:
    bool openDevice(int rate) {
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
        if (out) { out->stop(); delete out; out = 0; dev = 0; }
        inRate = rate;
        outRate = fmt.frequency();
        phase = 0;
        out = new QAudioOutput(info, fmt);
        out->setBufferSize(outRate * 4 / 8);   // ~125 ms
        dev = out->start();
        if (!dev) { delete out; out = 0; return false; }
        return true;
    }

public:

    // game audio thread
    void write(const char *buf, int len) {
        QMutexLocker lock(&mutex);
        if (!out) return;
        statIn += len;
        if (outRate == inRate) pending.append(buf, len);
        else resampleAppend(reinterpret_cast<const qint16 *>(buf), len / 4);
    }

    // game audio thread: in input-rate bytes, which is what the game reasons in
    int queuedBytes() {
        QMutexLocker lock(&mutex);
        const qint64 total = pending.size() + deviceBytes;
        return int(total * inRate / outRate);
    }

    void pumpLocked() {
        if (!out) return;
        deviceBytes = qMax(0, out->bufferSize() - out->bytesFree());
        if (out->state() == QAudio::ActiveState || out->state() == QAudio::IdleState) {
            const int devMs = int(qint64(deviceBytes + pending.size()) * 1000 / (outRate * 4));
            if (devMs < statMin) statMin = devMs;
            if (devMs < 15) { if (!wasLow) statLow++; wasLow = true; }
            else wasLow = false;
        }
        const int n = qMin(out->bytesFree(), pending.size()) & ~3;
        if (n <= 0) return;
        const qint64 written = gameVolume ? gameVolume->write(dev, pending.constData(), n)
                                          : dev->write(pending.constData(), n);
        if (written > 0) pending.remove(0, int(written));
    }

    void suspend() { QMutexLocker lock(&mutex); reqSuspend = 1; }
    void resume()  { QMutexLocker lock(&mutex); reqSuspend = 0; }

    void close() {
        QMutexLocker lock(&mutex);
        reqClose = true;
        pending.clear();
    }

private:
    // linear interpolation, keeps the fractional position across calls. phase is
    // relative to in[0]; -1..0 interpolates from the previous call's last frame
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
    qint16 last[2];
    int reqRate;          // open request (game thread -> AudioThread)
    bool reqClose;
    int reqSuspend;       // -1 none, 0 resume, 1 suspend
    int openResult;       // -1 pending, 0 failed, 1 open
    QWaitCondition opened;
    qint64 statIn;
    int statLow, statMin;
    bool wasLow;
    QElapsedTimer statClock;
};

class AudioPump : public QObject {
    Q_OBJECT
public:
    explicit AudioPump(AudioSink *s) : sink(s) {}
public slots:
    void tick() { sink->service(); }
private:
    AudioSink *sink;
};

// the QAudioOutput's thread: its own event loop (DevSound's callbacks) and
// a 10 ms feed, above the render work (High: TimeCritical is a real-time
// priority above the phone's own servers)
class AudioThread : public QThread {
public:
    explicit AudioThread(AudioSink *s) : sink(s) {}
protected:
    void run() {
        e7FpRunFast();
        e7CpuRegister("sink");
        AudioPump pump(sink);
        QTimer timer;
        QObject::connect(&timer, SIGNAL(timeout()), &pump, SLOT(tick()));
        timer.start(10);
        exec();
        sink->close();
        sink->service();
    }
private:
    AudioSink *sink;
};
// created on the Qt thread before the game starts (QAudioOutput wants its
// owner's event loop); the game only calls open/write through e7fe_audio_*
static AudioSink *g_audio = 0;
static QElapsedTimer g_clock;

/* HDMI cable (TV out): 1 connected, 0 not, -1 unknown. Symbian^3 mirrors the
 * 640x360 screen to the TV (720p, an exact 2x) by itself. Event driven: the
 * accessory server notifies on Qt's active scheduler, so the frame loop makes
 * no IPC calls. Needs no capabilities; where the monitor is missing
 * (EKA2L1) the state stays -1. From the Shipwright E7 frontend. */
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

/* while the cable is in, keep the phone screen (and so the TV picture) on:
   a game played with a Bluetooth keyboard or pad sends no touch events */
// keep the screen on and unlocked while the game is in the foreground (it is
// played with the keyboard or the touch pad, and the intro, loads and cutscenes
// run for minutes without input; a lock takes the GL surface away), and on a
// TV in the background too. Same as Half-Life (halflife/e7/qt/main.cpp).
static void keepAwake(bool foreground) {
    static TvWatch *w = 0;
    static qint64 last = -10000;
    if (!w) w = new TvWatch;
    const qint64 now = g_clock.elapsed();
    if (now - last < 3000) return;
    last = now;
#ifdef Q_OS_SYMBIAN
    if (foreground || w->connected() == 1) User::ResetInactivityTime();
#endif
}

class GameWidget;
static GameWidget *g_widget = 0;
static bool g_quitting = false;

/* The data folder: ROM (baserom.u.z64 / .z64 as the PC port names it),
 * the PC-made sidecars, saves and ge007.ini. The first drive that has
 * \data\GoldenEye wins; mass memory (E:) otherwise. */
static QString findDataDir() {
    const char *drives[] = { "E:", "F:", "C:" };
    for (unsigned i = 0; i < sizeof(drives) / sizeof(drives[0]); i++) {
        const QString d = QString(drives[i]) + "/data/GoldenEye";
        if (QFileInfo(d).isDir()) return d;
    }
    const QString d = "E:/data/GoldenEye";
    QDir().mkpath(d);
    return d;
}

class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), gamepad(e7pad::GyroAim), started(false), active(true), touchSeen(false),
          padStarted(false), padId(-1), padStatus(-1), motionArm(false) {
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        timer.setSingleShot(true);
        connect(&timer, SIGNAL(timeout()), this, SLOT(tick()));
        gamepad.setStackSize(64 * 1024);
    }

    void swap() { swapBuffers(); }
    bool hasPad() const { return padId >= 0; }
    // with a gamepad only the menu button is drawn and takes taps
    bool touchActs(int x, int y) const {
        return !hasPad() || optionsOverlayIsOpen() || e7_touch_with_pad(x, y);
    }

public slots:
    void startGame() {
        GameStartup::write("GoldenEye", "Entering game startup");
        if (started) return;
        makeCurrent();
        static char arg0[] = "ge007";
        static char *argv[] = { arg0, 0 };
        // reserve the fixed-address window first and log where the kernel
        // put it: ROM (0x10000000) and DRAM must both fall inside
        uintptr_t base; size_t size;
        e7MemWindow(&base, &size);
        // the process's own memory, so fast3d never reads a host pointer as
        // an N64 segment ref; again once the game threads exist
        e7MemScanHost();
        // test switch: a file "e7testpads" in the data folder holding a
        // number (1-4) attaches that many idle pads (e7/e7_pad.h), so the
        // multiplayer menu and a split-screen match can be checked without
        // the Bluetooth pad driver
        QFile tp("e7testpads");
        if (tp.open(QIODevice::ReadOnly)) {
            const int n = qBound(1, QString(tp.readAll()).trimmed().toInt(), E7PAD_MAX);
            for (int i = 0; i < n; i++) e7_pad_attach("Test pad", 0, 0);
        }
        if (ge007_main(1, argv) != 0) {
            QMessageBox::critical(this, "GoldenEye 007",
                "The game could not start. See ge007.log in the data folder "
                "(E:\\data\\GoldenEye): the ROM and its sidecars go there.");
            qApp->quit();
            return;
        }
        e7MemScanHost();
        GameStartup::write("GoldenEye", "Game engine initialized");
        started = true;
        timer.start(0);
    }

    void stopGame() {
        gamepad.stop();
        if (padId >= 0) { e7_pad_detach(padId); padId = -1; }
        timer.stop();
        started = false;
        g_quitting = true;
    }

protected:
    // the game draws everything; keep Qt from painting over it
    void initializeGL() { }
    void resizeGL(int, int) { }
    void paintGL() { }
    void paintEvent(QPaintEvent *) { }

    // single-touch fallback (EKA2L1, Qt Simulator) until a real touch event arrives
    void mousePressEvent(QMouseEvent *e)   {
        if (touchSeen) return;
        e7_touch_size(width(), height());
        if (!touchActs(e->x(), e->y())) return;
        touchIds.insert(100);
        e7_touch_down(100, e->x(), e->y());
    }
    void mouseMoveEvent(QMouseEvent *e)    { if (!touchSeen) e7_touch_move(100, e->x(), e->y()); }
    void mouseReleaseEvent(QMouseEvent *)  { if (!touchSeen && touchIds.remove(100)) e7_touch_up(100); }

    void keyPressEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        e7_key(e->key(), 1);
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        e7_key(e->key(), 0);
    }

    bool event(QEvent *e) {
        switch (e->type()) {
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd: {
            QTouchEvent *te = static_cast<QTouchEvent *>(e);
            touchSeen = true;   // Qt also synthesizes mouse events: ignore those
            e7_touch_size(width(), height());
            foreach (const QTouchEvent::TouchPoint &p, te->touchPoints()) {
                const QPoint pos = p.pos().toPoint();
                switch (p.state()) {
                case Qt::TouchPointPressed:
                    if (touchActs(pos.x(), pos.y())) {
                        touchIds.insert(p.id());
                        e7_touch_down(p.id(), pos.x(), pos.y());
                    }
                    break;
                case Qt::TouchPointMoved:    e7_touch_move(p.id(), pos.x(), pos.y()); break;
                case Qt::TouchPointReleased: if (touchIds.remove(p.id())) e7_touch_up(p.id()); break;
                default: break;
                }
            }
            e->accept();
            return true;
        }
        case QEvent::WindowActivate:
        case QEvent::ApplicationActivate:
            active = true;
            if (g_audio) g_audio->resume();
            if (started) timer.start(0);
            break;
        case QEvent::WindowDeactivate:
        case QEvent::ApplicationDeactivate:
            active = false;
            e7vibra_stop();
            if (g_audio) g_audio->suspend();
            break;
        default:
            break;
        }
        return QGLWidget::event(e);
    }

private slots:
    void tick() {
        if (!started) return;
        // read pending touch and key events now: back-to-back zero timers
        // can run ahead of the window server's events, and at ~10 fps the
        // phone then delivered only ~2 touch moves a second (the look jumped,
        // the stick released late). Everything waiting, not one event: one
        // call took about one touch event, so with the stick held too the look
        // finger got a few updates a second. It stops when nothing is left, or
        // after 4 ms. The timer is single shot and restarted below, so this
        // cannot re-enter tick().
        QCoreApplication::processEvents(QEventLoop::AllEvents, 4);
        if (!started) return;
        if (padStarted) updatePad();
        e7_input_tick();
        keepAwake(active);
        videoPumpEvents();
        if (active) makeCurrent();
        const int drew = active ? portRenderWorkerPoll() : 0;
        if (drew && !padStarted) {
            GameStartup::write("GoldenEye", "First frame rendered, starting controller listener");
            padStarted = true;
            gamepad.start();
        }
        // the vibra follows the game's Rumble Pak (port/src/input.c), not
        // while the settings menu is open or the app is in the background
        if (drew) { if (optionsOverlayIsOpen()) e7vibra_stop(); else e7vibra_tick(); }
        applyBrightness();
        // the game threads pace themselves (VI ticks); poll again soon, at
        // once if a frame was just presented (the next may already be queued)
        timer.start(drew ? 0 : 2);
    }

private:
    void updatePad() {
        e7_touch_pad(hasPad());
        const e7pad_state &pad = gamepad.sample();
        const bool motionHeld = gamepad.aimEngaged(
            active && !optionsOverlayIsOpen() && !QApplication::activeModalWidget());
        if (motionHeld && !motionArm) inputNotifyClick();
        motionArm = motionHeld;
        const bool motionAiming = motionHeld && inputE7RelativeMouseActive();
        const QPointF aim = gamepad.aimDelta(motionAiming);
        if (motionAiming) {
            const float mouseCountsPerDegree = 12.0f;
            motionMouse += aim * mouseCountsPerDegree;
            const int dx = int(motionMouse.x()), dy = int(motionMouse.y());
            motionMouse -= QPointF(dx, dy);
            if (dx || dy) SDL_SendMouseMotion(0, 0, 1, dx, dy);
        } else {
            motionMouse = QPointF();
        }
        if (pad.status != padStatus) {
            padStatus = pad.status;
            if (padStatus == E7PAD_LISTENING)
                GameStartup::write("GoldenEye", "Controller listener ready");
            else if (padStatus == E7PAD_CONNECTED)
                GameStartup::write("GoldenEye", "Bluetooth controller connected");
        }
        if (!pad.connected) {
            if (padId >= 0) e7_pad_detach(padId);
            padId = -1;
            return;
        }
        if (padId < 0) {
            padId = e7_pad_attach(pad.name[0] ? pad.name : "DualShock 3",
                                  SDL_CONTROLLER_TYPE_PS3, e7pad_can_rumble());
            if (padId < 0) return;
            GameStartup::write("GoldenEye", "Controller published to the game");
            foreach (int id, touchIds) e7_touch_up(id);
            touchIds.clear();
        }
        static const int mapping[] = {
            SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_LEFTSTICK,
            SDL_CONTROLLER_BUTTON_RIGHTSTICK, SDL_CONTROLLER_BUTTON_START,
            SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
            SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT,
            -1, -1, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
            SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_X
        };
        for (unsigned i = 0; i < sizeof(mapping) / sizeof(mapping[0]); ++i)
            if (mapping[i] >= 0) e7_pad_button(padId, mapping[i], active && (pad.buttons & (1u << i)));
        e7_pad_axis(padId, SDL_CONTROLLER_AXIS_LEFTX, active ? int(pad.axes[E7PAD_LX] * 32767) : 0);
        e7_pad_axis(padId, SDL_CONTROLLER_AXIS_LEFTY, active ? int(pad.axes[E7PAD_LY] * 32767) : 0);
        e7_pad_axis(padId, SDL_CONTROLLER_AXIS_RIGHTX, active ? int(pad.axes[E7PAD_RX] * 32767) : 0);
        e7_pad_axis(padId, SDL_CONTROLLER_AXIS_RIGHTY, active ? int(pad.axes[E7PAD_RY] * 32767) : 0);
        const float lt = pad.triggers[E7PAD_LT] > 0 ? pad.triggers[E7PAD_LT] : (pad.buttons & PadL2 ? 1.f : 0.f);
        const float rt = pad.triggers[E7PAD_RT] > 0 ? pad.triggers[E7PAD_RT] : (pad.buttons & PadR2 ? 1.f : 0.f);
        e7_pad_axis(padId, SDL_CONTROLLER_AXIS_TRIGGERLEFT, active ? int(lt * 32767) : 0);
        e7_pad_axis(padId, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, active ? int(rt * 32767) : 0);
        uint16_t lo, hi;
        e7_pad_rumble(padId, &lo, &hi);
        e7pad_rumble(active ? lo / 65535.f : 0.f, active ? hi / 65535.f : 0.f, 0);
    }

    QTimer timer;
    E7Gamepad gamepad;
    QSet<int> touchIds;
    bool started, active, touchSeen, padStarted;
    int padId, padStatus;
    bool motionArm;
    QPointF motionMouse;
};


/* ---------------------------------------------------------------------- */
/* perf.log (e7fe_perf_line): lines are kept in memory and a lowest-priority
 * thread appends them every 5 s, so the render thread never waits for the
 * memory card. "nolog.on" in the data folder: no log. Fresh each run. */

namespace {
class PerfLog : public QThread {
public:
    static PerfLog &instance() { static PerfLog *p = new PerfLog; return *p; }
    void add(const char *line) {
        if (off) return;
        QMutexLocker l(&lock);
        if (text.size() < 64 * 1024) { text += line; text += '\n'; }
        if (!isRunning()) start(QThread::LowestPriority);
    }
protected:
    void run() {
        for (;;) {
            sleep(5);
            QByteArray out;
            { QMutexLocker l(&lock); out = text; text = QByteArray(); }
            if (out.isEmpty()) continue;
            QFile f("perf.log");
            if (f.open(QIODevice::WriteOnly | QIODevice::Append)) f.write(out);
        }
    }
private:
    PerfLog() : off(QFile::exists("nolog.on")) {
        setStackSize(32 * 1024);
        if (off) return;
        QFile::remove("perf.log");
        text = QByteArray("GoldenEye " E7_GE_VERSION " (") + (QFile::exists("oldshader.on") ? "old" : "lean")
             + " shaders" + (QFile::exists("perfgl.on") ? ", GL timing on" : "") + (e7RunFast ? "" : ", IEEE floats") + ")\n";
    }
    QMutex lock;
    QByteArray text;
    bool off;
};
}

/* ---------------------------------------------------------------------- */
/* Touch controls (e7fe_touch_draw): the look of the other E7 ports' touch
 * buttons (Shipwright): QPainter-drawn antialiased discs with line icons,
 * cached as textures and drawn as quads by a tiny program. The game's
 * renderer (fast3d) records the GL state it has set; e7GlForeignBegin/End
 * (port/fast3d/gfx_opengl.cpp) prepare it for these quads and put it back. */
extern "C" void e7GlForeignBegin(int w, int h);
extern "C" void e7GlForeignEnd(void);

namespace {

const char *kTouchVS =
    "attribute vec2 pos; attribute vec2 uv; uniform vec2 scale; varying vec2 v;\n"
    "void main(){ v = uv; gl_Position = vec4(pos.x*scale.x-1.0, 1.0-pos.y*scale.y, 0.0, 1.0); }\n";
const char *kTouchFS =
    "precision mediump float; varying vec2 v; uniform sampler2D tex; uniform float alpha;\n"
    "void main(){ vec4 c = texture2D(tex, v); gl_FragColor = vec4(c.rgb, c.a*alpha); }\n";

class TouchDraw {
public:
    TouchDraw() : prog(0), failed(false) {}

    void draw(const E7TouchSprite *sp, int n, const char *banner, int w, int h) {
        if (failed || (!prog && !init())) return;
        e7GlForeignBegin(w, h);     // fast3d's state is known there: no glGet*
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);   // keep the surface opaque
        glUseProgram(prog);
        glUniform2f(uScale, 2.0f / w, 2.0f / h);
        const float k = qMin(w / 640.0f, h / 360.0f), ox = w / 640.0f, oy = h / 360.0f;
        for (int i = 0; i < n; i++) {
            const int px = qMax(8, int(sp[i].size * k + 0.5f));
            glUniform1f(uAlpha, sp[i].alpha);
            quad(tex(sp[i].icon, px, sp[i].pressed != 0, sp[i].selected != 0),
                 sp[i].x * ox - px / 2.0f, sp[i].y * oy - px / 2.0f, px, px);
        }
        if (banner) {
            const int bw = int(360 * k), bh = int(30 * k);
            glUniform1f(uAlpha, 1.0f);
            quad(textTex(QString::fromUtf8(banner), bw, bh), (w - bw) / 2.0f, 6 * k, bw, bh);
        }
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        e7GlForeignEnd();
    }

private:
    GLuint prog;
    GLint uScale, uAlpha;
    bool failed;
    QHash<QString, GLuint> cache;

    static GLuint compile(GLenum type, const char *src) {
        GLuint sh = glCreateShader(type);
        glShaderSource(sh, 1, &src, 0);
        glCompileShader(sh);
        return sh;
    }
    bool init() {
        GLuint p = glCreateProgram();
        glAttachShader(p, compile(GL_VERTEX_SHADER, kTouchVS));
        glAttachShader(p, compile(GL_FRAGMENT_SHADER, kTouchFS));
        glBindAttribLocation(p, 0, "pos");
        glBindAttribLocation(p, 1, "uv");
        glLinkProgram(p);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(p); failed = true; return false; }
        glUseProgram(p);     // e7GlForeignEnd puts fast3d's back
        glUniform1i(glGetUniformLocation(p, "tex"), 0);
        uScale = glGetUniformLocation(p, "scale");
        uAlpha = glGetUniformLocation(p, "alpha");
        prog = p;
        return true;
    }

    void quad(GLuint t, float x, float y, float w, float h) {
        const GLfloat v[] = { x, y, 0, 0,  x + w, y, 1, 0,  x, y + h, 0, 1,  x + w, y + h, 1, 1 };
        glBindTexture(GL_TEXTURE_2D, t);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, v);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, v + 2);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    GLuint upload(const QImage &img) {
        const QImage gl = QGLWidget::convertToGLFormat(img.convertToFormat(QImage::Format_ARGB32)).mirrored(false, true);
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, gl.width(), gl.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, gl.constBits());
        return t;
    }

    GLuint textTex(const QString &text, int w, int h) {
        const QString key = QString("#%1|%2x%3").arg(text).arg(w).arg(h);
        QHash<QString, GLuint>::const_iterator it = cache.constFind(key);
        if (it != cache.constEnd()) return it.value();
        QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
        img.fill(0);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 190));
        p.drawRoundedRect(QRectF(1, 1, w - 2, h - 2), 8, 8);
        QFont f = p.font();
        f.setBold(true);
        f.setPixelSize(qMax(10, h * 9 / 20));
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(0, 0, w, h), Qt::AlignCenter, text);
        p.end();
        const GLuint t = upload(img);
        cache.insert(key, t);
        return t;
    }

    // white line icons with a soft shadow, in a 100x100 box around the centre
    static void icon(QPainter &p, int id, const QRectF &r) {
        const qreal u = qMin(r.width(), r.height());
        p.save();
        p.translate(r.center());
        p.scale(u / 100.0, u / 100.0);
        for (int pass = 0; pass < 2; pass++) {
            p.save();
            if (pass == 0) p.translate(2.5, 2.5);
            const QColor c = pass ? QColor(255, 255, 255) : QColor(0, 0, 0, 150);
            p.setPen(QPen(c, 9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            switch (id) {
            case E7TI_A: case E7TI_B: {
                QFont f = p.font();
                f.setBold(true);
                f.setPixelSize(78);
                p.setFont(f);
                p.setPen(c);
                p.drawText(QRectF(-50, -50, 100, 100), Qt::AlignCenter, id == E7TI_A ? "A" : "B");
                break;
            }
            case E7TI_FIRE:                       // crosshair
                p.drawEllipse(QPointF(0, 0), 26, 26);
                p.drawLine(QPointF(0, -46), QPointF(0, -16)); p.drawLine(QPointF(0, 16), QPointF(0, 46));
                p.drawLine(QPointF(-46, 0), QPointF(-16, 0)); p.drawLine(QPointF(16, 0), QPointF(46, 0));
                break;
            case E7TI_AIM:                        // scope: ring with a centre dot
                p.drawEllipse(QPointF(0, 0), 38, 38);
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawEllipse(QPointF(0, 0), 10, 10);
                break;
            case E7TI_RELOAD: {                   // circular arrow
                p.drawArc(QRectF(-34, -34, 68, 68), 60 * 16, 290 * 16);
                QPolygonF t;
                t << QPointF(10, -48) << QPointF(34, -30) << QPointF(6, -18);
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawPolygon(t);
                break;
            }
            case E7TI_CROUCH:                     // down chevron over a floor line
                p.drawPolyline(QPolygonF() << QPointF(-30, -34) << QPointF(0, -4) << QPointF(30, -34));
                p.drawLine(QPointF(-38, 30), QPointF(38, 30));
                break;
            case E7TI_START:                      // pause bars
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawRoundedRect(QRectF(-26, -32, 18, 64), 4, 4);
                p.drawRoundedRect(QRectF(8, -32, 18, 64), 4, 4);
                break;
            case E7TI_MENU:                       // three lines
                p.drawLine(QPointF(-34, -26), QPointF(34, -26));
                p.drawLine(QPointF(-34, 0), QPointF(34, 0));
                p.drawLine(QPointF(-34, 26), QPointF(34, 26));
                break;
            }
            p.restore();
        }
        p.restore();
    }

    GLuint tex(int id, int s, bool pressed, bool selected) {
        const QString key = QString("%1|%2|%3|%4").arg(id).arg(s).arg(pressed).arg(selected);
        QHash<QString, GLuint>::const_iterator it = cache.constFind(key);
        if (it != cache.constEnd()) return it.value();
        QImage img(s, s, QImage::Format_ARGB32_Premultiplied);
        img.fill(0);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        const QRectF r(2, 2, s - 4, s - 4);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 90));               // soft dark rim
        p.drawEllipse(r);
        QColor edge = pressed ? QColor(255, 200, 120) : QColor(255, 255, 255, 210);
        if (selected) edge = QColor(120, 220, 255);
        QColor fill(60, 66, 80, 150);
        switch (id) {
        case E7TI_FIRE:  fill = QColor(200, 40, 40, 170); break;
        case E7TI_A:     fill = QColor(40, 80, 200, 170); break;     // N64 colours
        case E7TI_B:     fill = QColor(30, 150, 60, 170); break;
        case E7TI_START: fill = QColor(190, 40, 40, 160); break;
        case E7TI_STICK: fill = QColor(60, 66, 80, 90); break;
        case E7TI_KNOB:  fill = QColor(230, 230, 235, 200); break;
        }
        if (pressed && id != E7TI_KNOB) fill = QColor(230, 110, 20, 200);
        p.setPen(QPen(edge, qMax(2.0, s / 30.0)));
        p.setBrush(fill);
        const QRectF f = r.adjusted(2, 2, -2, -2);
        p.drawEllipse(f);
        if (id != E7TI_STICK && id != E7TI_KNOB) {
            const qreal pad = f.width() * 0.22;
            icon(p, id, f.adjusted(pad, pad, -pad, -pad));
        }
        p.end();
        const GLuint t = upload(img);
        cache.insert(key, t);
        return t;
    }
};

TouchDraw *g_touchDraw;

}

/* ---------------------------------------------------------------------- */
/* e7_frontend.h                                                           */

extern "C" {

void e7fe_render_size(uint32_t *w, uint32_t *h) {
    *w = g_widget ? g_widget->width() : 640;
    *h = g_widget ? g_widget->height() : 360;
}

void e7fe_swap_buffers(void) { if (g_widget) g_widget->swap(); }
void e7fe_perf_line(const char *line) { PerfLog::instance().add(line); }

void e7fe_touch_draw(const E7TouchSprite *s, int n, const char *banner) {
    if (!g_widget) return;
    if (!g_touchDraw) g_touchDraw = new TouchDraw;
    g_touchDraw->draw(s, n, banner, g_widget->width(), g_widget->height());
}

double e7fe_now_ms(void) { return double(g_clock.elapsed()); }   // Qt 4.7: ms only

int e7fe_running(void) { return g_quitting ? 0 : 1; }

int e7fe_audio_open(int rate, int channels) {
    if (channels != 2 || !g_audio) return 0;
    return g_audio->open(rate) ? 1 : 0;
}
void e7fe_audio_close(void) { if (g_audio) g_audio->close(); }
void e7fe_audio_write(const void *buf, int len) {
    if (g_audio) g_audio->write(static_cast<const char *>(buf), len);
}
void e7fe_audio_stats(char *buf, int len) {
    if (g_audio) g_audio->stats(buf, len); else qsnprintf(buf, len, "audio: closed");
}
int e7fe_audio_queued_bytes(void) { return g_audio ? g_audio->queuedBytes() : 0; }

} // extern "C"

/* ---------------------------------------------------------------------- */

int main(int argc, char *argv[]) {
    GameStartup::write("GoldenEye", "Entered main", QIODevice::Truncate);
    // Reserve the fixed-address window before Qt and the GL widget map
    // anything: on the phone the GL surface/GPU mappings take the address
    // space low in the process, and a window reserved after them started at
    // 0x25c00000 -- above the DRAM arena (0x20000000), so the boot stopped.
    e7MemReserve();
    QApplication app(argc, argv);
    GameVolume volume;
    gameVolume = &volume;
    volume.start(QDir::fromNativeSeparators(QApplication::applicationDirPath()) + "/goldeneye-volume.ini");
    GameStartup::write("GoldenEye", "QApplication created");
    g_clock.start();

    const QString data = findDataDir();
    QDir::setCurrent(data);
    chdir(QDir::toNativeSeparators(data).toLocal8Bit().constData());

    e7RunFast = !QFile::exists("ieee.on");
    e7FpRunFast();
    e7CpuRegister("render");
    e7SamplerStart();

    g_audio = new AudioSink;
    AudioThread audioThread(g_audio);
    audioThread.setStackSize(64 * 1024);
    audioThread.start(QThread::HighPriority);

    QGLFormat fmt;
    fmt.setDepth(true);
    fmt.setDepthBufferSize(16);     // BCM2727: 16-bit depth is the fast path
    fmt.setAlpha(false);
    fmt.setDoubleBuffer(true);
    fmt.setSwapInterval(0);         // the game paces frames itself

    GameStartup::write("GoldenEye", "Creating OpenGL widget");
    GameWidget w(fmt);
    g_widget = &w;
    w.showFullScreen();
    GameStartup::window("GoldenEye", w);
    w.setFocus();

    QTimer::singleShot(0, &w, SLOT(startGame()));
    QObject::connect(&app, SIGNAL(aboutToQuit()), &w, SLOT(stopGame()));
    const int rc = app.exec();
    w.stopGame();
    g_widget = 0;
    // the game's threads are still running: leave without global destructors
    _exit(rc);
}

#include "main.moc"
