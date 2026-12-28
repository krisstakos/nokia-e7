/*
 * Quake II on the Nokia E7: Qt 4.7 frontend.
 *
 * Owns the fullscreen GLES2 surface, the frame loop, QWERTY + multitouch input,
 * the on-screen touch controls and audio via QAudioOutput. The engine is in
 * libquake2.a and talks to us through e7_host.h. The software renderer's 8-bit
 * frame arrives as RGB565 in e7host_present(), which draws it scaled to the
 * whole screen plus the touch overlay and swaps buffers.
 *
 * HDMI TV out: Symbian^3 mirrors the screen to the TV by itself (640x360 ->
 * 720p, an exact 2x) and routes the sound there too. TvWatch only tells the
 * engine the cable state (it can then draw just the MENU button) and keeps
 * the screen, and so the TV picture, from timing out while the cable is in.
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
#include <QImage>
#include <QPainter>
#include <QAudioOutput>
#include <QAudioDeviceInfo>
#include <QIODevice>
#include <QByteArray>
#include <QHash>
#include <cstring>
#include <GLES2/gl2.h>
#include <QUdpSocket>
#include <QHostInfo>
#include <QHostAddress>
#include <QAccelerometer>
QTM_USE_NAMESPACE
#ifdef Q_OS_SYMBIAN
#include <accmonitor.h>
#endif

#include "e7_host.h"
#include "e7vibra.h"
#include "../../../common/gamevolume/gamevolume.h"
#include "../../../common/e7input/e7input.h"
extern "C" void Sys_Printf(const char *fmt, ...);
static GameVolume *g_volume;   // the phone's volume keys scale the game's sound (common/gamevolume)

/* ---------------------------------------------------------------------- */
/* audio: the engine's sound ring is pulled and fed to QAudioOutput        */

class AudioSink {
public:
    AudioSink() : out(0), dev(0), inRate(22050), outRate(22050), phase(0) { }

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
            fmt.setFrequency(48000);                 // DevSound always does 48k / 44.1k
            if (!info.isFormatSupported(fmt)) fmt = info.nearestFormat(fmt);
        }
        inRate = rate;
        outRate = fmt.frequency();
        out = new QAudioOutput(info, fmt);
        out->setBufferSize(outRate * 4 / 8);         // ~125 ms
        dev = out->start();
        if (!dev) { delete out; out = 0; return false; }
        return true;
    }

    // to the device, scaled by the volume keys
    void put(const char *d, int n) { if (g_volume) g_volume->write(dev, d, n); else dev->write(d, n); }

    // top the device buffer up from the engine's ring
    void pump() {
        if (!out) return;
        const int freeOut = out->bytesFree() & ~3;
        if (freeOut < 512) return;
        if (outRate == inRate) {
            QByteArray b(freeOut, 0);
            const int n = e7_audio_pull(b.data(), freeOut);
            if (n > 0) put(b.constData(), n);
        } else {
            const int frames = freeOut / 4;
            int inFrames = int(frames * double(inRate) / outRate) + 2;
            QByteArray in(inFrames * 4, 0);
            inFrames = e7_audio_pull(in.data(), inFrames * 4) / 4;
            if (inFrames < 2) return;
            const qint16 *s = reinterpret_cast<const qint16 *>(in.constData());
            QByteArray o;
            o.reserve(freeOut);
            const double step = double(inRate) / outRate;
            while (phase < inFrames - 1 && o.size() + 4 <= freeOut) {
                const int i = int(phase);
                const double f = phase - i;
                qint16 v[2];
                for (int c = 0; c < 2; c++)
                    v[c] = qint16(s[i * 2 + c] + (s[(i + 1) * 2 + c] - s[i * 2 + c]) * f);
                o.append(reinterpret_cast<const char *>(v), 4);
                phase += step;
            }
            phase -= inFrames;
            if (phase < 0) phase = 0;
            put(o.constData(), o.size());
        }
    }

    void suspend() { if (out) out->suspend(); }
    void resume()  { if (out) out->resume(); }
    void close()   { if (out) { out->stop(); delete out; out = 0; dev = 0; } }

