/*
 * Crash Bandicoot (c1 decomp) on the Nokia E7: Qt 4.7 frontend.
 *
 * The game (libc1.a) runs its own blocking frame loop (c1_run) on the GUI
 * thread and calls back once per frame:
 *   e7host_pump_events  - Qt delivers input and window events here
 *   e7host_swap_buffers - the frame is drawn: we add the touch overlay and swap
 * Same controls and menu as the c2c frontend: floating D-pad stick + PSX
 * buttons (movable, resizable, opacity), Off/Auto/Always, HDMI, rebindable
 * keys, a keyboard help page and an in-GL options menu. Keys and touches
 * become PSX pad bits (e7_pad_set). The menu runs inside a swap, over a copy
 * of the last frame, so the game is really paused while it is open.
 */
#include "../../../common/gamestartup/gamestartup.h"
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
#include "../../../common/gamevolume/gamevolume.h"
#include "../../../common/e7input/e7input.h"
#include <QAudioOutput>
#include <QAudioDeviceInfo>
#include <QIODevice>
#include <QByteArray>
#include <QHash>
#include <QSet>
#include <QThread>
#include <qmath.h>
#include <cstring>
#include <GLES2/gl2.h>

static GameVolume *gameVolume;
#ifdef Q_OS_SYMBIAN
#include <unistd.h>
#include <e32std.h>
#include <e32property.h>
#include <accmonitor.h>
#endif

