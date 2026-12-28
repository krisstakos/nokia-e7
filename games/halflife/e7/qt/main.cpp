/*
 * Half-Life (Xash3D FWGS) on the Nokia E7: Qt 4.7 frontend.
 *
 * Owns the fullscreen GLES2 surface, the frame loop, QWERTY + multitouch input
 * and audio via QAudioOutput. The engine is in libhalflife.a and talks to us
 * through e7_host.h. Everything runs on the GUI thread: a timer calls
 * hl_frame(), the engine's software renderer hands its RGB565 frame to
 * e7host_present(), which uploads it, draws it to the whole screen and swaps.
 *
 * The touch controls (move/look areas, FIRE, JUMP, menu...) are the engine's
 * own touch layer (Xash in_touch.c, drawn by the renderer, editable in
 * Options > Touch), so the frontend only forwards touch points.
 *
 * HDMI TV out: Symbian^3 mirrors the screen to the TV itself (640x360 -> 720p)
 * and routes the sound there too. TvWatch only keeps the screen, and so the TV
 * picture, from timing out while the cable is in.
 *
 * Vibration: the client's mobility API (damage in cl_dll/health.cpp) reaches
 * Platform_Vibrate -> e7host_vibrate -> common/e7vibra.
 */
#include "e7brightness.h"
#include "../../../../common/gamestartup/gamestartup.h"
#include <QApplication>
#include <QGLWidget>
#include <QTimer>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QTouchEvent>
#include "e7pad_game.h"
#include <QVector>
#include <QMouseEvent>
#include <QMessageBox>
#include <QDir>
#include <QFile>
#include <QAudioOutput>
#include <QAudioDeviceInfo>
#include <QIODevice>
#include <QByteArray>
#include <QStringList>
#include <cstring>
#include <cstdlib>
#include <unistd.h>
#include <GLES2/gl2.h>
#ifdef Q_OS_SYMBIAN
#include <accmonitor.h>
#include <hal.h>
#endif

#include "e7_host.h"
#include "e7vibra.h"
#include "../../../../common/e7input/e7input.h"
#include "../../../../common/gamevolume/gamevolume.h"

// diagnostics (E:\data\GameStartup\HalfLife.txt, E:\halflife\engine.log,
// the perf/hitch lines and the engine's timers) only while E:\halflife\log
// exists: a release run writes no logs and times nothing
static bool g_log = false;
static void hlLog(const QByteArray &line, QIODevice::OpenMode mode = QIODevice::Append)
{
    if (g_log) GameStartup::write("HalfLife", line, mode);
}


// phone volume keys (common/gamevolume, as in c1 and sm64)
static GameVolume *gameVolume;

/* ---------------------------------------------------------------------- */
/* audio: the engine's DMA ring is pulled and fed to QAudioOutput          */

class AudioSink {
public:
    AudioSink() : out(0), dev(0), inRate(44100), outRate(44100), phase(0) { }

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