private:
    QAudioOutput *out;
    QIODevice *dev;
    int inRate, outRate;
    double phase;
};

/* ---------------------------------------------------------------------- */

// tilt: feeds the engine, which decides what to do with it (e7_tilt cvar)
class TiltFeed : public QObject, public QAccelerometerFilter {
public:
    TiltFeed() { sensor.addFilter(this); sensor.setDataRate(30); sensor.start(); }
    bool filter(QAccelerometerReading *r) {
        e7_accel(float(r->x()), float(r->y()), float(r->z()));
        return false;
    }
    QAccelerometer sensor;
};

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

class GameWidget;
static GameWidget *g_widget = 0;
static AudioSink *g_audio = 0;
static QByteArray g_userPath;
static bool g_quitting = false;

static const char *VS =
    "attribute vec2 pos; attribute vec2 uv; uniform vec2 scale; varying vec2 v;\n"
    "void main(){ v = uv; gl_Position = vec4(pos.x*scale.x-1.0, 1.0-pos.y*scale.y, 0.0, 1.0); }\n";
static const char *FS =
    "precision mediump float; varying vec2 v; uniform sampler2D tex; uniform float alpha;\n"
    "void main(){ vec4 c = texture2D(tex, v); gl_FragColor = vec4(c.rgb, c.a*alpha); }\n";

class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), gamepad(e7pad::GyroAim), started(false), active(true), glReady(false), touchSeen(false),
          presented(false), padStarted(false),
          frameTex(0), frameW(0), frameH(0), prog(0), lastMs(0), tvAwakeMs(0) {
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        timer.setSingleShot(true);
        connect(&timer, SIGNAL(timeout()), this, SLOT(tick()));
    }

    // called from e7host_present, inside q2_frame
    void present(const unsigned short *px, int w, int h) {
        if (!glReady) initGL();
        glViewport(0, 0, width(), height());
        glDisable(GL_BLEND);
        glBindTexture(GL_TEXTURE_2D, frameTex);
        if (w != frameW || h != frameH) {
            frameW = w; frameH = h;
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, px);
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, px);
        }
        glUniform1f(uAlpha, 1.0f);
        quad(0, 0, 640, 360);

        drawOverlay();
        finishFrame();
    }

    // GPU renderer finished its frame: overlay on top, swap
    void glSwap() {
        if (!glReady) initGL();
        glUseProgram(prog);
        glViewport(0, 0, width(), height());
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_SCISSOR_TEST);
        glActiveTexture(GL_TEXTURE0);
        glDisableVertexAttribArray(2);
        glDisableVertexAttribArray(3);
        glUniform1f(uAlpha, 1.0f);
        drawOverlay();
        finishFrame();
    }