#include "e7_host.h"
#include "e7vibra.h"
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
// screen to the TV by itself (640x360 -> 720p); the game only adapts to it
// (touch buttons, screen timeout). No capabilities needed; -1 in the emulator.
static int hdmiConnected() {
#ifdef Q_OS_SYMBIAN
    if (QFile::exists("nohdmi")) return -1;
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

static void keepScreenOn() {
#ifdef Q_OS_SYMBIAN
    User::ResetInactivityTime();
#endif
}

// QThread::msleep is protected in Qt 4.7
struct Sleeper : public QThread { static void ms(unsigned long n) { QThread::msleep(n); } };

/* ---------------------------------------------------------------------- */
/* audio: the game pushes s16 stereo; QAudioOutput is fed from the frame loop */

class AudioSink {
public:
    AudioSink() : out(0), dev(0) { }

    bool open(int rate) {
        QAudioFormat fmt;
        fmt.setFrequency(rate);
        fmt.setChannels(2);
        fmt.setSampleSize(16);
        fmt.setCodec("audio/pcm");
        fmt.setByteOrder(QAudioFormat::LittleEndian);
        fmt.setSampleType(QAudioFormat::SignedInt);
        QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
        if (!info.isFormatSupported(fmt)) fmt = info.nearestFormat(fmt);
        if (fmt.frequency() != rate) return false;   // no resampler: ask for what we can do
        out = new QAudioOutput(info, fmt);
        out->setBufferSize(rate * 4 / 4);            // 250 ms ring
        dev = out->start();
        if (!dev) { delete out; out = 0; return false; }
        return true;
    }
    int queuedBytes() const {
        if (!out) return 0;
        return qMax(0, out->bufferSize() - out->bytesFree());
    }
    void write(const char *buf, int len) {
        if (!out || muted) return;
        const int n = qMin(out->bytesFree(), len) & ~3;
        if (n > 0) gameVolume->write(dev, buf, n);
    }
    void suspend() { if (out) out->suspend(); }
    void resume()  { if (out) out->resume(); }
    void close()   { if (out) { out->stop(); delete out; out = 0; dev = 0; } }
    static bool muted;

private:
    QAudioOutput *out;
    QIODevice *dev;
};
bool AudioSink::muted = false;

/* ---------------------------------------------------------------------- */
/* actions and settings (same layout as the c2c frontend)                  */

struct ActionDef { const char *id; const char *title; unsigned flag; int key1; int key2; };

static const ActionDef ACTIONS[] = {
    { "up",     "Up",             E7_PAD_UP,       Qt::Key_Up,        Qt::Key_W },
    { "down",   "Down",           E7_PAD_DOWN,     Qt::Key_Down,      Qt::Key_S },
    { "left",   "Left",           E7_PAD_LEFT,     Qt::Key_Left,      Qt::Key_A },
    { "right",  "Right",          E7_PAD_RIGHT,    Qt::Key_Right,     Qt::Key_D },
    { "cross",  "Cross (jump)",   E7_PAD_CROSS,    Qt::Key_Space,     Qt::Key_K },
    { "square", "Square (spin)",  E7_PAD_SQUARE,   Qt::Key_Control,   Qt::Key_J },
    { "circle", "Circle",         E7_PAD_CIRCLE,   Qt::Key_Shift,     Qt::Key_L },
    { "tri",    "Triangle",       E7_PAD_TRIANGLE, Qt::Key_I,         Qt::Key_Tab },
    { "l1",     "L1",             E7_PAD_L1,       Qt::Key_Q,         0 },
    { "r1",     "R1",             E7_PAD_R1,       Qt::Key_E,         0 },
    { "l2",     "L2",             E7_PAD_L2,       Qt::Key_Z,         0 },
    { "r2",     "R2",             E7_PAD_R2,       Qt::Key_C,         0 },
    { "start",  "Start (pause)",  E7_PAD_START,    Qt::Key_Return,    Qt::Key_P },
    { "select", "Select",         E7_PAD_SELECT,   Qt::Key_Backspace, Qt::Key_O }
};
static const int NACT = int(sizeof(ACTIONS) / sizeof(ACTIONS[0]));

struct TouchBtn {
    const char *id;       // also the icon id
    unsigned flag;
    float defX, defY;     // centre in the virtual 640x360 space
    float size;           // diameter, virtual pixels
    bool  round;
    bool  fixed;          // the menu button: always shown, not a pad button
};

// Crash 1 plays with Cross and Square; Circle/Triangle/Select are for menus
static const TouchBtn TBTN[] = {
    { "CROSS",    E7_PAD_CROSS,    544, 306, 78, true,  false },
    { "SQUARE",   E7_PAD_SQUARE,   476, 244, 72, true,  false },
    { "CIRCLE",   E7_PAD_CIRCLE,   598, 236, 66, true,  false },
    { "TRIANGLE", E7_PAD_TRIANGLE, 546, 172, 60, true,  false },
    { "START",    E7_PAD_START,    596,  40, 52, false, false },
    { "SELECT",   E7_PAD_SELECT,   530,  40, 52, false, false },
    { "GEAR",     0,                40,  40, 48, true,  true  }
};
static const int NTB = int(sizeof(TBTN) / sizeof(TBTN[0]));

struct Config {
    int key[NACT][2];
    int touchMode;          // 0 off, 1 auto (hidden while the keyboard is used), 2 always
    int tvHide;             // 1: while an HDMI cable is in, hide the touch buttons
    int opacity;            // 20..100
    int size;               // 60..140 %
    int wide;               // 0 4:3, 1 wide, 2 wider
    int fps60;
    int aa, color32, dither;
    int vibra, vibraStrength;
    int sound;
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
        touchMode = 1; tvHide = 1; wide = 1; fps60 = 0; aa = 0; color32 = 1; dither = 1;
        vibra = 1; vibraStrength = E7VIBRA_DEFAULT_STRENGTH; sound = 1; fps = 0;
    }

    // settings from before this frontend (c1keys.cfg "gfx"/"vibra" lines); keys start fresh
    void importOld(const QString &file) {
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return;
        while (!f.atEnd()) {
            const QStringList w = QString::fromLatin1(f.readLine()).simplified().split(' ');
            if (w.size() < 3) continue;
            const int n = w[1].toInt(), v = w[2].toInt();
            if (w[0] == "vibra") { if (n == 0) vibra = v != 0; if (n == 1) vibraStrength = qBound(10, v, 100); }
            if (w[0] == "gfx") {
                if (n == 0) aa = v != 0;
                if (n == 1) color32 = v != 0;
                if (n == 2) dither = v != 0;
                if (n == 3) wide = qBound(0, v, 2);
                if (n == 4) fps60 = v != 0;
            }
        }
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
        wide     = qBound(0, s.value("video/wide", wide).toInt(), 2);
        fps60    = s.value("video/fps60", fps60).toInt() ? 1 : 0;
        aa       = s.value("video/msaa", aa).toInt() ? 1 : 0;
        color32  = s.value("video/color32", color32).toInt() ? 1 : 0;
        dither   = s.value("video/dither", dither).toInt() ? 1 : 0;
        fps      = s.value("video/show_fps", fps).toInt() ? 1 : 0;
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
        for (int i = 0; i < NTB; i++) {
            s.setValue(QString("layout/%1_x").arg(TBTN[i].id), bx[i]);
            s.setValue(QString("layout/%1_y").arg(TBTN[i].id), by[i]);
        }
        s.setValue("video/wide", wide);
        s.setValue("video/fps60", fps60);
        s.setValue("video/msaa", aa);
        s.setValue("video/color32", color32);
        s.setValue("video/dither", dither);
        s.setValue("video/show_fps", fps);
        s.setValue("vibra/on", vibra);
        s.setValue("vibra/strength", vibraStrength);
        s.setValue("audio/sound", sound);
        s.sync();
    }

    // the part the game reads every frame (AA and colour depth: at the next start)
    void apply() const {
        e7_gfx_wide = wide;
        e7_gfx_fps60 = fps60;
        e7_gfx_dither = dither;
        AudioSink::muted = !sound;
        e7vibra_config(vibra, vibraStrength);
    }
};