    // top the device buffer up from the engine's ring
    void pump() {
        if (!out) return;
        const int freeOut = out->bytesFree() & ~3;
        if (freeOut < 512) return;
        if (outRate == inRate) {
            QByteArray b(freeOut, 0);
            const int n = e7_audio_pull(b.data(), freeOut);
            if (n > 0) gameVolume->write(dev, b.constData(), n);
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
            gameVolume->write(dev, o.constData(), o.size());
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

// HDMI cable watch: event driven (accessory server notifications on the active
// scheduler). Needs no capabilities; where the monitor is missing (emulator)
// the state stays -1.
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
    void query() {
        RConnectedAccessories acc;
        TInt n = 0;
        TRAPD(err, n = mon->GetConnectedAccessoriesL(acc));
        (void) n;
        int r = (err == KErrNone || err == KErrNotFound) ? 0 : -1;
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

// the folder holding valve/ (cands: where it was looked for)
static QString findGameBase(QStringList *cands = 0)
{
    QStringList c;
    c << "E:/halflife" << "F:/halflife" << "C:/data/halflife" << "D:/halflife"
      << QDir::fromNativeSeparators(QApplication::applicationDirPath()) + "/halflife"
      << QDir::homePath() + "/halflife";
    const QByteArray env = qgetenv("HL_BASE");
    if (!env.isEmpty()) c.prepend(QString::fromLocal8Bit(env));
    if (cands) *cands = c;
    foreach (const QString &d, c)
        if (QFile::exists(d + "/valve/liblist.gam") || QFile::exists(d + "/valve/gameinfo.txt")) return d;
    return QString();
}

// gl_msaa_samples as the engine saved it in valve/opengl.cfg: the GL surface
// is made before the engine runs, so anti-aliasing applies from the next start
static int savedMsaaSamples()
{
    const QString base = findGameBase();
    QFile f(base + "/valve/opengl.cfg");
    if (base.isEmpty() || !f.open(QIODevice::ReadOnly)) return 0;
    while (!f.atEnd()) {
        const QByteArray l = f.readLine().trimmed();
        if (!l.startsWith("gl_msaa_samples")) continue;
        const QList<QByteArray> p = l.split('"');
        const int n = p.size() > 1 ? p.at(1).toInt() : 0;
        return n >= 4 ? 4 : n >= 2 ? 2 : 0;   // what an ES 2.0 phone GPU may offer
    }
    return 0;
}
/* The engine's own stack. Loading a map needs 256-512 KB of stack (measured
 * under qemu with c0a0: 256 KB crashes, 512 KB works), but Symbian gives the
 * main thread at most 80 KB, so the game died right after "Game started".
 * The engine stays on the GUI thread (GL, Qt events, audio all stay
 * single-threaded) but runs on a big heap block: e7_on_stack switches sp for
 * the call and back. */
static const int ENGINE_STACK = 2 * 1024 * 1024;
static char *g_engineStack = 0;

extern "C" __attribute__((naked, noinline))
void e7_on_stack(void *arg, void (*fn)(void *), void *top)
{
    __asm__ volatile(
        "push {r4, lr}\n"
        "mov  r4, sp\n"
        "mov  sp, r2\n"
        "blx  r1\n"
        "mov  sp, r4\n"
        "pop  {r4, pc}\n");
}

struct EngineCall { int which; const char *base; int argc; char **argv; int ret; };
static void engineCallFn(void *p)
{
    EngineCall *c = static_cast<EngineCall *>(p);
    switch (c->which) {
    case 0: c->ret = hl_init(c->base, c->argc, c->argv); break;
    case 1: c->ret = hl_frame(); break;
    case 2: hl_request_quit(); c->ret = 0; break;
    }
}
static int engineCall(EngineCall &c)
{
    if (!g_engineStack) g_engineStack = static_cast<char *>(malloc(ENGINE_STACK));
    if (!g_engineStack) { engineCallFn(&c); return c.ret; }   // no memory: try the small stack
    void *top = reinterpret_cast<void *>((reinterpret_cast<quintptr>(g_engineStack) + ENGINE_STACK - 64) & ~quintptr(15));
    e7_on_stack(&c, engineCallFn, top);
    return c.ret;
}
static int engineInit(const char *base, int argc, char **argv) { EngineCall c = { 0, base, argc, argv, 0 }; return engineCall(c); }
static int engineFrame() { EngineCall c = { 1, 0, 0, 0, 0 }; return engineCall(c); }
static void engineQuit() { EngineCall c = { 2, 0, 0, 0, 0 }; engineCall(c); }

/* The engine's render size. ref_soft's world drawing costs per pixel and is
 * most of the frame (c0a0 under qemu at 640x360: 42-70 ms of 61-98), so it
 * renders smaller and the blit stretches it to the screen. Default 480x270;
 * E:\halflife\resolution.txt ("640x360", "400x225"...) overrides it. */
static int g_renderW = 480, g_renderH = 270;
static void readRenderSize(const QString &base)
{
    QFile f(base + "/resolution.txt");
    if (!f.open(QIODevice::ReadOnly)) return;
    const QList<QByteArray> p = f.readAll().trimmed().split('x');
    if (p.size() != 2) return;
    const int w = p.at(0).trimmed().toInt(), h = p.at(1).trimmed().toInt();
    if (w >= 320 && w <= 640 && h >= 180 && h <= 360) { g_renderW = w & ~1; g_renderH = h & ~1; }
}

static bool g_useGl = false;
static QString g_probePath;
static int g_glFrames = 0;
static QString g_basePath;
static bool chooseRenderer(const QString &base)
{
    QFile cfg(base + "/renderer.txt");
    if (cfg.open(QIODevice::ReadOnly) && cfg.readAll().trimmed().toLower() == "soft")
        return false;
    // ref_gl by default since its textures are 16-bit (gl2_shim): with RGBA8
    // c0a0 failed 698 uploads with GL_OUT_OF_MEMORY. A GL run that doesn't
    // exit cleanly (crash, freeze, reboot) leaves gl_probe behind and the
    // next start uses ref_soft.
    g_basePath = base;
    g_probePath = base + "/gl_probe";
    if (QFile::exists(g_probePath)) {
        hlLog("The last GL run did not exit cleanly (gl_probe left over): ref_soft. "
                                       "Delete gl_probe to try GL again");
        g_probePath.clear();
        return false;
    }
    QFile probe(g_probePath);
    if (probe.open(QIODevice::WriteOnly)) probe.write("GL start in progress\n");
    return true;
}
// The GL renderer counts as working only after a clean exit with at least
// 60 GL frames: the first try ran 60 frames, then GL_OUT_OF_MEMORY left a
// black screen and the phone had to be rebooted, with no fallback.
static void glCleanExit()
{
    if (!g_useGl || g_probePath.isEmpty() || g_glFrames < 60) return;
    QFile::remove(g_probePath);
    g_probePath.clear();
    hlLog("GL renderer OK");
}
// GL is trusted once it has drawn 600 frames: a freeze or reboot happens at
// startup or at the first level load, and closing the app with the red key
// (no clean exit) must not send the next start to ref_soft
static void glFrameDone()
{
    if (g_useGl && ++g_glFrames == 600)
        glCleanExit();
}

static GameWidget *g_widget = 0;
static AudioSink *g_audio = 0;
static QByteArray g_userPath;
static bool g_quitting = false;
static bool g_blitStale = false;   // ref_gl changed the GL state the soft blit relies on

// nanoseconds for the perf log (Qt 4.7's QElapsedTimer has ms only); the
// engine and its timing run on the GUI thread only
// microsecond clock for the engine's load timing (sys_con.c, Sys_E7LoadTotals)
extern "C" unsigned long long e7_t[12]; // engine load/hitch counters (sys_con.c)
extern "C" unsigned e7_n[12];
extern "C" unsigned long long e7_now_us()
{
    if (!g_log) return 0;   // timers off: the engine's counters stay 0
    static TInt freq = 0;
    if (!freq) HAL::Get(HAL::EFastCounterFrequency, freq);
    static TUint32 last = 0;
    static unsigned long long high = 0;
    const TUint32 c = User::FastCounter();
    if (c < last) high += 0x100000000ULL;
    last = c;
    return (high + c) * 1000000ULL / (unsigned long long)(freq > 0 ? freq : 1000);
}

static qint64 nsNow()
{
#ifdef Q_OS_SYMBIAN
    static TInt freq = 0;
    static TUint32 last = 0;
    static qint64 ticks = 0;
    if (!freq) { HAL::Get(HAL::EFastCounterFrequency, freq); last = User::FastCounter(); }
    const TUint32 c = User::FastCounter();
    ticks += TUint32(c - last);
    last = c;
    return freq > 0 ? ticks * 1000000000LL / freq : 0;
#else
    static QElapsedTimer t;
    if (!t.isValid()) t.start();
    return t.elapsed() * 1000000LL;
#endif
}

static const char *VS =
    "attribute vec2 pos; attribute vec2 uv; varying vec2 v;\n"
    "void main(){ v = uv; gl_Position = vec4(pos, 0.0, 1.0); }\n";
// The frame arrives in ref_soft's own 16-bit format (high byte RRRGGGBB, low
// byte GBRGBRGB: the low bits of each channel). It is uploaded as
// LUMINANCE_ALPHA (L = low byte, A = high byte) and turned into colour by one
// lookup in a 256x256 table texture, so the CPU does no per-pixel conversion.
static const char *FS =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n precision highp float;\n#else\n precision mediump float;\n#endif\n"
    "varying vec2 v; uniform sampler2D tex; uniform sampler2D lut;\n"
    "void main(){ vec4 p = texture2D(tex, v);\n"
    "  gl_FragColor = texture2D(lut, vec2(p.r, p.a) * (255.0 / 256.0) + (0.5 / 256.0)); }\n";

// CPU path (when the GPU lookup fails its self-test): the frame is converted
// to RGB565 on the CPU and drawn as is
static const char *FS_PLAIN =
    "precision mediump float;\n"
    "varying vec2 v; uniform sampler2D tex;\n"
    "void main(){ gl_FragColor = texture2D(tex, v); }\n";

// ref_soft's R_BuildScreenMap for an RGB565 target, as a 256x256 texture:
// x = low byte, y = high byte
static void buildPaletteLut(quint16 *lut)
{
    for (int i = 0; i < 256; i++) {
        const unsigned r1 = ((i >> 5) << 2) & 31, g1 = ((i >> 2) << 3) & 63, b1 = (i << 3) & 31;
        const unsigned major = (r1 * 32 / 31) << 11 | (g1 * 64 / 63) << 5 | (b1 * 32 / 31);
        for (int j = 0; j < 256; j++) {
            const unsigned r = ((j >> 5) & 1) << 1 | ((j >> 2) & 1);
            const unsigned g = ((j >> 7) & 1) << 2 | ((j >> 4) & 1) << 1 | ((j >> 1) & 1);
            const unsigned b = ((j >> 6) & 1) << 2 | ((j >> 3) & 1) << 1 | (j & 1);
            const unsigned minor = (r * 32 / 31) << 11 | (g * 64 / 63) << 5 | (b * 32 / 31);
            lut[i * 256 + j] = quint16(major | minor);
        }
    }
}

class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), gamepad(e7pad::GyroAim), started(false), active(true), glReady(false), touchSeen(false),
          frameTex(0), texW(0), texH(0), prog(0), lutTex(0), quadVbo(0), tvAwakeMs(0), cpuBlit(false),
          pfStart(0), pfLast(0), pfFrameNs(0), pfPresentNs(0), pfSwapNs(0), pfMaxGapNs(0), pfGpuNs(0), pfFrames(0), pfPresents(0), pfGpuN(0), pfDrawUs0(0), pfDrawN0(0), pfPhase0(), hitchLines(0) {
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        timer.setSingleShot(true);
        connect(&timer, SIGNAL(timeout()), this, SLOT(tick()));
    }

    // ref_gl's end of frame (e7host_gl_swap): timed for the perf log
    void glSwap() {
        // every 8th frame: wait for the GPU first, so the log can tell
        // GPU-bound frames (fill rate) from CPU-bound ones
        if (g_log && (pfPresents & 7) == 7) {
            const qint64 g0 = nsNow();
            glFinish();
            pfGpuNs += nsNow() - g0;
            pfGpuN++;
        }
        const qint64 t0 = nsNow();
        swapBuffers();
        pfSwapNs += nsNow() - t0;
        pfPresents++;
    }

    // called from e7host_present, inside hl_frame
    void present(const unsigned short *px, int w, int h, int stride) {
        const qint64 t0 = nsNow();
        if (!glReady) initGL();
        else if (g_blitStale) restoreBlitState();
        g_blitStale = false;
        glViewport(0, 0, width(), height());
        glDisable(GL_BLEND);
        glBindTexture(GL_TEXTURE_2D, frameTex);
        // GLES2 has no UNPACK_ROW_LENGTH: the buffer is packed (stride == w)
        (void) stride;
        const void *data = px;
        GLenum fmt = GL_LUMINANCE_ALPHA, type = GL_UNSIGNED_BYTE;
        if (cpuBlit) {
            if (rgb.size() < w * h) rgb.resize(w * h);
            const quint16 *lut = cpuLut.constData();
            quint16 *o = rgb.data();
            for (int i = 0, n = w * h; i < n; i++) o[i] = lut[px[i]];
            data = o; fmt = GL_RGB; type = GL_UNSIGNED_SHORT_5_6_5;
        }
        if (w != texW || h != texH) {
            texW = w; texH = h;
            glTexImage2D(GL_TEXTURE_2D, 0, fmt, w, h, 0, fmt, type, data);
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, fmt, type, data);
        }
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        const qint64 t1 = nsNow();
        swapBuffers();
        const qint64 t2 = nsNow();
        pfPresentNs += t1 - t0;
        pfPresents++;
        pfSwapNs += t2 - t1;
        e7vibra_tick();
    }

public slots:
    void startGame() {
        hlLog("Entering game startup");
        if (started) return;
        makeCurrent();
        QStringList cands;
        const QString base = findGameBase(&cands);
        if (base.isEmpty()) {
            e7host_fatal(("Half-Life data not found.\nCopy the valve folder of your Half-Life install to one of:\n" +
                          QStringList(cands.mid(0, 3)).join("\n")).toLocal8Bit().constData());
            return;
        }
        installExtras(base);
        readRenderSize(base);
        if (g_log) {
            QFile::remove(base + "/engine-prev.log");   // the previous run's engine log stays as engine-prev.log
            QFile::rename(base + "/engine.log", base + "/engine-prev.log");
        }
        hlLog("Render size " + QByteArray::number(g_renderW) + "x" + QByteArray::number(g_renderH));
        g_userPath = base.toLocal8Bit();
        // renderer: ref_gles3compat with 16-bit textures, or ref_soft blitted
        // by our shader (chooseRenderer: "soft" in renderer.txt, or after a
        // GL run that did not exit cleanly)
        // -log: the console goes to <base>/engine.log too (missing files)
        g_useGl = chooseRenderer(base);
        hlLog(QByteArray("Renderer ") + (g_useGl ? "gles3compat" : "soft"));
        static char a0[] = "halflife", a1[] = "-game", a2[] = "valve", a3[] = "-ref", a4[] = "soft", a5[] = "-log";
        static char a4gl[] = "gles3compat", a6[] = "-minshaders";
        static char *args[] = { a0, a1, a2, a3, a4, a5, 0, 0, 0, 0 };
        int nargs = 6;
        if (g_useGl) { args[4] = a4gl; args[6] = a6; nargs = 7; }
        if (!g_log) { args[5] = args[nargs - 1]; args[--nargs] = 0; }   // no -log: no engine.log
        // E:/halflife/devlog: developer messages in engine.log (what loads when)
        static char ad0[] = "-dev", ad1[] = "2";
        if (QFile::exists(base + "/devlog")) { args[nargs++] = ad0; args[nargs++] = ad1; }
        hlLog("Initializing engine from " + base.toLocal8Bit());
        started = true;
        if (engineInit(base.toLocal8Bit().constData(), nargs, args) != 0) { started = false; return; }
        gamepad.start();
        timer.start(0);
    }

    void stopGame() {
        gamepad.stop();
        timer.stop();
        if (!started) return;
        started = false;
        g_quitting = true;
        makeCurrent();
        engineQuit();
        for (int i = 0; i < 4 && engineFrame(); i++) { }
        glCleanExit();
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
                case Qt::TouchPointPressed:  e7_touch_down(p.id(), tx(pos.x()), ty(pos.y())); break;
                case Qt::TouchPointMoved:    e7_touch_move(p.id(), tx(pos.x()), ty(pos.y())); break;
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

    // single-touch fallback (EKA2L1); id 15 is the last slot the engine side keeps
    // the engine wants touch positions in render pixels
    int tx(qreal x) const { return !g_useGl && width() > 0 ? int(x * g_renderW / width()) : int(x); }
    int ty(qreal y) const { return !g_useGl && height() > 0 ? int(y * g_renderH / height()) : int(y); }
    void mousePressEvent(QMouseEvent *e)   { if (!touchSeen) e7_touch_down(15, tx(e->x()), ty(e->y())); }
    void mouseMoveEvent(QMouseEvent *e)    { if (!touchSeen) e7_touch_move(15, tx(e->x()), ty(e->y())); }
    void mouseReleaseEvent(QMouseEvent *)  { if (!touchSeen) e7_touch_up(15); }

    // e7input_key: the physical key (key() gives Fn-layer symbols on the
    // E7, K = '+'); typed text for the console follows the same key
    void keyPressEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        const int k = e7input_key(e);
        int ch = 0;
        if (k >= Qt::Key_A && k <= Qt::Key_Z)
            ch = ((e->modifiers() & Qt::ShiftModifier) ? 'A' : 'a') + (k - Qt::Key_A);
        else if (!e->text().isEmpty())
            ch = e->text().at(0).unicode();
        if (!e7_key_event(k, 1, ch)) QGLWidget::keyPressEvent(e);
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        if (!e7_key_event(e7input_key(e), 0, 0)) QGLWidget::keyReleaseEvent(e);
    }

private slots:
    void tick() {
        // first everything waiting, not one event: with the zero timer below
        // the event loop took about one touch event between two frames, so
        // with the move finger down too the look finger got a few updates a
        // second (jerky, late aiming). It stops when nothing is left, or after
        // 4 ms. The guard: a resume in there restarts the timer, and that
        // must not run a frame inside this one.
        static bool draining = false;
        if (draining) return;
        draining = true;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 4);
        draining = false;
        if (!active || !started) return;
#ifdef Q_OS_SYMBIAN
        // keep the screen on and unlocked: there is no touch while the game
        // is played with the keyboard or watched (tram ride)
        {
            static qint64 lastWake = 0;
            const qint64 t = nsNow();
            if (t - lastWake > 3000000000LL) { User::ResetInactivityTime(); lastWake = t; }
        }
#endif
        const qint64 t0 = clock.elapsed();
        const qint64 f0 = nsNow();
        unsigned long long c0[12];
        if (g_log) memcpy(c0, e7_t, sizeof(c0));
        const e7pad_state &pad = gamepad.sample();
        e7_joystick(pad.connected, pad.axes, pad.triggers, pad.buttons);
        const bool aiming = gamepad.aimEngaged(e7_aim_available() && !QApplication::activeModalWidget());
        const QPointF aim = gamepad.aimDelta(aiming);
        const float mouseCountsPerDegree = 1.0f / 0.022f; // Xash's stock m_yaw and m_pitch
        e7_motion_aim(aiming, aim.x() * mouseCountsPerDegree, aim.y() * mouseCountsPerDegree);
        const int alive = engineFrame();
        if (g_log) {
            hitchCheck(f0, c0);
            perfFrame(f0);
        }
        if (g_audio) g_audio->pump();
        glFrameDone();
        if (!alive) {
            started = false;
            glCleanExit();   // the engine quit by itself (menu Quit)
            if (!g_quitting) e7host_quit();
            return;
        }
#ifdef Q_OS_SYMBIAN
        // on the TV the phone screen isn't touched for minutes: keep it (and the mirror) on
        if (g_tv && g_tv->connected() == 1 && t0 - tvAwakeMs > 5000) {
            tvAwakeMs = t0;
            User::ResetInactivityTime();
        }
#endif
        // the engine paces itself (fps_max); give the event loop a turn
        timer.start(0);
    }

private:
    // Xash's own assets (touch button images, fonts, menu art) ship with the
    // app as extras.pk3; the engine mounts every .pk3 in the game folder
    static void installExtras(const QString &base) {
        const QString dst = base + "/valve/extras.pk3";
        QStringList srcs;
        srcs << QDir::fromNativeSeparators(QApplication::applicationDirPath()) + "/extras.pk3"
             << "C:/data/halflife/extras.pk3" << "E:/data/halflife/extras.pk3";
        foreach (const QString &s, srcs) {
            if (!QFile::exists(s)) continue;
            QFileInfo si(s), di(dst);
            if (di.exists() && di.size() == si.size()) return;
            QFile::remove(dst);
            QFile::copy(s, dst);
            return;
        }
    }

