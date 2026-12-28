/*
 * SMB Vanilla for the Nokia E7: Qt frontend. The game is in libsmb.a (e7_game.h).
 * This file owns main(): a fullscreen GLES2 widget that stretches the 256x240
 * picture over the whole screen, QWERTY keyboard input, QAudioOutput, 60 Hz pacing.
 * No touch controls: the E7 keyboard is the controller.
 */
#include "e7brightness.h"
#include <QApplication>
#include <QByteArray>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGLShaderProgram>
#include <QGLWidget>
#include <QKeyEvent>
#include "e7pad_game.h"
#include <QImage>
#include <QPainter>
#include <QMessageBox>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include "../../../../../../common/gamevolume/gamevolume.h"
#include <QAudioOutput>
#include <QAudioFormat>
#include <QAudioDeviceInfo>

static GameVolume *gameVolume;

#include "e7_game.h"

/* ---------------------------------------------------------------------- */
/* audio                                                                    */

class AudioSink {
public:
    AudioSink() : out(0), dev(0), channels(1), rate(0) { }

    // Opens the output and returns the sample rate it really runs at (0: no sound)
    int open() {
        QAudioFormat fmt;
        fmt.setFrequency(44100);
        fmt.setChannels(1);
        fmt.setSampleSize(16);
        fmt.setCodec("audio/pcm");
        fmt.setByteOrder(QAudioFormat::LittleEndian);
        fmt.setSampleType(QAudioFormat::SignedInt);

        QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
        if (!info.isFormatSupported(fmt)) fmt = info.nearestFormat(fmt);
        if (fmt.sampleSize() != 16 || fmt.sampleType() != QAudioFormat::SignedInt ||
            fmt.channels() < 1 || fmt.channels() > 2)
            return 0;

        channels = fmt.channels();
        rate = fmt.frequency();
        out = new QAudioOutput(info, fmt);
        out->setBufferSize(rate * 2 * channels / 8);        // ~125 ms
        dev = out->start();
        if (!dev) { delete out; out = 0; return 0; }
        return rate;
    }

    void write(const qint16 *s, int n) {
        if (!out || n <= 0) return;
        // keep latency bounded: drop instead of queueing more than ~150 ms
        if (pending.size() > rate * 2 * channels * 150 / 1000) pending.clear();
        if (channels == 1) {
            pending.append(reinterpret_cast<const char *>(s), n * 2);
        } else {
            const int offset = pending.size();
            pending.resize(offset + n * 4);
            qint16 *stereo = reinterpret_cast<qint16 *>(pending.data() + offset);
            for (int i = 0; i < n; i++) {
                stereo[i * 2] = s[i];
                stereo[i * 2 + 1] = s[i];
            }
        }
    }

    void pump() {
        if (!out || pending.isEmpty()) return;
        const int n = qMin(out->bytesFree(), pending.size()) & ~(2 * channels - 1);
        if (n <= 0) return;
        const qint64 w = gameVolume->write(dev, pending.constData(), n);
        if (w > 0) pending.remove(0, int(w));
    }

    void suspend() { if (out) out->suspend(); }
    void resume()  { if (out) out->resume(); }
    void close()   { if (out) { out->stop(); delete out; out = 0; dev = 0; } pending.clear(); }

private:
    QAudioOutput *out;
    QIODevice *dev;
    QByteArray pending;
    int channels, rate;
};

/* ---------------------------------------------------------------------- */

/* Lost Levels: how many times the game was beaten (unlocks the later worlds).
   Kept in the app's private folder; nothing else is saved. */
static QString progressFile() {
    return QDir::toNativeSeparators(QApplication::applicationDirPath() + "/progress.txt");
}

static void saveProgress(int beaten) {
    QFile f(progressFile());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        f.write(QByteArray::number(beaten));
        f.write("\n");
    }
}

static int loadProgress() {
    QFile f(progressFile());
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return 0;
    return f.readAll().trimmed().toInt();
}

static unsigned buttonFor(int key) {
    switch (key) {
    case Qt::Key_Up:    case Qt::Key_W: return E7_BTN_UP;
    case Qt::Key_Down:  case Qt::Key_S: return E7_BTN_DOWN;
    case Qt::Key_Left:  case Qt::Key_A: return E7_BTN_LEFT;
    case Qt::Key_Right: case Qt::Key_D: return E7_BTN_RIGHT;
    case Qt::Key_L: case Qt::Key_K: case Qt::Key_Space: return E7_BTN_A;   // jump
    case Qt::Key_J: case Qt::Key_H: case Qt::Key_Control: return E7_BTN_B; // run / fire
    case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Select: return E7_BTN_START;
    case Qt::Key_Shift: case Qt::Key_Tab: case Qt::Key_Backspace: return E7_BTN_SELECT;
    default: return 0;
    }
}