public slots:
    void startGame() {
        if (started) return;
        makeCurrent();
        QStringList cands;
        cands << "E:/quake2" << "F:/quake2" << "C:/data/quake2" << "D:/quake2"
              << QDir::fromNativeSeparators(QApplication::applicationDirPath()) + "/quake2"
              << QDir::homePath() + "/quake2";
        const QByteArray env = qgetenv("Q2_BASE");
        if (!env.isEmpty()) cands.prepend(QString::fromLocal8Bit(env));
        QString base;
        foreach (const QString &c, cands)
            if (QFile::exists(c + "/baseq2/pak0.pak")) { base = c; break; }
        if (base.isEmpty()) {
            e7host_fatal(("Quake II data not found.\nCopy the baseq2 folder (with pak0.pak) to one of:\n" +
                          QStringList(cands.mid(0, 3)).join("\n")).toLocal8Bit().constData());
            return;
        }
        started = true;
        if (q2_init(base.toLocal8Bit().constData()) != 0) { started = false; return; }
        lastMs = clock.elapsed();
        timer.start(0);
    }

    void stopGame() {
        gamepad.stop();
        timer.stop();
        if (!started) return;
        started = false;
        g_quitting = true;
        makeCurrent();
        q2_shutdown();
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
            touchSeen = true;       // Qt also synthesizes mouse events from touches: ignore those
            if (e->type() == QEvent::TouchBegin) e7_touch_begin();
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
        case QEvent::ApplicationActivate:   setActive(true);  break;
        case QEvent::WindowDeactivate:
        case QEvent::ApplicationDeactivate: setActive(false); break;
        default: break;
        }
        return QGLWidget::event(e);
    }

    // single-touch fallback (EKA2L1); id 100 never collides
    void mousePressEvent(QMouseEvent *e)   { if (!touchSeen) e7_touch_down(100, e->x(), e->y()); }
    void mouseMoveEvent(QMouseEvent *e)    { if (!touchSeen) e7_touch_move(100, e->x(), e->y()); }
    void mouseReleaseEvent(QMouseEvent *)  { if (!touchSeen) e7_touch_up(100); }

    void keyPressEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        if (!e7_key_event(e->key(), 1, 0)) QGLWidget::keyPressEvent(e);
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        if (!e7_key_event(e->key(), 0, 0)) QGLWidget::keyReleaseEvent(e);
    }

private slots:
    void tick() {
        // first everything waiting, not one event: between two frames the event
        // loop took about one touch event, so with the move stick held too the
        // look finger got a few updates a second (jerky aiming). It stops when
        // nothing is left, or after 4 ms; the guard: this frame's timer must not
        // start another frame from in there.
        static bool draining = false;
        if (draining) return;
        draining = true;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 4);
        draining = false;
        if (!active || !started) return;
        makeCurrent();
        const qint64 t0 = clock.elapsed();
        int msec = int(t0 - lastMs);
        lastMs = t0;
        if (msec > 250) msec = 250;                 // came back from a stall
        const e7pad_state &pad = gamepad.sample();
        e7_joystick(pad.connected, pad.axes, pad.buttons);
        const bool aiming = gamepad.aimEngaged(e7_aim_available() && !QApplication::activeModalWidget());
        const QPointF aim = gamepad.aimDelta(aiming);
        e7_motion_aim(aiming, aim.x(), aim.y());
        const int alive = q2_frame(msec);
        if (g_audio) g_audio->pump();
        if (!alive) return;
        if (presented && !padStarted) {
            padStarted = true;
            gamepad.start();
        }
#ifdef Q_OS_SYMBIAN
        // on the TV the phone screen isn't touched for minutes: keep it (and the mirror) on
        if (g_tv && g_tv->connected() == 1 && t0 - tvAwakeMs > 5000) {
            tvAwakeMs = t0;
            User::ResetInactivityTime();
        }
#endif
        const qint64 spent = clock.elapsed() - t0;
#ifdef Q_OS_SYMBIAN
        // cap at ~60 fps with the high-resolution timer: a QTimer here wakes on
        // the 1/64 s system tick, so a 6 ms wait became up to 16 ms and frame
        // times jumped about even when the game kept up (felt as stutter)
        if (spent < 16) User::AfterHighRes(TTimeIntervalMicroSeconds32(int(16 - spent) * 1000));
        timer.start(0);
#else
        timer.start(int(qMax<qint64>(0, 16 - spent)));  // cap at ~60 fps
#endif
    }

