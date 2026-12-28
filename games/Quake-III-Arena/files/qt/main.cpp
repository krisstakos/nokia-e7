/*
 * Quake III Arena on the Nokia E7: Qt 4.7 frontend.
 *
 * The engine (libquake3.a: client, server, bots, renderer on a GLES2 shim,
 * game/cgame/ui linked in natively) runs one frame per q3_frame() call on the
 * GUI thread; it calls back e7host_gl_swap() when a frame is drawn, and we put
 * the touch overlay on top and swap.
 *
 * Same controls and menu as the c2c/c1 frontends: on-screen buttons (movable,
 * resizable, opacity), Off/Auto/Always, HDMI, rebindable keys with two slots,
 * a keyboard help page when the QWERTY slides open, and an in-GL options menu
 * that runs inside a swap over a copy of the last frame (the game clock skips
 * the time it was open). Quake specifics:
 *   - left half: floating analog stick (walk/run + strafe);
 *   - right half: drag to look; FIRE also looks while held;
 *   - Quake's own menus and console: taps move the menu cursor and click.
 */
#include <QApplication>
#include <QGLWidget>
#include <QTimer>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QKeySequence>
#include <QTouchEvent>
#include "e7pad_game.h"
#include <QMouseEvent>
#include <QMessageBox>
#include <QDir>
#include <QFile>
#include <QStringList>
#include <QImage>
#include <QPainter>
#include <QSettings>
#include <QAudioOutput>
#include <QAudioDeviceInfo>
#include <QIODevice>
#include <QByteArray>
#include <QHash>
#include <QSet>
#include <QThread>
#include <QUdpSocket>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QHostInfo>
#include <QEventLoop>
#include <qmath.h>
#include <cstring>
#include <GLES2/gl2.h>
#ifdef Q_OS_SYMBIAN
#include <unistd.h>
#include <e32std.h>
#include <e32property.h>
#include <accmonitor.h>
#include <hal.h>
#endif

#include "e7_host.h"
#include "e7vibra.h"
#include "../../../common/gamevolume/gamevolume.h"
#include "../../../common/e7input/e7input.h"
static GameVolume *g_volume;   // the phone's volume keys scale the game's sound (common/gamevolume)
extern "C" unsigned e7_us(void);   // defined below; microsecond clock
#include "e7brightness.h"

/* ---------------------------------------------------------------------- */
/* phone state                                                             */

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
// screen to the TV by itself; we only adapt the touch buttons and keep the
// screen on. No capabilities needed; -1 in the emulator.
static int hdmiConnected() {
#ifdef Q_OS_SYMBIAN
    static CAccMonitor *mon = 0;
    static bool failed = false;
    if (failed) return -1;
    if (!mon) {
        TRAPD(err, mon = CAccMonitor::NewL());
        if (err != KErrNone || !mon) { failed = true; mon = 0; return -1; }
    }
    RConnectedAccessories acc;
    TRAPD(err, mon->GetConnectedAccessoriesL(acc));
    int r = (err == KErrNone || err == KErrNotFound) ? 0 : -1;
    for (TInt i = 0; r == 0 && i < acc.Count(); i++)
        if (acc[i]->Exists(KAccMonHDMI)) r = 1;
    acc.ResetAndDestroy();
    acc.Close();
    return r;
#else
    return -1;
#endif
}

// QThread::msleep is protected in Qt 4.7
struct Sleeper : public QThread { static void ms(unsigned long n) { QThread::msleep(n); } };

static QByteArray g_userPath;
static void logLine(const QString &s) {
    QFile f(QString::fromLocal8Bit(g_userPath.constData()) + "/frontend.log");
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) f.write((s + "\n").toLocal8Bit());
}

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

    // top the device buffer up from the engine's ring (muted: pulled and dropped)
    void pump() {
        if (!out) return;
        const int freeOut = out->bytesFree() & ~3;
        if (freeOut < 512) return;
        if (outRate == inRate) {
            buf.resize(freeOut);
            const int n = e7_audio_pull(buf.data(), freeOut);
            if (n > 0 && !muted) put(buf.constData(), n);
            return;
        }
        const int frames = freeOut / 4;
        int inFrames = int(frames * double(inRate) / outRate) + 2;
        buf.resize(inFrames * 4);
        inFrames = e7_audio_pull(buf.data(), inFrames * 4) / 4;
        if (inFrames < 2 || muted) return;
        const qint16 *s = reinterpret_cast<const qint16 *>(buf.constData());
        res.resize(freeOut);
        qint16 *o = reinterpret_cast<qint16 *>(res.data());
        int n = 0;
        const double step = double(inRate) / outRate;
        while (phase < inFrames - 1 && (n + 1) * 4 <= freeOut) {
            const int i = int(phase);
            const double f = phase - i;
            for (int c = 0; c < 2; c++)
                o[n * 2 + c] = qint16(s[i * 2 + c] + (s[(i + 1) * 2 + c] - s[i * 2 + c]) * f);
            n++;
            phase += step;
        }
        phase -= inFrames - 1;
        if (phase < 0) phase = 0;
        put(res.constData(), n * 4);
    }

    void suspend() { if (out) out->suspend(); }
    void resume()  { if (out) out->resume(); }
    void close()   { if (out) { out->stop(); delete out; out = 0; dev = 0; } }
    static bool muted;

private:
    QAudioOutput *out;
    QIODevice *dev;
    int inRate, outRate;
    double phase;
    QByteArray buf, res;
};
bool AudioSink::muted = false;

/* ---------------------------------------------------------------------- */
/* actions and settings (same layout as the c2c frontend)                  */

// cmd: "+x" = held command (+x / -x), "@esc" = the Escape key, else run on press
struct ActionDef { const char *id; const char *title; const char *cmd; int key1; int key2; };

static const ActionDef ACTIONS[] = {
    { "fwd",     "Forward",          "+forward",   Qt::Key_Up,        Qt::Key_W },
    { "back",    "Back",             "+back",      Qt::Key_Down,      Qt::Key_S },
    { "sleft",   "Strafe left",      "+moveleft",  Qt::Key_A,         0 },
    { "sright",  "Strafe right",     "+moveright", Qt::Key_D,         0 },
    { "tleft",   "Turn left",        "+left",      Qt::Key_Left,      0 },
    { "tright",  "Turn right",       "+right",     Qt::Key_Right,     0 },
    { "lup",     "Look up",          "+lookup",    Qt::Key_R,         0 },
    { "ldown",   "Look down",        "+lookdown",  Qt::Key_F,         0 },
    { "fire",    "Fire",             "+attack",    Qt::Key_Control,   Qt::Key_K },
    { "jump",    "Jump",             "+moveup",    Qt::Key_Space,     Qt::Key_J },
    { "crouch",  "Crouch",           "+movedown",  Qt::Key_C,         0 },
    { "walk",    "Walk",             "+speed",     Qt::Key_Shift,     0 },
    { "wnext",   "Next weapon",      "weapnext",   Qt::Key_E,         Qt::Key_Period },
    { "wprev",   "Previous weapon",  "weapprev",   Qt::Key_Q,         Qt::Key_Comma },
    { "zoom",    "Zoom",             "+zoom",      Qt::Key_Z,         0 },
    { "scores",  "Scores",           "+scores",    Qt::Key_Tab,       Qt::Key_X },
    { "use",     "Use item",         "+button2",   Qt::Key_U,         Qt::Key_Return },
    { "menu",    "Game menu (Esc)",  "@esc",       Qt::Key_Backspace, Qt::Key_Escape },
    { "console", "Console",          "toggleconsole", Qt::Key_QuoteLeft, 0 }
};
static const int NACT = int(sizeof(ACTIONS) / sizeof(ACTIONS[0]));
enum { A_FIRE = 8, A_JUMP = 9, A_CROUCH = 10, A_WNEXT = 12, A_ZOOM = 14, A_SCORES = 15, A_MENU = 17 };

struct TouchBtn {
    const char *id;       // also the icon id
    int action;           // ACTIONS index, -1 = the options menu
    float defX, defY;     // centre in the virtual 640x360 space
    float size;           // diameter, virtual pixels
    bool  round;
    bool  fixed;          // shown in Quake's menus too, ignores the opacity setting
    bool  look;           // dragging it also turns the view
};