    // one line per 5 s in E:\data\GameStartup\HalfLife.txt: engine calls
    // (ticks), frames shown, and where the wall time went
    // GL test cycle, on while E:/halflife/gltest exists: in a level, each
    // setting runs for one 5 s perf window, so one play session shows what
    // makes the VideoCore III slow (the CPU-side work is the same in qemu)
    int glTestPhase = -1;
    void glTestStep() {
        static const char *const steps[][2] = {
            { "base", "r_vbo 1; gl_texturemode GL_LINEAR_MIPMAP_LINEAR; r_drawentities 1; hud_draw 1; touch_enable 1; r_drawworld 1" },
            { "r_vbo 0 (no world VBO)", "r_vbo 0" },
            { "nearest texture filter", "r_vbo 1; gl_texturemode GL_NEAREST_MIPMAP_NEAREST" },
            { "linear, no mip blend", "gl_texturemode GL_LINEAR_MIPMAP_NEAREST" },
            { "no models", "gl_texturemode GL_LINEAR_MIPMAP_LINEAR; r_drawentities 0" },
            { "no HUD", "r_drawentities 1; hud_draw 0" },
            { "no touch buttons", "hud_draw 1; touch_enable 0" },
            { "no world", "touch_enable 1; r_drawworld 0" },
        };
        const int n = int(sizeof(steps) / sizeof(steps[0]));
        if (!g_useGl || !hl_in_level() || !QFile::exists(g_basePath + "/gltest")) {
            if (glTestPhase > 0) hl_command(steps[0][1]);
            glTestPhase = -1;
            return;
        }
        glTestPhase = (glTestPhase + 1) % n;
        hlLog(QByteArray("gltest next window: ") + steps[glTestPhase][0]);
        hl_command(steps[glTestPhase][1]);
    }

