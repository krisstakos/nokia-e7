/*
 * Need For Speed II SE on the Nokia E7: Qt 4.7 frontend.
 *
 * The game (libnfs2se.a: the C++ translation of the PC game, the wrapper's Glide->GLES2
 * layer and e7/sdl_e7.c) runs on its own thread because it blocks in its own message loop.
 * This file owns what must live on the GUI thread:
 *   - the fullscreen QGLWidget; the game thread makes its context current (doneCurrent here
 *     first) and swaps through e7host_gl_swap(), which draws the touch buttons on top;
 *   - input: touch buttons (drive keys + virtual joystick buttons), taps elsewhere (the
 *     wrapper turns a tap into Enter), the QWERTY and soft keys;
 *   - tilt steering with the accelerometer: off / as Left-Right keys / as a joystick axis;
 *   - sound (QAudioOutput fed from the ring in sdl_e7.c), message boxes, vibra, screen-on;
 *   - HDMI: the OS mirrors the screen to the TV; with the cable in, the buttons fade and tilt
 *     steering comes on (e7_hdmi.cpp detects the cable).
 */
#include "../../../../common/gamestartup/gamestartup.h"
#include "../../../../common/gamevolume/gamevolume.h"
#include <QApplication>
#include <QGLWidget>
#include <QTimer>
#include <QElapsedTimer>
#include <QThread>
#include <QHash>
#include <QKeyEvent>
#include <QTouchEvent>
#include <QAtomicInt>
#include <QMutex>
#include <QSemaphore>
#include <QVarLengthArray>
#ifdef Q_OS_SYMBIAN
#include <EGL/egl.h>
#endif
#include <QWaitCondition>
#include "e7brightness.h"
#include "e7pad_game.h"
#include <QMouseEvent>
#include <QMessageBox>
#include <QShortcut>
#include <QDir>
#include <QDateTime>
#include <QFileInfo>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QSettings>
#include <QAudioOutput>
#include <QAudioDeviceInfo>
#include <QIODevice>
#include <QByteArray>
#include <qmath.h>
#include <cstring>
#include <cstdlib>
#include <GLES2/gl2.h>
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#include <hal.h>
#include <sensrvaccelerometersensor.h>
#include <sensrvchannel.h>
#include <sensrvchannelfinder.h>
#include <sensrvdatalistener.h>
#endif

#include "e7_host.h"
#include "e7vibra.h"
#include "e7_hdmi.h"

/* ---------------------------------------------------------------------- */
/* SDL key and scancode numbers (SDL_keycode.h / SDL_scancode.h)           */

enum {
    K_RETURN = 13, K_ESCAPE = 27, K_BACKSPACE = 8, K_TAB = 9, K_SPACE = 32,
    K_RIGHT = 0x4000004F, K_LEFT = 0x40000050, K_DOWN = 0x40000051, K_UP = 0x40000052,
    K_LSHIFT = 0x400000E1, K_LCTRL = 0x400000E0, K_DELETE = 127,
    K_HOME = 0x4000004A, K_END = 0x4000004D, K_PAGEUP = 0x4000004B, K_PAGEDOWN = 0x4000004E,
    S_RETURN = 40, S_ESCAPE = 41, S_BACKSPACE = 42, S_TAB = 43, S_SPACE = 44,
    S_RIGHT = 79, S_LEFT = 80, S_DOWN = 81, S_UP = 82, S_LSHIFT = 225, S_LCTRL = 224
};

// Qt key -> SDL sym + scancode; false if the game has no use for it
static bool mapKey(int qk, int &sym, int &sc) {
    if (qk >= Qt::Key_A && qk <= Qt::Key_Z) { sym = 'a' + (qk - Qt::Key_A); sc = 4 + (qk - Qt::Key_A); return true; }
    if (qk >= Qt::Key_1 && qk <= Qt::Key_9) { sym = '1' + (qk - Qt::Key_1); sc = 30 + (qk - Qt::Key_1); return true; }
    if (qk == Qt::Key_0) { sym = '0'; sc = 39; return true; }
    switch (qk) {
    case Qt::Key_Return: case Qt::Key_Enter: sym = K_RETURN; sc = S_RETURN; return true;
    case Qt::Key_Escape: case Qt::Key_Context1: case Qt::Key_Context2: case Qt::Key_Menu:
    case Qt::Key_Back: case Qt::Key_Cancel:
        sym = K_ESCAPE; sc = S_ESCAPE; return true;
    case Qt::Key_Backspace: sym = K_BACKSPACE; sc = S_BACKSPACE; return true;
    case Qt::Key_Tab: sym = K_TAB; sc = S_TAB; return true;
    case Qt::Key_Space: sym = K_SPACE; sc = S_SPACE; return true;
    case Qt::Key_Up: sym = K_UP; sc = S_UP; return true;
    case Qt::Key_Down: sym = K_DOWN; sc = S_DOWN; return true;
    case Qt::Key_Left: sym = K_LEFT; sc = S_LEFT; return true;
    case Qt::Key_Right: sym = K_RIGHT; sc = S_RIGHT; return true;
    case Qt::Key_Shift: sym = K_LSHIFT; sc = S_LSHIFT; return true;
    case Qt::Key_Control: sym = K_LCTRL; sc = S_LCTRL; return true;
    case Qt::Key_Delete: sym = K_DELETE; sc = 76; return true;
    case Qt::Key_Home: sym = K_HOME; sc = 74; return true;
    case Qt::Key_End: sym = K_END; sc = 77; return true;
    case Qt::Key_PageUp: sym = K_PAGEUP; sc = 75; return true;
    case Qt::Key_PageDown: sym = K_PAGEDOWN; sc = 78; return true;
    case Qt::Key_Minus: sym = '-'; sc = 45; return true;
    case Qt::Key_Equal: sym = '='; sc = 46; return true;
    case Qt::Key_Period: sym = '.'; sc = 55; return true;
    case Qt::Key_Comma: sym = ','; sc = 54; return true;
    }
    return false;
}

/* ---------------------------------------------------------------------- */
/* paths, logging                                                          */

static QByteArray g_userPath;
static QString g_cfgFile;

static void brightnessLog(const char *line) {
    GameStartup::write("NFSIISE", line);
}

static void appendFile(const QString &name, const QString &text) {
    QFile f(QString::fromLocal8Bit(g_userPath.constData()) + "/" + name);
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        f.write((text + "\n").toLocal8Bit());
}

static void keepScreenOn() {
#ifdef Q_OS_SYMBIAN
    User::ResetInactivityTime();
#endif
}

static const int kExitTimeoutMs = 3000;

#ifdef Q_OS_SYMBIAN
static TInt exitWatchdog(TAny *) {
    User::After(kExitTimeoutMs * 1000);
    RProcess().Kill(KErrCancel);
    return KErrCancel;
}
#endif

