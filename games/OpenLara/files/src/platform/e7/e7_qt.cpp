/*
 * OpenLara on the Nokia E7: Qt 4.7 frontend.
 *
 * Fullscreen GLES2 surface showing the frame the engine renders on the GPU
 * (render_gl.cpp, native 640x360 by default), hardware QWERTY with rebindable keys, a multitouch overlay (floating move
 * stick + buttons, layout editor) and sound through QAudioOutput. The engine is
 * in e7_engine.cpp and talks to us through e7_host.h.
 */
#include <QApplication>
#include <QGLWidget>
#include <QTimer>
#include <QElapsedTimer>
#include <QVector>
#include <QKeyEvent>
#include <QTouchEvent>
#include "e7pad_game.h"
#include <QMouseEvent>
#include <QMessageBox>









#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include "../../../../../common/gamevolume/gamevolume.h"
#include "../../../../../common/e7input/e7input.h"
#include <QAudioOutput>
#include <QAudioDeviceInfo>
#include <QIODevice>
#include <QByteArray>
#include <QHash>
#include <QList>
#include <QSet>
#include <qmath.h>
#include <cstring>
#include <GLES2/gl2.h>

static GameVolume *gameVolume;
#ifdef Q_OS_SYMBIAN
#include <e32property.h>
#endif

#include "e7_host.h"
#include "e7vibra.h"
#include "e7brightness.h"

// state of the slide-out QWERTY: 1 open, 0 closed, -1 unknown. The E7 publishes it
// as the HWRM grip status (P&S category KPSUidHWRM; 1 = open, 2 = closed); the flip
// status is the fallback some devices use for the same thing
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

/* ---------------------------------------------------------------------- */
/* actions and settings                                                    */

struct ActionDef { const char *id; const char *title; unsigned flag; int key1; int key2; };

// every action has two key slots; defaults suit the E7 slide-out QWERTY
static const ActionDef ACTIONS[] = {
    { "fwd",    "Forward",       E7_UP,     Qt::Key_Up,      Qt::Key_W },
    { "back",   "Backward",      E7_DOWN,   Qt::Key_Down,    Qt::Key_S },
    { "left",   "Turn left",     E7_LEFT,   Qt::Key_Left,    Qt::Key_A },
    { "right",  "Turn right",    E7_RIGHT,  Qt::Key_Right,   Qt::Key_D },
    { "action", "Action / shoot",E7_ACTION, Qt::Key_E,       Qt::Key_Control },
    { "jump",   "Jump",          E7_JUMP,   Qt::Key_Space,   Qt::Key_J },
    { "walk",   "Walk (no fall)",E7_WALK,   Qt::Key_Shift,   Qt::Key_Z },
    { "look",   "Look",          E7_LOOK,   Qt::Key_L,       Qt::Key_X },
    { "draw",   "Draw weapons",  E7_DRAW,   Qt::Key_Q,       Qt::Key_C },
    { "roll",   "Roll",          E7_ROLL,   Qt::Key_R,       Qt::Key_V },
    { "menu",   "Inventory",     E7_MENU,   Qt::Key_Return,  Qt::Key_Tab },
    { "cam",    "Free camera",   E7_START,  Qt::Key_F,       Qt::Key_B },
    { "w1",     "Pistols",       E7_WEAP1,  Qt::Key_1,       0 },
    { "w2",     "Magnums",       E7_WEAP2,  Qt::Key_2,       0 },
    { "w3",     "Uzis",          E7_WEAP3,  Qt::Key_3,       0 },
    { "w4",     "Shotgun",       E7_WEAP4,  Qt::Key_4,       0 }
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
    { "ACTION", E7_ACTION, 566, 250, 96, true,  false },
    { "JUMP",   E7_JUMP,   468, 300, 80, true,  false },
    { "DRAW",   E7_DRAW,   584, 140, 68, true,  false },
    { "ROLL",   E7_ROLL,   466, 206, 66, true,  false },
    { "WALK",   E7_WALK,   372, 306, 66, true,  false },
    { "LOOK",   E7_LOOK,   372, 232, 66, true,  false },
    { "MENU",   E7_MENU,   596,  40, 56, true,  false },
    { "GEAR",   0,          40,  40, 48, true,  true  }
};
static const int NTB = int(sizeof(TBTN) / sizeof(TBTN[0]));

enum { VIEW_MIN = 5, VIEW_MAX = 16 };     // draw distance slider range (sectors)
enum { AA_OFF = 0, AA_FXAA, AA_MSAA };     // draw distance slider range (sectors)