static Config g_cfg;
static QString g_cfgFile;
static QByteArray g_userPath, g_dataPath;
static AudioSink *g_audio = 0;
static bool g_quitting = false;
static bool g_active = true;
static int g_aaTrialFrames = 0;
static QString g_aaTrialFile;
static int g_surfaceAA = 0, g_surfaceColor32 = 0;   // what this run's surface was made with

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

enum { PAGE_NONE = 0, PAGE_MAIN, PAGE_KEYS, PAGE_CAPTURE, PAGE_HELP };
enum { M_RESUME, M_TOUCH, M_OPACITY, M_SIZE, M_MOVE, M_TV, M_KEYS, M_HELP, M_SCREEN, M_RATE,
       M_AA, M_COLOR, M_DITHER, M_VIBRA, M_VIBSTR, M_BRIGHT, M_SOUND, M_FPS, M_QUIT, M_COUNT };

class GameWidget : public QGLWidget {
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), gamepad(e7pad::TiltSteering), glReady(false), touchSeen(false), editing(false), keyboardUsed(false),
          touchMask(0), sentMask(0), prog(0), uAlpha(0), menuTex(0), frozenTex(0), frozenOk(false),
          stickId(-1), stickDx(0), stickDy(0), sx(0), sy(0), kx(0), ky(0), editSel(-1),
          page(PAGE_NONE), wantPage(PAGE_NONE), sel(0), scroll(0), capAction(0), capSlot(0), menuDirty(true),
          menuTouchId(-1), menuDragged(false), menuLastY(0), menuStartX(0), menuStartY(0),
          helpFromMenu(false), slide(-1), slidePolledAt(-1000), tv(-1), tvPolledAt(-10000),
          fpsAt(0), fpsFrames(0), fpsShown(0) {
        padMask = 0;
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        rebuildKeyMap();
        clock.start();
    }

    // e7host_swap_buffers: the game's frame is in the back buffer
    void swap() {
        if (!glReady) initGL();
        if (wantPage != PAGE_NONE && !g_quitting) runMenu();
        beginDraw();
        drawOverlay();
        endDraw();
        swapBuffers();
        if (g_active) e7vibra_tick(); else e7vibra_stop();
        // frames reached the screen with MSAA on: the surface works
        if (g_aaTrialFrames > 0 && --g_aaTrialFrames == 0) QFile::remove(g_aaTrialFile);
        fpsFrames++;
    }

    // e7host_pump_events: once per game frame
    void startPad() { gamepad.start(); }
    void stopPad() { gamepad.stop(); }

    void pump() {
        QCoreApplication::processEvents();
        // backgrounded: park here (no drawing, no CPU) until we are back
        while (!g_active && !g_quitting) {
            Sleeper::ms(50);
            QCoreApplication::processEvents();
            if (isHidden()) break;
        }
        poll();
    }

    void requestMenu(int pg = PAGE_MAIN) { if (!g_quitting) wantPage = pg; }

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

    static int keyOf(const QKeyEvent *e) { return normKey(e7input_key(e)); }  // common/e7input
    static bool isMenuKey(int k) {
        return k == Qt::Key_Escape || k == Qt::Key_Back || k == Qt::Key_Menu || k == Qt::Key_Context1 || k == Qt::Key_F1;
    }

    void keyPressEvent(QKeyEvent *e) {
        if (e->isAutoRepeat() && page == PAGE_NONE) return;
        const int k = keyOf(e);
        if (page != PAGE_NONE) { menuKey(k); e->accept(); return; }
        if (isMenuKey(k)) {
            if (editing) { endEdit(); return; }
            requestMenu();
            return;
        }
        if (g_cfg.touchMode == 1) keyboardUsed = true;
        heldKeys.insert(k);
        updatePad();
        e->accept();
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        heldKeys.remove(keyOf(e));
        updatePad();
        e->accept();
    }