// Sample startup from a separate thread so a blocked GUI or swap can be seen
// without writing to storage from the frame or audio callbacks.
namespace StartupTrace {
enum GuiPhase { BetweenTicks, PumpingAudio, CheckingAccessories, UpdatingInput };
enum RenderPhase { BetweenFrames, DrawingOverlay, SwappingBuffers };
enum AudioPhase { AudioOff, FindingDevice, CheckingFormat, CreatingOutput, StartingOutput,
                  AudioRunning, AudioFailed };
static QAtomicInt guiPhase(BetweenTicks), renderPhase(BetweenFrames);
static QAtomicInt audioPhase(AudioOff);
static QAtomicInt ticksCompleted(0), framesPresented(0);
static QAtomicInt overlayTimeMs(0), swapTimeMs(0);
static int profileHz;

#ifdef Q_OS_SYMBIAN
static TInt profileCountsUp = 1;
static QAtomicInt foreground(1), graphicsStalled(0), stallEndedMs(0);

// The game thread, for its exit reason and registers when graphics stall: a crashed game thread
// looks like a hung swap (the GUI thread goes on)
static RThread gameThread;
static bool gameThreadOpen;
static QByteArray gameThreadReport()
{
    if (!gameThreadOpen) return "game thread handle unavailable";
    QByteArray r;
    const TExitType type = gameThread.ExitType();
    if (type == EExitPending) r = "game thread alive";
    else {
        const TExitCategoryName cat = gameThread.ExitCategory();
        r = "game thread DIED: " + QByteArray(type == EExitPanic ? "panic " : type == EExitKill ? "kill " : "terminate ")
            + QString::fromUtf16(cat.Ptr(), cat.Length()).toLatin1() + " " + QByteArray::number(gameThread.ExitReason());
    }
    TUint32 regs[32];
    memset(regs, 0, sizeof regs);
    TPtr8 p((TUint8 *)regs, sizeof regs);
    gameThread.Context(p);
    r += ", context " + QByteArray::number(p.Length()) + " bytes";
    if (p.Length() >= 16 * 4)
        r += ": pc " + QByteArray::number(uint(regs[15]), 16) + " lr " + QByteArray::number(uint(regs[14]), 16)
            + " sp " + QByteArray::number(uint(regs[13]), 16) + " r0 " + QByteArray::number(uint(regs[0]), 16);
    TModuleMemoryInfo mi;
    if (RProcess().GetMemoryInfo(mi) == KErrNone)
        r += ", code base " + QByteArray::number(quint32(mi.iCodeBase), 16)
            + " size " + QByteArray::number(quint32(mi.iCodeSize), 16);
    return r;
}

// where the system libraries sit, to place a crash address (one function from each)
static QByteArray moduleAddresses()
{
    return "modules: QtCore " + QByteArray::number(quintptr(&qVersion), 16)
        + " QtGui " + QByteArray::number(quintptr(&QApplication::style), 16)
        + " QtOpenGL " + QByteArray::number(quintptr(&QGLContext::currentContext), 16)
        + " libEGL " + QByteArray::number(quintptr(&eglSwapBuffers), 16)
        + " libGLESv2 " + QByteArray::number(quintptr(&glDrawArrays), 16)
        + " euser " + QByteArray::number(quintptr(&User::After), 16)
        + " exe " + QByteArray::number(quintptr(&gameThreadReport), 16);
}

static TInt graphicsWatchdog(TAny *) {
    const int pollMs = 250;
    // 15 s (2 s until 4.7.65): a swap after a touch stalls; is it stuck or only slow?
    const int timeoutMs = 15000;
    unsigned previous = 0;
    int stalledMs = 0;
    for (;;) {
        User::After(pollMs * 1000);
        const unsigned progress = e7_graphics_progress();
        if (foreground.fetchAndAddAcquire(0) && (progress & 1u) && progress == previous)
            stalledMs += pollMs;
        else {
            if (stalledMs >= 1000) stallEndedMs.fetchAndStoreRelease(stalledMs);
            stalledMs = 0;
        }
        previous = progress;

        // The sampler can record the stalled graphics call. Closing the process never waits for it.
        graphicsStalled.fetchAndStoreRelease(stalledMs >= 1250);
        if (stalledMs >= timeoutMs && e7_graphics_progress() == progress
            && foreground.fetchAndAddAcquire(0)) {
            RProcess().Kill(KErrTimedOut);
            return KErrTimedOut;
        }
    }
}
#endif

#ifdef Q_OS_SYMBIAN
// Every thread on the phone (ours, the window server, the graphics driver's, the kernel's idle
// "Null" thread) with its CPU time since the last call: where the frame's CPU time really goes.
// Returns the busiest few as "name ms/s".
struct ThreadUse { qint64 us; QByteArray name; };
static QByteArray threadCpuReport(QHash<quint64, qint64> &last, qint64 intervalMs) {
    typedef ThreadUse Use;
    QList<Use> uses;
    QHash<quint64, qint64> now;
    qint64 idleUs = -1, totalUs = 0;
    TFindThread finder(_L("*"));
    TFullName name;
    while (finder.Next(name) == KErrNone) {
        RThread t;
        if (t.Open(finder) != KErrNone) continue;
        TTimeIntervalMicroSeconds cpu;
        const TInt err = t.GetCpuTime(cpu);
        const quint64 id = t.Id().Id();
        t.Close();
        if (err != KErrNone) {
            if (err == KErrNotSupported) return ", thread cpu: not supported";
            continue;
        }
        const qint64 us = cpu.Int64();
        now.insert(id, us);
        if (!last.contains(id)) continue;
        const qint64 used = us - last.value(id);
        if (used <= 0) continue;
        const TPtr8 narrow = name.Collapse();
        const QByteArray full((const char *)narrow.Ptr(), narrow.Length());
        if (full.endsWith("::Null")) { idleUs = used; continue; }
        totalUs += used;
        Use u;
        u.us = used;
        u.name = full;
        uses.append(u);
    }
    last = now;
    if (uses.isEmpty() || intervalMs <= 0) return QByteArray();
    // the busiest first (a few hundred threads: a plain selection of the top 7 is enough)
    QByteArray out = ", cpu_ms/s: busy " + QByteArray::number(totalUs / intervalMs)
        + (idleUs >= 0 ? ", idle " + QByteArray::number(idleUs / intervalMs) : QByteArray());
    for (int n = 0; n < 7 && !uses.isEmpty(); ++n) {
        int best = 0;
        for (int i = 1; i < uses.size(); ++i)
            if (uses[i].us > uses[best].us) best = i;
        const Use u = uses.takeAt(best);
        if (u.us * 100 < intervalMs * 1000) break;   // under 10 ms/s
        // "process[uid]0001::thread": keep the process name and the thread name
        QByteArray shortName = u.name;
        const int bracket = shortName.indexOf('[');
        const int colons = shortName.indexOf("::");
        if (bracket > 0 && colons > bracket)
            shortName = shortName.left(bracket) + shortName.mid(colons);
        out += ", " + shortName + " " + QByteArray::number(u.us / intervalMs);
    }
    return out;
}
#endif

// The last GUI-side events (touches, window events) and the GUI tick time, written out when the
// graphics watchdog fires: what was going on when a swap hung
static QMutex g_trailLock;
static QByteArray g_trail[16];
static int g_trailNext;
static QElapsedTimer g_trailClock;
static QAtomicInt g_guiTickMs(0);
static void trail(const QByteArray &what)
{
    QMutexLocker l(&g_trailLock);
    if (!g_trailClock.isValid()) g_trailClock.start();
    g_trail[g_trailNext] = QByteArray::number(g_trailClock.elapsed()) + " ms " + what;
    g_trailNext = (g_trailNext + 1) % 16;
}
static void guiTicked()
{
    if (!g_trailClock.isValid()) { QMutexLocker l(&g_trailLock); if (!g_trailClock.isValid()) g_trailClock.start(); }
    g_guiTickMs.fetchAndStoreRelease(int(g_trailClock.elapsed()));
}
static void writeTrail()
{
    QMutexLocker l(&g_trailLock);
    if (!g_trailClock.isValid()) return;
    GameStartup::write("NFSIISE", "Now " + QByteArray::number(g_trailClock.elapsed())
                       + " ms, last GUI tick at " + QByteArray::number(g_guiTickMs.fetchAndAddAcquire(0))
                       + " ms; last events:");
    for (int i = 0; i < 16; ++i) {
        const QByteArray &t = g_trail[(g_trailNext + i) % 16];
        if (!t.isEmpty()) GameStartup::write("NFSIISE", "  " + t);
    }
}

// GPU memory from EGL_NOK_resource_profiling (game thread, every 30 frames): -1 unknown
static QAtomicInt g_gpuTotalKB(-1), g_gpuUsedKB(-1), g_gpuOwnKB(-1), g_gpuPeakKB(0);
static void sampleGpuMemory()
{
#ifdef Q_OS_SYMBIAN
    typedef EGLBoolean (*Query)(EGLDisplay, EGLint, EGLint *, EGLint, EGLint *);
    static Query query = 0;
    static bool looked = false;
    if (!looked) {
        looked = true;
        query = (Query)eglGetProcAddress("eglQueryProfilingDataNOK");
        GameStartup::write("NFSIISE", query ? "GPU memory profiling available" : "GPU memory profiling unavailable");
    }
    if (!query) return;
    const EGLDisplay dpy = eglGetCurrentDisplay();
    EGLint count = 0;
    if (!query(dpy, 0x0001 | 0x0002, 0, 0, &count) || count <= 0) return;   // global + memory
    QVarLengthArray<EGLint, 64> d(count);
    if (!query(dpy, 0x0001 | 0x0002, d.data(), count, &count)) return;
    const qint64 me = RProcess().Id().Id();
    qint64 pid = -1, own = 0;
    for (int i = 0; i < count; ) {
        const EGLint tag = d[i];
        if (tag == 0x3070 && i + 1 < count) { g_gpuTotalKB.fetchAndStoreRelease(d[i + 1] >> 10); i += 2; }
        else if (tag == 0x3071 && i + 1 < count) {
            const int kb = d[i + 1] >> 10;
            g_gpuUsedKB.fetchAndStoreRelease(kb);
            if (kb > g_gpuPeakKB.fetchAndAddAcquire(0)) g_gpuPeakKB.fetchAndStoreRelease(kb);
            i += 2;
        }
        else if (tag == 0x3072 && i + 2 < count) { pid = (qint64(quint32(d[i + 2])) << 32) | quint32(d[i + 1]); i += 3; }
        else if ((tag == 0x3073 || tag == 0x3074) && i + 1 < count) { if (pid == me) own += d[i + 1]; i += 2; }
        else ++i;
    }
    g_gpuOwnKB.fetchAndStoreRelease(int(own >> 10));
#endif
}

class Sampler : public QThread {
public:
    Sampler() : stopping(0) {}
    ~Sampler() {
        stopping.fetchAndStoreRelease(1);
        wait();
    }

protected:
    void run() {
        const char *gui[] = { "between ticks", "audio pump", "accessories", "input" };
        const char *render[] = { "between frames", "overlay", "buffer swap" };
        const char *audio[] = { "off", "find device", "check format", "create output",
                                "start output", "running", "failed" };
        QElapsedTimer clock;
        clock.start();
        qint64 lastMs = 0;
        int lastFrames = framesPresented.fetchAndAddAcquire(0);
        int lastOverlayMs = overlayTimeMs.fetchAndAddAcquire(0);
        int lastSwapMs = swapTimeMs.fetchAndAddAcquire(0);
        E7RenderStats lastRender;
        e7_render_stats(&lastRender);
        E7ProfileTimes lastProfile[E7ProfileCount];
        e7_render_profile(lastProfile);
        const char *profileNames[] = { "grDrawTriangle setup", "glDrawArrays",
                                       "game texture binding", "texture upload" };
        GameStartup::write("NFSIISE-profile",
                           profileHz > 0 ? "Sampled one call in 47. Values are mean elapsed microseconds per call."
                                         : "Hardware performance counter unavailable",
                           QIODevice::Truncate);
        GameStartup::write("NFSIISE-fps", "Completed swaps per second, sampled every 2 seconds",
                           QIODevice::Truncate);
#ifdef Q_OS_SYMBIAN
        bool reportedStall = false;
        QHash<quint64, qint64> threadCpu;
        threadCpuReport(threadCpu, 0);
#endif
        for (int sample = 1; ; ++sample) {
            msleep(500);
            if (stopping.fetchAndAddAcquire(0)) break;
            const qint64 nowMs = e7pad::elapsedMilliseconds(clock.elapsed());
            const int frames = framesPresented.fetchAndAddAcquire(0);
#ifdef Q_OS_SYMBIAN
            const bool stalled = graphicsStalled.fetchAndAddAcquire(0);
            static QHash<quint64, qint64> stallCpu;
            static int stallSamples;
            if (stalled && !reportedStall) {
                GameStartup::write("NFSIISE", QByteArray("Graphics watchdog armed during ")
                                   + render[renderPhase.fetchAndAddAcquire(0)]);
                writeTrail();
                GameStartup::write("NFSIISE", gameThreadReport());
                GameStartup::write("NFSIISE", moduleAddresses());
                stallCpu.clear();
                threadCpuReport(stallCpu, 0);
                stallSamples = 0;
            } else if (stalled && (++stallSamples == 2 || stallSamples == 12)) {
                // which threads run while the swap waits (window server, graphics driver?)
                GameStartup::write("NFSIISE", "While stalled" + threadCpuReport(stallCpu, stallSamples == 2 ? 1000 : 5000));
                GameStartup::write("NFSIISE", gameThreadReport());
            }
            reportedStall = stalled;
            if (const int ended = stallEndedMs.fetchAndStoreRelease(0))
                GameStartup::write("NFSIISE", "Graphics stall ended after " + QByteArray::number(ended) + " ms");
#endif
            if (nowMs - lastMs >= 2000) {
                const int presented = frames - lastFrames;
                const int overlayMs = overlayTimeMs.fetchAndAddAcquire(0);
                const int swapMs = swapTimeMs.fetchAndAddAcquire(0);
                E7RenderStats stats;
                e7_render_stats(&stats);
                // where a frame went: the game thread's time in the GL draws (GPU waits show up
                // here), the copy to the screen, uploads, overlay+swap; the rest is CPU work
                QByteArray glTiming;
                if (presented > 0 && profileHz > 0) {
                    const double perFrame = 1000.0 / profileHz / presented;
                    const double drawMs = (stats.drawTicks - lastRender.drawTicks) * perFrame;
                    const double blitMs = (stats.blitTicks - lastRender.blitTicks) * perFrame;
                    const double uploadMs = (stats.uploadTicks - lastRender.uploadTicks) * perFrame;
                    const double frameMs = double(nowMs - lastMs) / presented;
                    const double swapAll = double(swapMs - lastSwapMs + overlayMs - lastOverlayMs) / presented;
                    glTiming = ", frame_ms=" + QByteArray::number(frameMs, 'f', 1)
                        + " (draws " + QByteArray::number(drawMs, 'f', 1)
                        + ", screen copy " + QByteArray::number(blitMs, 'f', 1)
                        + ", uploads " + QByteArray::number(uploadMs, 'f', 1)
                        + ", overlay+swap " + QByteArray::number(swapAll, 'f', 1)
                        + ", cpu rest " + QByteArray::number(frameMs - drawMs - blitMs - uploadMs - swapAll, 'f', 1) + ")";
                    const unsigned probes = stats.finishCount - lastRender.finishCount;
                    if (probes > 0)
                        glTiming += ", gpu_behind_ms=" + QByteArray::number(
                            (stats.finishTicks - lastRender.finishTicks) * 1000.0 / profileHz / probes, 'f', 1);
                }
                QByteArray state;
#ifdef Q_OS_SYMBIAN
                state = foreground.fetchAndAddAcquire(0) ? ", foreground" : ", background";
                if (graphicsStalled.fetchAndAddAcquire(0)) state += ", graphics stalled";
#endif
                QByteArray timing;
                if (presented > 0) {
                    timing = ", overlay_ms/frame="
                        + QByteArray::number(double(overlayMs - lastOverlayMs) / presented, 'f', 1)
                        + ", swap_ms/frame="
                        + QByteArray::number(double(swapMs - lastSwapMs) / presented, 'f', 1);
                }
                GameStartup::write("NFSIISE-fps",
                    QByteArray("+") + QByteArray::number(nowMs) + " ms: fps="
                    + QByteArray::number(presented * 1000.0 / (nowMs - lastMs), 'f', 1)
                    + ", frames=" + QByteArray::number(presented)
                    + ", interval_ms=" + QByteArray::number(nowMs - lastMs)
                    + ", res=" + QByteArray::number(stats.width) + "x" + QByteArray::number(stats.height)
                    + ", draws=" + QByteArray::number(stats.draws - lastRender.draws)
                    + ", uploads=" + QByteArray::number(stats.uploads - lastRender.uploads)
                    + " (palette " + QByteArray::number(stats.paletteUploads - lastRender.paletteUploads) + ")"
                    + ", pages=" + QByteArray::number(stats.pages)
                    + " (uploads " + QByteArray::number(stats.pageUploads - lastRender.pageUploads) + ")"
                    + ", own_textures_kb=" + QByteArray::number(stats.textureKB)
                    + ", gpu_mem_kb=" + QByteArray::number(g_gpuUsedKB.fetchAndAddAcquire(0))
                    + "/" + QByteArray::number(g_gpuTotalKB.fetchAndAddAcquire(0))
                    + " (peak " + QByteArray::number(g_gpuPeakKB.fetchAndAddAcquire(0))
                    + ", ours " + QByteArray::number(g_gpuOwnKB.fetchAndAddAcquire(0)) + ")"
                    + ", gamma=" + QByteArray::number(stats.gamma100 / 100.0, 'f', 2)
                    + glTiming
#ifdef Q_OS_SYMBIAN
                    + threadCpuReport(threadCpu, nowMs - lastMs)
#endif
                    + ", texture_slots=" + QByteArray::number(stats.textureSlots)
                    + timing
                    + state + ", render=" + render[renderPhase.fetchAndAddAcquire(0)]);
                if (profileHz > 0) {
                    E7ProfileTimes profile[E7ProfileCount];
                    e7_render_profile(profile);
                    QByteArray entry = "+" + QByteArray::number(nowMs) + " ms";
                    bool any = false;
                    for (int i = 0; i < E7ProfileCount; ++i) {
                        const unsigned samples = profile[i].samples - lastProfile[i].samples;
                        if (samples != 0) {
                            const unsigned ticks = profile[i].ticks - lastProfile[i].ticks;
                            entry += ", " + QByteArray(profileNames[i]) + "="
                                + QByteArray::number(1e6 * ticks / profileHz / samples, 'f', 1)
                                + " us (" + QByteArray::number(samples) + ")";
                            lastProfile[i] = profile[i];
                            any = true;
                        }
                    }
                    if (any) GameStartup::write("NFSIISE-profile", entry);
                }
                lastMs = nowMs;
                lastFrames = frames;
                lastOverlayMs = overlayMs;
                lastSwapMs = swapMs;
                lastRender = stats;
            }
            if (sample > 20) continue;
            QByteArray recovery;
#ifdef Q_OS_SYMBIAN
            if (graphicsStalled.fetchAndAddAcquire(0))
                recovery = ", rendering stalled; automatic exit armed";
#endif
            GameStartup::write("NFSIISE",
                QByteArray("Startup +") + QByteArray::number(nowMs) + " ms: ticks="
                + QByteArray::number(ticksCompleted.fetchAndAddAcquire(0))
                + " (" + gui[guiPhase.fetchAndAddAcquire(0)] + "), frames="
                + QByteArray::number(frames)
                + " (" + render[renderPhase.fetchAndAddAcquire(0)] + "), audio="
                + audio[audioPhase.fetchAndAddAcquire(0)] + recovery);
        }
    }

private:
    QAtomicInt stopping;
};
}