private:
    E7Gamepad gamepad;

    void finishFrame() {
        swapBuffers();
        if (!presented) {
            presented = true;
            Sys_Printf("E7: first frame presented\n");
        }
        e7vibra_tick();
    }

    void setActive(bool on) {
        if (on == active || !started) { active = on; return; }
        active = on;
        if (on) {
            if (g_audio) g_audio->resume();
            lastMs = clock.elapsed();
            timer.start(0);
        } else {
            timer.stop();
            e7vibra_stop();
            e7_joystick(0, 0, 0);
            e7_touch_all_up();
            e7_all_keys_up();
            if (g_audio) g_audio->suspend();
        }
    }

    static GLuint compile(GLenum type, const char *src) {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, 0);
        glCompileShader(s);
        return s;
    }

    void initGL() {
        prog = glCreateProgram();
        glAttachShader(prog, compile(GL_VERTEX_SHADER, VS));
        glAttachShader(prog, compile(GL_FRAGMENT_SHADER, FS));
        glBindAttribLocation(prog, 0, "pos");
        glBindAttribLocation(prog, 1, "uv");
        glLinkProgram(prog);
        glUseProgram(prog);
        glUniform1i(glGetUniformLocation(prog, "tex"), 0);
        uAlpha = glGetUniformLocation(prog, "alpha");
        glUniform2f(glGetUniformLocation(prog, "scale"), 2.0f / 640, 2.0f / 360);
        glGenTextures(1, &frameTex);
        glBindTexture(GL_TEXTURE_2D, frameTex);
        setTexParams(GL_LINEAR);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glDisable(GL_DEPTH_TEST);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glReady = true;
    }

    static void setTexParams(GLint filter) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    // textured quad in the virtual 640x360 space
    void quad(float x, float y, float w, float h) {
        const GLfloat v[] = { x, y, 0, 0,  x + w, y, 1, 0,  x, y + h, 0, 1,  x + w, y + h, 1, 1 };
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, v);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, v + 2);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    // vector icons, drawn in a unit square scaled into `r`; id is the button's label
    static void drawIcon(QPainter &p, const QString &id, const QRectF &r) {
        const qreal u = qMin(r.width(), r.height());
        p.save();
        p.translate(r.center());
        p.scale(u / 100.0, u / 100.0);                   // icon space: -50..50
        const QColor ink(255, 255, 255, 255), shade(0, 0, 0, 150);
        for (int pass = 0; pass < 2; pass++) {           // pass 0: shadow, 1: ink
            p.save();
            if (pass == 0) p.translate(2.5, 2.5);
            const QColor c = pass ? ink : shade;
            QPen pen(c, 8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            if (id == "FIRE") {                          // crosshair
                p.drawEllipse(QPointF(0, 0), 26, 26);
                p.drawLine(QPointF(0, -46), QPointF(0, -14));
                p.drawLine(QPointF(0, 46), QPointF(0, 14));
                p.drawLine(QPointF(-46, 0), QPointF(-14, 0));
                p.drawLine(QPointF(46, 0), QPointF(14, 0));
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawEllipse(QPointF(0, 0), 6, 6);
            } else if (id == "JUMP") {                   // double up chevron
                QPainterPath a; a.moveTo(-30, 8); a.lineTo(0, -22); a.lineTo(30, 8);
                QPainterPath b; b.moveTo(-30, 36); b.lineTo(0, 6); b.lineTo(30, 36);
                p.drawPath(a); p.drawPath(b);
            } else if (id == "DUCK") {                   // down chevron + floor bar
                QPainterPath a; a.moveTo(-28, -18); a.lineTo(0, 10); a.lineTo(28, -18);
                p.drawPath(a);
                p.drawLine(QPointF(-30, 34), QPointF(30, 34));
            } else if (id == "PREV" || id == "NEXT") {   // pistol silhouette + arrow
                const int d = (id == "NEXT") ? 1 : -1;
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawRoundedRect(QRectF(-34, -26, 52, 18), 4, 4);       // slide
                p.drawRoundedRect(QRectF(-34 + (d > 0 ? 0 : 14), -10, 20, 36), 4, 4); // grip
                p.setPen(pen); p.setBrush(Qt::NoBrush);
                QPainterPath a;
                a.moveTo(d * 30, 18); a.lineTo(d * 44, 30); a.lineTo(d * 30, 42);
                p.drawPath(a);
            } else if (id == "USE") {                    // item box with a plus
                p.drawRoundedRect(QRectF(-34, -34, 68, 68), 12, 12);
                p.drawLine(QPointF(0, -16), QPointF(0, 16));
                p.drawLine(QPointF(-16, 0), QPointF(16, 0));
            } else if (id == "INV") {                    // 2x2 grid
                p.setPen(Qt::NoPen); p.setBrush(c);
                for (int i = 0; i < 2; i++)
                    for (int j = 0; j < 2; j++)
                        p.drawRoundedRect(QRectF(-36 + i * 40, -36 + j * 40, 32, 32), 6, 6);
            } else if (id == "MENU") {                   // hamburger
                p.drawLine(QPointF(-34, -26), QPointF(34, -26));
                p.drawLine(QPointF(-34, 0), QPointF(34, 0));
                p.drawLine(QPointF(-34, 26), QPointF(34, 26));
            } else if (id == "OP-" || id == "OP+") {      // opacity: half-filled disc + sign
                p.drawEllipse(QPointF(0, -10), 24, 24);
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawPie(QRectF(-24, -34, 48, 48), 90 * 16, 180 * 16);
                p.setPen(pen); p.setBrush(Qt::NoBrush);
                p.drawLine(QPointF(-16, 36), QPointF(16, 36));
                if (id == "OP+") p.drawLine(QPointF(0, 22), QPointF(0, 50));
            } else if (id == "SZ-" || id == "SZ+") {      // size: nested squares + sign
                p.drawRoundedRect(QRectF(-34, -40, 68, 52), 6, 6);
                p.setPen(Qt::NoPen); p.setBrush(c);
                const qreal k = (id == "SZ+") ? 30 : 14;
                p.drawRoundedRect(QRectF(-k / 2, -14 - k / 2 + 0, k, k * 0.8), 3, 3);
                p.setPen(pen); p.setBrush(Qt::NoBrush);
                p.drawLine(QPointF(-16, 36), QPointF(16, 36));
                if (id == "SZ+") p.drawLine(QPointF(0, 22), QPointF(0, 50));
            } else if (id == "RESET") {                   // circular arrow
                QPainterPath a; a.arcMoveTo(QRectF(-32, -32, 64, 64), 60);
                a.arcTo(QRectF(-32, -32, 64, 64), 60, 270);
                p.drawPath(a);
                QPainterPath h; h.moveTo(16, -42); h.lineTo(34, -28); h.lineTo(12, -22);
                p.drawPath(h);
            } else if (id == "DONE") {                    // check mark
                QPainterPath a; a.moveTo(-34, 2); a.lineTo(-10, 28); a.lineTo(36, -26);
                p.drawPath(a);
            } else if (id == "BACK") {                   // arrow left
                p.drawLine(QPointF(38, 0), QPointF(-34, 0));
                QPainterPath a; a.moveTo(-8, -28); a.lineTo(-36, 0); a.lineTo(-8, 28);
                p.drawPath(a);
            }
            p.restore();
        }
        p.restore();
    }

    // pre-rendered button / stick graphics, cached by shape
    GLuint shapeTex(const QString &label, int w, int h, bool round, bool pressed) {
        const QString key = QString("%1|%2x%3|%4|%5").arg(label).arg(w).arg(h).arg(round).arg(pressed);
        QHash<QString, GLuint>::const_iterator it = texCache.constFind(key);
        if (it != texCache.constEnd()) return it.value();

        QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
        img.fill(0);
        QPainter p(&img);
        if (label.startsWith('#')) {                        // text panel
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 170));
            p.drawRoundedRect(QRectF(1, 1, w - 2, h - 2), 8, 8);
            QFont fnt = p.font();
            fnt.setBold(true);
            fnt.setPixelSize(qMax(12, h * 5 / 11));
            p.setFont(fnt);
            p.setPen(QColor(255, 255, 255));
            p.drawText(QRectF(0, 0, w, h), Qt::AlignCenter, label.mid(1));
            p.end();
            QImage g2 = QGLWidget::convertToGLFormat(img.convertToFormat(QImage::Format_ARGB32)).mirrored(false, true);
            GLuint t2;
            glGenTextures(1, &t2);
            glBindTexture(GL_TEXTURE_2D, t2);
            setTexParams(GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, g2.constBits());
            if (texCache.size() > 200) {                    // text panels change with every value
                foreach (GLuint old, texCache) glDeleteTextures(1, &old);
                texCache.clear();
            }
            texCache.insert(key, t2);
            return t2;
        }
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        const QRectF r(2, 2, w - 4, h - 4);
        // soft dark base, then a lighter face; orange when held
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 90));
        if (round) p.drawEllipse(r); else p.drawRoundedRect(r, 9, 9);
        p.setPen(QPen(pressed ? QColor(255, 200, 120, 255) : QColor(255, 255, 255, 210), 3));
        p.setBrush(pressed ? QColor(230, 110, 20, 200) : QColor(60, 66, 80, 150));
        const QRectF f = r.adjusted(2, 2, -2, -2);
        if (round) p.drawEllipse(f); else p.drawRoundedRect(f, 8, 8);
        if (!label.isEmpty()) {
            // icon area: inset from the face; wide buttons keep a square icon
            const qreal pad = round ? f.width() * 0.2 : f.height() * 0.14;
            drawIcon(p, label, f.adjusted(pad, pad, -pad, -pad));
        }
        p.end();
        // convertToGLFormat flips for GL's bottom-up rows; our quads are top-down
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
        e7_overlay_t o;
        e7_overlay_get(&o);
        if (!o.visible) return;
        glEnable(GL_BLEND);
        glUniform1f(uAlpha, o.opacity);
        if (o.stick) {
            glBindTexture(GL_TEXTURE_2D, shapeTex("", 128, 128, true, false));
            quad(o.sx - 64, o.sy - 64, 128, 128);
            glBindTexture(GL_TEXTURE_2D, shapeTex("", 56, 56, true, true));
            quad(o.kx - 28, o.ky - 28, 56, 56);
        }
        for (int i = 0; i < o.nbtn; i++) {
            const e7_btn_t &b = o.btn[i];
            glUniform1f(uAlpha, b.fixed ? 1.0f : o.opacity);
            glBindTexture(GL_TEXTURE_2D, shapeTex(QString::fromLatin1(b.label), b.w, b.h, b.round, b.pressed));
            quad(b.x, b.y, b.w, b.h);
        }
        glDisable(GL_BLEND);
    }

    QTimer timer;
    QElapsedTimer clock;
    bool started, active, glReady, touchSeen, presented, padStarted;
    GLuint frameTex;
    int frameW, frameH;
    GLuint prog;
    GLint uAlpha;
    qint64 lastMs, tvAwakeMs;
    QHash<QString, GLuint> texCache;