private:
    void quitGame() {
        g_quitting = true;
        page = wantPage = PAGE_NONE;
        g_cfg.save(g_cfgFile);
        c1_request_quit();
    }

    // keyboard slide and HDMI cable (cheap property read / rare accessory query)
    void poll() {
        const bool wasConnected = gamepad.connected();
        const e7pad_state &pad = gamepad.sample();
        if (pad.connected && !wasConnected) releaseAll();
        padMask = pad.connected && g_active ? psxButtons(pad) : 0;
        updatePad();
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
            fpsShown = fpsFrames * 1000 / qMax(1, now - fpsAt);
            fpsFrames = 0; fpsAt = now;
        }
    }

    void pollTv(bool now_ = false) {
        const int now = int(clock.elapsed());
        if (!now_ && now - tvPolledAt < 4000) return;
        tvPolledAt = now;
        const int t = hdmiConnected();
        if (t != tv) {
            if (t >= 0) e7_log(t ? "hdmi connected" : "hdmi disconnected");
            tv = t; menuDirty = true;
        }
        if (tv == 1) keepScreenOn();
    }

    /* ---- menu: runs inside swap() until it is closed ---- */
    void runMenu() {
        const int ticks = c1_ticks();
        page = wantPage;
        wantPage = PAGE_NONE;
        helpFromMenu = false;
        sel = 0;
        menuDirty = true;
        releaseAll();
        pollTv(true);
        e7_log("menu open");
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
        e7_log("menu close");
        g_cfg.save(g_cfgFile);
        g_cfg.apply();
        rebuildKeyMap();
        releaseAll();
        if (g_audio) g_audio->resume();
        c1_set_ticks(ticks);            // the game does not see the time the menu was open
        // the back buffer held the menu: the frame comes back for the overlay
        beginDraw();
        drawFrozen();
        endDraw();
    }

    void closeMenu() { page = PAGE_NONE; }

    QString mainLabel(int i) const {
        static const char *tm[] = { "Off", "Auto", "Always" };
        static const char *wd[] = { "4:3", "Widescreen", "Wider" };
        const bool aaRestart = g_cfg.aa != g_surfaceAA, colRestart = g_cfg.color32 != g_surfaceColor32;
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
        case M_SCREEN:  return QString("Screen: %1").arg(wd[g_cfg.wide]);
        case M_RATE:    return QString("Frame rate: %1").arg(g_cfg.fps60 ? "60 (experimental)" : "30");
        case M_AA:      return QString("Anti-aliasing: %1%2").arg(e7_gfx_aa_failed && g_cfg.aa ? "n/a" : g_cfg.aa ? "4x MSAA" : "Off")
                                                             .arg(aaRestart ? " (restart)" : "");
        case M_COLOR:   return QString("Colours: %1%2").arg(g_cfg.color32 ? "32-bit" : "16-bit")
                                                       .arg(colRestart ? " (restart)" : "");
        case M_DITHER:  return QString("Dithering: %1").arg(mainDisabled(i) ? "-" : g_cfg.dither ? "On" : "Off");
        case M_VIBRA:   return QString("Vibration: %1").arg(g_cfg.vibra ? "On" : "Off");
        case M_VIBSTR:  return QString("Vibration strength: %1%").arg(g_cfg.vibraStrength);
        case M_BRIGHT:  return QString("Brightness: %1").arg(e7brightness_name(e7brightness_level()));
        case M_SOUND:   return QString("Sound: %1").arg(g_cfg.sound ? "On" : "Off");
        case M_FPS:     return QString("Show FPS: %1").arg(g_cfg.fps ? "On" : "Off");
        case M_QUIT:    return "Quit game";
        }
        return QString();
    }

    // items that do nothing with the other settings (shown greyed out)
    static bool mainDisabled(int i) {
        return (i == M_DITHER && g_cfg.color32) || (i == M_VIBSTR && !g_cfg.vibra);
    }

    static void cycle(int &v, int dir, int n) { v = (v + dir + n) % n; }

    void mainAdjust(int i, int dir) {
        switch (i) {
        case M_TOUCH:   cycle(g_cfg.touchMode, dir, 3); break;
        case M_OPACITY: g_cfg.opacity += dir * 10; if (g_cfg.opacity > 100) g_cfg.opacity = 20; if (g_cfg.opacity < 20) g_cfg.opacity = 100; break;
        case M_SIZE:    g_cfg.size += dir * 10; if (g_cfg.size > 140) g_cfg.size = 60; if (g_cfg.size < 60) g_cfg.size = 140; break;
        case M_TV:      g_cfg.tvHide ^= 1; break;
        case M_SCREEN:  cycle(g_cfg.wide, dir, 3); break;
        case M_RATE:    g_cfg.fps60 ^= 1; break;
        case M_AA:      g_cfg.aa ^= 1; e7_gfx_aa_failed = 0; break;
        case M_COLOR:   g_cfg.color32 ^= 1; break;
        case M_DITHER:  if (!mainDisabled(i)) g_cfg.dither ^= 1; break;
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
        case M_FPS:     g_cfg.fps ^= 1; break;
        }
        menuDirty = true;
    }

    void mainActivate(int i) {
        switch (i) {
        case M_RESUME: closeMenu(); break;
        case M_MOVE:   closeMenu(); editing = true; editSel = -1; updatePad(); break;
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
        const bool back = isMenuKey(k);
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
            if (M_COUNT % 2)
                p.drawText(mainCell(M_COUNT), Qt::AlignCenter, "Saves: the game's save screen\n(c1save.dat, app folder)");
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
    // copy the game's finished frame (still in the back buffer) into a texture
    void captureFrame() {
        glBindTexture(GL_TEXTURE_2D, frozenTex);
        while (glGetError() != GL_NO_ERROR) { }
        glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 0, 0, width(), height(), 0);
        frozenOk = glGetError() == GL_NO_ERROR;
        if (!frozenOk) e7_log("menu: could not copy the frame (black background)");
    }
    void drawFrozen() {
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
        e7_log(on ? "activate" : "deactivate");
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

    E7Gamepad gamepad;
    unsigned padMask;

    unsigned psxButtons(const e7pad_state &pad) const {
        static const unsigned map[] = {
            E7_PAD_SELECT, 0, 0, E7_PAD_START, E7_PAD_UP, E7_PAD_RIGHT, E7_PAD_DOWN, E7_PAD_LEFT,
            E7_PAD_L2, E7_PAD_R2, E7_PAD_L1, E7_PAD_R1, E7_PAD_TRIANGLE, E7_PAD_CIRCLE, E7_PAD_CROSS, E7_PAD_SQUARE
        };
        unsigned buttons = 0;
        for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); ++i)
            if (pad.buttons & (1u << i)) buttons |= map[i];
        const float steer = gamepad.motion().steering(pad.axes[E7PAD_LX]);
        if (steer > 0.32f) buttons |= E7_PAD_RIGHT;
        if (steer < -0.32f) buttons |= E7_PAD_LEFT;
        if (pad.axes[E7PAD_LY] > 0.32f) buttons |= E7_PAD_DOWN;
        if (pad.axes[E7PAD_LY] < -0.32f) buttons |= E7_PAD_UP;
        return buttons;
    }

    void releaseAll() {
        heldKeys.clear();
        touches.clear();
        stickId = -1; stickDx = stickDy = 0;
        touchMask = 0;
        updatePad();
    }

    void rebuildKeyMap() {
        keyMap.clear();
        for (int i = 0; i < NACT; i++)
            for (int j = 0; j < 2; j++)
                if (g_cfg.key[i][j]) { const int k = normKey(g_cfg.key[i][j]); keyMap.insert(k, keyMap.value(k, 0) | ACTIONS[i].flag); }
    }

    // keys + touches -> the game's pad; only the changes are sent (a press latches for a frame or two)
    void updatePad() {
        unsigned m = 0;
        if (!editing && page == PAGE_NONE) {
            foreach (int k, heldKeys) m |= keyMap.value(k, 0);
            m |= touchMask | (g_active ? padMask : 0);
        }
        const unsigned down = m & ~sentMask, up = sentMask & ~m;
        if (up) e7_pad_set(up, 0);
        if (down) e7_pad_set(down, 1);
        sentMask = m;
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
            E7_PAD_RIGHT, E7_PAD_RIGHT | E7_PAD_DOWN, E7_PAD_DOWN, E7_PAD_DOWN | E7_PAD_LEFT,
            E7_PAD_LEFT, E7_PAD_LEFT | E7_PAD_UP, E7_PAD_UP, E7_PAD_UP | E7_PAD_RIGHT };
        return dirs[sector];
    }
    void recompute() {
        unsigned m = 0;
        for (QHash<int, Touch>::const_iterator it = touches.constBegin(); it != touches.constEnd(); ++it)
            if (it.value().role == 1 && it.value().btn >= 0) m |= TBTN[it.value().btn].flag;
        if (stickId >= 0) m |= stickDirs(stickDx, stickDy);
        touchMask = m;
        updatePad();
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
            return;
        }
        if (gamepad.connected()) return;
        if (b >= 0 && TBTN[b].fixed) { releaseAll(); requestMenu(); return; }   // the menu button always works
        if (!stickActive()) return;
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
        e7gl_restore();
    }

    // our GL state on top of the game's renderer; endDraw() gives it back
    void beginDraw() {
        glUseProgram(prog);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glDisableVertexAttribArray(2);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glActiveTexture(GL_TEXTURE0);
        glViewport(0, 0, width(), height());
        glDisable(GL_SCISSOR_TEST);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    void endDraw() { e7gl_restore(); }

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
            } else {                                    // start / select: text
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
            glBindTexture(GL_TEXTURE_2D, shapeTex(QString("#%1 fps").arg(fpsShown), 72, 24, false, false, false));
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

    QElapsedTimer clock;
    bool glReady, touchSeen, editing, keyboardUsed;
    unsigned touchMask, sentMask;
    GLuint prog;
    GLint uAlpha;
    GLuint menuTex, frozenTex;
    bool frozenOk;
    QSet<int> heldKeys;
    QHash<int, unsigned> keyMap;
    QHash<int, Touch> touches;
    int stickId;
    float stickDx, stickDy, sx, sy, kx, ky;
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
};