struct Config {
    int key[NACT][2];
    int touchMode;          // 0 off, 1 auto (hidden while the keyboard is used), 2 always
    int opacity;            // 20..100
    int size;               // 60..140 %
    int res;                // 3D resolution: 0 640x360 (native), 1 480x270, 2 320x180
    int smooth;             // bilinear upscaling (lower resolutions)
    int sfx, music;
    int swapSticks;         // 0: move stick left, look stick right; 1: swapped
    int viewDist;           // draw distance in sectors (VIEW_MIN..VIEW_MAX)
    int texFilter;          // bilinear 3D textures
    int aa;                 // AA_OFF, AA_FXAA (post-process), AA_MSAA (4x surface, needs a restart)
    int vibra;              // phone vibration when Lara is hit
    int vibraStrength;      // 10..100 %
    float bx[NTB], by[NTB]; // button centres
    int dirty;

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
        touchMode = 1; res = 0; smooth = 1; sfx = 1; music = 1; swapSticks = 0; viewDist = 10; texFilter = 1; aa = AA_FXAA; dirty = 0;
        vibra = 1; vibraStrength = E7VIBRA_DEFAULT_STRENGTH;
    }

    void load(const QString &file) {
        QSettings s(file, QSettings::IniFormat);
        for (int i = 0; i < NACT; i++)
            for (int j = 0; j < 2; j++)
                key[i][j] = s.value(QString("keys/%1_%2").arg(ACTIONS[i].id).arg(j), key[i][j]).toInt();
        touchMode = s.value("touch/mode", touchMode).toInt();
        opacity   = s.value("touch/opacity", opacity).toInt();
        size      = s.value("touch/size", size).toInt();
        swapSticks = s.value("touch/swap_sticks", swapSticks).toInt() ? 1 : 0;
        for (int i = 0; i < NTB; i++) {
            bx[i] = s.value(QString("layout/%1_x").arg(TBTN[i].id), bx[i]).toDouble();
            by[i] = s.value(QString("layout/%1_y").arg(TBTN[i].id), by[i]).toDouble();
        }
        res    = qBound(0, s.value("video/res", res).toInt(), 2);
        smooth = s.value("video/smooth", smooth).toInt();
        sfx    = s.value("audio/sfx", sfx).toInt();
        music  = s.value("audio/music", music).toInt();
        viewDist = qBound(int(VIEW_MIN), s.value("video/view_dist", viewDist).toInt(), int(VIEW_MAX));
        texFilter = s.value("video/tex_filter", texFilter).toInt() ? 1 : 0;
        aa     = qBound(int(AA_OFF), s.value("video/aa", aa).toInt(), int(AA_MSAA));
        vibra  = s.value("vibra/on", vibra).toInt() ? 1 : 0;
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
        s.setValue("touch/swap_sticks", swapSticks);
        for (int i = 0; i < NTB; i++) {
            s.setValue(QString("layout/%1_x").arg(TBTN[i].id), bx[i]);
            s.setValue(QString("layout/%1_y").arg(TBTN[i].id), by[i]);
        }
        s.setValue("video/res", res);
        s.setValue("video/smooth", smooth);
        s.setValue("audio/sfx", sfx);
        s.setValue("audio/music", music);
        s.setValue("video/view_dist", viewDist);
        s.setValue("video/aa", aa);
        s.setValue("video/tex_filter", texFilter);
        s.setValue("vibra/on", vibra);
        s.setValue("vibra/strength", vibraStrength);
        s.sync();
    }
};

static Config g_cfg;
static QString g_cfgFile;
static QByteArray g_userPath;
static bool g_aaRequested;      // this launch asked for multisampling
static bool g_aaRunning;        // the surface was created with multisampling
static bool g_aaTrial;          // first AA launch: confirmed by the first presented frame

/* ---------------------------------------------------------------------- */
/* audio                                                                   */

class AudioSink {
public:
    AudioSink() : out(0), dev(0), inRate(E7_SND_RATE), outRate(E7_SND_RATE), phase(0) { }

    bool open() {
        QAudioFormat fmt;
        fmt.setFrequency(E7_SND_RATE);
        fmt.setChannels(2);
        fmt.setSampleSize(16);
        fmt.setCodec("audio/pcm");
        fmt.setByteOrder(QAudioFormat::LittleEndian);
        fmt.setSampleType(QAudioFormat::SignedInt);

        QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
        if (!info.isFormatSupported(fmt)) {
            fmt.setFrequency(48000);                 // DevSound does 48k / 44.1k
            if (!info.isFormatSupported(fmt)) fmt = info.nearestFormat(fmt);
        }
        inRate = E7_SND_RATE;
        outRate = fmt.frequency();
        phase = 0;
        pending.clear();
        out = new QAudioOutput(info, fmt);
        out->setBufferSize(outRate * 4 / 6);         // ~165 ms
        dev = out->start();
        if (!dev) { delete out; out = 0; return false; }
        return true;
    }

    void pump() {
        if (!out) return;
        const int freeOut = out->bytesFree() & ~3;
        if (freeOut < 1024) return;
        const int frames = freeOut / 4;
        if (outRate == inRate) {
            QByteArray b(freeOut, 0);
            e7_audio_pull(reinterpret_cast<short *>(b.data()), frames);
            gameVolume->write(dev, b.constData(), freeOut);
            return;
        }
        // linear resample to the device rate; input frames not used up yet and the
        // fractional position carry over to the next call (no clicks, exact speed)
        const double step = double(inRate) / outRate;
        const int need = int(phase + frames * step) + 2;
        if (pending.size() / 2 < need) {
            const int have = pending.size() / 2;
            pending.resize(need * 2);
            e7_audio_pull(pending.data() + have * 2, need - have);
        }
        const short *s = pending.constData();
        QByteArray o(frames * 4, 0);
        short *d = reinterpret_cast<short *>(o.data());
        for (int i = 0; i < frames; i++) {
            const int k = int(phase);
            const double f = phase - k;
            d[i * 2 + 0] = short(s[k * 2 + 0] + (s[(k + 1) * 2 + 0] - s[k * 2 + 0]) * f);
            d[i * 2 + 1] = short(s[k * 2 + 1] + (s[(k + 1) * 2 + 1] - s[k * 2 + 1]) * f);
            phase += step;
        }
        const int drop = int(phase);
        pending.remove(0, drop * 2);
        phase -= drop;
        gameVolume->write(dev, o.constData(), o.size());
    }

    void suspend() { if (out) out->suspend(); }
    void resume()  { if (out) out->resume(); }
    void close()   { if (out) { out->stop(); delete out; out = 0; dev = 0; } }

private:
    QAudioOutput *out;
    QIODevice *dev;
    int inRate, outRate;
    double phase;               // resampler position in pending (frames)
    QVector<short> pending;     // 22050 Hz stereo frames not consumed yet
};

static AudioSink *g_audio = 0;