/* ---------------------------------------------------------------------- */
/* audio: the ring in sdl_e7.c is pulled and fed to QAudioOutput           */

// The game requests a sink after starting its mixer. Only the GUI uses QAudioOutput.
static QAtomicInt requestedAudioRate(0);

class AudioSink {
public:
    explicit AudioSink(const QString &settingsFile)
        : out(0), dev(0), inRate(22050), outRate(22050),
          requestedRate(0), updating(false), phase(0) {
        volume.start(settingsFile);
    }

    void update(bool active) {
        if (updating) return;
        const int rate = requestedAudioRate.fetchAndAddAcquire(0);
        if (rate != requestedRate) {
            updating = true;
            requestedRate = rate;
            close();
            if (rate) {
                bool opened = false;
                GameStartup::write("NFSIISE", "Mixer ready. Opening audio at "
                                   + QByteArray::number(rate) + " Hz");
#ifdef Q_OS_SYMBIAN
                TRAPD(error, opened = open(rate));
                if (error != KErrNone) {
                    GameStartup::write("NFSIISE", "Audio output error " + QByteArray::number(error));
                    close();
                }
#else
                opened = open(rate);
#endif
                StartupTrace::audioPhase.fetchAndStoreRelease(
                    opened ? StartupTrace::AudioRunning : StartupTrace::AudioFailed);
                GameStartup::write("NFSIISE", opened ? "Audio output started" : "Audio output failed");
                if (opened && !active) out->suspend();
            } else {
                StartupTrace::audioPhase.fetchAndStoreRelease(StartupTrace::AudioOff);
            }
            updating = false;
        }
        pump();
    }

    void suspend() { if (dev && !updating) out->suspend(); }
    void resume() { if (dev && !updating) out->resume(); }
    void close() {
        dev = 0;
        if (out) {
            QAudioOutput *output = out;
            out = 0;
            output->stop();
            delete output;
        }
    }

private:
    bool open(int rate) {
        QAudioFormat fmt;
        fmt.setFrequency(rate);
        fmt.setChannels(2);
        fmt.setSampleSize(16);
        fmt.setCodec("audio/pcm");
        fmt.setByteOrder(QAudioFormat::LittleEndian);
        fmt.setSampleType(QAudioFormat::SignedInt);
        StartupTrace::audioPhase.fetchAndStoreRelease(StartupTrace::FindingDevice);
        QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
        StartupTrace::audioPhase.fetchAndStoreRelease(StartupTrace::CheckingFormat);
        if (!info.isFormatSupported(fmt)) {
            fmt.setFrequency(48000);                 // DevSound always does 48k / 44.1k
            if (!info.isFormatSupported(fmt)) fmt = info.nearestFormat(fmt);
        }
        inRate = rate;
        outRate = fmt.frequency();
        StartupTrace::audioPhase.fetchAndStoreRelease(StartupTrace::CreatingOutput);
        out = new QAudioOutput(info, fmt);
        out->setBufferSize(outRate * 4 / 8);         // ~125 ms
        StartupTrace::audioPhase.fetchAndStoreRelease(StartupTrace::StartingOutput);
        dev = out->start();
        if (!dev) { delete out; out = 0; return false; }
        phase = 0;
        return true;
    }

    // top the device buffer up from the game's ring
    void pump() {
        if (!dev) return;
        const int freeOut = out->bytesFree() & ~3;
        if (freeOut < 512) return;
        if (outRate == inRate) {
            buf.resize(freeOut);
            const int n = e7_audio_pull(buf.data(), freeOut);
            if (n > 0) volume.write(dev, buf.constData(), n);
            return;
        }
        const int frames = freeOut / 4;
        int inFrames = int(frames * double(inRate) / outRate) + 2;
        buf.resize(inFrames * 4);
        inFrames = e7_audio_pull(buf.data(), inFrames * 4) / 4;
        if (inFrames < 2) return;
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
        if (n > 0) volume.write(dev, res.constData(), n * 4);
    }

    QAudioOutput *out;
    QIODevice *dev;
    int inRate, outRate, requestedRate;
    bool updating;
    double phase;
    GameVolume volume;
    QByteArray buf, res;
};

/* ---------------------------------------------------------------------- */
/* touch buttons                                                           */

enum Action { A_KEY, A_TILT, A_CALIB, A_WIDE, A_EXIT, A_PADSET };
enum Icon { I_GAS, I_BRAKE, I_LEFT, I_RIGHT, I_MENU, I_OK, I_TILT, I_CENTER, I_WIDE, I_CAM, I_GEARUP,
            I_GEARDOWN, I_HAND, I_EXIT, I_PAD };

extern "C" int32_t wideScreen;   // src/Wrapper.c: show races 16:9 (OpenGL2.c, e7_wide_wrap)
enum TiltMode { TILT_OFF, TILT_KEYS, TILT_PAD, TILT_MODES };

struct Button {
    const char *id;
    QRect r;                 // logical 640x360
    Action act;
    int sym, sc;             // key it presses
    int joyBit;              // joystick button bit, -1 none
    Icon icon;
    int states;              // images per button: tilt shows its mode, MENU pause/back, wide 4:3/16:9
    int show;                // 0 always, 1 only while tilt is off, 2 only while tilt is on
    bool round;
};

static const Button BTNS[] = {
    { "gas",   QRect(516, 238, 114, 114), A_KEY, K_UP,    S_UP,    0, I_GAS,      1, 0, true },
    { "brake", QRect(396, 262, 108,  90), A_KEY, K_DOWN,  S_DOWN,  1, I_BRAKE,    1, 0, true },
    { "left",  QRect( 10, 262, 100,  90), A_KEY, K_LEFT,  S_LEFT, -1, I_LEFT,     1, 1, true },
    { "right", QRect(118, 262, 100,  90), A_KEY, K_RIGHT, S_RIGHT,-1, I_RIGHT,    1, 1, true },
    { "esc",   QRect( 10,   8,  60,  40), A_KEY, K_ESCAPE,S_ESCAPE,-1,I_MENU,     2, 0, false },
    { "ok",    QRect( 78,   8,  60,  40), A_KEY, K_RETURN,S_RETURN,-1,I_OK,       1, 0, false },
    { "tilt",  QRect(146,   8,  60,  40), A_TILT, 0,      0,      -1, I_TILT,     3, 0, false },
    { "wide",  QRect(214,   8,  60,  40), A_WIDE, 0,      0,      -1, I_WIDE,     2, 0, false },
    { "cal",   QRect( 78,   8,  60,  40), A_CALIB, 0,     0,      -1, I_CENTER,   1, 2, false },
    { "cam",   QRect(570,   8,  60,  40), A_KEY, 'c',     6,       5, I_CAM,      1, 0, false },
    { "up",    QRect(570,  56,  60,  44), A_KEY, 'a',     4,       2, I_GEARUP,   1, 0, false },
    { "down",  QRect(570, 104,  60,  44), A_KEY, 'z',     29,      3, I_GEARDOWN, 1, 0, false },
    { "hb",    QRect(570, 152,  60,  44), A_KEY, K_SPACE, S_SPACE, 4, I_HAND,     1, 0, false },
    // OK for the pause menu (no mouse there), out of the HUD's way
    { "ok2",   QRect(570, 200,  60,  34), A_KEY, K_RETURN,S_RETURN,-1,I_OK,       1, 0, false },
    { "exit",  QRect(498,   8,  60,  40), A_EXIT, 0,      0,      -1,I_EXIT,      1, 0, false },
    // the controller settings (as Select on the pad); menus only
    { "pad",   QRect(282,   8,  60,  40), A_PADSET, 0,    0,      -1,I_PAD,       1, 0, false },
};
static const int NBTN = int(sizeof(BTNS) / sizeof(BTNS[0]));

// 'a' and 'z' sc: letters are 4 + index
static int scanOf(const Button &b) {
    if (b.sym >= 'a' && b.sym <= 'z') return 4 + (b.sym - 'a');
    return b.sc;
}