static GameWidget *g_widget = 0;

/* ---------------------------------------------------------------------- */

extern "C" {

void e7host_get_size(uint32_t *w, uint32_t *h) {
    *w = g_widget ? g_widget->width() : 640;
    *h = g_widget ? g_widget->height() : 360;
}
void e7host_swap_buffers(void) { if (g_widget) g_widget->swap(); }
void e7host_pump_events(void) { if (g_widget) g_widget->pump(); else QCoreApplication::processEvents(); }
void e7host_open_menu(void) { if (g_widget) g_widget->requestMenu(); }

void e7host_sleep_ms(int ms) { Sleeper::ms(ms); }

const char *e7host_user_path(void) { return g_userPath.constData(); }
const char *e7host_data_path(void) { return g_dataPath.constData(); }

void e7host_fatal(const char *msg) {
    QFile f(QString::fromLocal8Bit(g_userPath.constData()) + QDir::separator() + "fatal.txt");
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        f.write(msg);
        f.write("\n");
    }
    if (!g_quitting)
        QMessageBox::critical(0, "c1", QString::fromLocal8Bit(msg));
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

// Where the game data (streams/s*.nsd|nsf) lives: the first of these that has it.
static QString findDataDir(const QString &appDir) {
    QStringList cands;
    cands << appDir << "E:/c1" << "F:/c1" << "C:/data/c1" << "E:/data/c1";
    foreach (const QString &d, cands)
        if (QFile::exists(d + "/streams/s0000000.nsd") || QFile::exists(d + "/streams/s0000001.nsd")
            || !QDir(d + "/streams").entryList(QStringList("*.nsd")).isEmpty())
            return d;
    return appDir;
}

class Runner : public QObject {
    Q_OBJECT
public slots:
    void go() {
        g_widget->startPad();
        int rc = c1_run();
        g_widget->stopPad();
        Q_UNUSED(rc);
        g_quitting = true;
        g_cfg.save(g_cfgFile);
        if (g_audio) g_audio->close();
        qApp->quit();
    }
};

int main(int argc, char *argv[]) {
    GameStartup::write("CrashBandicoot", "Entered main", QIODevice::Truncate);
    QApplication app(argc, argv);
    e7brightness_init();        // fixed brightness while in front (common/e7brightness)
    e7input_allow_parallel();   // several keys at once (common/e7input)
    GameVolume volume;
    gameVolume = &volume;
    GameStartup::write("CrashBandicoot", "QApplication created");

    QString dir = QApplication::applicationDirPath();
    QDir().mkpath(dir);
    g_userPath = QDir::toNativeSeparators(dir).toLocal8Bit();
    const QString dataDir = findDataDir(dir);
    g_dataPath = QDir::toNativeSeparators(dataDir).toLocal8Bit();
    QDir::setCurrent(dataDir);          // the game opens "./streams/..."

    g_cfgFile = dir + "/c1.ini";
    if (!QFile::exists(g_cfgFile)) g_cfg.importOld(dir + "/c1keys.cfg");
    g_cfg.load(g_cfgFile);
    volume.start(g_cfgFile);

    int aa = g_cfg.aa;
    g_aaTrialFile = dir + "/c1aa.trial";
    if (aa) {
        // a launch with MSAA that never showed a frame turns it off, so a
        // driver without multisampled surfaces can't lock the game out
        if (QFile::exists(g_aaTrialFile)) {
            QFile::remove(g_aaTrialFile);
            e7_gfx_aa_failed = 1;
            g_cfg.aa = aa = 0;
            g_cfg.save(g_cfgFile);
        } else {
            QFile t(g_aaTrialFile);
            if (t.open(QIODevice::WriteOnly)) t.close();
            g_aaTrialFrames = 60;
        }
    }
    g_surfaceAA = aa;
    g_surfaceColor32 = g_cfg.color32;
    e7_gfx_aa = aa;
    e7_gfx_color32 = g_cfg.color32;
    g_cfg.apply();

    QGLFormat fmt;
    fmt.setDepth(false);                // the game sorts in software; no depth buffer
    fmt.setAlpha(false);
    if (g_cfg.color32) {                // no banding in fades, twice the framebuffer bandwidth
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
    if (aa) {
        fmt.setSampleBuffers(true);
        fmt.setSamples(4);
    }

    GameStartup::write("CrashBandicoot", "Creating OpenGL widget");
    GameWidget w(fmt);
    g_widget = &w;
    w.showFullScreen();
    GameStartup::window("CrashBandicoot", w);
    w.setFocus();
    w.makeCurrent();

    Runner runner;
    if (QDir(dataDir + "/streams").entryList(QStringList("*.nsd")).isEmpty()) {
        // Without the game data the engine would dereference a null FILE*
        e7host_fatal("No game data found. Copy the s*.nsd / s*.nsf files from the game disc "
                     "to E:\\c1\\streams (lowercase names), then start again.");
        return 1;
    }
    QTimer::singleShot(0, &runner, SLOT(go()));
    const int rc = app.exec();
    g_widget = 0;
    return rc;
}

#include "main.moc"