public:
    QElapsedTimer &clk() { return clock; }
};

/* ---------------------------------------------------------------------- */
/* e7_host.h implementation                                                */

extern "C" {

void e7host_get_size(int *w, int *h) {
    *w = g_widget ? g_widget->width() : 640;
    *h = g_widget ? g_widget->height() : 360;
}

void e7host_gl_swap(void) { if (g_widget) g_widget->glSwap(); }

void e7host_present(const unsigned short *rgb565, int w, int h) {
    if (g_widget) g_widget->present(rgb565, w, h);
}

const char *e7host_user_path(void) { return g_userPath.constData(); }

void e7host_fatal(const char *msg) {
    QFile f(QString::fromLocal8Bit(g_userPath.constData()) + "/fatal.txt");
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        f.write(msg);
        f.write("\n");
    }
    if (!g_quitting)
        QMessageBox::critical(0, "Quake II", QString::fromLocal8Bit(msg));
    QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection);
}

void e7host_quit(void) {
    g_quitting = true;
    QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection);
}

static QUdpSocket *g_udp[2] = { 0, 0 };

int e7host_net_open(int slot, int port) {
    if (slot < 0 || slot > 1) return 0;
    delete g_udp[slot];
    g_udp[slot] = new QUdpSocket;
    if (!g_udp[slot]->bind(QHostAddress::Any, port)) {
        QFile f(QString::fromLocal8Bit(g_userPath.constData()) + "/net.txt");
        if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
            f.write(QString("bind %1: %2 (%3)\n").arg(port).arg(g_udp[slot]->errorString()).arg(int(g_udp[slot]->error())).toLocal8Bit());
        delete g_udp[slot]; g_udp[slot] = 0;
        return 0;
    }
    return 1;
}