static QString keyName(int k) {
    if (!k) return QString("-");
    switch (k) {
    case Qt::Key_Control: return "Ctrl";
    case Qt::Key_Shift:   return "Shift";
    case Qt::Key_Alt:     return "Alt";
    case Qt::Key_Return:  return "Enter";
    case Qt::Key_Enter:   return "Enter";
    case Qt::Key_Space:   return "Space";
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

// FXAA (Lottes' "FXAA 3.11 PC console"-style reduced filter): 4 diagonal taps +
// centre (coords from the vertex shader: no dependent reads) find the edge
// direction, 4 taps along it blend; 9 fetches, a handful of ALU per pixel
static const char *FXAA_VS =
    "attribute vec2 pos; attribute vec2 uv; uniform vec2 scale; uniform vec2 rcp;\n"
    "varying vec2 v; varying vec4 d0; varying vec4 d1;\n"
    "void main(){ v = uv;\n"
    "  d0 = vec4(uv - rcp, uv + vec2(rcp.x, -rcp.y));\n"         // NW, NE
    "  d1 = vec4(uv + vec2(-rcp.x, rcp.y), uv + rcp);\n"         // SW, SE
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

// in-game menu pages (drawn into the GL surface: a native fullscreen dialog kills the EGL context on Symbian)
enum { PAGE_NONE = 0, PAGE_MAIN, PAGE_KEYS, PAGE_CAPTURE, PAGE_HELP };
enum { M_RESUME, M_TOUCH, M_OPACITY, M_SIZE, M_MOVE, M_STICKS, M_KEYS, M_HELP, M_ASPECT, M_DIST, M_AA, M_FILTER, M_SMOOTH, M_SFX, M_MUSIC, M_VIBRA, M_VIBSTR, M_BRIGHT, M_QUIT, M_COUNT };

class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), gamepad(e7pad::TiltSteering), started(false), active(true), glReady(false), touchSeen(false),
          editing(false), keyboardUsed(false), redraw(true), touchMask(0), tapMask(0),
          menuTex(0), backdrop(0), prog(0), uAlpha(0), fxaaProg(0), uFxaaRcp(0),
          stickId(-1), stickDx(0), stickDy(0), sx(0), sy(0), kx(0), ky(0),
          lookId(-1), lookDx(0), lookDy(0), lsx(0), lsy(0), lkx(0), lky(0), editSel(-1),
          page(PAGE_NONE), sel(0), scroll(0), capAction(0), capSlot(0), menuDirty(true),
          menuTouchId(-1), menuDragged(false), menuLastY(0), menuStartX(0), menuStartY(0), menuOpenedAt(0), pausedTotal(0),
          helpFromMenu(false), slide(-1), slidePolledAt(-1000) {
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        timer.setSingleShot(true);
        connect(&timer, SIGNAL(timeout()), this, SLOT(tick()));
        rebuildKeyMap();
    }

    QElapsedTimer &clk() { return clock; }

public slots:
    void startGame() {
        if (started) return;
        makeCurrent();
        QStringList cands;
        const QByteArray env = qgetenv("OPENLARA_BASE");
        if (!env.isEmpty()) cands << QString::fromLocal8Bit(env);
        cands << "E:/openlara" << "F:/openlara" << "C:/data/openlara" << "D:/openlara"
              << QDir::fromNativeSeparators(QApplication::applicationDirPath()) + "/openlara"
              << QDir::homePath() + "/openlara";
        QString base;
        foreach (const QString &c, cands)
            if (QFile::exists(c + "/data/LEVEL1.PKD")) { base = c; break; }
        if (base.isEmpty()) {
            QMessageBox::critical(0, "OpenLara", "Game data not found.\nCopy the data folder (LEVEL1.PKD, TRACKS.AD4,\nTITLE.SCR ...) to one of:\n" +
                                  QStringList(cands.mid(0, 4)).join("\n"));
            QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection);
            return;
        }
        if (!e7_init(base.toLocal8Bit().constData(), g_userPath.constData())) {
            QMessageBox::critical(0, "OpenLara", "Engine start failed");
            QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection);
            return;
        }
        started = true;
        applyRes();
        e7_set_view_dist(g_cfg.viewDist);
        e7_set_offscreen(g_cfg.aa == AA_FXAA);
        e7_set_tex_filter(g_cfg.texFilter);
        if (!g_audio) g_audio = new AudioSink;
        g_audio->open();
        e7_set_audio(g_cfg.sfx, g_cfg.music);
        gamepad.start();
        timer.start(0);
    }

    void stopGame() {
        gamepad.stop();
        timer.stop();
        if (!started) return;
        started = false;
        g_cfg.save(g_cfgFile);
        makeCurrent();
        e7_shutdown();
        if (g_audio) g_audio->close();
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

    // keypad Enter (also what EKA2L1 sends) works as Return, in bindings too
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
        tapMask |= keyMap.value(k, 0);
        e->accept();
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        heldKeys.remove(keyOf(e));
        e->accept();
    }

private slots:
    void tick() {
        if (!started) return;
        if (!active) { timer.start(100); return; }       // never let the loop die
        const int now = int(clock.elapsed());

        if (now - slidePolledAt >= 500) {       // keyboard slid open: show the bindings
            slidePolledAt = now;
            const int s = keyboardSlide();
            if (s >= 0 && s != slide) {
                const bool opened = (slide == 0 && s == 1);
                slide = s;
                keyboardUsed = (s == 1);        // "Auto" touch controls follow the slide
                redraw = true;
                if (opened && page == PAGE_NONE && !editing) openMenu(PAGE_HELP);
            }
        }

        if (page != PAGE_NONE) {
            // menu: game paused, redraw only when something changed
            if (menuDirty || redraw) presentMenu();
            if (g_audio) g_audio->pump();
            timer.start(30);
            return;
        }

        const bool wasConnected = gamepad.connected();
        const e7pad_state &pad = gamepad.sample();
        if (pad.connected != wasConnected) {
            if (pad.connected) releaseAll();
            redraw = true;
        }
        unsigned padMask = 0;
        int padTurn = turnScale();
        float lookX = 0, lookY = 0;
        if (pad.connected) {
            const unsigned b = pad.buttons;
            const float lx = gamepad.motion().steering(pad.axes[E7PAD_LX]), ly = pad.axes[E7PAD_LY];
            const float rx = pad.axes[E7PAD_RX], ry = pad.axes[E7PAD_RY];
            if (qAbs(rx) > 0.16f || qAbs(ry) > 0.16f) {
                padMask = E7_LOOK;
                lookX = rx;
                lookY = ry;
            } else {
                if ((b & PadLeft) || lx < -0.16f) padMask |= E7_LEFT;
                if ((b & PadRight) || lx > 0.16f) padMask |= E7_RIGHT;
                if ((b & PadUp) || ly < -0.22f) padMask |= E7_UP;
                if ((b & PadDown) || ly > 0.22f) padMask |= E7_DOWN;
                if (!(b & (PadLeft | PadRight)) && qAbs(lx) > 0.16f)
                    padTurn = int(qAbs(lx) * 256);
            }
            if (b & PadCross) padMask |= E7_JUMP;
            if (b & (PadSquare | PadR2)) padMask |= E7_ACTION;
            if (b & PadTriangle) padMask |= E7_DRAW;
            if (b & PadCircle) padMask |= E7_ROLL;
            if (b & PadL1) padMask |= E7_WALK;
            if (b & (PadStart | PadSelect)) padMask |= E7_MENU;
        }
        // tapMask: a press released again before the next 30 Hz logic step still counts for that step
        e7_set_controls(editing ? 0 : (controlMask() | tapMask | padMask), 0);
        e7_set_turn(padTurn);
        e7_set_analog_look(editing ? 0 : lookX, editing ? 0 : lookY);
        e7_set_screen(width(), height());
        const int rendered = e7_frame(now - pausedTotal);
        if (rendered) tapMask = 0;
        if (rendered) {
            present(true);
        } else if (redraw && !e7_frame_direct()) {
            present(false);     // direct mode: the next game frame (<= 33 ms) redraws it
        }
        if (g_audio) g_audio->pump();

        // wake at the next 30 Hz boundary, but often enough to feed the audio
        int wait = 33 - (int(clock.elapsed()) % 33);
        if (wait > 14) wait = 14;
        timer.start(wait);
    }