/* the button icons, drawn white into box b; s is the button's state */
static void drawIcon(QPainter &p, Icon icon, int s, const QRectF &b)
{
    const qreal u = qMin(b.width(), b.height());
    const QPointF c = b.center();
    const qreal lw = qMax(qreal(2), u / 14);
    QPen pen(Qt::white, lw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    #define PT(ax, ay) QPointF(c.x() + (ax) * u, c.y() + (ay) * u)
    switch (icon) {
    case I_PAD: {
        // a gamepad: body, d-pad cross and two buttons
        p.drawRoundedRect(QRectF(PT(-0.40, -0.20), PT(0.40, 0.22)), u * 0.12, u * 0.12);
        p.drawLine(PT(-0.28, 0), PT(-0.12, 0));
        p.drawLine(PT(-0.20, -0.08), PT(-0.20, 0.08));
        p.setBrush(Qt::white);
        p.drawEllipse(PT(0.14, 0.04), u * 0.04, u * 0.04);
        p.drawEllipse(PT(0.26, -0.06), u * 0.04, u * 0.04);
        break;
    }
    case I_EXIT: {
        QFont font = p.font();
        font.setPixelSize(16);
        font.setBold(true);
        p.setFont(font);
        p.drawText(b, Qt::AlignCenter, "Exit");
        break;
    }
    case I_GAS: case I_BRAKE: {
        // a pedal with grip ribs: tall and narrow for gas, wide for brake
        const qreal w = icon == I_GAS ? 0.30 : 0.50, h = icon == I_GAS ? 0.52 : 0.40;
        const QRectF r(PT(-w / 2, -h / 2), PT(w / 2, h / 2));
        p.drawRoundedRect(r, u * 0.06, u * 0.06);
        const int n = icon == I_GAS ? 4 : 3;
        for (int i = 1; i <= n; i++) {
            const qreal y = -h / 2 + h * i / (n + 1);
            p.drawLine(PT(-w / 2 + 0.07, y), PT(w / 2 - 0.07, y));
        }
        break;
    }
    case I_LEFT: case I_RIGHT: {
        const qreal d = icon == I_LEFT ? -1 : 1;
        QPolygonF t; t << PT(d * 0.24, 0) << PT(-d * 0.16, -0.24) << PT(-d * 0.16, 0.24);
        p.setBrush(Qt::white);
        p.drawPolygon(t);
        break;
    }
    case I_MENU:
        if (s == 0) {                    // in a race: pause
            p.setBrush(Qt::white);
            p.drawRect(QRectF(PT(-0.20, -0.24), PT(-0.06, 0.24)));
            p.drawRect(QRectF(PT(0.06, -0.24), PT(0.20, 0.24)));
        } else {                         // in the menus: back
            QPainterPath a;
            a.moveTo(PT(0.30, 0.22));
            a.cubicTo(PT(0.30, -0.10), PT(0.10, -0.12), PT(-0.22, -0.12));
            p.drawPath(a);
            QPolygonF h; h << PT(-0.32, -0.12) << PT(-0.12, -0.30) << PT(-0.12, 0.06);
            p.setBrush(Qt::white);
            p.drawPolygon(h);
        }
        break;
    case I_OK: {
        QPolygonF v; v << PT(-0.26, 0.0) << PT(-0.08, 0.20) << PT(0.28, -0.22);
        pen.setWidthF(lw * 1.6); p.setPen(pen);
        p.drawPolyline(v);
        break;
    }
    case I_TILT: {
        // a phone held sideways, with what tilting does: nothing / arrow keys / analog wheel
        p.save();
        p.translate(c - QPointF(0, u * 0.02));
        p.rotate(s == 0 ? 0 : -14);
        p.drawRoundedRect(QRectF(-u * 0.30, -u * 0.17, u * 0.60, u * 0.34), u * 0.06, u * 0.06);
        p.restore();
        if (s == 0) {
            pen.setWidthF(lw * 1.2); p.setPen(pen);
            p.drawLine(PT(-0.36, 0.30), PT(0.36, -0.30));
        } else if (s == 1) {
            p.setBrush(Qt::white);
            QPolygonF l; l << PT(-0.46, 0.0) << PT(-0.36, -0.09) << PT(-0.36, 0.09);
            QPolygonF r; r << PT(0.46, 0.0) << PT(0.36, -0.09) << PT(0.36, 0.09);
            p.drawPolygon(l); p.drawPolygon(r);
        } else {
            p.drawArc(QRectF(PT(-0.46, -0.40), PT(0.46, 0.52)), 200 * 16, 140 * 16);
            p.setBrush(Qt::white);
            p.drawEllipse(PT(0, 0.40), u * 0.05, u * 0.05);
        }
        break;
    }
    case I_CENTER:
        p.drawEllipse(c, u * 0.20, u * 0.20);
        p.drawLine(PT(-0.32, 0), PT(-0.10, 0)); p.drawLine(PT(0.10, 0), PT(0.32, 0));
        p.drawLine(PT(0, -0.32), PT(0, -0.10)); p.drawLine(PT(0, 0.10), PT(0, 0.32));
        break;
    case I_WIDE: {
        // the screen shape races use: 4:3 or 16:9
        const qreal h = 0.40, w = s ? h * 16 / 9 : h * 4 / 3;
        p.drawRect(QRectF(PT(-w / 2, -h / 2), PT(w / 2, h / 2)));
        if (s) {
            p.drawLine(PT(-w / 2 + 0.12, 0), PT(w / 2 - 0.12, 0));
            p.setBrush(Qt::white);
            QPolygonF l; l << PT(-w / 2 + 0.08, 0) << PT(-w / 2 + 0.18, -0.07) << PT(-w / 2 + 0.18, 0.07);
            QPolygonF r; r << PT(w / 2 - 0.08, 0) << PT(w / 2 - 0.18, -0.07) << PT(w / 2 - 0.18, 0.07);
            p.drawPolygon(l); p.drawPolygon(r);
        }
        break;
    }
    case I_CAM:
        p.drawRoundedRect(QRectF(PT(-0.32, -0.16), PT(0.32, 0.26)), u * 0.05, u * 0.05);
        p.drawRect(QRectF(PT(-0.12, -0.26), PT(0.12, -0.16)));
        p.drawEllipse(PT(0, 0.05), u * 0.12, u * 0.12);
        break;
    case I_GEARUP: case I_GEARDOWN: {
        const qreal d = icon == I_GEARUP ? -1 : 1;
        pen.setWidthF(lw * 1.4); p.setPen(pen);
        QPolygonF a; a << PT(-0.22, -d * 0.02) << PT(0, d * 0.18) << PT(0.22, -d * 0.02);
        QPolygonF b2; b2 << PT(-0.22, -d * 0.20) << PT(0, 0) << PT(0.22, -d * 0.20);
        p.drawPolyline(a); p.drawPolyline(b2);
        break;
    }
    case I_HAND:
        // the parking brake lamp: (!) in a circle
        p.drawEllipse(c, u * 0.22, u * 0.22);
        p.drawArc(QRectF(PT(-0.36, -0.30), PT(-0.12, 0.30)), 120 * 16, 120 * 16);
        p.drawArc(QRectF(PT(0.12, -0.30), PT(0.36, 0.30)), -60 * 16, 120 * 16);
        pen.setWidthF(lw * 1.3); p.setPen(pen);
        p.drawLine(PT(0, -0.12), PT(0, 0.04));
        p.drawPoint(PT(0, 0.12));
        break;
    }
    #undef PT
}

class GameWidget;
static GameWidget *g_widget = 0;
static AudioSink *g_audio = 0;
static volatile bool g_active = true;

// The game thread draws and swaps on its own. Behind a Qt dialog or with the app in the
// background, a swap can block in EGL and the process dies when the window comes back
// (4.7.47, holding pause for the controller settings). The game thread holds before its swap
// while the GUI asks it to or the window is inactive.
// Proportional steering through the arrow keys. With its default controls the game reads only
// the keyboard in a race (it never read the joystick axis in the profiler), so a held arrow is
// full lock. The GUI publishes the stick/tilt amount; once a frame the game thread presses the
// arrow for that share of frames. If the game reads the joystick axis (joystick bound in its
// controls), the arrows stay off and the axis steers on its own.
static QAtomicInt g_analogSteer(0);     // -10000..10000
static QAtomicInt g_analogOn(0);
extern "C" volatile unsigned e7_joy_axis_reads;

static void analogSteerFrame()
{
    static float acc;
    static int held, lastSign;
    static unsigned lastReads;
    static int axisFrames;
    const unsigned reads = e7_joy_axis_reads;
    if (reads != lastReads) { lastReads = reads; axisFrames = 60; }
    else if (axisFrames > 0) --axisFrames;
    int want = 0;
    if (g_analogOn.fetchAndAddAcquire(0) && axisFrames == 0) {
        const float v = g_analogSteer.fetchAndAddAcquire(0) / 10000.0f;
        float a = qAbs(v);
        const float dead = 0.06f, full = 0.9f;
        if (a > dead) {
            a = qMin(1.0f, (a - dead) / (full - dead));
            const int sign = v < 0 ? -1 : 1;
            if (sign != lastSign) { acc = 0; lastSign = sign; }
            acc += a;
            if (acc >= 0.999f) { acc -= 1.0f; want = sign; }
        } else {
            acc = 0;
            lastSign = 0;
        }
    }
    if (want == held) return;
    if (held < 0) e7_key(K_LEFT, S_LEFT, 0);
    if (held > 0) e7_key(K_RIGHT, S_RIGHT, 0);
    if (want < 0) e7_key(K_LEFT, S_LEFT, 1);
    if (want > 0) e7_key(K_RIGHT, S_RIGHT, 1);
    held = want;
}

// Analog pedals the same way: the controller's R2/L2 pressure (DualShock 3) is the share of
// frames gas/brake is down. -1: the GUI drives that pedal as a plain key (menus, no pad).
static QAtomicInt g_analogGas(-1), g_analogBrake(-1);  // 0..10000

static void analogPedalFrame()
{
    static float acc[2];
    static bool held[2];
    static const int keys[2][2] = { { K_UP, S_UP }, { K_DOWN, S_DOWN } };
    for (int i = 0; i < 2; ++i) {
        const int raw = (i ? g_analogBrake : g_analogGas).fetchAndAddAcquire(0);
        if (raw < 0) {                      // not ours: let go once, the GUI presses it
            if (held[i]) { e7_key(keys[i][0], keys[i][1], 0); held[i] = false; }
            acc[i] = 0;
            continue;
        }
        const float dead = 0.05f, full = 0.92f;
        float a = raw / 10000.0f;
        a = a <= dead ? 0 : qMin(1.0f, (a - dead) / (full - dead));
        bool want = false;
        if (a >= 1.0f) { want = true; acc[i] = 0; }
        else if (a > 0) { acc[i] += a; if (acc[i] >= 0.999f) { acc[i] -= 1.0f; want = true; } }
        else acc[i] = 0;
        if (want != held[i]) { e7_key(keys[i][0], keys[i][1], want); held[i] = want; }
    }
}

// The game's menus read the mouse (e7_menu_active). The race's pause menu doesn't: the game's
// own pause flag (e7_game_paused) covers it and the screens it opens (yes/no questions).
static QAtomicInt g_menuNow(0);
static bool menuActive() { return g_menuNow.fetchAndAddAcquire(0) != 0; }

// GUI thread, every tick
static bool updateMenuActive()
{
    // the pause flags can stay set after Continue: paused only while the race clock stands still
    static int lastClock = -1; static QElapsedTimer still;
    const int clock = e7_race_clock();
    if (clock != lastClock || !still.isValid()) { lastClock = clock; still.start(); }
    const bool paused = e7_game_paused() != 0 && still.elapsed() >= 150;
    const bool menu = e7_menu_active() != 0 || paused;
    g_menuNow.fetchAndStoreRelease(menu);
    return menu;
}

static QMutex g_renderGateLock;
static QWaitCondition g_renderGateWake, g_renderGateParked;
static bool g_renderHold = false, g_renderIsParked = false;
// cleared when the window goes inactive, set again by the GUI only after it has checked the
// surface and let go of the context (the game must not wake while Qt uses it: 4.7.53)
static volatile bool g_renderActive = true;
static volatile bool g_renderExiting = false;

static void renderGateRelease()
{
    QMutexLocker l(&g_renderGateLock);
    g_renderHold = false;
    g_renderGateWake.wakeAll();
}
static void renderGateActive(bool on)
{
    QMutexLocker l(&g_renderGateLock);
    g_renderActive = on;
    g_renderGateWake.wakeAll();
}

// GUI thread: ask the game thread to stop before its next swap. Never wait here: the swap
// needs the GUI thread's event loop (4.7.48 blocked it and the watchdog killed the game).
static void renderGateRequest()
{
    QMutexLocker l(&g_renderGateLock);
    g_renderHold = true;
}
// the GUI thread swaps each frame for the game thread and then releases this
static QSemaphore g_presented;

static bool renderGateParked()
{
    QMutexLocker l(&g_renderGateLock);
    return g_renderIsParked;
}

// game thread, before a swap: wait while held or in the background (not when exiting)
static bool renderGateNeeded() { return g_renderHold || !g_renderActive; }

static bool renderGateWait()
{
    if (!g_renderHold && g_renderActive) return false;
    QMutexLocker l(&g_renderGateLock);
    while ((g_renderHold || !g_renderActive) && !g_renderExiting) {
        g_renderIsParked = true;
        g_renderGateParked.wakeAll();
        g_renderGateWake.wait(&g_renderGateLock, 100);
    }
    g_renderIsParked = false;
    return true;
}

/* ---------------------------------------------------------------------- */
/* tilt                                                                    */

class Tilt
#ifdef Q_OS_SYMBIAN
    : public MSensrvDataListener
#endif
{
public:
    Tilt() : mode(TILT_OFF), steer(0), have(false), calibrate(true), rx(1), ry(0)
#ifdef Q_OS_SYMBIAN
          , sensor(0)
#endif
    {
        a[0] = a[1] = a[2] = 0;
    }
    ~Tilt() { closeSensor(); }

    void setMode(int m) {
        mode = m;
        if (m != TILT_OFF) {
#ifdef Q_OS_SYMBIAN
            if (!sensor) {
                TRAPD(err, openSensorL());
                if (err != KErrNone)
                    GameStartup::write("NFSIISE", "Accelerometer unavailable: " + QByteArray::number(err));
            }
#endif
            calibrate = true;
        } else {
            closeSensor();
        }
    }
    void recenter() { calibrate = true; }

    // -1..1 (right edge down = +), from the phone held upright like a wheel
    float update() {
        if (mode == TILT_OFF || !have) { steer = 0; return 0; }
        const float magnitude = qSqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        if (magnitude < 1.0f) { steer = 0; return 0; }
        if (calibrate) {
            // neutral: gravity along the screen's down direction; screen-right is that turned 90 degrees
            const float l = qSqrt(a[0] * a[0] + a[1] * a[1]);
            if (l > magnitude * 0.2f) {
                const float dx = -a[0] / l, dy = -a[1] / l;
                rx = -dy; ry = dx;
            } else { rx = 1; ry = 0; }          // held flat: assume the device axes
            calibrate = false;
        }
        const float roll = -(a[0] * rx + a[1] * ry) / magnitude;
        const float dead = 0.04f, full = 0.5f;           // ~2 degrees to ~30 degrees
        float s = 0;
        if (roll > dead) s = (roll - dead) / (full - dead);
        else if (roll < -dead) s = (roll + dead) / (full - dead);
        if (s > 1) s = 1; if (s < -1) s = -1;
        steer = s;
        return s;
    }

    bool active() const { return mode != TILT_OFF; }
    int mode;
    float steer;

private:
    void closeSensor() {
#ifdef Q_OS_SYMBIAN
        if (sensor) {
            sensor->StopDataListening();
            sensor->CloseChannel();
            delete sensor;
            sensor = 0;
        }
#endif
        have = false;
    }

#ifdef Q_OS_SYMBIAN
    void openSensorL() {
        CSensrvChannelFinder *finder = CSensrvChannelFinder::NewLC();
        RSensrvChannelInfoList channels;
        CleanupClosePushL(channels);
        TSensrvChannelInfo wanted;
        wanted.iChannelType = KSensrvChannelTypeIdAccelerometerXYZAxisData;
        finder->FindChannelsL(channels, wanted);
        if (!channels.Count()) User::Leave(KErrNotFound);
        CSensrvChannel *channel = CSensrvChannel::NewL(channels[0]);
        CleanupStack::PushL(channel);
        channel->OpenChannelL();
        channel->StartDataListeningL(this, 1, 8, 0);
        sensor = channel;
        CleanupStack::Pop(channel);
        CleanupStack::PopAndDestroy(2, finder);
    }

    void DataReceived(CSensrvChannel &channel, TInt count, TInt) {
        TPckgBuf<TSensrvAccelerometerAxisData> sample;
        for (TInt i = 0; i < count && channel.GetData(sample) == KErrNone; ++i) {
            const float axes[] = { float(sample().iAxisX), float(sample().iAxisY), float(sample().iAxisZ) };
            const float weight = have ? 0.3f : 1.0f;
            for (int axis = 0; axis < 3; ++axis)
                a[axis] += (axes[axis] - a[axis]) * weight;
            have = true;
        }
    }

    void DataError(CSensrvChannel &, TSensrvErrorSeverity severity) {
        if (severity == ESensrvErrorSeverityFatal) {
            have = false;
            calibrate = true;
        }
    }

    void GetDataListenerInterfaceL(TUid, TAny *&interface) { interface = 0; }
#endif

    bool have, calibrate;
    float a[3], rx, ry;
#ifdef Q_OS_SYMBIAN
    CSensrvChannel *sensor;
#endif
};

/* ---------------------------------------------------------------------- */
/* the widget                                                              */

static const char *VS =
    "attribute vec2 aPos; attribute vec2 aUV; varying vec2 vUV;"
    "void main() { vUV = aUV; gl_Position = vec4(aPos, 0.0, 1.0); }";
static const char *FS =
    "precision mediump float; varying vec2 vUV; uniform sampler2D uTex; uniform float uAlpha;"
    "void main() { vec4 c = texture2D(uTex, vUV); gl_FragColor = vec4(c.rgb, c.a * uAlpha); }";

class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), gamepad(e7pad::TiltSteering),
          glReady(false), prog(0), uAlpha(0), touchSeen(false),
          tiltLeft(false), tiltRight(false), joyButtons(0), padSelectHeld(false), loggedStick(0),
          menuTouchId(-1), menuKeyFrame(-1),
          hdmi(false), hdmiTilt(false), ticks(0), exitRequested(false) {
        padVisible = 0;
        padActions = 0;
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        memset(tex, 0, sizeof(tex));
        memset(held, 0, sizeof(held));
        memset(btnCount, 0, sizeof(btnCount));
        for (int i = 0; i < 16; i++) touchBtn[i] = -2;
        QSettings s(g_cfgFile, QSettings::IniFormat);
        tilt.setMode(qBound(0, s.value("tilt", 0).toInt(), int(TILT_MODES) - 1));
        wideScreen = s.value("wide", 1).toInt() ? 1 : 0;
        fastRendering = s.value("fast_race_resolution", false).toBool();
        fastRenderHeight = qBound(160, s.value("fast_render_height", 240).toInt(), 240);
        e7_set_fast_render_height(fastRendering ? fastRenderHeight : 0);
        // HDMI mode: hdmi_force=1 pretends the cable is in (the emulator has no HDMI),
        // hdmi_alpha = the buttons' opacity on the TV, hdmi_tilt=0 keeps tilt as it is
        hdmiForce = s.value("hdmi_force", 0).toInt() != 0;
        hdmiAlpha = qBound(0.0f, s.value("hdmi_alpha", 0.15).toFloat(), 1.0f);
        hdmiAutoTilt = s.value("hdmi_tilt", 1).toInt() != 0;
        makeImages();
        timer.setInterval(33);
        connect(&timer, SIGNAL(timeout()), this, SLOT(tick()));
        menuHold.setSingleShot(true);
        menuHold.setInterval(600);
        connect(&menuHold, SIGNAL(timeout()), this, SLOT(openControllerSettings()));
        settingsWait.setInterval(20);
        connect(&settingsWait, SIGNAL(timeout()), this, SLOT(settingsWhenHeld()));
        new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Q), this, SLOT(requestExit()),
                      0, Qt::ApplicationShortcut);
        new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_F), this, SLOT(toggleFastRendering()));
        new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_B), this, SLOT(cycleBrightness()));
    }

    Tilt tilt;