void e7host_net_close(int slot) {
    if (slot < 0 || slot > 1) return;
    delete g_udp[slot];
    g_udp[slot] = 0;
}

void e7host_net_send(int slot, const unsigned char ip[4], int port, const void *data, int len, int broadcast) {
    if (slot < 0 || slot > 1 || !g_udp[slot]) return;
    const QHostAddress a = broadcast ? QHostAddress(QHostAddress::Broadcast)
        : QHostAddress((quint32(ip[0]) << 24) | (quint32(ip[1]) << 16) | (quint32(ip[2]) << 8) | ip[3]);
    g_udp[slot]->writeDatagram(static_cast<const char *>(data), len, a, quint16(port));
}

int e7host_net_recv(int slot, unsigned char ip[4], int *port, void *buf, int maxlen) {
    if (slot < 0 || slot > 1 || !g_udp[slot] || !g_udp[slot]->hasPendingDatagrams()) return 0;
    QHostAddress from;
    quint16 p = 0;
    const qint64 n = g_udp[slot]->readDatagram(static_cast<char *>(buf), maxlen, &from, &p);
    if (n < 0) return 0;
    const quint32 v = from.toIPv4Address();
    ip[0] = v >> 24; ip[1] = v >> 16; ip[2] = v >> 8; ip[3] = v;
    *port = p;
    return int(n) > 0 ? int(n) : 0;
}

