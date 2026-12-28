/*
 * Bounce Boing Touch Voyage on the Nokia E7: Qt 4.7 frontend.
 *
 * Fullscreen GLES2 surface, touch gestures, QWERTY, Bluetooth gamepad with
 * tilt, sound. The game is the original ARM program (src/, tools/convert.py)
 * and talks to us through bb.h. It runs on a stack of its own on this thread,
 * so host_*() below must not leave, throw or run event loops.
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
#include <QAudioDeviceInfo>
#include <QHash>
#include <QSettings>
#include <QMutex>
#include <QThread>
#include <cstdio>
#include <cstring>
#include <cmath>
#include "../../../common/gamevolume/gamevolume.h"
#include "../../../common/e7input/e7input.h"
#include "e7pad_game.h"
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#include <e32math.h>
#include <hal.h>
#endif
#include "../src/bb.h"

static GameVolume *g_volume = 0;

static quint64 nowUs() {
#ifdef Q_OS_SYMBIAN
    static TInt freq = 0;
    static TUint last = 0;
    static TUint64 total = 0;
    if (!freq && (HAL::Get(HAL::EFastCounterFrequency, freq) != KErrNone || freq <= 0)) freq = 1000000;
    const TUint c = User::FastCounter();
    total += TUint(c - last);
    last = c;
    return total * 1000000 / TUint(freq);
#else
    static QElapsedTimer t;
    if (!t.isValid()) t.start();
    return t.nsecsElapsed() / 1000;
#endif
}

/* ---------------------------------------------------------------------- */
/* E:\data\BounceEndless\perf.log, new at each start: the game's messages, and a
 * line every 5 s with the frame rate and where the time went. Written by a
 * lowest-priority thread. A file nolog.on there: no log. */
class PerfLog : public QThread {
public:
    PerfLog() : dir("E:/data/BounceEndless"), off(QFile::exists(dir + "/nolog.on")) {
        setStackSize(32 * 1024);
        if (off || !QDir().mkpath(dir)) { off = true; return; }
        QFile::remove(dir + "/perf.log");
        text = "Bounce " BB_VERSION "\n";
    }
    void add(const char *line) {
        if (off) return;
        QMutexLocker l(&lock);
        if (text.size() < 32 * 1024) { text += line; text += '\n'; }
        if (!isRunning()) start(QThread::LowestPriority);
    }
    void flush() {
        QByteArray out;
        { QMutexLocker l(&lock); out = text; text = QByteArray(); }
        if (out.isEmpty()) return;
        QFile f(dir + "/perf.log");
        if (f.open(QIODevice::WriteOnly | QIODevice::Append)) f.write(out);
    }
protected:
    void run() { for (;;) { sleep(5); flush(); } }
private:
    QString dir;
    QMutex lock;
    QByteArray text;
    bool off;
};
static PerfLog *g_perf = 0;

/* ---------------------------------------------------------------------- */
/* The game makes 8000 Hz mono; the phone gets it at 48 or 44.1 kHz stereo */
class AudioSink : public QObject {
public:
    AudioSink() : out(0), dev(0), rate(48000), ringRead(0), ringCount(0), phase(0), prev(0) { }
    bool open() {
        QAudioFormat fmt;
        fmt.setFrequency(48000); fmt.setChannels(2); fmt.setSampleSize(16);
        fmt.setCodec("audio/pcm"); fmt.setByteOrder(QAudioFormat::LittleEndian);
        fmt.setSampleType(QAudioFormat::SignedInt);
        const QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
        if (!info.isFormatSupported(fmt)) fmt = info.nearestFormat(fmt);
        if (fmt.channels() != 2 || fmt.sampleSize() != 16) return false;
        rate = fmt.frequency();
        out = new QAudioOutput(info, fmt, this);
        out->setBufferSize(rate * 4 / 10);
        dev = out->start();
        return dev != 0;
    }
    /* called on the game's stack: only stores */
    void push(const s16 *pcm, int n) {
        for (int i = 0; i < n && ringCount < RING; i++) ring[(ringRead + ringCount++) & (RING - 1)] = pcm[i];
    }
    int queued() const {
        if (!dev) return RING;                  /* no sound: ask for none */
        const int device = qMax(0, out->bufferSize() - out->bytesFree());
        return ringCount + (device + pending.size()) / 4 * 8 / (rate / 1000);
    }
    void pump() {
        if (!dev) { ringCount = 0; return; }
        const int step = 8000 * 65536 / rate;
        const int have = pending.size();
        const int make = int((qint64(ringCount) << 16) / step) + 1;
        pending.resize(have + make * 4);
        qint16 *o = reinterpret_cast<qint16 *>(pending.data() + have);
        int n = 0;
        while (ringCount > 0 && n < make) {
            const int next = ring[ringRead & (RING - 1)];
            const qint16 v = qint16(prev + ((next - prev) * (phase >> 4) >> 12));
            *o++ = v; *o++ = v; n++;
            phase += step;
            if (phase >= 65536) { phase -= 65536; prev = next; ringRead = (ringRead + 1) & (RING - 1); ringCount--; }
        }
        pending.resize(have + n * 4);
        const int k = qMin(out->bytesFree(), pending.size()) & ~3;
        if (k <= 0) return;
        const qint64 w = g_volume->write(dev, pending.constData(), k);
        if (w > 0) pending.remove(0, int(w));
    }
    void suspend() { if (dev) out->suspend(); }
    void resume() { if (dev) out->resume(); }
private:
    enum { RING = 8192 };
    QAudioOutput *out;
    QIODevice *dev;
    int rate, ringRead, ringCount, phase, prev;
    qint16 ring[RING];
    QByteArray pending;
};
static AudioSink *g_audio = 0;
static quint64 g_paused = 0;        /* time the game must not see */