public slots:
    // GUI thread: show the frame the game thread drew. The swap must run here, on the thread
    // that owns the window: the game thread died in eglSwapBuffers with KERN-EXEC 0 (4.7.60-69).
    void presentFrame() {
        if (g_active && isVisible()) {
            makeCurrent();
            QGLWidget::swapBuffers();
#ifdef Q_OS_SYMBIAN
            const EGLint err = eglGetError();
            static int fails;
            if (err != EGL_SUCCESS && fails++ < 20)
                GameStartup::write("NFSIISE", "GUI swap: egl error " + QByteArray::number(err, 16));
#endif
            doneCurrent();
        }
        g_presented.release();
    }

    void cycleBrightness() {
        const int level = e7brightness_cycle();
        GameStartup::write("NFSIISE", QByteArray("Screen brightness: ") + e7brightness_name(level));
    }

    void toggleFastRendering() {
        fastRendering = !fastRendering;
        e7_set_fast_render_height(fastRendering ? fastRenderHeight : 0);
        saveSettings();
        GameStartup::write("NFSIISE", fastRendering ? "Fast race rendering on" : "Fast race rendering off");
    }

    void openControllerSettings() {
        if (menuTouchId >= 0) {
            touchBtn[menuTouchId] = -2;
            menuTouchId = -1;
            menuHold.stop();
        }
        if (settingsWait.isActive()) return;
        renderGateRequest();
        settingsClock.start();
        settingsWait.start();               // settingsWhenHeld() polls; events keep flowing
    }

    // GUI thread: if Qt made the game's context current here (a dialog, the window shown
    // again), let go of it so the game thread can take it back
    void releaseGuiContext(bool swapTest = false) {
        // With the game held, let Qt's own resize handling run once: on Symbian it rebuilds the
        // window's EGL surface if a dialog or the background took it (this widget's
        // resizeEvent is otherwise empty so that Qt never grabs the context mid-game).
        if (renderGateParked()) {
            QResizeEvent ev(size(), size());
            QGLWidget::resizeEvent(&ev);
            GameStartup::write("NFSIISE", "GUI thread ran Qt's surface check");
            // the game's first swap after a dialog hung (4.7.50-55): swap twice from this thread
            // first, as the ports that survive the dialog do
            if (swapTest && g_renderActive && !QApplication::activeModalWidget()) {
                makeCurrent();
                QElapsedTimer t;
                t.start();
                for (int i = 0; i < 2; ++i) {
                    glClearColor(0, 0, 0, 1);
                    glClear(GL_COLOR_BUFFER_BIT);
                    QGLWidget::swapBuffers();
                }
#ifdef Q_OS_SYMBIAN
                const int err = eglGetError();
#else
                const int err = 0;
#endif
                GameStartup::write("NFSIISE", "GUI thread swapped twice in "
                                   + QByteArray::number(int(t.elapsed())) + " ms, egl error "
                                   + QByteArray::number(err, 16));
            }
        }
        if (QGLContext::currentContext() != context()) return;
        doneCurrent();
        GameStartup::write("NFSIISE", "GUI thread had the OpenGL context; released it");
    }

    void settingsWhenHeld() {
        if (!renderGateParked()) {
            if (settingsClock.elapsed() < 1500) return;
            settingsWait.stop();
            renderGateRelease();
            GameStartup::write("NFSIISE", "Controller settings: game did not stop within 1.5 s");
            return;
        }
        settingsWait.stop();
        GameStartup::write("NFSIISE", "Controller settings: game held before its swap");
        gamepad.showSettings(this, true);
        // show() returns at once: keep the game held until the dialog is gone (it deletes
        // itself on close). 4.7.50-54 let it go while the dialog was still on screen.
        QWidget *dialog = QApplication::activeModalWidget();
        if (dialog && dialog != this) {
            connect(dialog, SIGNAL(destroyed()), this, SLOT(settingsClosed()));
            return;
        }
        settingsClosed();
    }

    void settingsClosed() {
        GameStartup::write("NFSIISE", "Controller settings closed");
        if (g_renderActive) releaseGuiContext(true);   // else the window's return does it
        renderGateRelease();
    }

    void requestExit() {
        if (exitRequested) return;
        exitRequested = true;
        g_renderExiting = true;
        renderGateRelease();
        renderGateActive(true);
#ifdef Q_OS_SYMBIAN
        // Arm a native deadline before entering SDL, which may be waiting on the game.
        RThread watchdog;
        const TInt error = watchdog.Create(_L("ExitWatchdog"), exitWatchdog,
                                           KDefaultStackSize, KMinHeapSize, 0x10000, 0);
        if (error != KErrNone) {
            RProcess().Kill(KErrCancel);
            return;
        }
        watchdog.Resume();
        watchdog.Close();
#else
        QTimer::singleShot(kExitTimeoutMs, this, SLOT(forceExit()));
#endif
        GameStartup::write("NFSIISE", "Exit requested");
        e7_quit_request();
    }

#ifndef Q_OS_SYMBIAN
    void forceExit() { std::exit(EXIT_FAILURE); }