private:
    /* ---- menu ---- */
    void openMenu(int pg = PAGE_MAIN) {
        if (!started) return;
        releaseAll();
        e7vibra_stop();
        e7_set_controls(0, 0);
        page = pg;
        helpFromMenu = false;
        sel = 0;
        menuDirty = true;
        makeCurrent();
        backdrop = e7_snapshot();     // the game frame behind the menu
        menuOpenedAt = int(clock.elapsed());
        if (g_audio) g_audio->suspend();
    }

    void closeMenu() {
        page = PAGE_NONE;
        pausedTotal += int(clock.elapsed()) - menuOpenedAt;   // the game clock does not run in the menu
        g_cfg.save(g_cfgFile);
        e7_set_audio(g_cfg.sfx, g_cfg.music);
        rebuildKeyMap();
        redraw = true;
        if (g_audio) g_audio->resume();
    }

    QString mainLabel(int i) const {
        static const char *tm[] = { "Off", "Auto", "Always" };
        switch (i) {
        case M_RESUME:  return "Resume";
        case M_TOUCH:   return QString("Touch controls: %1").arg(tm[g_cfg.touchMode]);
        case M_OPACITY: return QString("Touch opacity: %1%").arg(g_cfg.opacity);
        case M_SIZE:    return QString("Touch size: %1%").arg(g_cfg.size);
        case M_MOVE:    return "Move touch buttons";
        case M_STICKS:  return g_cfg.swapSticks ? "Sticks: Look left / Move right" : "Sticks: Move left / Look right";
        case M_KEYS:    return "Key bindings";
        case M_HELP:    return "Show keyboard controls";
        case M_ASPECT:  return QString("Resolution: %1").arg(g_cfg.res == 0 ? "640x360 (native)" : (g_cfg.res == 1 ? "480x270" : "320x180"));
        case M_DIST:    return QString("Draw distance: %1").arg(g_cfg.viewDist);
        case M_AA: {
            static const char *nm[] = { "Off", "Fast (FXAA)", "4x MSAA" };
            QString t = QString("Anti-aliasing: %1").arg(nm[g_cfg.aa]);
            const bool msaa = (g_cfg.aa == AA_MSAA);
            if (msaa && g_aaRequested && !g_aaRunning) t += " (n/a)";
            else if (msaa != g_aaRunning) t += " (restart)";
            else if (msaa && g_cfg.res) t += " (native)";
            return t;
        }
        case M_FILTER:  return QString("Texture filtering: %1").arg(g_cfg.texFilter ? "Smooth" : "Pixelated");
        case M_SMOOTH:  return QString("Smooth upscaling: %1").arg(g_cfg.smooth ? "On" : "Off");
        case M_SFX:     return QString("Sound effects: %1").arg(g_cfg.sfx ? "On" : "Off");
        case M_MUSIC:   return QString("Music: %1").arg(g_cfg.music ? "On" : "Off");
        case M_VIBRA:   return QString("Vibration: %1").arg(g_cfg.vibra ? "On" : "Off");
        case M_VIBSTR:  return QString("Vibration strength: %1%").arg(g_cfg.vibraStrength);
        case M_BRIGHT:  return QString("Brightness: %1").arg(e7brightness_name(e7brightness_level()));
        case M_QUIT:    return "Quit game";
        }
        return QString();
    }

    void mainAdjust(int i, int dir) {          // dir: +1 / -1 (taps use +1)
        switch (i) {
        case M_TOUCH:   g_cfg.touchMode = (g_cfg.touchMode + dir + 3) % 3; break;
        case M_OPACITY: g_cfg.opacity += dir * 10; if (g_cfg.opacity > 100) g_cfg.opacity = 20; if (g_cfg.opacity < 20) g_cfg.opacity = 100; break;
        case M_SIZE:    g_cfg.size += dir * 10; if (g_cfg.size > 140) g_cfg.size = 60; if (g_cfg.size < 60) g_cfg.size = 140; break;
        case M_ASPECT:  g_cfg.res = (g_cfg.res + (dir > 0 ? 1 : 2)) % 3; applyRes(); break;
        case M_SMOOTH:  g_cfg.smooth ^= 1; break;
        case M_STICKS:  g_cfg.swapSticks ^= 1; break;
        case M_FILTER:  g_cfg.texFilter ^= 1; e7_set_tex_filter(g_cfg.texFilter); break;
        case M_DIST:    g_cfg.viewDist = qBound(int(VIEW_MIN), g_cfg.viewDist + dir, int(VIEW_MAX)); e7_set_view_dist(g_cfg.viewDist); break;
        case M_AA:      g_cfg.aa = (g_cfg.aa + dir + 3) % 3; e7_set_offscreen(g_cfg.aa == AA_FXAA); break;
        case M_SFX:     g_cfg.sfx ^= 1; e7_set_audio(g_cfg.sfx, g_cfg.music); break;
        case M_MUSIC:   g_cfg.music ^= 1; e7_set_audio(g_cfg.sfx, g_cfg.music); break;
        case M_VIBRA:   g_cfg.vibra ^= 1;
                        e7vibra_config(g_cfg.vibra, g_cfg.vibraStrength); e7vibra_preview(); break;
        case M_VIBSTR:  g_cfg.vibraStrength += dir * 10;
                        if (g_cfg.vibraStrength > 100) g_cfg.vibraStrength = 10;
                        if (g_cfg.vibraStrength < 10) g_cfg.vibraStrength = 100;
                        e7vibra_config(g_cfg.vibra, g_cfg.vibraStrength); e7vibra_preview(); break;
        case M_BRIGHT:  e7brightness_cycle(); break;
        }
        menuDirty = true;
    }

    void mainActivate(int i) {
        switch (i) {
        case M_RESUME: closeMenu(); break;
        case M_MOVE:   closeMenu(); editing = true; editSel = -1; break;
        case M_KEYS:   page = PAGE_KEYS; sel = 0; scroll = 0; menuDirty = true; break;
        case M_HELP:   page = PAGE_HELP; helpFromMenu = true; menuDirty = true; break;
        case M_QUIT:   g_cfg.save(g_cfgFile); QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection); break;
        default:       mainAdjust(i, 1); break;
        }
    }

    // geometry of the pages (virtual 640x360)
    enum { ROW_H = 36, KEYS_TOP = 44, KEYS_VISIBLE = 9 };
    QRect sliderBar() const { const QRect c = mainCell(M_DIST); return QRect(c.x() + 190, c.y() + c.height() / 2 - 5, c.width() - 210, 10); }
    void sliderSet(float x) {
        const QRect b = sliderBar();
        const float t = qBound(0.0f, (x - b.x()) / float(b.width()), 1.0f);
        const int v = VIEW_MIN + int(t * (VIEW_MAX - VIEW_MIN) + 0.5f);
        if (v != g_cfg.viewDist) { g_cfg.viewDist = v; e7_set_view_dist(v); menuDirty = true; }
    }
    // two columns; the row pitch shrinks so every row fits the 360 px screen
    static int mainPitch() { return qMin(39, (360 - 4) / ((M_COUNT + 1) / 2)); }
    QRect mainCell(int i) const { return QRect(10 + (i % 2) * 315, 4 + (i / 2) * mainPitch(), 305, mainPitch() - 3); }
    QRect keysSlot(int row, int slot) const { return QRect(340 + slot * 150, KEYS_TOP + row * ROW_H - scroll + 2, 140, ROW_H - 4); }
    int keysMaxScroll() const { return qMax(0, NACT * ROW_H - KEYS_VISIBLE * ROW_H); }
    QRect backBtn() const { return QRect(10, 4, 150, 36); }
    QRect defBtn()  const { return QRect(480, 4, 150, 36); }
    // keyboard controls panel
    QRect helpPanel()   const { return QRect(16, 10, 608, 340); }
    QRect helpEditBtn() const { return QRect(40, 298, 260, 40); }
    QRect helpOkBtn()   const { return QRect(340, 298, 260, 40); }

    void closeHelp() {
        if (helpFromMenu) { page = PAGE_MAIN; sel = M_HELP; menuDirty = true; }
        else closeMenu();
    }
    void helpToKeys() { page = PAGE_KEYS; sel = 0; scroll = 0; menuDirty = true; }

    void menuKey(int k) {
        if (page == PAGE_HELP) {        // any key continues; Backspace / C jumps to rebinding
            if (k == Qt::Key_Backspace) helpToKeys(); else closeHelp();
            return;
        }
        if (page == PAGE_CAPTURE) {
            if (k == Qt::Key_Escape || k == Qt::Key_Back || k == Qt::Key_Context2) { page = PAGE_KEYS; menuDirty = true; return; }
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
        const bool back = (k == Qt::Key_Escape || k == Qt::Key_Back || k == Qt::Key_Menu || k == Qt::Key_Context1 || k == Qt::Key_F1);
        const bool ok = (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Space || k == Qt::Key_Select || k == Qt::Key_Control);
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
                if (mainCell(i).contains(p)) {
                    sel = i;
                    if (i == M_DIST) sliderSet(x); else mainActivate(i);
                    menuDirty = true;
                    return;
                }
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
            const int rows = (NACT + 1) / 2, top = pr.y() + 40, rh = 30;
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
            p.drawText(helpEditBtn(), Qt::AlignCenter, "Change keys (Backspace)");
            p.drawText(helpOkBtn(), Qt::AlignCenter, "Play (any key)");
        } else if (page == PAGE_MAIN) {
            for (int i = 0; i < M_COUNT; i++) {
                const QRect r = mainCell(i);
                p.setPen(QPen(i == sel ? QColor(255, 210, 140) : line, 2));
                p.setBrush(i == sel ? hot : face);
                p.drawRoundedRect(r, 8, 8);
                p.setPen(QColor(255, 255, 255));
                if (i == M_DIST) {          // label + slider
                    p.drawText(r.adjusted(14, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, mainLabel(i));
                    const QRect b = sliderBar();
                    const float t = float(g_cfg.viewDist - VIEW_MIN) / (VIEW_MAX - VIEW_MIN);
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor(0, 0, 0, 120));
                    p.drawRoundedRect(b, 5, 5);
                    p.setBrush(QColor(255, 210, 140));
                    p.drawRoundedRect(QRectF(b.x(), b.y(), b.width() * t, b.height()), 5, 5);
                    p.setBrush(QColor(255, 255, 255));
                    p.setPen(QPen(QColor(0, 0, 0, 120), 1));
                    p.drawEllipse(QPointF(b.x() + b.width() * t, b.center().y() + 0.5), 10, 10);
                    // the classic default (10)
                    const float d = float(10 - VIEW_MIN) / (VIEW_MAX - VIEW_MIN);
                    p.setPen(QPen(QColor(255, 255, 255, 160), 2));
                    p.drawLine(QPointF(b.x() + b.width() * d, b.bottom() + 6), QPointF(b.x() + b.width() * d, b.bottom() + 10));
                } else {
                    p.drawText(r, Qt::AlignCenter, mainLabel(i));
                }
            }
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
            if (keysMaxScroll() > 0) {                              // scroll bar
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
                p.drawText(QRect(90, 190, 460, 60), Qt::AlignCenter, "Backspace: clear     Esc: cancel\n(tap anywhere to cancel)");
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
        beginPresent(backdrop, true);
        quad(0, 0, 640, 360);
        glEnable(GL_BLEND);
        glBindTexture(GL_TEXTURE_2D, menuTex);
        quad(0, 0, 640, 360);
        glDisable(GL_BLEND);
        swapBuffers();
    }

    /* ---- state ---- */
    void setActive(bool on) {
        if (on == active || !started) { active = on; return; }
        active = on;
        if (on) {
            if (g_audio && page == PAGE_NONE) g_audio->resume();
            timer.start(0);
        } else {
            timer.stop();
            e7vibra_stop();
            releaseAll();
            e7_set_controls(0, 0);
            if (g_audio) g_audio->suspend();
            e7_suspend();       // Symbian may close a background app at any time
        }
    }

    E7Gamepad gamepad;

    void releaseAll() {
        heldKeys.clear();
        touches.clear();
        stickId = -1; stickDx = stickDy = 0;
        lookId = -1; lookDx = lookDy = 0;
        touchMask = 0;
        tapMask = 0;
        redraw = true;
    }

    void rebuildKeyMap() {
        keyMap.clear();
        for (int i = 0; i < NACT; i++)
            for (int j = 0; j < 2; j++)
                if (g_cfg.key[i][j]) { const int k = normKey(g_cfg.key[i][j]); keyMap.insert(k, keyMap.value(k, 0) | ACTIONS[i].flag); }
    }

    // the move stick turns in proportion to its sideways push: from 30% of
    // the full turn speed just past the dead zone to 100% at the rim. Turn
    // keys held, or no stick: the stock full-speed turn.
    int turnScale() const {
        unsigned keys = 0;
        foreach (int k, heldKeys) keys |= keyMap.value(k, 0);
        if (stickId < 0 || (keys & (E7_LEFT | E7_RIGHT))) return 256;
        const float T = 0.32f * 64, R = 64;
        const float a = qAbs(stickDx);
        if (a <= T) return 0;
        const float f = 0.3f + 0.7f * qMin(1.0f, (a - T) / (R - T));
        return int(f * 256);
    }

    unsigned controlMask() const {
        unsigned m = 0;
        foreach (int k, heldKeys) m |= keyMap.value(k, 0);
        m |= touchMask;
        return m;
    }

    /* ---- geometry in the virtual 640x360 space ---- */
    // touch buttons: "Auto" hides them while the keyboard is slid open (or being typed on);
    // the move stick (left half) and look stick (right half) stay active unless touch is Off
    bool buttonsVisible() const {
        if (gamepad.connected() || g_cfg.touchMode == 0) return false;
        if (g_cfg.touchMode == 1 && (keyboardUsed || slide == 1)) return false;
        return true;
    }
    bool sticksActive() const { return !gamepad.connected() && g_cfg.touchMode != 0; }

    float btnSize(int i) const { return TBTN[i].size * g_cfg.size / 100.0f; }

    QPointF toVirtual(float x, float y) const { return QPointF(x * 640.0 / width(), y * 360.0 / height()); }

    int hitButton(const QPointF &p) const {
        for (int i = NTB - 1; i >= 0; i--) {
            const float r = btnSize(i) / 2 + 8;
            const float dx = p.x() - g_cfg.bx[i], dy = p.y() - g_cfg.by[i];
            if (dx * dx + dy * dy <= r * r) return i;
        }
        return -1;
    }

    /* ---- touch ---- */
    struct Touch { int role; int btn; };    // 0 move stick, 1 button, 2 edit drag, 3 look stick
    static unsigned stickDirs(float dx, float dy) {
        const float T = 0.32f * 64;
        unsigned m = 0;
        if (dy < -T) m |= E7_UP;
        if (dy >  T) m |= E7_DOWN;
        if (dx < -T) m |= E7_LEFT;
        if (dx >  T) m |= E7_RIGHT;
        return m;
    }
    void recompute() {
        touchMask = 0;
        for (QHash<int, Touch>::const_iterator it = touches.constBegin(); it != touches.constEnd(); ++it)
            if (it.value().role == 1) touchMask |= TBTN[it.value().btn].flag;
        if (stickId >= 0) touchMask |= stickDirs(stickDx, stickDy);
        // hold Look + steer the view. Up and down are swapped for the look
        // stick: the game's Up while looking tips the head down (a gamepad
        // convention), and on a touch stick a drag up should look up
        if (lookId >= 0)  touchMask |= E7_LOOK | stickDirs(lookDx, -lookDy);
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
        if (!sticksActive()) { redraw = true; return; }
        if (b >= 0 && buttonsVisible()) {
            if (TBTN[b].id[0] == 'G') { touches.clear(); recompute(); openMenu(); return; }
            Touch t = { 1, b }; touches.insert(id, t);
            tapMask |= TBTN[b].flag;
        } else if ((p.x() < 320) != (g_cfg.swapSticks != 0)) {     // the move-stick half
            if (stickId < 0) {
                Touch t = { 0, -1 }; touches.insert(id, t);
                stickId = id; sx = kx = p.x(); sy = ky = p.y(); stickDx = stickDy = 0;
            }
        } else if (lookId < 0) {
            Touch t = { 3, -1 }; touches.insert(id, t);
            lookId = id; lsx = lkx = p.x(); lsy = lky = p.y(); lookDx = lookDy = 0;
        }
        recompute();
    }

    void touchMove(int id, float x, float y) {
        const QPointF p = toVirtual(x, y);
        if (id == menuTouchId) {
            if (qAbs(p.y() - menuStartY) > 10 || qAbs(p.x() - menuStartX) > 10) menuDragged = true;
            if (page == PAGE_MAIN && mainCell(M_DIST).contains(QPoint(int(menuStartX), int(menuStartY)))) {
                sel = M_DIST;
                sliderSet(p.x());           // drag the slider
                menuDirty = true;
            }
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
            stickDx = dx; stickDy = dy; kx = sx + dx; ky = sy + dy;
            recompute();
        } else if (it.value().role == 3) {
            float dx = p.x() - lsx, dy = p.y() - lsy;
            const float len = qSqrt(dx * dx + dy * dy), R = 64;
            if (len > R) { dx *= R / len; dy *= R / len; }
            lookDx = dx; lookDy = dy; lkx = lsx + dx; lky = lsy + dy;
            recompute();
        } else if (it.value().role == 2) {
            const int b = it.value().btn;
            g_cfg.bx[b] = qBound<float>(28, float(p.x() + dragOff.x()), 612);
            g_cfg.by[b] = qBound<float>(28, float(p.y() + dragOff.y()), 332);
            redraw = true;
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
        if (it.value().role == 3) { lookId = -1; lookDx = lookDy = 0; }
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
        fxaaProg = glCreateProgram();
        glAttachShader(fxaaProg, compile(GL_VERTEX_SHADER, FXAA_VS));
        glAttachShader(fxaaProg, compile(GL_FRAGMENT_SHADER, FXAA_FS));
        glBindAttribLocation(fxaaProg, 0, "pos");
        glBindAttribLocation(fxaaProg, 1, "uv");
        glLinkProgram(fxaaProg);
        GLint linked = 0;
        glGetProgramiv(fxaaProg, GL_LINK_STATUS, &linked);
        if (!linked) { glDeleteProgram(fxaaProg); fxaaProg = 0; }     // no AA rather than no picture
        if (fxaaProg) {
            glUseProgram(fxaaProg);
            glUniform1i(glGetUniformLocation(fxaaProg, "tex"), 0);
            glUniform2f(glGetUniformLocation(fxaaProg, "scale"), 2.0f / 640, 2.0f / 360);
            uFxaaRcp = glGetUniformLocation(fxaaProg, "rcp");
            glUseProgram(prog);
        }
        glUniform2f(glGetUniformLocation(prog, "scale"), 2.0f / 640, 2.0f / 360);
        glGenTextures(1, &menuTex);
        glBindTexture(GL_TEXTURE_2D, menuTex);
        setTexParams(GL_LINEAR);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glDisable(GL_DEPTH_TEST);
        glClearColor(0, 0, 0, 1);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glReady = true;
    }

    static void setTexParams(GLint filter) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    void quad(float x, float y, float w, float h) {
        const GLfloat v[] = { x, y, 0, 0,  x + w, y, 1, 0,  x, y + h, 0, 1,  x + w, y + h, 1, 1 };
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, v);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, v + 2);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    static void applyRes() {
        static const int W[3] = { 640, 480, 320 }, H[3] = { 360, 270, 180 };
        e7_set_render_size(W[g_cfg.res], H[g_cfg.res]);
    }

    // the engine renders with its own GL state: take it back. tex: the engine frame
    // to show (clear = the window gets fully redrawn from it)
    void beginPresent(GLuint tex, bool clear) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, width(), height());
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);  // the engine leaves its multiply blend set
        glUseProgram(prog);
        glActiveTexture(GL_TEXTURE0);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        if (clear) glClear(GL_COLOR_BUFFER_BIT);
        if (tex) {
            glBindTexture(GL_TEXTURE_2D, tex);
            setTexParams(g_cfg.res && g_cfg.smooth ? GL_LINEAR : GL_NEAREST);
        }
        glUniform1f(uAlpha, 1.0f);
    }

    // fresh: the engine just rendered a frame. At native resolution it is already
    // in the back buffer (only the overlay goes on top), otherwise it is upscaled
    void present(bool fresh) {
        if (!glReady) initGL();
        redraw = false;
        if (fresh && e7_frame_direct()) {
            beginPresent(0, false);
        } else {
            beginPresent(e7_frame_texture(), true);
            if (g_cfg.aa == AA_FXAA && fxaaProg) {
                static const int W[3] = { 640, 480, 320 }, H[3] = { 360, 270, 180 };
                setTexParams(GL_LINEAR);            // the filter taps between texels
                glUseProgram(fxaaProg);
                glUniform2f(uFxaaRcp, 1.0f / W[g_cfg.res], 1.0f / H[g_cfg.res]);
                quad(0, 0, 640, 360);
                glUseProgram(prog);
            } else {
                quad(0, 0, 640, 360);   // the 3D frame is rendered at 16:9
            }
        }
        drawOverlay();
        swapBuffers();
        e7vibra_tick();
        if (g_aaTrial) {        // multisampled surface works: keep it
            g_aaTrial = false;
            QSettings s(g_cfgFile, QSettings::IniFormat);
            s.setValue("video/aa_trial", 0);
            s.sync();
        }
    }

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
            QPen pen(c, 8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            if (id == "ACTION") {                         // open hand: circle + dot
                p.drawEllipse(QPointF(0, 0), 26, 26);
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawEllipse(QPointF(0, 0), 8, 8);
            } else if (id == "JUMP") {                    // double up chevron
                QPainterPath a; a.moveTo(-30, 8); a.lineTo(0, -22); a.lineTo(30, 8);
                QPainterPath b; b.moveTo(-30, 36); b.lineTo(0, 6); b.lineTo(30, 36);
                p.drawPath(a); p.drawPath(b);
            } else if (id == "DRAW") {                    // pistol
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawRoundedRect(QRectF(-40, -28, 80, 18), 4, 4);       // slide + barrel
                p.drawRect(QRectF(30, -34, 6, 8));                        // front sight
                QPolygonF grip;                                           // angled grip
                grip << QPointF(-40, -12) << QPointF(-14, -12) << QPointF(-22, 34) << QPointF(-44, 34);
                p.drawPolygon(grip);
                p.setPen(QPen(c, 6, Qt::SolidLine, Qt::RoundCap));        // trigger guard
                p.setBrush(Qt::NoBrush);
                p.drawArc(QRectF(-20, -22, 26, 26), 180 * 16, 180 * 16);
            } else if (id == "MENU") {                    // inventory grid
                p.setPen(Qt::NoPen); p.setBrush(c);
                for (int i = 0; i < 2; i++)
                    for (int j = 0; j < 2; j++)
                        p.drawRoundedRect(QRectF(-36 + i * 40, -36 + j * 40, 32, 32), 6, 6);
            } else if (id == "ROLL") {                    // circular arrow (turn around)
                p.drawArc(QRectF(-30, -30, 60, 60), 120 * 16, -290 * 16);
                p.setPen(Qt::NoPen); p.setBrush(c);
                QPolygonF head;                           // tip at the arc's end, pointing up
                head << QPointF(-29, -24) << QPointF(-44, 0) << QPointF(-13, 0);
                p.drawPolygon(head);
            } else if (id == "WALK") {                    // two footprints
                p.setPen(Qt::NoPen); p.setBrush(c);
                for (int f = 0; f < 2; f++) {
                    p.save();
                    p.translate(f ? 17 : -17, f ? -12 : 12);
                    p.rotate(f ? 12 : -12);
                    p.drawEllipse(QRectF(-13, -30, 26, 34));   // sole
                    p.drawEllipse(QRectF(-10, 8, 20, 18));     // heel
                    p.restore();
                }
            } else if (id == "LOOK") {                    // eye
                QPainterPath eye;
                eye.moveTo(-42, 0);
                eye.quadTo(0, -40, 42, 0);
                eye.quadTo(0, 40, -42, 0);
                p.drawPath(eye);
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawEllipse(QPointF(0, 0), 12, 12);
            } else if (id == "GEAR") {                    // hamburger
                p.drawLine(QPointF(-34, -26), QPointF(34, -26));
                p.drawLine(QPointF(-34, 0), QPointF(34, 0));
                p.drawLine(QPointF(-34, 26), QPointF(34, 26));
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
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, gl.constBits());
        texCache.insert(key, t);
        return t;
    }

    void drawStick(float cx, float cy, float knobX, float knobY) {
        glBindTexture(GL_TEXTURE_2D, shapeTex("", 128, 128, true, false, false));
        quad(cx - 64, cy - 64, 128, 128);
        glBindTexture(GL_TEXTURE_2D, shapeTex("", 56, 56, true, true, false));
        quad(knobX - 28, knobY - 28, 56, 56);
    }

    void drawOverlay() {
        const bool buttons = editing || buttonsVisible();
        const bool sticks = !editing && sticksActive() && (stickId >= 0 || lookId >= 0);
        if (!buttons && !sticks) return;
        glEnable(GL_BLEND);
        const float op = g_cfg.opacity / 100.0f;
        if (editing) {
            glUniform1f(uAlpha, 1.0f);
            glBindTexture(GL_TEXTURE_2D, shapeTex("#Drag the buttons.  Esc = done", 300, 32, false, false, false));
            quad(170, 6, 300, 32);
        }
        if (sticks) {
            glUniform1f(uAlpha, op);
            if (stickId >= 0) drawStick(sx, sy, kx, ky);
            if (lookId >= 0)  drawStick(lsx, lsy, lkx, lky);
        }
        if (!buttons) { glDisable(GL_BLEND); return; }
        for (int i = 0; i < NTB; i++) {
            const int s = int(btnSize(i) + 0.5f);
            const bool pressed = !editing && TBTN[i].flag && (touchMask & TBTN[i].flag);
            glUniform1f(uAlpha, TBTN[i].fixed ? 1.0f : op);
            glBindTexture(GL_TEXTURE_2D, shapeTex(QString::fromLatin1(TBTN[i].id), s, s, TBTN[i].round, pressed, editing && i == editSel));
            quad(g_cfg.bx[i] - s / 2.0f, g_cfg.by[i] - s / 2.0f, s, s);
        }
        glDisable(GL_BLEND);
    }

    QTimer timer;
    QElapsedTimer clock;
    bool started, active, glReady, touchSeen, editing, keyboardUsed;
    bool redraw;
    GLuint menuTex;
    GLuint backdrop;    // engine snapshot behind the menu
    GLuint prog;
    GLint uAlpha;
    GLuint fxaaProg;    // anti-aliasing post-process (frame texture -> window)
    GLint uFxaaRcp;
    QSet<int> heldKeys;
    QHash<int, unsigned> keyMap;
    QHash<int, Touch> touches;
    unsigned touchMask;
    unsigned tapMask;       // buttons pressed since the last game logic step
    int stickId;
    float stickDx, stickDy, sx, sy, kx, ky;
    int lookId;             // right-half drag: Look + direction
    float lookDx, lookDy, lsx, lsy, lkx, lky;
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
    int menuOpenedAt, pausedTotal;
    bool helpFromMenu;      // the controls panel returns to the menu, not the game
    int slide, slidePolledAt;
};