extern "C" {
unsigned long long host_time_us(void) { return nowUs() - g_paused; }
int  host_audio_queued(void) { return g_audio ? g_audio->queued() : 1 << 20; }
void host_audio_write(const s16 *pcm, int n) { if (g_audio) g_audio->push(pcm, n); }
void host_log(const char *line) { if (g_perf) g_perf->add(line); }
}

/* ---------------------------------------------------------------------- */
/* Keys and pad buttons mean one thing in a level and another in the menus.
 * What a press means is fixed when it starts, so holding a button while the
 * screen changes does nothing on the next one. */
enum Act { ActUp, ActDown, ActLeft, ActRight, ActJump, ActForm, ActOk, ActBack, ActPause, ActNone };
static u32 meaning(Act a) {
    const bool game = bb_in_game();
    const u32 ok = bb_ok_is_softkey() ? K_LSK : K_SELECT;
    switch (a) {
    case ActUp: return K_UP;
    case ActDown: return K_DOWN;
    case ActLeft: return K_LEFT;
    case ActRight: return K_RIGHT;
    case ActJump: return game ? K_JUMP : ok;
    case ActForm: return game ? K_FORM : 0;
    case ActOk: return game ? K_JUMP : ok;
    case ActBack: return game ? 0 : K_RSK;
    case ActPause: return game ? K_LSK : ok;
    default: return 0;
    }
}

class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), started(false), active(true), gamepad(e7pad::TiltMove), padButtons(0),
          padConnected(false), kind(0), touchSeen(false), stoppedAt(0), pressed(0) {
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        timer.setSingleShot(true);
        connect(&timer, SIGNAL(timeout()), this, SLOT(tick()));
        memset(padHeld, 0, sizeof padHeld);
        memset(&perf, 0, sizeof perf);
        clock.start();
    }

public slots:
    void startGame() {
        if (started) return;
        GameStartup::write("Bounce", "Starting the game");
        const QString own = QDir::fromNativeSeparators(QApplication::applicationDirPath());
        QStringList at;
        at << own + "/bounce.pak" << "E:/private/E1A57018/bounce.pak" << "C:/private/E1A57018/bounce.pak" << "F:/private/E1A57018/bounce.pak";
        QString pak;
        foreach (const QString &p, at) if (QFile::exists(p)) { pak = p; break; }
        makeCurrent();
        QDir().mkpath(own);
        bb_show_smooth(Prefs().value("smoothing", true).toBool());
        if (pak.isEmpty() || !bb_gl_init() || !bb_init(QDir::toNativeSeparators(pak).toLocal8Bit().constData(),
                                                       QDir::toNativeSeparators(own).toLocal8Bit().constData())) {
            GameStartup::write("Bounce", pak.isEmpty() ? "bounce.pak is missing" : "The game could not start");
            QMessageBox::critical(this, "Bounce", pak.isEmpty() ? tr("The game's files are missing. Install the game again.")
                                                                : tr("The game could not start."));
            qApp->quit();
            return;
        }
        started = true;
#ifdef Q_OS_SYMBIAN
        gamepad.start();
#endif
        timer.start(0);
    }
    void stopGame() {
        timer.stop();
        if (!started) return;
        started = false;
        gamepad.quit();
        gamepad.wait();
    }