#endif

    // the GUI thread's 30 Hz job: tilt -> keys/joystick, vibra, audio, screen on
    void tick() {
        StartupTrace::guiTicked();
        keepScreenOn();
        if (menuKeyFrame >= 0) {
            const qint64 heldMs = e7pad::elapsedMilliseconds(menuKeyTime.elapsed());
            const int presented = StartupTrace::framesPresented.fetchAndAddAcquire(0);
            if (heldMs >= 250 || (heldMs >= 50 && presented != menuKeyFrame)) releaseMenuKey();
        }
        StartupTrace::guiPhase.fetchAndStoreRelease(StartupTrace::PumpingAudio);
        if (g_audio) g_audio->update(g_active);
        StartupTrace::guiPhase.fetchAndStoreRelease(StartupTrace::CheckingAccessories);
        if (g_active) e7vibra_tick(); else e7vibra_stop();
        if (ticks++ % 30 == 0) pollHdmi();
        StartupTrace::guiPhase.fetchAndStoreRelease(StartupTrace::UpdatingInput);
        const float s = tilt.update();
        const bool wasConnected = gamepad.connected();
        const e7pad_state &pad = gamepad.sample();
        if (pad.connected && !wasConnected) {
            releaseAll();
            if (tiltLeft) e7_key(K_LEFT, S_LEFT, 0);
            if (tiltRight) e7_key(K_RIGHT, S_RIGHT, 0);
            tiltLeft = tiltRight = false;
            loggedStick = 0;
        }
        padVisible.fetchAndStoreRelease(pad.connected);
        {
            static int lastStatus = -1;
            if (pad.status != lastStatus) {
                lastStatus = pad.status;
                StartupTrace::trail("controller status " + QByteArray::number(pad.status));
            }
        }
        const bool usePad = g_active && pad.connected && !QApplication::activeModalWidget();
        const bool selectHeld = pad.connected && (pad.buttons & PadSelect);
        const bool openSettings = usePad && selectHeld && !padSelectHeld;
        padSelectHeld = selectHeld;
        const bool menu = updateMenuActive();
        const float stick = usePad ? pad.axes[E7PAD_LX] : 0;
        const unsigned stickDirection = stick < -0.25f ? 1u : stick > 0.25f ? 2u : 0u;
        if (stickDirection & ~loggedStick) {
            loggedStick |= stickDirection;
            GameStartup::write("NFSIISE", QByteArray("Controller left stick X=")
                               + QByteArray::number(stick, 'f', 2));
        }
        const float steer = usePad && !menu ? gamepad.motion().steering(stick) : stick;
        const int mode = usePad || !g_active ? TILT_OFF : tilt.mode;
        // in a race the stick and tilt steer in proportion (analogSteerFrame); menus keep the arrows
        const bool analog = g_active && !menu && (usePad || mode != TILT_OFF);
        g_analogSteer.fetchAndStoreRelease(int(qBound(-1.0f, usePad ? steer : s, 1.0f) * 10000));
        g_analogOn.fetchAndStoreRelease(analog);
        // in a race R2/L2 pressure is the pedal (X/Circle: full); pads without analog triggers
        // report 0 there and their R2/L2 buttons count as full
        const bool pedals = usePad && !menu;
        if (pedals) {
            const float rt = pad.triggers[E7PAD_RT], lt = pad.triggers[E7PAD_LT];
            const float gas = pad.buttons & PadCross ? 1.0f : rt > 0.02f ? rt : pad.buttons & PadR2 ? 1.0f : 0.0f;
            const float brake = pad.buttons & PadCircle ? 1.0f : lt > 0.02f ? lt : pad.buttons & PadL2 ? 1.0f : 0.0f;
            g_analogGas.fetchAndStoreRelease(int(gas * 10000));
            g_analogBrake.fetchAndStoreRelease(int(brake * 10000));
            static int loggedPedal;
            if ((rt > 0.02f && rt < 0.9f) && !(loggedPedal & 1)) { loggedPedal |= 1; GameStartup::write("NFSIISE", "Controller analog R2=" + QByteArray::number(rt, 'f', 2)); }
            if ((lt > 0.02f && lt < 0.9f) && !(loggedPedal & 2)) { loggedPedal |= 2; GameStartup::write("NFSIISE", "Controller analog L2=" + QByteArray::number(lt, 'f', 2)); }
        } else {
            g_analogGas.fetchAndStoreRelease(-1);
            g_analogBrake.fetchAndStoreRelease(-1);
        }
        updatePadButtons(usePad ? pad.buttons : 0, analog ? 0.0f : steer, menu,
                         usePad ? pad.axes[E7PAD_LY] : 0.0f, pedals);
        bool l = tiltLeft, r = tiltRight;
        if (mode == TILT_KEYS && !analog) {
            l = s < (tiltLeft ? -0.18f : -0.30f);
            r = s > (tiltRight ? 0.18f : 0.30f);
        } else { l = r = false; }
        if (l != tiltLeft) { tiltLeft = l; e7_key(K_LEFT, S_LEFT, l); }
        if (r != tiltRight) { tiltRight = r; e7_key(K_RIGHT, S_RIGHT, r); }
        if (usePad) {
            e7_joy_set(1, int(steer * 32767), joyButtons);
        } else if (mode == TILT_PAD)
            e7_joy_set(1, int(s * 32767), joyButtons);
        else
            e7_joy_set(0, 0, 0);
        StartupTrace::ticksCompleted.fetchAndAddRelease(1);
        StartupTrace::guiPhase.fetchAndStoreRelease(StartupTrace::BetweenTicks);
        if (openSettings) openControllerSettings();
    }

public:
    void startTicks() { gamepad.start(); timer.start(); }

    // --- game thread -------------------------------------------------------
    // e7host_gl_swap: the game's frame is in the back buffer
    void swapFrame() {
        const bool firstFrame = !glReady;
        QElapsedTimer clock;
        clock.start();
        StartupTrace::renderPhase.fetchAndStoreRelease(StartupTrace::DrawingOverlay);
        if (firstFrame) initGL();
        drawOverlay();
        {
            static int n;
            if (n++ % 30 == 0) StartupTrace::sampleGpuMemory();
        }
        analogSteerFrame();
        analogPedalFrame();
        if (renderGateNeeded()) {
            // Hand the context over while held: a dialog over the window or the background can
            // make Qt use it on the GUI thread, and a swap after that hung (4.7.50, 4.7.51).
            if (g_renderHold) {
                // the window is about to be covered (long press, dialog): in a race the GPU
                // had no memory left for that and the swap froze (4.7.48-56); pages refill later
                const unsigned pages = e7_render_release_gpu();
                GameStartup::write("NFSIISE", "Game held: freed " + QByteArray::number(pages)
                                   + " texture pages");
            }
            glFinish();
#ifdef Q_OS_SYMBIAN
            const quintptr before = quintptr(eglGetCurrentSurface(EGL_DRAW));
#else
            const quintptr before = 0;
#endif
            doneCurrent();
            renderGateWait();
            makeCurrent();
            const bool ok = QGLContext::currentContext() == context();
#ifdef Q_OS_SYMBIAN
            const quintptr after = quintptr(eglGetCurrentSurface(EGL_DRAW));
            const int eglError = eglGetError();
#else
            const quintptr after = 0;
            const int eglError = 0;
#endif
            GameStartup::write("NFSIISE", QByteArray(ok ? "Game resumed: OpenGL context taken back"
                                                        : "Game resumed: OpenGL context NOT current")
                               + ", surface " + QByteArray::number(qulonglong(before), 16)
                               + " -> " + QByteArray::number(qulonglong(after), 16)
                               + ", egl error " + QByteArray::number(eglError, 16));
        }
        const int overlayMs = e7pad::elapsedMilliseconds(clock.restart());
        StartupTrace::renderPhase.fetchAndStoreRelease(StartupTrace::SwappingBuffers);
        {
            static bool logged;
            if (!logged) { logged = true; GameStartup::write("NFSIISE", "Frames are shown by the GUI thread"); }
        }
        glFlush();
        doneCurrent();
        QMetaObject::invokeMethod(this, "presentFrame", Qt::QueuedConnection);
        while (!g_presented.tryAcquire(1, 100))
            if (g_renderExiting) break;
        makeCurrent();
        StartupTrace::overlayTimeMs.fetchAndAddRelaxed(overlayMs);
        StartupTrace::swapTimeMs.fetchAndAddRelaxed(e7pad::elapsedMilliseconds(clock.elapsed()));
        StartupTrace::framesPresented.fetchAndAddRelease(1);
        StartupTrace::renderPhase.fetchAndStoreRelease(StartupTrace::BetweenFrames);
        if (firstFrame) GameStartup::write("NFSIISE", "Presented first frame");
    }

    void saveSettings() {
        QSettings s(g_cfgFile, QSettings::IniFormat);
        s.setValue("tilt", hdmiTilt ? int(TILT_OFF) : tilt.mode);   // HDMI's own tilt isn't kept
        s.setValue("wide", int(wideScreen));
        s.setValue("fast_race_resolution", fastRendering);
    }

protected:
    void paintEvent(QPaintEvent *) { }      // the game thread draws
    void resizeEvent(QResizeEvent *) { }
    void closeEvent(QCloseEvent *e) {
        e->ignore();
        requestExit();
    }
    void changeEvent(QEvent *e) {
        if (e->type() == QEvent::ActivationChange) {
            const bool act = isActiveWindow();
            if (act != g_active) {
                g_active = act;
#ifdef Q_OS_SYMBIAN
                StartupTrace::foreground.fetchAndStoreRelease(act);
#endif
                if (act) { releaseGuiContext(!g_renderHold); renderGateActive(true); }   // only now may the game wake
                else renderGateActive(false);
                if (g_audio) { if (act) g_audio->resume(); else g_audio->suspend(); }
                // Our own settings dialog holds the game already: don't make it close and reopen
                // its whole graphics (Glide) as it does on losing focus.
                static bool focusLostSent = false;
                if (!act && !g_renderHold) { e7_focus(0); focusLostSent = true; }
                else if (act && focusLostSent) { e7_focus(1); focusLostSent = false; }
                if (!act) { updatePadButtons(0); releaseAll(); e7_joy_set(0, 0, 0); }
            }
        }
        QGLWidget::changeEvent(e);
    }

    void keyPressEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        int sym, sc;
        if (mapKey(e->key(), sym, sc)) {
            e7_key(sym, sc, 1);
        }
        const QString t = e->text();
        if (!t.isEmpty() && t.at(0).unicode() >= 0x20 && t.at(0).unicode() < 0x7F)
            e7_text(t.toUtf8().constData());
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) return;
        int sym, sc;
        if (mapKey(e->key(), sym, sc)) {
            e7_key(sym, sc, 0);
        }
    }

    bool event(QEvent *e) {
        switch (e->type()) {
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd: {
            touchSeen = true;
            QTouchEvent *te = static_cast<QTouchEvent *>(e);
            foreach (const QTouchEvent::TouchPoint &p, te->touchPoints()) {
                const int id = p.id() & 15;
                if (p.state() == Qt::TouchPointPressed || p.state() == Qt::TouchPointReleased)
                    StartupTrace::trail(QByteArray(p.state() == Qt::TouchPointPressed ? "touch down " : "touch up ")
                          + QByteArray::number(id) + " at " + QByteArray::number(int(p.pos().x()))
                          + "," + QByteArray::number(int(p.pos().y())) + " button "
                          + QByteArray::number(p.state() == Qt::TouchPointPressed ? hit(p.pos(), gamepad.connected()) : touchBtn[id]));
                if (p.state() == Qt::TouchPointPressed) pointDown(id, p.pos());
                else if (p.state() == Qt::TouchPointMoved) pointMove(id, p.pos());
                else if (p.state() == Qt::TouchPointReleased) pointUp(id, p.pos());
            }
            e->accept();
            return true;
        }
        case QEvent::Paint: case QEvent::Timer: case QEvent::UpdateRequest: case QEvent::MetaCall:
        case QEvent::MouseMove: case QEvent::MouseButtonPress: case QEvent::MouseButtonRelease:
        case QEvent::KeyPress: case QEvent::KeyRelease: case QEvent::ShortcutOverride:
            break;
        default:                            // anything unusual: long taps, gestures, focus, windows
            StartupTrace::trail("event " + QByteArray::number(int(e->type())));
            break;
        }
        return QGLWidget::event(e);
    }
    void mousePressEvent(QMouseEvent *e) { if (!touchSeen) pointDown(15, e->pos()); }
    void mouseMoveEvent(QMouseEvent *e) { if (!touchSeen) pointMove(15, e->pos()); }
    void mouseReleaseEvent(QMouseEvent *e) { if (!touchSeen) pointUp(15, e->pos()); }