static const TouchBtn TBTN[] = {
    { "FIRE",   A_FIRE,   558, 284, 96, true,  false, true  },
    { "JUMP",   A_JUMP,   448, 314, 64, true,  false, false },
    { "CROUCH", A_CROUCH, 452, 234, 54, true,  false, false },
    { "WPN",    A_WNEXT,  560, 178, 56, true,  false, false },
    { "ZOOM",   A_ZOOM,   616, 196, 42, true,  false, false },
    { "TAB",    A_SCORES, 524,  34, 50, false, false, false },
    { "ESC",    A_MENU,   592,  34, 50, false, true,  false },
    { "GEAR",   -1,        40,  40, 48, true,  true,  false }
};
static const int NTB = int(sizeof(TBTN) / sizeof(TBTN[0]));

struct Config {
    int key[NACT][2];
    int touchMode;          // 0 off, 1 auto (hidden while the keyboard is used), 2 always
    int tvHide;             // 1: while an HDMI cable is in, hide the touch buttons
    int opacity;            // 20..100
    int size;               // 60..140 %
    int look;               // touch look speed 1..10
    int invert;             // touch look: drag up = look down
    int color32;            // 32-bit surface (restart)
    int vibra, vibraStrength;
    int sound;
    int fps;                // 0 off, 1 fps, 2 fps + GL stats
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
        touchMode = 1; tvHide = 1; look = 5; invert = 0; color32 = 0;
        vibra = 1; vibraStrength = E7VIBRA_DEFAULT_STRENGTH; sound = 1; fps = 0;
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
        look      = qBound(1, s.value("touch/look", look).toInt(), 10);
        invert    = s.value("touch/invert", invert).toInt() ? 1 : 0;
        for (int i = 0; i < NTB; i++) {
            bx[i] = s.value(QString("layout/%1_x").arg(TBTN[i].id), bx[i]).toDouble();
            by[i] = s.value(QString("layout/%1_y").arg(TBTN[i].id), by[i]).toDouble();
        }
        color32  = s.value("video/color32", color32).toInt() ? 1 : 0;
        fps      = qBound(0, s.value("video/show_fps", fps).toInt(), 2);
        vibra    = s.value("vibra/on", vibra).toInt() ? 1 : 0;
        vibraStrength = qBound(10, s.value("vibra/strength", vibraStrength).toInt() / 10 * 10, 100);
        sound    = s.value("audio/sound", sound).toInt() ? 1 : 0;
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
        s.setValue("touch/look", look);
        s.setValue("touch/invert", invert);
        for (int i = 0; i < NTB; i++) {
            s.setValue(QString("layout/%1_x").arg(TBTN[i].id), bx[i]);
            s.setValue(QString("layout/%1_y").arg(TBTN[i].id), by[i]);
        }
        s.setValue("video/color32", color32);
        s.setValue("video/show_fps", fps);
        s.setValue("vibra/on", vibra);
        s.setValue("vibra/strength", vibraStrength);
        s.setValue("audio/sound", sound);
        s.sync();
    }

    void apply() const {
        AudioSink::muted = !sound;
        e7vibra_config(vibra, vibraStrength);
    }
};

static Config g_cfg;
static QString g_cfgFile;
static AudioSink *g_audio = 0;
static QUdpSocket *g_udp = 0;   // game port: all multiplayer traffic (e7host_net_*)
static bool g_quitting = false;
static bool g_active = true;
static int g_surfaceColor32 = 0;   // what this run's surface was made with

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
    case Qt::Key_Escape:    return "Esc";
    default: break;
    }
    const QString n = QKeySequence(k).toString();
    return n.isEmpty() ? QString("#%1").arg(k) : n;
}

/* Quake's renderer settings, shown in our menu (cvars live in q3config.cfg) */
static int q3int(const char *name) { return int(q3_cvar(name)); }
static void q3set(const char *name, int v) { q3_cvar_set(name, QByteArray::number(v).constData()); }

/* ---------------------------------------------------------------------- */
/* the game widget                                                         */

static const char *VS =
    "attribute vec2 pos; attribute vec2 uv; uniform vec2 scale; varying vec2 v;\n"
    "void main(){ v = uv; gl_Position = vec4(pos.x*scale.x-1.0, 1.0-pos.y*scale.y, 0.0, 1.0); }\n";
static const char *FS =
    "precision mediump float; varying vec2 v; uniform sampler2D tex; uniform float alpha;\n"
    "void main(){ vec4 c = texture2D(tex, v); gl_FragColor = vec4(c.rgb, c.a*alpha); }\n";

enum { PAGE_NONE = 0, PAGE_MAIN, PAGE_KEYS, PAGE_CAPTURE, PAGE_HELP };
enum { M_RESUME, M_Q3MENU, M_CONTROLLER, M_TOUCH, M_OPACITY, M_SIZE, M_MOVE, M_TV, M_KEYS, M_HELP, M_LOOK,
       M_INVERT, M_DETAIL, M_LIGHT, M_DLIGHT, M_COLOR, M_VIBRA, M_VIBSTR, M_BRIGHT, M_SOUND, M_FPS, M_QUIT, M_COUNT };

class GameWidget : public QGLWidget {
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), gamepad(e7pad::GyroAim), glReady(false), touchSeen(false), editing(false), keyboardUsed(false),
          prog(0), uAlpha(0), menuTex(0), frozenTex(0), frozenOk(false),
          stickId(-1), sx(0), sy(0), kx(0), ky(0), lookRx(0), lookRy(0), editSel(-1),
          page(PAGE_NONE), wantPage(PAGE_NONE), sel(0), scroll(0), capAction(0), capSlot(0), menuDirty(true),
          menuTouchId(-1), menuDragged(false), menuLastY(0), menuStartX(0), menuStartY(0),
          helpFromMenu(false), slide(-1), slidePolledAt(-1000), tv(-1), tvPolledAt(-10000),
          fpsAt(0), fpsFrames(0), fpsShown(0), statDraws(0), statTris(0), statProgs(0),
          kMouse1(178), kEscape(27), restartNeeded(false), lastCatcher(0) {
        padButtons = padBlocked = 0;
        padGameplay = false;
        padTime = 0;
        padMouseX = padMouseY = motionMouseX = motionMouseY = 0;
        lastGyroStatus = -1;
        gyroLogAt = 0;
        gyroMin = gyroMax = -1;
        motionCountsX = motionCountsY = 0;
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        memset(actCount, 0, sizeof(actCount));
        rebuildKeyMap();
        clock.start();
    }

    void engineReady() {
        kMouse1 = e7_qkey("MOUSE1");
        kEscape = e7_qkey("ESCAPE");
        gamepad.start();
    }

    void stopPad() { gamepad.stop(); }

    // e7host_gl_swap: Quake's frame is in the back buffer
    void swap() {
        if (!glReady) initGL();
        if (wantPage != PAGE_NONE && !g_quitting) runMenu();
        beginDraw();
        drawOverlay();
        endDraw();
        swapBuffers();
        if (g_active) e7vibra_tick(); else e7vibra_stop();
        fpsFrames++;
        statDraws += e7gl_draws; statTris += e7gl_tris; statProgs += e7gl_progswitch;
        e7gl_draws = e7gl_tris = e7gl_progswitch = 0;
    }

    void requestMenu(int pg = PAGE_MAIN) { if (!g_quitting) wantPage = pg; }

    // keyboard slide and HDMI cable (cheap property read / rare accessory query)
    void poll() {
        const int now = int(clock.elapsed());
        if (now - slidePolledAt >= 500) {       // keyboard slid open: show the bindings
            slidePolledAt = now;
            const int s = keyboardSlide();
            if (s >= 0 && s != slide) {
                const bool opened = (slide == 0 && s == 1);
                slide = s;
                keyboardUsed = (s == 1);
                if (opened && page == PAGE_NONE && !editing) requestMenu(PAGE_HELP);
            }
        }
        pollTv();
        if (now - fpsAt >= 1000) {
            const int dt = qMax(1, now - fpsAt), f = qMax(1, fpsFrames);
            fpsShown = fpsFrames * 1000 / dt;
            statLine = QString("%1 fps  %2 draws  %3k tris  %4 sh").arg(fpsShown).arg(statDraws / f)
                           .arg(statTris / f / 1000.0, 0, 'f', 1).arg(statProgs / f);
            if (g_cfg.fps == 2) logLine(statLine);
            fpsFrames = 0; fpsAt = now;
            statDraws = statTris = statProgs = 0;
        }
        // the UI/console took the keyboard: let go of what the game held
        const int catcher = q3_keycatcher() & 7;
        if (catcher != lastCatcher) {
            lastCatcher = catcher;
            if (catcher) releaseGame();
        }
        updatePad(now);
        lookFlush();   // the view follows the look fingers, right before the frame
    }

    void quitGame() {
        g_quitting = true;
        page = wantPage = PAGE_NONE;
        g_cfg.save(g_cfgFile);
    }