class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), gamepad(e7pad::TiltSteering), prog(0), tex(0), helpTex(0), helpOn(true), helpUntil(0), fresh(false), stretch(true),
          started(false), active(true), latch(0), nextFrameAt(0) {
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setFocusPolicy(Qt::StrongFocus);
        timer.setSingleShot(true);
        connect(&timer, SIGNAL(timeout()), this, SLOT(tick()));
        clock.start();
    }

    bool loadRom(QString *err) {
        QStringList dirs;
        dirs << "E:/smb" << "E:/data/smb" << "C:/data/smb" << "E:/" << "C:/data" << "D:/smb"
             << QApplication::applicationDirPath();
        QStringList names;
        names << "smb.nes" << "smb2j.fds" << "smb2j.nes";
        foreach (const QString &d, dirs) {
            foreach (const QString &n, names) {
                QFile f(QDir::toNativeSeparators(d + "/" + n));
                if (f.exists() && f.open(QIODevice::ReadOnly)) {
                    rom = f.readAll();
                    return true;
                }
            }
        }
        *err = "Put your own smb.nes (or smb2j.fds) in E:\\smb\\ on the phone.";
        return false;
    }

public slots:
    void begin() {
        const int rate = audio.open();
        e7game_set_progress(loadProgress(), saveProgress);
        if (e7game_init(reinterpret_cast<const unsigned char *>(rom.constData()),
                        size_t(rom.size()), rate) != 0) {
            audio.close();
            QMessageBox::critical(0, "SMB Vanilla", "Could not start the game: not a valid SMB1 / SMB2J ROM.");
            QApplication::quit();
            return;
        }
        started = true;
        gamepad.start();
        rom.clear();
        nextFrameAt = clock.elapsed() * 1000;
        helpUntil = clock.elapsed() + 8000;
        timer.start(0);
    }

    void shutdown() {
        gamepad.stop();
        timer.stop();
        if (started) { e7game_fini(); started = false; }
        audio.close();
    }

protected:
    void initializeGL() {
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, E7_W, E7_H, 0, GL_RGB, GL_UNSIGNED_BYTE, 0);

        prog = new QGLShaderProgram(this);
        prog->addShaderFromSourceCode(QGLShader::Vertex,
            "attribute highp vec2 pos;\n"
            "varying highp vec2 uv;\n"
            "void main() { uv = vec2(pos.x, 1.0 - pos.y); gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0); }\n");
        prog->addShaderFromSourceCode(QGLShader::Fragment,
            "varying highp vec2 uv;\n"
            "uniform sampler2D tex;\n"
            "void main() { gl_FragColor = texture2D(tex, uv); }\n");
        prog->bindAttributeLocation("pos", 0);
        prog->link();

        // controls panel, drawn once into a texture and shown at the start
        QImage img(512, 256, QImage::Format_ARGB32);
        img.fill(0);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(255, 255, 255, 230), 3));
        p.setBrush(QColor(0, 0, 0, 200));
        p.drawRoundedRect(QRectF(4, 4, 504, 248), 14, 14);
        QFont f = p.font();
        f.setPixelSize(30);
        f.setBold(true);
        p.setFont(f);
        p.setPen(QColor(255, 220, 80));
        p.drawText(QRect(0, 10, 512, 40), Qt::AlignCenter, "CONTROLS");
        f.setPixelSize(21);
        f.setBold(false);
        p.setFont(f);
        static const char *rows[][2] = {
            { "Arrows / W A S D", "Move" },
            { "L / K / Space",    "Jump" },
            { "J / H / Ctrl",     "Run / fireball" },
            { "Enter",            "Start" },
            { "Shift / Tab",      "Select" },
            { "F",                "Fill screen / original shape" },
        };
        for (int i = 0; i < 6; i++) {
            const int y = 58 + i * 31;
            p.setPen(QColor(255, 255, 255));
            p.drawText(QRect(24, y, 200, 28), Qt::AlignLeft | Qt::AlignVCenter, rows[i][0]);
            p.setPen(QColor(190, 220, 255));
            p.drawText(QRect(224, y, 280, 28), Qt::AlignLeft | Qt::AlignVCenter, rows[i][1]);
        }
        p.end();
        img = img.rgbSwapped();         // ARGB32 is B,G,R,A in memory; GL wants R,G,B,A

        glGenTextures(1, &helpTex);
        glBindTexture(GL_TEXTURE_2D, helpTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 512, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.constBits());
    }

    void resizeGL(int, int) { }

    void paintGL() {
        const int w = width(), h = height();
        // fill the whole screen by default; `F` switches to the NES 256:240 shape
        int vx = 0, vy = 0, vw = w, vh = h;
        if (!stretch) {
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            vw = qMin(w, h * E7_W / E7_H);
            vh = vw * E7_H / E7_W;
            vx = (w - vw) / 2;
            vy = (h - vh) / 2;
        }
        glViewport(vx, vy, vw, vh);

        glBindTexture(GL_TEXTURE_2D, tex);
        if (fresh && started) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, E7_W, E7_H, GL_RGB, GL_UNSIGNED_BYTE, e7game_pixels());
            fresh = false;
        }
        static const GLfloat quad[8] = { 0, 0,  1, 0,  0, 1,  1, 1 };
        prog->bind();
        prog->setUniformValue("tex", 0);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quad);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        if (helpOn && helpTex) {
            const int ow = w * 3 / 4, oh = ow / 2;
            glViewport((w - ow) / 2, (h - oh) / 2, ow, oh);
            glBindTexture(GL_TEXTURE_2D, helpTex);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glDisable(GL_BLEND);
        }
        glDisableVertexAttribArray(0);
    }

    void keyPressEvent(QKeyEvent *e) {
        if (e->key() == Qt::Key_Escape) { QApplication::quit(); return; }
        if (e->isAutoRepeat()) return;
        if (e->key() == Qt::Key_F) { stretch = !stretch; updateGL(); return; }
        const unsigned b = buttonFor(e->key());
        if (!b) { QGLWidget::keyPressEvent(e); return; }
        down.insert(e->key());
        helpOn = false;               // the first key press dismisses the controls panel
        latch |= b;                  // a tap shorter than a frame still counts
    }

    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        if (!buttonFor(e->key())) { QGLWidget::keyReleaseEvent(e); return; }
        down.remove(e->key());
    }

    bool event(QEvent *e) {
        if (e->type() == QEvent::WindowDeactivate) setActive(false);
        else if (e->type() == QEvent::WindowActivate) setActive(true);
        return QGLWidget::event(e);
    }