private:
    // ---- buttons
    bool visible(int i, bool padConnected, bool menu) const {
        // menus: MENU, OK and the switches (the driving buttons would cover menu items);
        // races: no OK or switches, they would cover the HUD (16:9 has no side bars)
        const Button &b = BTNS[i];
        if (b.act == A_PADSET) return menu;
        if (padConnected) return b.icon == I_MENU;
        if (menu) {
            if (b.act == A_CALIB) return false;
            if (b.act == A_KEY && b.sym != K_ESCAPE && b.sym != K_RETURN) return false;
            if (!strcmp(b.id, "ok2")) return false;
        } else if (b.act == A_TILT || b.act == A_WIDE || !strcmp(b.id, "ok")) {
            return false;
        }
        const int s = b.show;
        return s == 0 || (s == 1 && tilt.mode == TILT_OFF) || (s == 2 && tilt.mode != TILT_OFF);
    }
    QRectF px(int i) const {
        const qreal k = qreal(width()) / 640.0;
        const QRect &r = BTNS[i].r;
        return QRectF(r.x() * k, r.y() * k, r.width() * k, r.height() * k);
    }
    int hit(const QPointF &p, bool padConnected) const {
        // the biggest comfort: a button's hit box is a little larger than its drawing
        const bool menu = menuActive() != 0;
        for (int i = 0; i < NBTN; i++)
            if (visible(i, padConnected, menu) && px(i).adjusted(-6, -6, 6, 6).contains(p)) return i;
        return -1;
    }
    void press(int i, bool down) {
        const Button &b = BTNS[i];
        if (b.act == A_KEY) {
            // two fingers on one button count twice
            btnCount[i] += down ? 1 : -1;
            if (btnCount[i] < 0) btnCount[i] = 0;
            const bool now = btnCount[i] > 0;
            if (now == held[i]) return;
            held[i] = now;
            e7_key(b.sym, scanOf(b), now);
            if (b.joyBit >= 0) {
                if (now) joyButtons |= 1u << b.joyBit; else joyButtons &= ~(1u << b.joyBit);
            }
        } else if (down) {
            if (b.act == A_TILT) {
                hdmiTilt = false;                 // the player's choice from now on
                setTilt((tilt.mode + 1) % TILT_MODES);
                saveSettings();
            } else if (b.act == A_CALIB) {
                tilt.recenter();
            } else if (b.act == A_WIDE) {
                wideScreen = !wideScreen;
                saveSettings();
            }
        }
    }
    void setTilt(int m) {
        tilt.setMode(m);
        if (tilt.mode == TILT_OFF) { if (tiltLeft) e7_key(K_LEFT, S_LEFT, 0); if (tiltRight) e7_key(K_RIGHT, S_RIGHT, 0); tiltLeft = tiltRight = false; }
    }
    // ---- HDMI (GUI thread, once a second)
    void pollHdmi() {
        int c = hdmiForce ? 1 : e7hdmi_connected();
        if (c < 0) {
            static bool logged = false;
            if (!logged) { logged = true; appendFile("frontend.log", QString("hdmi: accessory monitor unavailable (%1)").arg(e7hdmi_error())); }
            c = 0;
        }
        if ((c != 0) == hdmi) return;
        hdmi = c != 0;
        appendFile("frontend.log", hdmi ? "hdmi: connected" : "hdmi: disconnected");
        if (hdmi && hdmiAutoTilt && tilt.mode == TILT_OFF) {
            // the phone becomes the wheel: steer by tilting it, eyes on the TV
            hdmiTilt = true;
            setTilt(TILT_KEYS);
        } else if (!hdmi && hdmiTilt) {
            hdmiTilt = false;
            setTilt(TILT_OFF);
        }
    }
    E7Gamepad gamepad;
    QAtomicInt padVisible;
    unsigned padActions;

    void updatePadButtons(unsigned buttons, float steer = 0, bool menu = false, float stickY = 0,
                          bool pedals = false) {
        enum { Left = 2, Right = 3 };
        const struct { unsigned mask; int button; } map[] = {
            { PadStart | (menu ? unsigned(PadCircle) : 0u), 4 },
            { menu ? unsigned(PadCross) : 0u, 5 },
            { menu ? unsigned(PadUp) : pedals ? 0u : PadR2 | PadCross, 0 },
            { menu ? unsigned(PadDown) : pedals ? 0u : PadL2 | PadCircle, 1 },
            { menu ? unsigned(PadLeft) : 0u, Left }, { menu ? unsigned(PadRight) : 0u, Right },
            { menu ? 0u : unsigned(PadTriangle), 9 }, { menu ? 0u : unsigned(PadR1), 10 },
            { menu ? 0u : unsigned(PadL1), 11 }, { menu ? 0u : unsigned(PadSquare), 12 }
        };
        unsigned actions = 0;
        for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); ++i)
            if (buttons & map[i].mask) actions |= 1u << map[i].button;
        if (menu) {                         // the stick moves through menus too
            if (stickY < (padActions & 1u ? -0.35f : -0.55f)) actions |= 1u << 0;
            if (stickY > (padActions & 2u ? 0.35f : 0.55f)) actions |= 1u << 1;
        }

        // Default keyboard bindings need arrows. Custom joystick bindings still receive the axis.
        if (steer < (padActions & (1u << Left) ? -0.15f : -0.25f))
            actions |= 1u << Left;
        if (steer > (padActions & (1u << Right) ? 0.15f : 0.25f))
            actions |= 1u << Right;
        for (int i = 0; i < NBTN; ++i)
            if ((actions ^ padActions) & (1u << i)) press(i, (actions & (1u << i)) != 0);
        padActions = actions;
    }

    void pointDown(int id, const QPointF &p) {
        const bool padConnected = gamepad.connected();
        const int b = hit(p, padConnected);
        if (b >= 0 && BTNS[b].act == A_PADSET) { touchBtn[id] = b; return; }   // opens on release
        if (padConnected) {
            if (b >= 0 && menuTouchId < 0) {
                touchBtn[id] = b;
                menuTouchId = id;
                menuHold.start();
                renderGateRequest();        // hold the game and free GPU memory at once
            }
            return;
        }
        touchBtn[id] = b;
        if (b >= 0) {
            if (BTNS[b].act != A_EXIT && BTNS[b].icon != I_MENU) press(b, true);
            return;
        }
        lastPos[id] = p;
        e7_finger(id + 1, float(p.x() / width()), float(p.y() / height()), 0, 0, 0);
    }
    void pointMove(int id, const QPointF &p) {
        if (menuTouchId == id && hit(p, true) != touchBtn[id]) {
            menuHold.stop();
            menuTouchId = -1;
            touchBtn[id] = -2;
            if (!settingsWait.isActive()) renderGateRelease();
        }
        if (touchBtn[id] != -1) return;       // a button keeps its finger
        const QPointF d = p - lastPos[id];
        lastPos[id] = p;
        e7_finger(id + 1, float(p.x() / width()), float(p.y() / height()),
                  float(d.x() / width()), float(d.y() / height()), 1);
    }
    void pointUp(int id, const QPointF &p) {
        const int b = touchBtn[id];
        touchBtn[id] = -2;
        if (menuTouchId == id) {
            menuTouchId = -1;
            menuHold.stop();
            if (!settingsWait.isActive()) renderGateRelease();
            if (b >= 0 && hit(p, true) == b) sendMenuTap();
            return;
        }
        if (b >= 0) {
            if (BTNS[b].act == A_PADSET) {
                if (hit(p, gamepad.connected()) == b) {
                    GameStartup::write("NFSIISE", "On-screen controller settings pressed");
                    openControllerSettings();
                }
            } else if (BTNS[b].act == A_EXIT) {
                if (hit(p, gamepad.connected()) == b) requestExit();
            } else if (BTNS[b].icon == I_MENU) {
                if (hit(p, gamepad.connected()) == b) sendMenuTap();
            } else {
                press(b, false);
            }
            return;
        }
        if (b == -1) e7_finger(id + 1, float(p.x() / width()), float(p.y() / height()), 0, 0, 2);
    }
    void sendMenuTap() {
        if (menuKeyFrame >= 0) return;
        // The game samples held keys. Down and up in the same game iteration can cancel out.
        menuKeyFrame = StartupTrace::framesPresented.fetchAndAddAcquire(0);
        menuKeyTime.start();
        const char *action = menuActive() ? "On-screen Back pressed" : "On-screen Pause pressed";
        GameStartup::write("NFSIISE", QByteArray(action) + " at frame "
                           + QByteArray::number(menuKeyFrame));
        e7_key(K_ESCAPE, S_ESCAPE, 1);
    }
    void releaseMenuKey() {
        if (menuKeyFrame < 0) return;
        menuKeyFrame = -1;
        e7_key(K_ESCAPE, S_ESCAPE, 0);
    }
    void releaseAll() {
        menuHold.stop();
        if (menuTouchId >= 0 && !settingsWait.isActive() && !QApplication::activeModalWidget())
            renderGateRelease();            // a pause press that will never see its release
        menuTouchId = -1;
        releaseMenuKey();
        for (int i = 0; i < NBTN; i++) {
            if (held[i]) { btnCount[i] = 0; held[i] = false; e7_key(BTNS[i].sym, scanOf(BTNS[i]), 0); }
        }
        joyButtons = 0;
        e7_cancel_touch();
        for (int id = 0; id < 16; id++)
            touchBtn[id] = -2;
    }

    // ---- images (GUI thread, before the game starts)
    void makeImages() {
        for (int i = 0; i < NBTN; i++) {
            for (int s = 0; s < 3; s++) {
                if (s >= BTNS[i].states) { imgs[i][s] = QImage(); continue; }
                const QRect &r = BTNS[i].r;
                QImage img(r.width(), r.height(), QImage::Format_ARGB32);
                img.fill(0);
                QPainter p(&img);
                p.setRenderHint(QPainter::Antialiasing);
                p.setPen(QPen(QColor(255, 255, 255, 230), 2));
                p.setBrush(QColor(20, 20, 20, 255));
                const QRectF rr(2, 2, r.width() - 4, r.height() - 4);
                if (BTNS[i].round) p.drawRoundedRect(rr, r.width() / 4.0, r.height() / 4.0);
                else p.drawRoundedRect(rr, 8, 8);
                drawIcon(p, BTNS[i].icon, s, rr);
                p.end();
                imgs[i][s] = QGLWidget::convertToGLFormat(img);
            }
        }
    }

    // ---- GL (game thread, context current)
    GLuint compile(GLenum type, const char *src) {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, 0);
        glCompileShader(s);
        return s;
    }
    void initGL() {
        glReady = true;
        GLuint vs = compile(GL_VERTEX_SHADER, VS), fs = compile(GL_FRAGMENT_SHADER, FS);
        prog = glCreateProgram();
        glAttachShader(prog, vs);
        glAttachShader(prog, fs);
        glBindAttribLocation(prog, 0, "aPos");
        glBindAttribLocation(prog, 1, "aUV");
        glLinkProgram(prog);
        GLint ok = 0;
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) { prog = 0; appendFile("frontend.log", "overlay shader failed"); }
        uAlpha = glGetUniformLocation(prog, "uAlpha");
        glUseProgram(prog);
        glUniform1i(glGetUniformLocation(prog, "uTex"), 0);
        for (int i = 0; i < NBTN; i++)
            for (int s = 0; s < 3; s++) {
                if (imgs[i][s].isNull()) continue;
                glGenTextures(1, &tex[i][s]);
                glBindTexture(GL_TEXTURE_2D, tex[i][s]);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, imgs[i][s].width(), imgs[i][s].height(), 0,
                             GL_RGBA, GL_UNSIGNED_BYTE, imgs[i][s].constBits());
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                imgs[i][s] = QImage();       // the GPU has it now
            }
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    void drawOverlay() {
        if (!prog) return;
        const bool padConnected = padVisible.fetchAndAddAcquire(0);
        const int W = width(), H = height();

        // grBufferSwap has finished the display pass and restores the game state after the swap.
        glViewport(0, 0, W, H);
        glDisable(GL_SCISSOR_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(prog);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);

        const bool menu = menuActive() != 0;
        for (int i = 0; i < NBTN; i++) {
            if (!visible(i, padConnected, menu)) continue;
            int s = 0;
            if (BTNS[i].act == A_TILT) s = tilt.mode;
            else if (BTNS[i].act == A_WIDE) s = wideScreen ? 1 : 0;
            else if (BTNS[i].icon == I_MENU) s = menu ? 1 : 0;
            if (!tex[i][s]) continue;
            const QRectF r = px(i);
            const float x0 = float(r.left() / W * 2 - 1), x1 = float(r.right() / W * 2 - 1);
            const float y0 = float(1 - r.top() / H * 2), y1 = float(1 - r.bottom() / H * 2);
            // convertToGLFormat stores the image bottom-up, so the top vertices take v = 1
            const float v[16] = { x0, y0, 0, 1,  x1, y0, 1, 1,  x0, y1, 0, 0,  x1, y1, 1, 0 };
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, v);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, v + 2);
            glBindTexture(GL_TEXTURE_2D, tex[i][s]);
            const bool on = held[i] || (BTNS[i].act == A_TILT && tilt.mode != TILT_OFF);
            // on the TV (HDMI mirrors this screen) the buttons stay faint: they are for the fingers
            if (hdmi) glUniform1f(uAlpha, on ? qMax(hdmiAlpha, 0.35f) : hdmiAlpha);
            else glUniform1f(uAlpha, on ? 0.75f : 0.38f);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }

        glDisableVertexAttribArray(0);
        glDisableVertexAttribArray(1);
        glEnable(GL_SCISSOR_TEST);
    }

    bool glReady;
    GLuint prog;
    GLint uAlpha;
    GLuint tex[NBTN][3];
    QImage imgs[NBTN][3];
    QTimer timer, menuHold, settingsWait;
    QElapsedTimer settingsClock;
    bool touchSeen;
    bool tiltLeft, tiltRight;
    unsigned joyButtons;
    bool padSelectHeld;
    unsigned loggedStick;
    int menuTouchId, menuKeyFrame;
    QElapsedTimer menuKeyTime;
    bool held[NBTN];
    int btnCount[NBTN];
    int touchBtn[16];            // -2 unused, -1 finger forwarded to the game, >= 0 button
    QPointF lastPos[16];
    volatile bool hdmi;          // GUI thread writes, the game thread's overlay reads
    bool hdmiTilt;               // tilt was switched on by HDMI, goes off with the cable
    bool hdmiForce, hdmiAutoTilt;
    float hdmiAlpha;
    unsigned ticks;
    bool exitRequested;
    bool fastRendering;
    int fastRenderHeight;
};