protected:
    void initializeGL() { }
    void resizeGL(int, int) { }
    void paintGL() { }
    void paintEvent(QPaintEvent *) { }

    bool event(QEvent *e) {
        switch (e->type()) {
        case QEvent::TouchBegin: case QEvent::TouchUpdate: case QEvent::TouchEnd:
            touchSeen = true;       /* Qt also makes mouse events out of touches */
            foreach (const QTouchEvent::TouchPoint &p, static_cast<QTouchEvent *>(e)->touchPoints()) {
                if (p.state() == Qt::TouchPointPressed) down(p.id(), p.pos());
                else if (p.state() == Qt::TouchPointMoved) move(p.id(), p.pos());
                else if (p.state() == Qt::TouchPointReleased) up(p.id(), p.pos());
            }
            if (e->type() == QEvent::TouchEnd) fingers.clear();
            e->accept();
            return true;
        case QEvent::WindowActivate: case QEvent::ApplicationActivate: setActive(true); break;
        case QEvent::WindowDeactivate: case QEvent::ApplicationDeactivate: setActive(false); break;
        default: break;
        }
        return QGLWidget::event(e);
    }
    void mousePressEvent(QMouseEvent *e) { if (!touchSeen) down(100, e->posF()); }
    void mouseMoveEvent(QMouseEvent *e) { if (!touchSeen) move(100, e->posF()); }
    void mouseReleaseEvent(QMouseEvent *e) { if (!touchSeen) up(100, e->posF()); }

    static Act actOf(int key) {
        switch (key) {
        case Qt::Key_Up: case Qt::Key_W: return ActUp;
        case Qt::Key_Down: case Qt::Key_S: return ActDown;
        case Qt::Key_Left: case Qt::Key_A: return ActLeft;
        case Qt::Key_Right: case Qt::Key_D: return ActRight;
        case Qt::Key_Space: case Qt::Key_J: return ActJump;
        case Qt::Key_Shift: case Qt::Key_K: case Qt::Key_Control: return ActForm;
        case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Select: return ActOk;
        case Qt::Key_Backspace: case Qt::Key_Escape: return bb_in_game() ? ActPause : ActBack;
        case Qt::Key_P: return ActPause;
        default: return ActNone;
        }
    }
    void keyPressEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        const int k = e7input_key(e);
        const Act a = started ? actOf(k) : ActNone;
        if (a == ActNone) { QGLWidget::keyPressEvent(e); return; }
        const u32 m = meaning(a);
        keysHeld.insert(k, m);
        pressed |= m;               /* also when it is up again before the next picture */
        kind = 1;
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        if (!keysHeld.remove(e7input_key(e))) QGLWidget::keyReleaseEvent(e);
    }

private slots:
    void tick() {
        if (!started || !active) return;
        if (QApplication::activeModalWidget()) {        /* the gamepad dialog: hold the game */
            if (!stoppedAt) { stoppedAt = nowUs(); if (g_audio) g_audio->suspend(); }
            timer.start(50);
            return;
        }
        resumeClock();
        const quint64 t0 = nowUs();
        input();
        makeCurrent();
        const int on = bb_frame();
        const quint64 t1 = nowUs();
        if (bb_has_picture()) bb_draw(width(), height());
        const quint64 t2 = nowUs();
        if (bb_has_picture()) swapBuffers();
        const quint64 t3 = nowUs();
        if (g_audio) g_audio->pump();
        if (!on) { qApp->quit(); return; }
        if (bb_settings_wanted()) { release(); gamepad.showSettings(this, true); }
        if (bb_tilt_toggled()) setTilt(!gamepad.motion().config().enabled);
        if (bb_smooth_toggled()) { bb_show_smooth(!bb_smooth); Prefs().setValue("smoothing", bb_smooth != 0); }
        count(t0, t1, t2, t3);
        const quint64 used = nowUs() - t0;
        timer.start(used < 15000 ? int((16000 - used) / 1000) : 0);
    }