private:
    E7Gamepad gamepad;

private slots:
    void tick() {
        if (!active || !started) return;
        if (helpOn && clock.elapsed() > helpUntil) helpOn = false;
        // Keep sub-millisecond deadlines even though Qt 4's clock and timer use
        // milliseconds. An early timer wake-up must not advance the game.
        const qint64 period = 16639;                    // NTSC NES frame, in µs
        const qint64 now = clock.elapsed() * 1000;
        if (now - nextFrameAt > 250000) nextFrameAt = now;
        int due = 0;
        while (nextFrameAt <= now && due < 4) {
            due++;
            nextFrameAt += period;
        }
        if (!due) {
            scheduleTick();
            return;
        }

        const e7pad_state &pad = gamepad.sample();
        unsigned padMask = 0;
        if (pad.connected) {
            const unsigned b = pad.buttons;
            if ((b & PadUp) || pad.axes[E7PAD_LY] < -0.35f) padMask |= E7_BTN_UP;
            if ((b & PadDown) || pad.axes[E7PAD_LY] > 0.35f) padMask |= E7_BTN_DOWN;
            const float steer = gamepad.motion().steering(pad.axes[E7PAD_LX]);
            if ((b & PadLeft) || steer < -0.35f) padMask |= E7_BTN_LEFT;
            if ((b & PadRight) || steer > 0.35f) padMask |= E7_BTN_RIGHT;
            if (b & PadCross) padMask |= E7_BTN_A;
            if (b & (PadSquare | PadCircle)) padMask |= E7_BTN_B;
            if (b & PadStart) padMask |= E7_BTN_START;
            if (b & PadSelect) padMask |= E7_BTN_SELECT;
            if (padMask) helpOn = false;
        }
        for (int i = 0; i < due; i++) {
            unsigned m = latch | padMask;
            foreach (int k, down) m |= buttonFor(k);
            latch = 0;
            e7game_set_buttons(m);
            e7game_frame(i == due - 1);
            qint16 s[2048];
            const int n = e7game_audio(s, 2048);
            audio.write(s, n);
        }
        audio.pump();
        fresh = true;
        updateGL();

        scheduleTick();
    }

private:
    void scheduleTick() {
        const qint64 remaining = nextFrameAt - clock.elapsed() * 1000;
        timer.start(int(qMax<qint64>(1, (remaining + 999) / 1000)));
    }

    void setActive(bool a) {
        if (a == active) return;
        active = a;
        if (!started) return;
        if (a) {
            nextFrameAt = clock.elapsed() * 1000;
            audio.resume();
            timer.start(0);
        } else {
            timer.stop();
            down.clear();
            latch = 0;
            e7game_set_buttons(0);
            audio.suspend();
        }
    }

    QGLShaderProgram *prog;
    GLuint tex, helpTex;
    bool helpOn;
    qint64 helpUntil;
    bool fresh, stretch, started, active;
    QByteArray rom;
    AudioSink audio;
    QSet<int> down;
    unsigned latch;
    QTimer timer;
    QElapsedTimer clock;
    qint64 nextFrameAt;
};

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    e7brightness_init();        // fixed brightness while in front, Mid (common/e7brightness)
    GameVolume volume;
    gameVolume = &volume;
    volume.start(QDir::fromNativeSeparators(QApplication::applicationDirPath()) + "/smb.ini");

    QGLFormat fmt;
    fmt.setDepth(false);
    fmt.setAlpha(false);
    fmt.setDoubleBuffer(true);
    fmt.setSwapInterval(0);         // we pace frames ourselves

    GameWidget w(fmt);
    QString err;
    if (!w.loadRom(&err)) {
        QMessageBox::critical(0, "SMB Vanilla", err);
        return 1;
    }
    w.showFullScreen();
    w.setFocus();
    QTimer::singleShot(0, &w, SLOT(begin()));
    QObject::connect(&app, SIGNAL(aboutToQuit()), &w, SLOT(shutdown()));
    const int rc = app.exec();
    w.shutdown();
    return rc;
}

#include "main.moc"