    // a slow frame while playing: log what the engine was doing in it
    // (load-time counters of sys_con.c, in ms)
    int hitchLines;
    void hitchCheck(qint64 f0, const unsigned long long *c0) {
        const qint64 ns = nsNow() - f0;
        if (ns < 150000000LL || hitchLines >= 150 || !hl_in_level()) return;
        hitchLines++;
        int d[12];
        for (int i = 0; i < 12; i++) d[i] = int((e7_t[i] - c0[i]) / 1000);
        char line[300];
        snprintf(line, sizeof(line),
                 "hitch %d ms: server %d, 3D %d, 2D %d, sound %d; GL draws %d, file reads %d, writes %d, opens/stats %d, GL uploads %d, allocs %d, sound loads %d, model loads %d",
                 int(ns / 1000000), d[8], d[9], d[10], d[11], d[7], d[0], d[2], d[1], d[3], d[4], d[5], d[6]);
        hlLog(line);
    }

    void perfFrame(qint64 f0) {
        const qint64 now = nsNow();
        const qint64 frameNs = now - f0;
        pfFrameNs += frameNs;
        if (pfLast && now - pfLast > pfMaxGapNs) pfMaxGapNs = now - pfLast;
        pfLast = now;
        pfFrames++;
        if (!pfStart) { pfStart = now; return; }
        const qint64 span = now - pfStart;
        if (span < 5000000000LL) return;
        // integers only: Symbian's printf garbled %f in c2c
        // shares of the 5 s in tenths of a percent; per shown frame in 0.1 ms
        const int shown = pfPresents ? pfPresents : 1;
        const int fps10 = int(qint64(pfPresents) * 10000000000LL / span);
        const int en = int((pfFrameNs - pfPresentNs - pfSwapNs) / shown / 100000);
        const int pr = int(pfPresentNs / shown / 100000), sw = int(pfSwapNs / shown / 100000);
        const int idle = int((span - pfFrameNs) * 1000 / span);
        const int gpu = pfGpuN ? int(pfGpuNs / pfGpuN / 100000) : 0;
        // CPU time in the GL driver's draw calls (gl2_shim), per shown frame
        const int drw = int((e7_t[7] - pfDrawUs0) / shown / 100);
        const int drn = int((e7_n[7] - pfDrawN0) / shown);
        pfDrawUs0 = e7_t[7];
        pfDrawN0 = e7_n[7];
        // where the engine's time went, per shown frame (0.1 ms)
        int ph[4];
        for (int i = 0; i < 4; i++) {
            ph[i] = int((e7_t[8 + i] - pfPhase0[i]) / shown / 100);
            pfPhase0[i] = e7_t[8 + i];
        }
        char line[340];
        snprintf(line, sizeof(line),
                 "perf: %d.%d fps (%d engine ticks), per frame: engine %d.%d ms (server %d.%d, 3D %d.%d, 2D %d.%d, sound %d.%d), GL draws %d.%d (%d), gpu wait %d.%d, upload+draw %d.%d, swap %d.%d; "
                 "outside the engine %d.%d%% of the time, max gap %d ms, %s",
                 fps10 / 10, fps10 % 10, pfFrames, en / 10, en % 10, ph[0] / 10, ph[0] % 10, ph[1] / 10, ph[1] % 10,
                 ph[2] / 10, ph[2] % 10, ph[3] / 10, ph[3] % 10, drw / 10, drw % 10, drn, gpu / 10, gpu % 10, pr / 10, pr % 10, sw / 10, sw % 10,
                 idle / 10, idle % 10, int(pfMaxGapNs / 1000000), g_useGl ? "ref_gl" : cpuBlit ? "ref_soft, CPU blit" : "ref_soft, GPU blit");
        hlLog(line);
        glTestStep();
        pfStart = now;
        pfFrames = pfPresents = 0;
        pfFrameNs = pfPresentNs = pfSwapNs = pfMaxGapNs = pfGpuNs = 0;
        pfGpuN = 0;
    }