protected:
    void initializeGL() { }
    void resizeGL(int, int) { }
    void paintGL() { }
    void paintEvent(QPaintEvent *) { }

    void closeEvent(QCloseEvent *e) { quitGame(); e->ignore(); }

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
        case QEvent::WindowActivate:
        case QEvent::ApplicationActivate:   setActive(true);  break;
        case QEvent::WindowDeactivate:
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
    // our options menu (Escape belongs to Quake)
    static bool isMenuKey(int k) {
        return k == Qt::Key_Menu || k == Qt::Key_Context1 || k == Qt::Key_F1 || k == Qt::Key_Back;
    }
    static bool isBackKey(int k) { return isMenuKey(k) || k == Qt::Key_Escape; }

    void keyPressEvent(QKeyEvent *e) {
        const int k = normKey(e->key());
        if (page != PAGE_NONE) { menuKey(k); e->accept(); return; }
        if (editing) { if (isBackKey(k) || k == Qt::Key_Backspace) endEdit(); return; }
        if (isMenuKey(k)) { if (!e->isAutoRepeat()) requestMenu(); return; }
        if (g_cfg.touchMode == 1) keyboardUsed = true;
        const bool typing = (q3_keycatcher() & 7) != 0;    // console, menus, chat
        if (!typing && keyMap.contains(k)) {
            if (!e->isAutoRepeat() && !heldActions.contains(k)) { heldActions.insert(k); press(keyMap.value(k), true); }
        } else {
            const int q = e7_qtkey(k, e->text().isEmpty() ? 0 : e->text().at(0).unicode());
            if (q) { rawKeys.insert(k, q); e7_key(q, 1); }
            if (typing) {
                const QString t = e->text();
                for (int i = 0; i < t.size(); i++) {
                    const int c = t.at(i).unicode();
                    if (c >= 32 && c < 127) e7_char(c);
                }
            }
        }
        e->accept();
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        const int k = normKey(e->key());
        if (heldActions.remove(k)) press(keyMap.value(k), false);
        QHash<int, int>::iterator it = rawKeys.find(k);
        if (it != rawKeys.end()) { e7_key(it.value(), 0); rawKeys.erase(it); }
        e->accept();
    }