private:
    /* ---- touch: drag anywhere to roll, tap to jump, two fingers at once to
     * change form, tap the top left corner to pause, hold a side edge to turn */
    struct Finger { QPointF from, at; qint64 since; bool dragged, used, menu; };
    QPointF logical(const QPointF &p) const { return QPointF(p.x() * SCR_W / qMax(1, width()), p.y() * SCR_H / qMax(1, height())); }
    void down(int id, const QPointF &pos) {
        if (!started) return;
        Finger f;
        f.from = f.at = logical(pos); f.since = clock.elapsed();
        f.dragged = f.used = false; f.menu = !bb_in_game();
        if (!f.menu) for (QHash<int, Finger>::iterator i = fingers.begin(); i != fingers.end(); ++i)
            if (!i->used && !i->dragged && !i->menu && f.since - i->since < 200) { i->used = f.used = true; pulse(K_FORM); break; }
        fingers.insert(id, f);
        kind = 0;
    }
    void move(int id, const QPointF &pos) {
        QHash<int, Finger>::iterator f = fingers.find(id);
        if (f == fingers.end()) return;
        f->at = logical(pos);
        const QPointF d = f->at - f->from;
        if (f->dragged || f->used || qMax(qAbs(d.x()), qAbs(d.y())) < (f->menu ? 20 : 7)) return;
        f->dragged = true;
        if (f->menu) swipe(d);
    }
    void up(int id, const QPointF &pos) {
        move(id, pos);
        if (!fingers.contains(id)) return;
        const Finger f = fingers.take(id);
        const qint64 held = clock.elapsed() - f.since;
        if (f.used || f.dragged) return;
        if (f.menu != !bb_in_game()) return;            /* the screen changed under it */
        if (f.menu) tapMenu(f.at);
        else if (f.at.x() < 60 && f.at.y() < 45) pulse(K_LSK);
        else if (held < 280) pulse(K_JUMP);
    }
    void swipe(const QPointF &d) {
        pulse(qAbs(d.x()) > qAbs(d.y()) ? (d.x() < 0 ? K_LEFT : K_RIGHT) : (d.y() < 0 ? K_UP : K_DOWN));
    }
    void tapMenu(const QPointF &p) {
        if (bb_menu_tap(int(p.x()), int(p.y()))) return;
        if (bb_ok_is_softkey()) pulse(K_LSK);
        else if (p.y() > SCR_H - 34 && (p.x() < 90 || p.x() > SCR_W - 90)) pulse(p.x() < 90 ? K_LSK : K_RSK);
        else if (!bb_on_menu_page()) pulse(K_SELECT);   /* the world map */
    }
    void pulse(u32 k) { pulses.insert(k, 5); }

    struct Prefs : QSettings { Prefs() : QSettings(QSettings::IniFormat, QSettings::UserScope, "e7bounceendless", "settings") {} };
    void setTilt(bool on) {
        gamepad.setMotionEnabled(on);
        e7pad_rumble(0, on ? 1 : 0, 150);
    }
    void release() { keysHeld.clear(); fingers.clear(); pulses.clear(); pressed = 0; memset(padHeld, 0, sizeof padHeld); bb_keys(0); bb_stick(0, 0); }

    void input() {
        u32 keys = pressed;
        pressed = 0;
        float x = 0, y = 0;
        const bool game = bb_in_game();
        foreach (u32 k, keysHeld) keys |= k;
        for (QHash<u32, int>::iterator i = pulses.begin(); i != pulses.end();) {
            keys |= i.key();
            if (--i.value() <= 0) i = pulses.erase(i); else ++i;
        }
        const qint64 now = clock.elapsed();
        foreach (const Finger &f, fingers) {
            if (f.menu || f.used) continue;
            if (f.dragged) {
                x = (f.at.x() - f.from.x()) / 48.0f; y = (f.from.y() - f.at.y()) / 48.0f;
            } else if (now - f.since > 300) {
                if (f.at.x() < 45) keys |= K_LEFT; else if (f.at.x() > SCR_W - 45) keys |= K_RIGHT;
            }
        }

        const e7pad_state &pad = gamepad.sample();
        padConnected = pad.connected != 0;
        const bool tilt = gamepad.motion().config().enabled;
        bb_show_tilt(tilt);
        if (padConnected) {
            static const struct { unsigned bit; Act act; } MAP[] = {
                { PadUp, ActUp }, { PadDown, ActDown }, { PadLeft, ActLeft }, { PadRight, ActRight },
                { PadL1, ActLeft }, { PadR1, ActRight }, { PadCross, ActJump }, { PadR2, ActJump },
                { PadSquare, ActForm }, { PadTriangle, ActForm }, { PadL2, ActForm }, { PadCircle, ActBack }, { PadStart, ActPause } };
            const unsigned went = pad.buttons & ~padButtons;
            for (unsigned i = 0; i < sizeof MAP / sizeof MAP[0]; i++) {
                if (went & MAP[i].bit) padHeld[i] = meaning(MAP[i].act);
                if (!(pad.buttons & MAP[i].bit)) padHeld[i] = 0;
                keys |= padHeld[i];
            }
            if (went & PadSelect) setTilt(!tilt);
            if (went & PadR3) setTilt(true);            /* the pose now is level */
            const float px = pad.axes[E7PAD_LX], py = -pad.axes[E7PAD_LY];
            if (px * px + py * py > 0.0064f) { x = px; y = py; }
            else if (game && x == 0 && y == 0) gamepad.motion().tiltStick(&x, &y);  /* tilt only rolls the ball */
            if (game && pad.axes[E7PAD_RX] < -0.35f) keys |= K_LEFT;
            if (game && pad.axes[E7PAD_RX] > 0.35f) keys |= K_RIGHT;
            if (went || px * px + py * py > 0.1f) kind = 2;
        } else memset(padHeld, 0, sizeof padHeld);
        padButtons = padConnected ? pad.buttons : 0;
        bb_input_kind(kind == 2 && tilt && pad.motion_valid ? 3 : kind == 2 && !padConnected ? 0 : kind);
        bb_keys(keys);
        bb_stick(x, y);
    }

    void resumeClock() {
        if (!stoppedAt) return;
        g_paused += nowUs() - stoppedAt;
        stoppedAt = 0;
        if (g_audio) g_audio->resume();
    }
    void setActive(bool on) {
        if (on == active) return;
        active = on;
        if (!started) return;
        if (on) { timer.start(0); return; }             /* tick() resumes the clock */
        timer.stop();
        release();
        if (bb_in_game()) pulse(K_LSK);                 /* come back to the pause menu */
        if (!stoppedAt) { stoppedAt = nowUs(); if (g_audio) g_audio->suspend(); }
    }

    void count(quint64 t0, quint64 t1, quint64 t2, quint64 t3) {
        if (!perf.since) perf.since = t0;
        perf.n++; perf.game += t1 - t0; perf.gl += t2 - t1; perf.swap += t3 - t2;
        perf.tris += bb_stat.tris; perf.draws += bb_stat.batches; perf.uploads += bb_stat.uploads;
        if (t3 - t0 > perf.worst) perf.worst = t3 - t0;
        if (t3 - perf.since < 5000000) return;
        char b[260];
        const float n = perf.n * 1000.0f;
        snprintf(b, sizeof b, "%6.1fs %s fps %4.1f | game %4.1f gl %4.1f swap %4.1f worst %4.0f ms | draws %3u tris %4u uploads %u tex %u KB | smooth %d pad %d motion %d",
                 double(t3 / 1e6), bb_in_game() ? "level" : "menu ", double(perf.n * 1e6 / (t3 - perf.since)),
                 double(perf.game / n), double(perf.gl / n), double(perf.swap / n), double(perf.worst / 1000.0f),
                 unsigned(perf.draws / perf.n), unsigned(perf.tris / perf.n), unsigned(perf.uploads), unsigned(bb_stat.texBytes / 1024),
                 bb_smooth, padConnected, gamepad.motion().ready());
        host_log(b);
        memset(&perf, 0, sizeof perf);
    }

    QTimer timer;
    bool started, active;
    E7Gamepad gamepad;
    unsigned padButtons;
    u32 padHeld[16];
    bool padConnected;
    int kind;
    bool touchSeen;
    quint64 stoppedAt;
    QElapsedTimer clock;
    QHash<int, Finger> fingers;
    QHash<int, u32> keysHeld;
    QHash<u32, int> pulses;
    u32 pressed;
    struct { quint64 since, game, gl, swap, worst; unsigned n, tris, draws, uploads; } perf;
};