    E7Gamepad gamepad;

    void setActive(bool on) {
        if (on == active || !started) { active = on; return; }
        active = on;
        e7_active(on ? 1 : 0);
        if (on) {
            if (g_audio) g_audio->resume();
            timer.start(0);
        } else {
            timer.stop();
            e7vibra_stop();
            e7_touch_all_up();
            if (g_audio) g_audio->suspend();
        }
    }

    static GLuint compile(GLenum type, const char *src) {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, 0);
        glCompileShader(s);
        return s;
    }

    // back to ref_soft after ref_gl had the context: our program, textures and
    // vertex arrays are no longer bound
    void restoreBlitState() {
        glUseProgram(prog);
        bindQuad();
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        GLint n = 8;
        glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &n);
        for (int i = 2; i < n; i++) glDisableVertexAttribArray(i);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, lutTex);
        glActiveTexture(GL_TEXTURE0);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
        texW = texH = 0;   // reallocate the frame texture
    }

    // the screen quad lives in a VBO: client-side vertex arrays are very slow
    // on VideoCore III (c2c)
    void bindQuad() {
        glBindBuffer(GL_ARRAY_BUFFER, quadVbo);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (const void *) 0);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (const void *) 8);
    }

    // Draws all 65536 frame values through the GPU lookup and reads them
    // back: VideoCore III's inexact float maths broke c2c's shader lookups.
    // On any mismatch the frame is converted on the CPU instead.
    void selfTest() {
        QVector<quint8> in(256 * 256 * 2);
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 256; x++) { in[(y * 256 + x) * 2] = quint8(x); in[(y * 256 + x) * 2 + 1] = quint8(y); }
        glBindTexture(GL_TEXTURE_2D, frameTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE_ALPHA, 256, 256, 0, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, in.constData());
        glViewport(0, 0, 256, 256);
        glDisable(GL_BLEND);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        QVector<quint8> out(256 * 256 * 4);
        glReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
        int bad = 0;
        char first[120] = "";
        for (int r = 0; r < 256; r++) {
            const int hi = 255 - r;   // row 0 read back is the bottom: texture row 255
            for (int x = 0; x < 256; x++) {
                const quint8 *o = &out[(r * 256 + x) * 4];
                const unsigned want = cpuLut[hi * 256 + x];
                const unsigned got = (o[0] >> 3) << 11 | (o[1] >> 2) << 5 | (o[2] >> 3);
                if (got == want) continue;
                if (!bad++) snprintf(first, sizeof(first), "first at %02x%02x: want %04x got %04x", hi, x, want, got);
            }
        }
        cpuBlit = bad != 0;
        if (cpuBlit) {
            glDeleteProgram(prog);
            prog = glCreateProgram();
            glAttachShader(prog, compile(GL_VERTEX_SHADER, VS));
            glAttachShader(prog, compile(GL_FRAGMENT_SHADER, FS_PLAIN));
            glBindAttribLocation(prog, 0, "pos");
            glBindAttribLocation(prog, 1, "uv");
            glLinkProgram(prog);
            glUseProgram(prog);
            glUniform1i(glGetUniformLocation(prog, "tex"), 0);
        }
        texW = texH = 0;
        char line[200];
        snprintf(line, sizeof(line), "blit self-test: %d of 65536 colours wrong%s%s -> %s blit",
                 bad, bad ? ", " : "", first, cpuBlit ? "CPU" : "GPU");
        hlLog(line);
    }

    static void setNearest() {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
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
        glUniform1i(glGetUniformLocation(prog, "lut"), 1);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
        // both textures are looked up texel for texel: no filtering
        glGenTextures(1, &lutTex);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, lutTex);
        setNearest();
        cpuLut.resize(256 * 256);
        buildPaletteLut(cpuLut.data());
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 256, 256, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, cpuLut.constData());
        glActiveTexture(GL_TEXTURE0);
        glGenTextures(1, &frameTex);
        glBindTexture(GL_TEXTURE_2D, frameTex);
        setNearest();
        static const GLfloat v[] = { -1, 1, 0, 0,  1, 1, 1, 0,  -1, -1, 0, 1,  1, -1, 1, 1 };
        glGenBuffers(1, &quadVbo);
        glBindBuffer(GL_ARRAY_BUFFER, quadVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(v), v, GL_STATIC_DRAW);
        bindQuad();
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_DITHER);
        selfTest();
        glReady = true;
    }

    QTimer timer;
    QElapsedTimer clock;
    bool started, active, glReady, touchSeen;
    GLuint frameTex;
    int texW, texH;
    GLuint prog;
    GLuint lutTex;
    GLuint quadVbo;
    qint64 tvAwakeMs;
    bool cpuBlit;
    QVector<quint16> cpuLut, rgb;
    qint64 pfStart, pfLast, pfFrameNs, pfPresentNs, pfSwapNs, pfMaxGapNs, pfGpuNs;
    int pfFrames, pfPresents, pfGpuN;
    unsigned long long pfDrawUs0;
    unsigned pfDrawN0;
    unsigned long long pfPhase0[4];