int e7host_resolve(const char *name, unsigned char ip[4]) {
    const QHostInfo info = QHostInfo::fromName(QString::fromLatin1(name));
    foreach (const QHostAddress &a, info.addresses())
        if (a.protocol() == QAbstractSocket::IPv4Protocol) {
            const quint32 v = a.toIPv4Address();
            ip[0] = v >> 24; ip[1] = v >> 16; ip[2] = v >> 8; ip[3] = v;
            return 1;
        }
    return 0;
}

int e7host_audio_open(int rate) {
    if (!g_audio) g_audio = new AudioSink;
    return g_audio->open(rate) ? 1 : 0;
}
void e7host_audio_close(void) { if (g_audio) g_audio->close(); }

} // extern "C"

/* ---------------------------------------------------------------------- */

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    e7input_allow_parallel();   // several keys at once: move and turn together (common/e7input)
    GameVolume volume;
    g_volume = &volume;

    QString dir = QApplication::applicationDirPath();
    QDir().mkpath(dir);
    g_userPath = QDir::fromNativeSeparators(dir).toLocal8Bit();
    volume.start(dir + "/quake2.ini");

    QGLFormat fmt;
    fmt.setDepth(true);
    fmt.setDepthBufferSize(16);
    fmt.setAlpha(false);
    fmt.setDoubleBuffer(true);
    fmt.setSwapInterval(0);

    TiltFeed tilt;
    TvWatch tv;
    g_tv = &tv;
    GameWidget w(fmt);
    g_widget = &w;
    w.clk().start();
    w.showFullScreen();
    w.setFocus();

    QTimer::singleShot(0, &w, SLOT(startGame()));
    QObject::connect(&app, SIGNAL(aboutToQuit()), &w, SLOT(stopGame()));
    const int rc = app.exec();
    w.stopGame();
    g_volume = 0;
    g_widget = 0;
    g_tv = 0;
    return rc;
}

#include "main.moc"