int main(int argc, char *argv[]) {
    GameStartup::write("Bounce", "Entered main", QIODevice::Truncate);
#ifdef Q_OS_SYMBIAN
    User::SetFloatingPointMode(EFpModeRunFast);     /* tiny numbers must not trap into the kernel */
#endif
    QApplication app(argc, argv);
    e7brightness_init();
    e7input_allow_parallel();
    GameVolume volume;
    g_volume = &volume;
    volume.start(QDir::fromNativeSeparators(QApplication::applicationDirPath()) + "/bounce-volume.ini");
    g_perf = new PerfLog;
    AudioSink audio;
    if (audio.open()) g_audio = &audio; else host_log("no sound output");

    QGLFormat fmt;
    fmt.setDepth(true);
    fmt.setDepthBufferSize(16);
    fmt.setAlpha(false);
    fmt.setDoubleBuffer(true);
    fmt.setSwapInterval(0);
    GameWidget w(fmt);
    w.showFullScreen();
    GameStartup::window("Bounce", w);
    w.setFocus();
    QTimer::singleShot(0, &w, SLOT(startGame()));
    QObject::connect(&app, SIGNAL(aboutToQuit()), &w, SLOT(stopGame()));
    const int rc = app.exec();
    w.stopGame();
    g_audio = 0;
    g_perf->flush();
    return rc;
}

#include "main.moc"