/* ---------------------------------------------------------------------- */
/* host: the GUI-thread side of the C ABI                                  */

class Host : public QObject {
    Q_OBJECT
public:
    Host() { }
public slots:
    void message(const QString &title, const QString &text, int kind) {
        if (kind == 2) appendFile("fatal.txt", title + ": " + text);
        QMessageBox::Icon ic = kind == 2 ? QMessageBox::Critical : kind == 1 ? QMessageBox::Warning : QMessageBox::Information;
        QMessageBox box(ic, title, text, QMessageBox::Ok, g_widget);
        box.exec();
    }
    void quit() { qApp->quit(); }
};
static Host *g_host = 0;

class GameThread : public QThread {
public:
    QByteArray dir;
protected:
    void run() {
#ifdef Q_OS_SYMBIAN
        RThread self;
        StartupTrace::gameThreadOpen = StartupTrace::gameThread.Open(self.Id(), EOwnerProcess) == KErrNone;
#endif
        GameStartup::write("NFSIISE", "Entering game startup");
        const int result = e7_game_main(dir.constData());
        GameStartup::write("NFSIISE", "Game returned " + QByteArray::number(result));
    }
};

extern "C" {

void e7host_get_size(int *w, int *h) {
    if (g_widget) { if (w) *w = g_widget->width(); if (h) *h = g_widget->height(); }
    else { if (w) *w = 640; if (h) *h = 360; }
}
int e7host_gl_make_current(void) {
    if (!g_widget) return 0;
    GameStartup::write("NFSIISE", "Game thread acquiring OpenGL context");
    g_widget->makeCurrent();
    const bool current = QGLContext::currentContext() == g_widget->context();
    GameStartup::write("NFSIISE", current ? "Game OpenGL context is current"
                                        : "Game OpenGL context could not be made current");
    return current;
}
void e7host_gl_done_current(void) { if (g_widget) g_widget->doneCurrent(); }
void e7host_gl_swap(void) { if (g_widget) g_widget->swapFrame(); }
unsigned e7host_profile_ticks(void) {
#ifdef Q_OS_SYMBIAN
    const unsigned ticks = User::FastCounter();
    return StartupTrace::profileCountsUp ? ticks : 0u - ticks;
#else
    return 0;
#endif
}

void e7host_message(const char *title, const char *text, int kind) {
    if (!g_host) return;
    QMetaObject::invokeMethod(g_host, "message", Qt::BlockingQueuedConnection,
                              Q_ARG(QString, QString::fromLocal8Bit(title ? title : "")),
                              Q_ARG(QString, QString::fromLocal8Bit(text ? text : "")),
                              Q_ARG(int, kind));
}
int e7host_audio_open(int rate) {
    if (rate <= 0) return 0;
    requestedAudioRate.fetchAndStoreRelease(rate);
    return 1;
}
void e7host_audio_close(void) {
    requestedAudioRate.fetchAndStoreRelease(0);
}
void e7host_quit(void) { QMetaObject::invokeMethod(g_host, "quit", Qt::QueuedConnection); }

} // extern "C"

/* ---------------------------------------------------------------------- */

// the folder with gamedata/, fedata/ and the loose text.*/install.win files
static QString findDataDir(const QString &appDir) {
    QStringList cands;
    cands << "E:/nfs2se" << "F:/nfs2se" << "E:/data/nfs2se" << "C:/data/nfs2se" << appDir;
    foreach (const QString &c, cands)
        if (QDir(c).exists("gamedata") && QDir(c).exists("fedata")) return c;
    return QString();
}

// the wrapper's own config, with the phone's defaults, once
static void ensureConfig(const QString &data) {
    const QString f = data + "/nfs2se.conf";
    if (QFile::exists(f)) return;
    QFile out(f);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) return;
    out.write("# Need For Speed II SE wrapper settings (see nfs2se.conf.template for all of them)\n"
              "UseOnlyOneCPU=0\n"
              "StartInFullScreen=1\n"
              "VSync=1\n"
              "FixedRenderingSize=0\n"
              "WindowSize=640x360\n"
              "KeepAspectRatio=1\n"
              "LinearTextureFiltering=1\n"
              "LinearSoundInterpolation=0\n"
              "\n");
}

int main(int argc, char *argv[]) {
#ifdef Q_OS_SYMBIAN
    if (HAL::Get(HALData::EFastCounterFrequency, StartupTrace::profileHz) != KErrNone)
        StartupTrace::profileHz = 0;
    HAL::Get(HALData::EFastCounterCountsUp, StartupTrace::profileCountsUp);
#endif
    e7_set_render_profiling(StartupTrace::profileHz > 0);
    GameStartup::write("NFSIISE", "Entered main", QIODevice::Truncate);
    QApplication app(argc, argv);
    GameStartup::write("NFSIISE", "QApplication created");

    const QString dir = QApplication::applicationDirPath();
    QDir().mkpath(dir);
    g_userPath = QDir::toNativeSeparators(dir).toLocal8Bit();
    g_cfgFile = dir + "/nfs2se_e7.ini";

    Host host;
    g_host = &host;

    QGLFormat fmt;
    fmt.setDepth(true);
    fmt.setDepthBufferSize(16);
    fmt.setStencil(false);
    fmt.setAlpha(false);
    fmt.setRedBufferSize(5);            // RGB565: half the framebuffer bandwidth of 32-bit
    fmt.setGreenBufferSize(6);
    fmt.setBlueBufferSize(5);
    fmt.setDoubleBuffer(true);
    const QSettings settings(g_cfgFile, QSettings::IniFormat);
    const int swapInterval = settings.value("vsync", false).toBool() ? 1 : 0;
    fmt.setSwapInterval(swapInterval);

    AudioSink audio(g_cfgFile);
    GameStartup::write("NFSIISE", "Creating OpenGL widget");
    GameWidget w(fmt);
    g_widget = &w;
    w.showFullScreen();
    GameStartup::window("NFSIISE", w);
    GameStartup::write("NFSIISE", QByteArray("Swap interval requested=")
                       + QByteArray::number(swapInterval) + ", Qt format="
                       + QByteArray::number(w.format().swapInterval()));
    w.setFocus();
    e7brightness_set_logger(brightnessLog);
    e7brightness_init();

    const QString data = findDataDir(dir);
    if (data.isEmpty()) {
        QMessageBox::critical(&w, "Need For Speed II SE",
            "No game data found. Copy the game's gamedata and fedata folders, plus the loose "
            "files from \"Need For Speed II SE\" (install.win, text.*), to E:\\nfs2se and start again.");
        return 1;
    }
    QDir::setCurrent(data);
    ensureConfig(data);
    appendFile("frontend.log", "data: " + data);
    GameStartup::write("NFSIISE", "Data folder: " + data.toLocal8Bit());
    // the controller library's own log (Bluetooth listen/reconnect), next to the game's
    e7pad_set_log_file(QDir::toNativeSeparators(data + "/e7pad.log").toLocal8Bit().constData());
#ifdef Q_OS_SYMBIAN
    GameStartup::write("NFSIISE", StartupTrace::moduleAddresses());
    // the phone's crash reports (MobileCrash) live on C:, out of the PC's sight: copy recent ones
    {
        const char *dirs[] = { "C:/data/mobilecrash", "C:/mobilecrash", "E:/mobilecrash",
                               "C:/data/crashes", "C:/logs", "C:/data/logs" };
        int found = 0;
        for (unsigned d = 0; d < sizeof dirs / sizeof dirs[0]; ++d) {
            QDir cd(QLatin1String(dirs[d]));
            if (!cd.exists()) continue;
            const QFileInfoList files = cd.entryInfoList(QDir::Files, QDir::Time);
            GameStartup::write("NFSIISE", QByteArray("Crash folder ") + dirs[d] + ": "
                               + QByteArray::number(files.size()) + " files");
            for (int i = 0; i < files.size() && i < 3; ++i) {
                if (files[i].lastModified().daysTo(QDateTime::currentDateTime()) > 3) break;
                const QString to = data + "/crash-" + files[i].fileName();
                QFile::remove(to);
                const bool ok = QFile::copy(files[i].absoluteFilePath(), to);
                GameStartup::write("NFSIISE", "  copied " + files[i].fileName().toLatin1() + (ok ? "" : " FAILED"));
                ++found;
            }
        }
        if (!found) GameStartup::write("NFSIISE", "No recent crash reports found");
    }
#endif

    w.doneCurrent();                    // the game thread takes the GL context
    GameStartup::write("NFSIISE", "GUI released OpenGL context");
    g_audio = &audio;
    w.startTicks();
    GameStartup::write("NFSIISE", "Started frontend timer and requested controller thread");

    GameThread gt;
    QObject::connect(&gt, SIGNAL(finished()), &host, SLOT(quit()), Qt::QueuedConnection);
    gt.dir = QDir::toNativeSeparators(data).replace('\\', '/').toLocal8Bit();
    gt.setStackSize(512 * 1024);
    GameStartup::write("NFSIISE", "Starting game thread with a 512 KB stack");
#ifdef Q_OS_SYMBIAN
    RThread watchdog;
    const TInt watchdogError = watchdog.Create(_L("GraphicsWatchdog"), StartupTrace::graphicsWatchdog,
                                               KDefaultStackSize, KMinHeapSize, 0x10000, 0);
    if (watchdogError == KErrNone) {
        watchdog.Resume();
        watchdog.Close();
    } else {
        GameStartup::write("NFSIISE", "Graphics watchdog unavailable: " + QByteArray::number(watchdogError));
    }
#endif
    gt.start();
    if (!gt.isRunning() && !gt.isFinished()) {
        GameStartup::write("NFSIISE", "Could not create game thread");
        QMessageBox::critical(&w, "Need For Speed II SE", "Could not create the game thread.");
        return 1;
    }

    StartupTrace::Sampler startupTrace;
    startupTrace.start();
    const int rc = app.exec();
    gt.wait();
    w.saveSettings();
    g_audio = 0;
    audio.close();
    g_widget = 0;
    return rc;
}

#include "main.moc"