public:
    QElapsedTimer &clk() { return clock; }
};

/* ---------------------------------------------------------------------- */
/* e7_host.h implementation                                                */

extern "C" {

void e7host_get_size(int *w, int *h) {
    if (g_useGl && g_widget) {   // ref_gl draws straight to the screen
        *w = g_widget->width();
        *h = g_widget->height();
        return;
    }
    *w = g_renderW;   // the blit stretches it to the widget
    *h = g_renderH;
}

// ---- GL renderer ----------------------------------------------------------
static const struct { const char *name; void *func; } g_glProcs[] = {
#define E7_GLES2(n) { #n, reinterpret_cast<void *>(&n) },
#include "gles2_procs.h"
};

void *e7host_gl_proc(const char *name) {
    for (size_t i = 0; i < sizeof(g_glProcs) / sizeof(g_glProcs[0]); i++)
        if (!strcmp(g_glProcs[i].name, name)) return g_glProcs[i].func;
    return 0;
}

void e7host_gl_owner(int engine_draws) {
    if (engine_draws) {
        // hand ref_gl the context in its default state
        glUseProgram(0);
        glActiveTexture(GL_TEXTURE0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        g_blitStale = true;
    }
}

int e7host_gl_samples() {
    if (!g_widget || !g_widget->format().sampleBuffers()) return 0;
    return g_widget->format().samples();
}

void e7host_gl_swap() {
    if (!g_widget) return;
    g_widget->glSwap();
    e7vibra_tick();
}

void e7host_present(const unsigned short *pixels, int w, int h, int stride) {
    if (g_widget) g_widget->present(pixels, w, h, stride);
}

const char *e7host_user_path(void) { return g_userPath.constData(); }

void e7host_listdir(const char *path, void (*add)(void *ctx, const char *name), void *ctx)
{
    // the engine chdir()s into the game folder and passes relative paths;
    // that working folder is Open C's, Qt has its own: resolve here
    QString dir = QFile::decodeName(path);
    if (QDir::isRelativePath(dir)) {
        char cwd[512];
        if (getcwd(cwd, sizeof(cwd)))
            dir = QFile::decodeName(cwd) + QLatin1Char('/') + dir;
    }
    const QStringList names = QDir(dir).entryList(
        QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Unsorted);
    foreach (const QString &n, names)
        add(ctx, QFile::encodeName(n).constData());
}

void e7host_fatal(const char *msg) {
    QFile f(QString::fromLocal8Bit(g_userPath.constData()) + "/fatal.txt");
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        f.write(msg);
        f.write("\n");
        f.close();          // before the modal box: it may be the last thing we do
    }
    if (!g_quitting)
        QMessageBox::critical(0, "Half-Life", QString::fromLocal8Bit(msg));
    g_quitting = true;
    QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection);
}