/* ---------------------------------------------------------------------- */

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    e7brightness_init();        // fixed brightness while in front (common/e7brightness)
    e7input_allow_parallel();   // several keys at once (common/e7input)
    GameVolume volume;
    gameVolume = &volume;

    QString dir = QApplication::applicationDirPath();
    QDir().mkpath(dir);
    g_userPath = QDir::fromNativeSeparators(dir).toLocal8Bit();
    g_cfgFile = QDir::fromNativeSeparators(dir) + "/openlara.ini";
    g_cfg.load(g_cfgFile);
    volume.start(g_cfgFile);
    e7vibra_config(g_cfg.vibra, g_cfg.vibraStrength);

    QGLFormat fmt;
    fmt.setDepth(true);         // the engine draws straight into the window at native res
    fmt.setAlpha(false);
    fmt.setDoubleBuffer(true);
    fmt.setSwapInterval(1);
    if (g_cfg.aa == AA_MSAA) {
        // a launch that never showed a frame with AA turns it off (driver without
        // multisampled surfaces must not lock the user out)
        QSettings s(g_cfgFile, QSettings::IniFormat);
        if (s.value("video/aa_trial", 0).toInt()) {
            g_cfg.aa = AA_FXAA;         // fall back to the post-process
            g_cfg.save(g_cfgFile);
            s.setValue("video/aa_trial", 0);
        } else {
            s.setValue("video/aa_trial", 1);
            g_aaTrial = true;
        }
        s.sync();
    }
    if (g_cfg.aa == AA_MSAA) {
        fmt.setSampleBuffers(true);
        fmt.setSamples(4);
    }

    GameWidget w(fmt);
    g_aaRequested = (g_cfg.aa == AA_MSAA);
    g_aaRunning = g_aaRequested && w.format().sampleBuffers();
    w.clk().start();
    w.showFullScreen();
    w.setFocus();

    QTimer::singleShot(0, &w, SLOT(startGame()));
    QObject::connect(&app, SIGNAL(aboutToQuit()), &w, SLOT(stopGame()));
    const int rc = app.exec();
    w.stopGame();
    return rc;
}

#include "e7_qt.moc"