private:
    E7Gamepad gamepad;
    unsigned padButtons, padBlocked;
    bool padGameplay;
    int padTime;
    float padMouseX, padMouseY, motionMouseX, motionMouseY;
    int lastGyroStatus, gyroLogAt, gyroMin, gyroMax, motionCountsX, motionCountsY;

    static int padAction(int i) {
        static const int action[] = {
            A_SCORES, 11, A_ZOOM, -1, 13, A_WNEXT, 16, -1,
            A_ZOOM, A_FIRE, 13, A_WNEXT, 16, A_CROUCH, A_JUMP, -1
        };
        return action[i];
    }

    int padKey(int i) const {
        switch (i) {
        case 3: case 13: return kEscape;
        case 4: return e7_qkey("UPARROW");
        case 5: return e7_qkey("RIGHTARROW");
        case 6: return e7_qkey("DOWNARROW");
        case 7: return e7_qkey("LEFTARROW");
        case 14: return e7_qkey("ENTER");
        default: return 0;
        }
    }

    void padEdges(unsigned buttons, bool gameplay) {
        for (int i = 0; i < 16; ++i) {
            const unsigned mask = 1u << i;
            if (!((padButtons ^ buttons) & mask)) continue;
            const bool down = (buttons & mask) != 0;
            if (gameplay && i != 3) press(padAction(i), down);
            else if (const int k = padKey(i)) e7_key(k, down);
        }
        padButtons = buttons;
    }

    void logGyro(const e7pad_state &pad, int now, bool gameplay, bool l2, bool ready, bool aiming,
                 int mouseX, int mouseY) {
        const bool enabled = gamepad.motion().config().enabled;
        const bool tilt = gamepad.motion().usingTiltAim();
        const int status = (enabled ? 1 : 0) | (pad.connected ? 2 : 0) |
                           (pad.motion_valid ? 4 : 0) | (ready ? 8 : 0) |
                           (gameplay ? 16 : 0) | (l2 ? 32 : 0) | (aiming ? 64 : 0) |
                           (tilt ? 128 : 0);
        if (enabled && pad.motion_valid) {
            const int raw = pad.gyro;
            gyroMin = gyroMin < 0 ? raw : qMin(gyroMin, raw);
            gyroMax = qMax(gyroMax, raw);
        }
        motionCountsX += qAbs(mouseX);
        motionCountsY += qAbs(mouseY);
        const bool interval = l2 && e7pad::elapsedMilliseconds(qint64(now) - gyroLogAt) >= 2000;
        if (status == lastGyroStatus && !interval) return;
        const bool wasEnabled = lastGyroStatus >= 0 && (lastGyroStatus & 1);
        lastGyroStatus = status;
        gyroLogAt = now;
        if (enabled || wasEnabled) {
            e7pad_debug hid;
            e7pad_state latest;
            const bool read = e7pad_try_snapshot(&latest, &hid) != 0;
            logLine(QString("gyro enabled=%1 connected=%2 reports=%3 hid_bytes=%4 motion=%5 "
                            "ready=%6 game=%7 l2=%8 aim=%9 raw_range=%10..%11 mouse_x_counts=%12 source=%13 mouse_y_counts=%14")
                        .arg(enabled).arg(pad.connected).arg(pad.reports).arg(read ? hid.report_len : -1)
                        .arg(pad.motion_valid).arg(ready).arg(gameplay).arg(l2).arg(aiming)
                        .arg(gyroMin).arg(gyroMax).arg(motionCountsX).arg(tilt ? "tilt" : "gyro").arg(motionCountsY));
        }
        gyroMin = gyroMax = -1;
        motionCountsX = motionCountsY = 0;
    }

    void updatePad(int now) {
        const bool wasConnected = gamepad.connected();
        const e7pad_state &pad = gamepad.sample();
        const bool gameplay = inGame() && !editing && page == PAGE_NONE;
        const int elapsed = qMin(50, int(e7pad::elapsedMilliseconds(qint64(now) - padTime)));
        padTime = now;
        if (pad.connected && !wasConnected) releaseGame();
        if (gameplay != padGameplay) releasePadButtons();
        padGameplay = gameplay;
        const unsigned buttons = pad.connected ? pad.buttons : 0;
        padBlocked &= buttons;
        padEdges(buttons & ~padBlocked, gameplay);
        const bool l2 = (buttons & PadL2) != 0;
        const bool gyroReady = gamepad.motion().ready();
        const bool aiming = gameplay && (padButtons & PadL2) && gyroReady && !QApplication::activeModalWidget();
        const float pitchDelta = gamepad.aimPitchDelta(aiming);
        int motionX = 0, motionY = 0;
        if (aiming) {
            // Quake reduces mouse sensitivity while L2 zooms. Allow a useful
            // turn even at the stock zoom FOV.
            const float zoomMouseCountsPerDegree = 12.0f;
            motionMouseX += gamepad.motion().aimRate() * elapsed * 0.001f * zoomMouseCountsPerDegree;
            motionMouseY += pitchDelta * zoomMouseCountsPerDegree;
            motionX = int(motionMouseX);
            motionY = int(motionMouseY);
            motionMouseX -= motionX;
            motionMouseY -= motionY;
        } else {
            motionMouseX = motionMouseY = 0;
        }
        logGyro(pad, now, gameplay, l2, gyroReady, aiming, motionX, motionY);
        if (!pad.connected && !wasConnected) return;
        e7_joy(0, gameplay && pad.connected ? int(pad.axes[E7PAD_LX] * 127) : 0);
        e7_joy(1, gameplay && pad.connected ? int(-pad.axes[E7PAD_LY] * 127) : 0);
        if (!gameplay || !pad.connected) {
            padMouseX = padMouseY = motionMouseX = motionMouseY = 0;
            return;
        }
        padMouseX += pad.axes[E7PAD_RX] * elapsed * 0.5f;
        padMouseY += pad.axes[E7PAD_RY] * elapsed * 0.5f;
        const int x = int(padMouseX), y = int(padMouseY);
        padMouseX -= x;
        padMouseY -= y;
        if (x + motionX || y + motionY) e7_mouse(x + motionX, y + motionY);
    }

    /* ---- actions -> Quake commands (counted: a key and a touch may hold the same one) ---- */
    void press(int a, bool down) {
        if (a < 0 || a >= NACT) return;
        const char *cmd = ACTIONS[a].cmd;
        if (down) {
            if (actCount[a]++ > 0) return;
            if (cmd[0] == '+') q3_command(QByteArray(cmd).append('\n').constData());
            else if (!strcmp(cmd, "@esc")) e7_key(kEscape, 1);
            else q3_command(QByteArray(cmd).append('\n').constData());
        } else {
            if (actCount[a] <= 0 || --actCount[a] > 0) return;
            if (cmd[0] == '+') q3_command(QByteArray(cmd).replace(0, 1, "-").append('\n').constData());
            else if (!strcmp(cmd, "@esc")) e7_key(kEscape, 0);
        }
    }

    void releasePadButtons() {
        motionMouseX = motionMouseY = 0;
        gamepad.aimPitchDelta(false);
        padBlocked |= padButtons;
        padEdges(0, padGameplay);
    }

    // stop everything the player holds (menu, focus lost, Quake's menu opened)
    void releaseGame() {
        releasePadButtons();
        for (int a = 0; a < NACT; a++)
            if (actCount[a] > 0) { actCount[a] = 1; press(a, false); }
        heldActions.clear();
        for (QHash<int, Touch>::iterator it = touches.begin(); it != touches.end(); ++it)
            if (it.value().role == 4) e7_key(kMouse1, 0);
        touches.clear();
        stickId = -1;
        e7_joy(0, 0); e7_joy(1, 0);
    }
    void releaseAll() {
        releaseGame();
        for (QHash<int, int>::const_iterator it = rawKeys.constBegin(); it != rawKeys.constEnd(); ++it) e7_key(it.value(), 0);
        rawKeys.clear();
    }

    void pollTv(bool now_ = false) {
        const int now = int(clock.elapsed());
        if (!now_ && now - tvPolledAt < 4000) return;
        tvPolledAt = now;
        const int t = hdmiConnected();
        if (t != tv) { tv = t; menuDirty = true; }
    }

    /* ---- menu: runs inside swap() until it is closed ---- */
    void runMenu() {
        QElapsedTimer open;
        open.start();
        page = wantPage;
        wantPage = PAGE_NONE;
        helpFromMenu = false;
        sel = 0;
        menuDirty = true;
        restartNeeded = false;
        releaseAll();
        pollTv(true);
        e7vibra_stop();
        if (g_audio) g_audio->suspend();
        captureFrame();
        while (page != PAGE_NONE && !g_quitting) {
            QCoreApplication::processEvents();
            if (!g_active) { Sleeper::ms(50); if (isHidden()) break; continue; }
            poll();
            if (menuDirty) presentMenu();
            else Sleeper::ms(15);
        }
        g_cfg.save(g_cfgFile);
        g_cfg.apply();
        rebuildKeyMap();
        releaseAll();
        if (g_audio) g_audio->resume();
        e7_time_skip(int(open.elapsed()));     // the game does not see the time the menu was open
        if (restartNeeded) q3_command("vid_restart\n");
        if (g_quitting) q3_command("quit\n");
        // the back buffer held the menu: the frame comes back for the overlay
        beginDraw();
        drawFrozen();
        endDraw();
    }

    void closeMenu() { page = PAGE_NONE; }

    QString mainLabel(int i) const {
        static const char *tm[] = { "Off", "Auto", "Always" };
        static const char *det[] = { "High", "Medium", "Low", "Lowest" };
        static const char *fp[] = { "Off", "On", "On + GL stats" };
        const bool colRestart = g_cfg.color32 != g_surfaceColor32;
        switch (i) {
        case M_RESUME:  return "Resume";
        case M_Q3MENU:  return "Quake III menu";
        case M_CONTROLLER: return "Controller settings";
        case M_TOUCH:   return QString("Touch controls: %1").arg(tm[g_cfg.touchMode]);
        case M_OPACITY: return QString("Touch opacity: %1%").arg(g_cfg.opacity);
        case M_SIZE:    return QString("Touch size: %1%").arg(g_cfg.size);
        case M_MOVE:    return "Move touch buttons";
        case M_TV:      return QString("On TV%1: %2").arg(tv == 1 ? " (on)" : "")
                                                     .arg(g_cfg.tvHide ? "Hide buttons" : "Show buttons");
        case M_KEYS:    return "Key bindings";
        case M_HELP:    return "Show keyboard controls";
        case M_LOOK:    return QString("Touch look speed: %1").arg(g_cfg.look);
        case M_INVERT:  return QString("Invert touch look: %1").arg(g_cfg.invert ? "On" : "Off");
        case M_DETAIL:  return QString("Texture detail: %1").arg(det[qBound(0, q3int("r_picmip"), 3)]);
        case M_LIGHT:   return QString("Lighting: %1").arg(q3int("r_vertexLight") ? "Vertex (fast)" : "Lightmaps");
        case M_DLIGHT:  return QString("Dynamic lights: %1").arg(q3int("r_dynamiclight") ? "On" : "Off");
        case M_COLOR:   return QString("Colours: %1%2").arg(g_cfg.color32 ? "32-bit" : "16-bit")
                                                       .arg(colRestart ? " (restart)" : "");
        case M_VIBRA:   return QString("Vibration: %1").arg(g_cfg.vibra ? "On" : "Off");
        case M_VIBSTR:  return QString("Vibration strength: %1%").arg(g_cfg.vibraStrength);
        case M_BRIGHT:  return QString("Brightness: %1").arg(e7brightness_name(e7brightness_level()));
        case M_SOUND:   return QString("Sound: %1").arg(g_cfg.sound ? "On" : "Off");
        case M_FPS:     return QString("Show FPS: %1").arg(fp[g_cfg.fps]);
        case M_QUIT:    return "Quit game";
        }
        return QString();
    }

    static bool mainDisabled(int i) { return i == M_VIBSTR && !g_cfg.vibra; }
    static void cycle(int &v, int dir, int n) { v = (v + dir + n) % n; }

    void mainAdjust(int i, int dir) {
        switch (i) {
        case M_TOUCH:   cycle(g_cfg.touchMode, dir, 3); break;
        case M_OPACITY: g_cfg.opacity += dir * 10; if (g_cfg.opacity > 100) g_cfg.opacity = 20; if (g_cfg.opacity < 20) g_cfg.opacity = 100; break;
        case M_SIZE:    g_cfg.size += dir * 10; if (g_cfg.size > 140) g_cfg.size = 60; if (g_cfg.size < 60) g_cfg.size = 140; break;
        case M_TV:      g_cfg.tvHide ^= 1; break;
        case M_LOOK:    g_cfg.look += dir; if (g_cfg.look > 10) g_cfg.look = 1; if (g_cfg.look < 1) g_cfg.look = 10; break;
        case M_INVERT:  g_cfg.invert ^= 1; break;
        case M_DETAIL:  { int v = qBound(0, q3int("r_picmip"), 3); cycle(v, dir, 4); q3set("r_picmip", v); restartNeeded = true; break; }
        case M_LIGHT:   q3set("r_vertexLight", !q3int("r_vertexLight")); restartNeeded = true; break;
        case M_DLIGHT:  q3set("r_dynamiclight", !q3int("r_dynamiclight")); break;
        case M_COLOR:   g_cfg.color32 ^= 1; break;
        case M_VIBRA:   g_cfg.vibra ^= 1; e7vibra_config(g_cfg.vibra, g_cfg.vibraStrength); e7vibra_preview(); break;
        case M_VIBSTR:
            if (mainDisabled(i)) break;
            g_cfg.vibraStrength += dir * 10;
            if (g_cfg.vibraStrength > 100) g_cfg.vibraStrength = 10;
            if (g_cfg.vibraStrength < 10) g_cfg.vibraStrength = 100;
            e7vibra_config(g_cfg.vibra, g_cfg.vibraStrength);
            e7vibra_preview();
            break;
        case M_BRIGHT:  e7brightness_cycle(); break;
        case M_SOUND:   g_cfg.sound ^= 1; break;
        case M_FPS:     cycle(g_cfg.fps, dir, 3); break;
        }
        menuDirty = true;
    }

    void mainActivate(int i) {
        switch (i) {
        case M_RESUME: closeMenu(); break;
        case M_Q3MENU: closeMenu(); e7_key(kEscape, 1); e7_key(kEscape, 0); break;
        case M_CONTROLLER: gamepad.showSettings(this, true); break;
        case M_MOVE:   closeMenu(); editing = true; editSel = -1; break;
        case M_KEYS:   page = PAGE_KEYS; sel = 0; scroll = 0; menuDirty = true; break;
        case M_HELP:   page = PAGE_HELP; helpFromMenu = true; menuDirty = true; break;
        case M_QUIT:   quitGame(); break;
        default:       mainAdjust(i, 1); break;
        }
    }

    enum { ROW_H = 36, KEYS_TOP = 44, KEYS_VISIBLE = 8 };
    // two columns; the row pitch shrinks so every row fits the 360 px screen
    enum { MAIN_ROWS = (M_COUNT + 2) / 2 };     // + the note's cell
    static int mainPitch() { return qMin(39, (360 - 4) / MAIN_ROWS); }
    QRect mainCell(int i) const { return QRect(10 + (i % 2) * 315, 4 + (i / 2) * mainPitch(), 305, mainPitch() - 3); }
    QRect keysSlot(int row, int slot) const { return QRect(340 + slot * 150, KEYS_TOP + row * ROW_H - scroll + 2, 140, ROW_H - 4); }
    int keysMaxScroll() const { return qMax(0, NACT * ROW_H - KEYS_VISIBLE * ROW_H); }
    QRect backBtn() const { return QRect(10, 4, 150, 36); }
    QRect defBtn()  const { return QRect(480, 4, 150, 36); }
    QRect helpPanel()   const { return QRect(16, 6, 608, 348); }
    QRect helpEditBtn() const { return QRect(40, 306, 260, 40); }
    QRect helpOkBtn()   const { return QRect(340, 306, 260, 40); }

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
            if (isBackKey(k) || k == Qt::Key_Context2) { page = PAGE_KEYS; menuDirty = true; return; }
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
        const bool back = isBackKey(k) || k == Qt::Key_Backspace;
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
        f.setPixelSize(17);
        f.setBold(true);
        p.setFont(f);
        const QColor face(52, 58, 74, 235), hot(190, 60, 30, 240), line(255, 255, 255, 120), gold(255, 200, 120);

        if (page == PAGE_HELP) {
            const QRect pr = helpPanel();
            p.setPen(QPen(gold, 2));
            p.setBrush(QColor(22, 26, 36, 240));
            p.drawRoundedRect(pr, 12, 12);
            p.setPen(gold);
            p.drawText(QRect(pr.x(), pr.y() + 4, pr.width(), 26), Qt::AlignCenter, "Keyboard controls");
            QFont fs = f; fs.setPixelSize(14); fs.setBold(false);
            QFont fk = f; fk.setPixelSize(14);
            const int rows = (NACT + 1) / 2, top = pr.y() + 32;
            const int rh = qMin(34, (helpEditBtn().top() - 4 - top) / rows);
            for (int i = 0; i < NACT; i++) {
                const int x = pr.x() + 14 + (i / rows) * 300, y = top + (i % rows) * rh;
                p.setFont(fs);
                p.setPen(QColor(200, 205, 215));
                p.drawText(QRect(x, y, 150, rh), Qt::AlignVCenter | Qt::AlignLeft, ACTIONS[i].title);
                QString keys = keyName(g_cfg.key[i][0]);
                if (g_cfg.key[i][1]) keys += " / " + keyName(g_cfg.key[i][1]);
                if (!g_cfg.key[i][0] && !g_cfg.key[i][1]) keys = "(none)";
                p.setFont(fk);
                p.setPen(QColor(255, 255, 255));
                p.drawText(QRect(x + 150, y, 140, rh), Qt::AlignVCenter | Qt::AlignLeft, keys);
            }
            p.setFont(f);
            p.setPen(QPen(line, 2)); p.setBrush(face);
            p.drawRoundedRect(helpEditBtn(), 8, 8);
            p.setPen(QPen(gold, 2)); p.setBrush(hot);
            p.drawRoundedRect(helpOkBtn(), 8, 8);
            p.setPen(QColor(255, 255, 255));
            p.drawText(helpEditBtn(), Qt::AlignCenter, "Change keys (Bksp)");
            p.drawText(helpOkBtn(), Qt::AlignCenter, "Play (any key)");
        } else if (page == PAGE_MAIN) {
            for (int i = 0; i < M_COUNT; i++) {
                const QRect r = mainCell(i);
                p.setPen(QPen(i == sel ? gold : line, 2));
                p.setBrush(i == sel ? hot : face);
                p.drawRoundedRect(r, 8, 8);
                p.setPen(mainDisabled(i) ? QColor(255, 255, 255, 90) : QColor(255, 255, 255));
                p.drawText(r, Qt::AlignCenter, mainLabel(i));
            }
            QFont fs = f; fs.setPixelSize(12); fs.setBold(false);
            p.setFont(fs);
            p.setPen(QColor(255, 255, 255, 150));
            if (M_COUNT % 2 == 0)
                p.drawText(QRect(10, 4 + MAIN_ROWS * mainPitch() - mainPitch(), 620, mainPitch() - 3), Qt::AlignCenter,
                           "Saves, player, bots and the rest: Quake III menu.  Detail/lighting changes restart the renderer.");
            else {   // odd number of items: the note takes the free right-hand cell
                fs.setPixelSize(11); p.setFont(fs);
                p.drawText(mainCell(M_COUNT), Qt::AlignCenter | Qt::TextWordWrap,
                           "Saves, player, bots: Quake III menu. Detail/lighting restart the renderer.");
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
                    p.setPen(QPen(hi ? gold : line, 2));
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
                p.setPen(QPen(gold, 2)); p.setBrush(QColor(30, 34, 46, 245));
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
        renderMenu();
        menuDirty = false;
        beginDraw();
        glBindTexture(GL_TEXTURE_2D, menuTex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 640, 360, 0, GL_RGBA, GL_UNSIGNED_BYTE, menuImg.constBits());
        drawFrozen();
        glUniform1f(uAlpha, 1.0f);
        glEnable(GL_BLEND);
        glBindTexture(GL_TEXTURE_2D, menuTex);
        quad(0, 0, 640, 360);
        endDraw();
        swapBuffers();
    }

    /* ---- the frame under the menu ---- */
    void captureFrame() {
        glBindTexture(GL_TEXTURE_2D, frozenTex);
        while (glGetError() != GL_NO_ERROR) { }
        glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 0, 0, width(), height(), 0);
        frozenOk = glGetError() == GL_NO_ERROR;
    }
    void drawFrozen() {
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        if (!frozenOk) return;
        glDisable(GL_BLEND);
        glUniform1f(uAlpha, 1.0f);
        glBindTexture(GL_TEXTURE_2D, frozenTex);
        quad(0, 0, 640, 360, 1, 0, 0, 1);    // GL rows are bottom-up
    }

    /* ---- state ---- */
    void setActive(bool on) {
        if (on == g_active) return;
        g_active = on;
        if (on) {
            if (g_audio && page == PAGE_NONE) g_audio->resume();
            menuDirty = true;
        } else {
            releaseAll();
            e7vibra_stop();
            if (g_audio) g_audio->suspend();
            g_cfg.save(g_cfgFile);
        }
    }

    void rebuildKeyMap() {
        keyMap.clear();
        for (int i = 0; i < NACT; i++)
            for (int j = 0; j < 2; j++)
                if (g_cfg.key[i][j]) keyMap.insert(normKey(g_cfg.key[i][j]), i);
    }

    /* ---- geometry in the virtual 640x360 space ---- */
    bool inGame() const { return q3_in_game() && !(q3_keycatcher() & 7); }
    bool buttonsVisible() const {
        if (g_cfg.touchMode == 0) return false;
        if (tv == 1 && g_cfg.tvHide) return false;
        if (g_cfg.touchMode == 1 && (keyboardUsed || slide == 1)) return false;
        return true;
    }
    bool showButton(int i, bool game) const {
        if (editing || TBTN[i].action < 0) return true;        // keep the options button accessible
        if (gamepad.connected() && game) return false;
        if (!game) return TBTN[i].fixed && g_cfg.touchMode != 0 && (q3_keycatcher() & 2);   // Esc = back in menus
        return buttonsVisible();
    }

    float btnSize(int i) const { return TBTN[i].size * g_cfg.size / 100.0f; }
    QPointF toVirtual(float x, float y) const { return QPointF(x * 640.0 / width(), y * 360.0 / height()); }

    int hitButton(const QPointF &p, bool game) const {
        int best = -1;
        float bestD = 0;
        for (int i = NTB - 1; i >= 0; i--) {
            if (!showButton(i, game)) continue;
            const float r = btnSize(i) / 2 + 8;
            const float dx = p.x() - g_cfg.bx[i], dy = p.y() - g_cfg.by[i];
            const float d = dx * dx + dy * dy;
            if (d <= r * r && (best < 0 || d < bestD)) { best = i; bestD = d; }
        }
        return best;
    }

    /* ---- touch ---- */
    // role: 0 stick, 1 button, 2 layout drag, 3 look, 4 Quake menu cursor, 5 swallowed
    // lx/ly: the finger at its last touch event (at time tl, ms), fvx/fvy its
    // speed (px/ms), sx_/sy_ where the view has been turned to so far
    struct Touch { int role; int btn; float lx, ly; float wx, wy;
                   bool lookStarted; double tl; float fvx, fvy, sx_, sy_; };

    static double nowMs() { return e7_us() / 1000.0; }

    // a look drag moved: only remember where the finger is and how fast it goes;
    // lookFlush turns the view just before each frame
    void look(Touch &t, float vx, float vy) {
        const double now = nowMs();
        if (!t.lookStarted) {
            t.lookStarted = true;
            t.sx_ = t.lx; t.sy_ = t.ly; t.fvx = t.fvy = 0; t.tl = now;
        }
        // a "moved" report without movement (another finger moved) says nothing
        // about this finger's speed: keep the estimate
        if (vx == t.lx && vy == t.ly) return;
        const double dt = now - t.tl;
        if (dt > 0.5) {
            // the speed over the last events, lightly smoothed: event timing jitters
            const float ivx = float((vx - t.lx) / dt), ivy = float((vy - t.ly) / dt);
            const float a = dt > 40 ? 1.0f : 0.5f;   // after a pause: take the new speed as is
            t.fvx += (ivx - t.fvx) * a; t.fvy += (ivy - t.fvy) * a;
        }
        t.lx = vx; t.ly = vy; t.tl = now;
    }

    // Turn the view to where each looking finger is now. Touch events and frames
    // (~25 fps) do not line up: one frame got two events of movement, the next
    // three, and the turn came a frame late, felt as uneven and laggy aiming.
    // So the finger is followed between events from its speed (at most 20 ms
    // ahead, and not past a finger that stopped: no new event for 60 ms). A
    // guess that went a little too far is absorbed, never turned back: a step
    // against the way the finger moves would be a visible jerk.
    void lookFlush() {
        const double now = nowMs();
        const float k = g_cfg.look * 1.0f;   // was 0.6: too slow
        for (QHash<int, Touch>::iterator it = touches.begin(); it != touches.end(); ++it) {
            Touch &t = it.value();
            if (!t.lookStarted) continue;
            const bool looking = t.role == 3 || (t.role == 1 && t.btn >= 0 && TBTN[t.btn].look);
            if (!looking) continue;
            const double since = now - t.tl;
            float px = t.lx, py = t.ly;
            if (since < 60) {
                const float ahead = float(qMin(since, 20.0));
                px += t.fvx * ahead; py += t.fvy * ahead;
            }
            float ddx = px - t.sx_, ddy = py - t.sy_;
            if (ddx * t.fvx < 0) ddx = 0;   // behind the last guess: absorb, no step back
            if (ddy * t.fvy < 0) ddy = 0;
            lookRx += ddx * k;
            lookRy += ddy * k * (g_cfg.invert ? -1 : 1);
            t.sx_ = px; t.sy_ = py;
        }
        const int dx = int(lookRx), dy = int(lookRy);
        if (dx || dy) { e7_mouse(dx, dy); lookRx -= dx; lookRy -= dy; }
    }

    void stickToJoy() {
        if (stickId < 0) { e7_joy(0, 0); e7_joy(1, 0); return; }
        const float R = 56, dead = 6;
        float dx = kx - sx, dy = ky - sy;
        const float len = qSqrt(dx * dx + dy * dy);
        if (len < dead) { e7_joy(0, 0); e7_joy(1, 0); return; }
        // past half way the stick runs; a little response curve near the centre
        const float s = qMin(1.0f, (len - dead) / (R * 0.7f - dead)) / len;
        e7_joy(0, int(dx * s * 127));
        e7_joy(1, int(-dy * s * 127));
    }

    void touchDown(int id, float x, float y) {
        const QPointF p = toVirtual(x, y);
        if (page != PAGE_NONE) {
            if (menuTouchId < 0) { menuTouchId = id; menuDragged = false; menuStartX = p.x(); menuStartY = menuLastY = p.y(); }
            return;
        }
        keyboardUsed = false;
        const bool game = inGame();
        const int b = hitButton(p, game);
        Touch t = { 5, b, float(p.x()), float(p.y()), x, y };
        if (editing) {
            editSel = b;
            if (b >= 0) { t.role = 2; touches.insert(id, t); dragOff = QPointF(g_cfg.bx[b] - p.x(), g_cfg.by[b] - p.y()); }
            return;
        }
        if (b >= 0 && TBTN[b].action < 0) { releaseAll(); requestMenu(); return; }
        if (b >= 0) {
            t.role = 1; touches.insert(id, t);
            press(TBTN[b].action, true);
            return;
        }
        const int catcher = q3_keycatcher() & 7;
        if (catcher & 2) {                               // Quake's menus: tap = cursor + click
            t.role = 4; touches.insert(id, t);
            e7_ui_cursor(int(x), int(y));
            e7_key(kMouse1, 1);
            return;
        }
        if (catcher & 1) { q3_command("toggleconsole\n"); touches.insert(id, t); return; }
        if (!game) {                                     // chat line, cinematics, loading
            e7_key(kEscape, 1); e7_key(kEscape, 0);
            touches.insert(id, t);
            return;
        }
        if (g_cfg.touchMode == 0 || gamepad.connected()) return;
        if (p.x() < 320 && stickId < 0) {                // left half: floating analog stick
            t.role = 0; touches.insert(id, t);
            stickId = id; sx = kx = p.x(); sy = ky = p.y();
            stickToJoy();
        } else {                                         // anywhere else: look
            t.role = 3; touches.insert(id, t);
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
        Touch &t = it.value();
        switch (t.role) {
        case 0: {
            float dx = p.x() - sx, dy = p.y() - sy;
            const float len = qSqrt(dx * dx + dy * dy), R = 56;
            if (len > R) {          // drag the base along: the stick never needs re-centring
                sx += dx * (1 - R / len); sy += dy * (1 - R / len);
                dx *= R / len; dy *= R / len;
            }
            kx = sx + dx; ky = sy + dy;
            stickToJoy();
            break;
        }
        case 1:
            if (t.btn >= 0 && TBTN[t.btn].look) look(t, p.x(), p.y());
            break;
        case 2: {
            const int b = t.btn;
            g_cfg.bx[b] = qBound<float>(28, float(p.x() + dragOff.x()), 612);
            g_cfg.by[b] = qBound<float>(28, float(p.y() + dragOff.y()), 332);
            break;
        }
        case 3:
            look(t, p.x(), p.y());
            break;
        case 4:
            e7_ui_cursor(int(x), int(y));
            break;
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
        const Touch t = it.value();
        touches.erase(it);
        if (t.role == 0) { stickId = -1; stickToJoy(); }
        else if (t.role == 1 && t.btn >= 0) press(TBTN[t.btn].action, false);
        else if (t.role == 4) e7_key(kMouse1, 0);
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
        glUniform2f(glGetUniformLocation(prog, "scale"), 2.0f / 640, 2.0f / 360);
        uAlpha = glGetUniformLocation(prog, "alpha");
        glGenTextures(1, &menuTex);
        glBindTexture(GL_TEXTURE_2D, menuTex);
        setTexParams(GL_LINEAR);
        glGenTextures(1, &frozenTex);
        glBindTexture(GL_TEXTURE_2D, frozenTex);
        setTexParams(GL_LINEAR);
        glReady = true;
    }

    // our GL state on top of the renderer's; endDraw() gives it back
    void beginDraw() {
        glUseProgram(prog);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glDisableVertexAttribArray(2);
        glDisableVertexAttribArray(3);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
        glViewport(0, 0, width(), height());
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDepthMask(GL_FALSE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    // the shim's program/arrays/textures back; the renderer's own state cache
    // (blend, depth, cull, scissor) is re-applied by glimp after the swap
    void endDraw() { E7GL_Restore(); }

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

    static void drawIcon(QPainter &p, const QString &id, const QRectF &r) {
        const qreal u = qMin(r.width(), r.height());
        p.save();
        p.translate(r.center());
        p.scale(u / 100.0, u / 100.0);
        const QColor shade(0, 0, 0, 150);
        QColor ink(255, 255, 255);
        if (id == "FIRE") ink = QColor(255, 120, 90);
        if (id == "JUMP" || id == "CROUCH") ink = QColor(150, 200, 255);
        if (id == "WPN" || id == "ZOOM") ink = QColor(255, 220, 130);
        for (int pass = 0; pass < 2; pass++) {
            p.save();
            if (pass == 0) p.translate(2.5, 2.5);
            const QColor c = pass ? ink : shade;
            p.setPen(QPen(c, 9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            if (id == "FIRE") {                        // crosshair
                p.drawEllipse(QPointF(0, 0), 26, 26);
                p.drawLine(QPointF(0, -44), QPointF(0, -14)); p.drawLine(QPointF(0, 14), QPointF(0, 44));
                p.drawLine(QPointF(-44, 0), QPointF(-14, 0)); p.drawLine(QPointF(14, 0), QPointF(44, 0));
            } else if (id == "JUMP" || id == "CROUCH") {   // chevrons up / down
                const qreal s = id == "JUMP" ? 1 : -1;
                QPolygonF a; a << QPointF(-30, 6 * s) << QPointF(0, -22 * s) << QPointF(30, 6 * s);
                QPolygonF b; b << QPointF(-30, 30 * s) << QPointF(0, 2 * s) << QPointF(30, 30 * s);
                p.drawPolyline(a); p.drawPolyline(b);
            } else if (id == "WPN") {                  // cycle arrow
                p.drawArc(QRectF(-30, -30, 60, 60), 60 * 16, 270 * 16);
                QPolygonF h; h << QPointF(4, -42) << QPointF(18, -26) << QPointF(-2, -16);
                p.drawPolyline(h);
            } else if (id == "ZOOM") {                 // magnifier
                p.drawEllipse(QPointF(-8, -8), 24, 24);
                p.drawLine(QPointF(10, 10), QPointF(34, 34));
            } else if (id == "GEAR") {
                p.drawLine(QPointF(-34, -26), QPointF(34, -26));
                p.drawLine(QPointF(-34, 0), QPointF(34, 0));
                p.drawLine(QPointF(-34, 26), QPointF(34, 26));
            } else {                                   // TAB / ESC: text
                QFont f = p.font();
                f.setBold(true);
                f.setPixelSize(id.length() > 2 ? 34 : 48);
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
            p.setBrush(pressed ? QColor(200, 70, 30, 200) : QColor(60, 66, 80, 150));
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
        texCache.insert(key, t);
        return t;
    }

    void drawStick(float cx, float cy, float knobX, float knobY) {
        glBindTexture(GL_TEXTURE_2D, shapeTex("", 112, 112, true, false, false));
        quad(cx - 56, cy - 56, 112, 112);
        glBindTexture(GL_TEXTURE_2D, shapeTex("", 52, 52, true, true, false));
        quad(knobX - 26, knobY - 26, 52, 52);
    }

    bool held(int b) const {
        for (QHash<int, Touch>::const_iterator it = touches.constBegin(); it != touches.constEnd(); ++it)
            if (it.value().role == 1 && it.value().btn == b) return true;
        return false;
    }

    void drawOverlay() {
        glUniform1f(uAlpha, 1.0f);
        glEnable(GL_BLEND);
        if (g_cfg.fps) {
            const QString s = g_cfg.fps == 2 ? statLine : QString("%1 fps").arg(fpsShown);
            const int w = g_cfg.fps == 2 ? 300 : 72;
            glBindTexture(GL_TEXTURE_2D, shapeTex("#" + s, w, 24, false, false, false));
            quad(320 - w / 2, 330, w, 24);
        }
        const bool game = inGame();
        const float op = g_cfg.opacity / 100.0f;
        if (editing) {
            glBindTexture(GL_TEXTURE_2D, shapeTex("#Drag the buttons.  Back / menu key = done", 360, 32, false, false, false));
            quad(140, 6, 360, 32);
        }
        if (game && !editing && stickId >= 0) {
            glUniform1f(uAlpha, op);
            drawStick(sx, sy, kx, ky);
        }
        for (int i = 0; i < NTB; i++) {
            if (!showButton(i, game)) continue;
            const int s = int(btnSize(i) + 0.5f);
            const bool pressed = !editing && held(i);
            glUniform1f(uAlpha, TBTN[i].fixed ? qMin(1.0f, op + 0.2f) : op);
            glBindTexture(GL_TEXTURE_2D, shapeTex(QString::fromLatin1(TBTN[i].id), s, s, TBTN[i].round, pressed, editing && i == editSel));
            quad(g_cfg.bx[i] - s / 2.0f, g_cfg.by[i] - s / 2.0f, s, s);
        }
        glDisable(GL_BLEND);
    }

    QElapsedTimer clock;
    bool glReady, touchSeen, editing, keyboardUsed;
    GLuint prog;
    GLint uAlpha;
    GLuint menuTex, frozenTex;
    bool frozenOk;
    QSet<int> heldActions;
    QHash<int, int> rawKeys;       // Qt key -> Quake key sent down
    QHash<int, int> keyMap;        // Qt key -> action
    int actCount[NACT];
    QHash<int, Touch> touches;
    int stickId;
    float sx, sy, kx, ky;
    float lookRx, lookRy;
    int editSel;
    QPointF dragOff;
    QHash<QString, GLuint> texCache;
    // menu
    int page, wantPage, sel, scroll, capAction, capSlot;
    bool menuDirty;
    int menuTouchId;
    bool menuDragged;
    float menuLastY, menuStartX, menuStartY;
    QImage menuImg;
    bool helpFromMenu;
    int slide, slidePolledAt;
    int tv, tvPolledAt;         // HDMI cable: 1 in, 0 out, -1 unknown
    int fpsAt, fpsFrames, fpsShown;
    int statDraws, statTris, statProgs;
    QString statLine;
    int kMouse1, kEscape;
    bool restartNeeded;
    int lastCatcher;
};

static GameWidget *g_widget = 0;

// one bounded asynchronous host lookup (e7host_resolve)
class Resolver : public QObject {
    Q_OBJECT
public:
    bool ok;
    quint32 v;
    Resolver() : ok(false), v(0), answered(false) { }
    void wait(const QString &name, int ms) {
        const int id = QHostInfo::lookupHost(name, this, SLOT(done(QHostInfo)));
        QTimer::singleShot(ms, &loop, SLOT(quit()));
        if (!answered) loop.exec(QEventLoop::ExcludeUserInputEvents);   // quit() before exec() is lost
        if (!answered) QHostInfo::abortHostLookup(id);
    }
public slots:
    void done(const QHostInfo &info) {
        answered = true;
        foreach (const QHostAddress &a, info.addresses())
            if (a.protocol() == QAbstractSocket::IPv4Protocol) {
                v = a.toIPv4Address();
                ok = true;
                break;
            }
        loop.quit();
    }
private:
    QEventLoop loop;
    bool answered;
};


/* ---------------------------------------------------------------------- */

extern "C" {

void e7host_get_size(int *w, int *h) {
    *w = g_widget ? g_widget->width() : 640;
    *h = g_widget ? g_widget->height() : 360;
}
void e7host_gl_swap(void) { if (g_widget) g_widget->swap(); }
// microsecond clock (touch look timing)
unsigned e7_us(void) {
#ifdef Q_OS_SYMBIAN
    static TInt freq = 0;
    if (!freq) { HAL::Get(HAL::EFastCounterFrequency, freq); if (freq <= 0) freq = 1000; }
    return unsigned((TUint64(TUint32(User::FastCounter())) * 1000000u) / TUint64(freq));
#else
    static QElapsedTimer t;
    if (!t.isValid()) t.start();
    return unsigned(t.nsecsElapsed() / 1000);
#endif
}
const char *e7host_user_path(void) { return g_userPath.constData(); }

void e7host_fatal(const char *msg) {
    QFile f(QString::fromLocal8Bit(g_userPath.constData()) + "/fatal.txt");
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        f.write(msg);
        f.write("\n");
    }
    if (!g_quitting)
        QMessageBox::critical(0, "Quake III Arena", QString::fromLocal8Bit(msg));
}

void e7host_quit(void) { g_quitting = true; }

int e7host_audio_open(int rate) {
    if (!g_audio) g_audio = new AudioSink;
    return g_audio->open(rate) ? 1 : 0;
}
void e7host_audio_close(void) { if (g_audio) g_audio->close(); }

/* network: one UDP socket for all game traffic, opened by the engine's NET_Init */

int e7host_net_open(int port) {
    delete g_udp;
    g_udp = new QUdpSocket;
    if (!g_udp->bind(QHostAddress::Any, (quint16)port)) {
        QFile f(QString::fromLocal8Bit(g_userPath.constData()) + "/net.txt");
        if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
            f.write(QString("bind %1: %2 (%3)\n").arg(port).arg(g_udp->errorString()).arg(int(g_udp->error())).toLocal8Bit());
        delete g_udp; g_udp = 0;
        return 0;
    }
    return 1;
}

void e7host_net_close(void) {
    delete g_udp;
    g_udp = 0;
}

void e7host_net_send(const unsigned char ip[4], int port, const void *data, int len, int broadcast) {
    if (!g_udp || len <= 0) return;
    const QHostAddress a = broadcast ? QHostAddress(QHostAddress::Broadcast)
        : QHostAddress((quint32(ip[0]) << 24) | (quint32(ip[1]) << 16) | (quint32(ip[2]) << 8) | ip[3]);
    g_udp->writeDatagram(static_cast<const char *>(data), len, a, quint16(port));
}

int e7host_net_recv(unsigned char ip[4], int *port, void *buf, int maxlen) {
    if (!g_udp || !g_udp->hasPendingDatagrams()) return 0;
    QHostAddress from;
    quint16 p = 0;
    const qint64 n = g_udp->readDatagram(static_cast<char *>(buf), maxlen, &from, &p);
    if (n < 0) return 0;
    const quint32 v = from.toIPv4Address();
    ip[0] = v >> 24; ip[1] = v >> 16; ip[2] = v >> 8; ip[3] = v;
    *port = p;
    return int(n) > 0 ? int(n) : 0;
}

/* Name lookups run on the engine's (GUI) thread, so never block on them
 * without bound: dotted quads are parsed directly, names are cached, and a real
 * lookup gets RESOLVE_WAIT_MS with user input held back. A miss is remembered
 * for RESOLVE_RETRY_MS, so the server browser's refreshes don't stall again. */
int e7host_resolve(const char *name, unsigned char ip[4]) {
    enum { RESOLVE_WAIT_MS = 3000, RESOLVE_RETRY_MS = 10000 };
    static QHash<QString, quint32> found;
    static QHash<QString, qint64> failed;   // name -> time of the miss
    static QElapsedTimer clock;
    if (!clock.isValid()) clock.start();

    const QString n = QString::fromLatin1(name).trimmed().toLower();
    quint32 v = 0;
    QHostAddress direct;
    if (direct.setAddress(n) && direct.protocol() == QAbstractSocket::IPv4Protocol) {
        v = direct.toIPv4Address();
    } else if (found.contains(n)) {
        v = found.value(n);
    } else {
        if (failed.contains(n) && clock.elapsed() - failed.value(n) < RESOLVE_RETRY_MS)
            return 0;
        Resolver r;
        r.wait(n, RESOLVE_WAIT_MS);
        if (!r.ok) {
            failed.insert(n, clock.elapsed());
            return 0;
        }
        v = r.v;
        found.insert(n, v);
        failed.remove(n);
    }
    ip[0] = v >> 24; ip[1] = v >> 16; ip[2] = v >> 8; ip[3] = v;
    return 1;
}

int e7host_net_local_ip(unsigned char ip[4]) {
    foreach (const QHostAddress &a, QNetworkInterface::allAddresses()) {
        if (a.protocol() != QAbstractSocket::IPv4Protocol || a == QHostAddress::LocalHost) continue;
        const quint32 v = a.toIPv4Address();
        ip[0] = v >> 24; ip[1] = v >> 16; ip[2] = v >> 8; ip[3] = v;
        return 1;
    }
    return 0;
}

} // extern "C"

/* ---------------------------------------------------------------------- */

// Where the game data (baseq3/pak0.pk3) lives: the first of these that has it.
static QString findDataDir(const QString &appDir) {
    QStringList cands;
    cands << "E:/quake3" << "F:/quake3" << "E:/data/quake3" << "C:/data/quake3" << appDir;
    foreach (const QString &d, cands)
        if (!QDir(d + "/baseq3").entryList(QStringList("*.pk3")).isEmpty()) return d;
    return QString();
}

class Runner : public QObject {
    Q_OBJECT
public:
    QByteArray base, cmdline;
public slots:
    void go() {
        if (q3_init(base.constData(), base.constData(), cmdline.constData()) != 0) {
            g_quitting = true;
        } else {
            g_widget->engineReady();
        }
        while (!g_quitting) {
            // everything waiting, not one event: a single processEvents() took
            // about one touch event per frame, so at ~25 fps the look finger got
            // ~20 updates a second alone and 4-7 with the move stick held too
            // (gaps up to 0.6 s, jumps of 100 px: jerky aiming). It stops when
            // nothing is left, or after 4 ms.
            QCoreApplication::processEvents(QEventLoop::AllEvents, 4);
            if (!g_active) {
                Sleeper::ms(50);
                continue;
            }
            g_widget->poll();
            if (g_quitting) break;
            if (!q3_frame()) break;
            if (g_audio) g_audio->pump();
        }
        g_quitting = true;
        g_widget->stopPad();
        q3_shutdown();
        g_cfg.save(g_cfgFile);
        if (g_audio) g_audio->close();
        qApp->quit();
    }
};

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    e7brightness_init();        // fixed brightness while in front (common/e7brightness)
    e7input_allow_parallel();   // several keys at once: move and turn together (common/e7input)
    GameVolume volume;
    g_volume = &volume;

    const QString dir = QApplication::applicationDirPath();
    QDir().mkpath(dir);
    g_userPath = QDir::toNativeSeparators(dir).toLocal8Bit();
    g_cfgFile = dir + "/quake3.ini";
    g_cfg.load(g_cfgFile);
    volume.start(g_cfgFile);
    g_surfaceColor32 = g_cfg.color32;
    g_cfg.apply();

    QGLFormat fmt;
    fmt.setDepth(true);
    fmt.setDepthBufferSize(24);         // on-chip on the SGX (tile based): costs nothing
    fmt.setStencil(false);
    fmt.setAlpha(false);
    if (g_cfg.color32) {
        fmt.setRedBufferSize(8);
        fmt.setGreenBufferSize(8);
        fmt.setBlueBufferSize(8);
    } else {
        fmt.setRedBufferSize(5);        // RGB565: half the framebuffer bandwidth of 32-bit
        fmt.setGreenBufferSize(6);
        fmt.setBlueBufferSize(5);
    }
    fmt.setDoubleBuffer(true);
    fmt.setSwapInterval(1);

    GameWidget w(fmt);
    g_widget = &w;
    w.showFullScreen();
    w.setFocus();
    w.makeCurrent();

    const QString data = findDataDir(dir);
    if (data.isEmpty()) {
        e7host_fatal("No game data found. Copy baseq3/pak0.pk3 (the full game's, or the free demo's) "
                     "to E:\\quake3\\baseq3 and start again.");
        return 1;
    }
    QDir::setCurrent(data);

    Runner runner;
    runner.base = QDir::toNativeSeparators(data).replace('\\', '/').toLocal8Bit();
    // the phone's defaults, set once: afterwards they are the player's (q3config.cfg)
    QByteArray cmd = "+set com_hunkMegs 40 +set com_zoneMegs 16 +set com_soundMegs 8 +set r_smp 0"
                     " +set sv_pure 0 +set cl_allowDownload 0";
    if (!QFile::exists(data + "/baseq3/q3config.cfg"))
        cmd += " +set r_picmip 1 +set r_texturebits 16 +set r_colorbits 16 +set r_depthbits 24"
               " +set r_ext_compressed_textures 0 +set r_flares 0 +set r_dynamiclight 0 +set r_lodbias 1"
               " +set r_subdivisions 16 +set r_vertexLight 0 +set r_gamma 1.3 +set com_maxfps 0 +set cl_run 1 +set cg_drawFPS 0"
               " +set s_khz 22 +set sensitivity 5 +set name E7Player +set cg_simpleItems 0 +set cg_marks 1"
               " +set com_introplayed 1";
    {
        // faster settings, applied once to an existing config too (the player can
        // change them back): no detail-texture passes (an extra blended draw on
        // many walls), no ejected shell casings, coarser curved surfaces
        QSettings s(g_cfgFile, QSettings::IniFormat);
        // each level is applied once, in order, to configs that have not had it
        const int level = s.value("perf/applied", 0).toInt();
        if (level < 1)
            cmd += " +set r_detailtextures 0 +set cg_brassTime 0";
        if (level < 2)
            cmd += " +set r_subdivisions 16 +set r_dynamiclight 0";
        if (level < 3) {
            // level 2 had vertex lighting and low-detail models: faster, but
            // the effects were gone and it looked dull, so level 3 undoes them
            cmd += " +set r_vertexLight 0 +set r_lodbias 1";
            s.setValue("perf/applied", 3);
        }
    }
    runner.cmdline = cmd;
    logLine("data: " + data);
    QTimer::singleShot(0, &runner, SLOT(go()));
    const int rc = app.exec();
    g_widget = 0;
    g_volume = 0;
    return rc;
}

#include "main.moc"