void e7host_quit(void) {
    g_quitting = true;
    QMetaObject::invokeMethod(qApp, "quit", Qt::QueuedConnection);
}

int e7host_audio_open(int rate) {
    if (!g_audio) g_audio = new AudioSink;
    return g_audio->open(rate) ? 1 : 0;
}
void e7host_audio_close(void) { if (g_audio) g_audio->close(); }

void e7host_vibrate(int msec) {
    if (msec <= 0) { e7vibra_stop(); return; }
    e7vibra_pulse(qMin(msec, 1000), 80);
}

void e7host_text_input(int enable) {
    // the E7 has a hardware keyboard; on-screen typing uses the engine's OSK
    (void) enable;
}

} // extern "C"

/* ---------------------------------------------------------------------- */

int main(int argc, char *argv[]) {
#ifdef Q_OS_SYMBIAN
    // keep the previous run's log: a GL run that froze was overwritten by
    // the next (safe-mode) start
    if (QFile::exists("E:/halflife/log")) {
        QFile::remove("E:/data/GameStartup/HalfLife-prev.txt");
        QFile::rename("E:/data/GameStartup/HalfLife.txt", "E:/data/GameStartup/HalfLife-prev.txt");
    }
#endif
    g_log = QFile::exists("E:/halflife/log");
    hlLog("Entered main", QIODevice::Truncate);
    hlLog("Build " __DATE__ " " __TIME__ " (logging off unless E:\\halflife\\log)");
    QApplication app(argc, argv);
    e7brightness_init();        // fixed brightness while in front, Mid (common/e7brightness)
    e7input_allow_parallel();   // several keys at once (common/e7input)
    hlLog("QApplication created");
    GameVolume volume;
    gameVolume = &volume;
    volume.start(QDir::fromNativeSeparators(QApplication::applicationDirPath()) + "/halflife-volume.ini");

    QString dir = QApplication::applicationDirPath();
    QDir().mkpath(dir);
    g_userPath = QDir::fromNativeSeparators(dir).toLocal8Bit();

    QGLFormat fmt;
    fmt.setDepth(true);
    fmt.setDepthBufferSize(16);
    fmt.setAlpha(false);
    fmt.setDoubleBuffer(true);
    fmt.setSwapInterval(0);
    if (const int samples = savedMsaaSamples()) {
        fmt.setSampleBuffers(true);
        fmt.setSamples(samples);
    }

    TvWatch tv;
    g_tv = &tv;
    hlLog("Creating OpenGL widget");
    GameWidget w(fmt);
    g_widget = &w;
    w.clk().start();
    w.showFullScreen();
    if (g_log) GameStartup::window("HalfLife", w);
    w.setFocus();

    QTimer::singleShot(0, &w, SLOT(startGame()));
    QObject::connect(&app, SIGNAL(aboutToQuit()), &w, SLOT(stopGame()));
    const int rc = app.exec();
    w.stopGame();
    g_widget = 0;
    g_tv = 0;
    return rc;
}

#include "main.moc"
