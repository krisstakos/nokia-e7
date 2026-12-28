/*
 * Ship of Harkinian (Ocarina of Time) on the Nokia E7: Qt 4.7 frontend.
 *
 * Owns the fullscreen GLES2 surface, input and audio. The game (merged into
 * libshipwright_e7.a) runs its game logic and rendering on this, the Qt main
 * thread, via soh_main(); audio synthesis runs on its own thread. libultraship's E7 backends (e7/gfx_e7.cpp,
 * e7/audio_e7.cpp) call back into the e7fe_* functions below to pump Qt
 * events, read keys, swap buffers and play sound.
 *
 * On top of the game frame: a touch overlay (floating stick + N64 buttons,
 * movable, mirrorable), rebindable QWERTY keys, an in-GL settings
 * menu (Menu / Esc / the hamburger button) with quality options, and the
 * keyboard bindings panel when the QWERTY slides open. HDMI TV out: the system
 * mirrors the screen; with the cable in, the touch buttons can hide and the
 * screen is kept from timing out. Settings: e7.ini next to the game data.
 */
#include "../../../../common/gamestartup/gamestartup.h"
#include "../../../../common/gamevolume/gamevolume.h"
#include <QApplication>
#include <QMessageBox>
#include <QGLWidget>
#include <QTimer>
#include <QSet>
#include <string.h>
#include <math.h>
#include <QElapsedTimer>
#include <cstdio>
#include <pthread.h>
#include <time.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <QKeyEvent>
#include <QKeySequence>
#include <QTouchEvent>
#include "e7pad_game.h"
#ifdef Q_OS_SYMBIAN
#include "e7pad_n64.h"
#endif
#include <QMouseEvent>
#include <QCloseEvent>
#include <QDir>
#include <QFileInfo>
#include <QDateTime>
#include <QLabel>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QAudioOutput>
#include <QAudioDeviceInfo>
#include <QIODevice>
#include <QByteArray>
#include <QMutex>
#include <QMutexLocker>
#include <QHash>
#include <QList>
#include <QQueue>
#include <qmath.h>
#include <unistd.h>
#include <GLES2/gl2.h>
#include "../glshadow/e7_glshadow.h"
#ifdef Q_OS_SYMBIAN
#include <e32property.h>
#include <e32std.h>
#include <hal.h>
#include <hal_data.h>
#include <accmonitor.h>
#endif

#include "../e7_frontend.h"
#include "../e7_timing.h"
#include "e7brightness.h"
#include "e7vibra.h"

// SoH's main() (soh/src/code/main.c, renamed by the E7 build)
extern "C" int soh_main(int argc, char* argv[]);

// phone volume keys (common/gamevolume, as in the other games): scales what
// AudioSink::pump() writes to the device
static GameVolume *gameVolume;

// The game's Rumble Pak (libultraship's ControllerRumble): on a DualShock 3/4 it
// runs the pad's motor instead of the phone's, with the same on/off and strength
// setting. Other pads (no rumble) keep the phone motor. The 2 s limit stops the
// pad if the game stalls with the motor on.
extern "C" void __real_e7vibra_motor(int on);
extern "C" void __wrap_e7vibra_motor(int on)
{
    if (!e7pad_can_rumble()) { __real_e7vibra_motor(on); return; }
    __real_e7vibra_motor(0);
    if (on && e7vibra_enabled()) e7pad_rumble(e7vibra_strength() / 100.0f, 0.0f, 2000);
    else e7pad_rumble(0.0f, 0.0f, 0);
}
static void stopRumble()
{
    e7vibra_stop();
    if (e7pad_can_rumble()) e7pad_rumble(0.0f, 0.0f, 0);
}

/* The engine's own stack. Symbian gives the main thread at most 80 KB and the
 * game ran soh_main on it: a deep call chain on loading a scene could
 * overflow it and kill the process with no log (as in Half-Life, where a map
 * load needed 256-512 KB). The engine stays on the GUI thread (GL, Qt events
 * and audio callbacks all stay where they were) but runs on a 1 MB heap block:
 * e7_on_stack switches sp for the call and back. */
static const int ENGINE_STACK = 1024 * 1024;
static char *g_engineStack;
static bool g_traceDirect = false;
static void traceFlush();
// the game thread's stack, for soh's by-name resource cache (game thread only)
extern "C" { char *g_e7GameStackLo, *g_e7GameStackHi; }
// the exe's read-only code segment: a name in it is a literal and never changes
extern "C" { const char *g_e7CodeLo, *g_e7CodeHi; }
static quintptr g_engineStackLo, g_engineStackHi;   // for the sampler's stack scan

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

static void sohMainFn(void *argv)
{
    soh_main(1, static_cast<char **>(argv));
}

static void runSohMain(char **argv)
{
    g_engineStack = static_cast<char *>(malloc(ENGINE_STACK));
    if (!g_engineStack) {
        GameStartup::write("Shipwright", "No memory for the engine stack: running on the main stack");
        soh_main(1, argv);
        return;
    }
    g_engineStackLo = reinterpret_cast<quintptr>(g_engineStack);
    g_engineStackHi = (g_engineStackLo + ENGINE_STACK - 64) & ~quintptr(15);
    TModuleMemoryInfo mi;
    if (RProcess().GetMemoryInfo(mi) == KErrNone) {
        g_e7CodeLo = reinterpret_cast<const char *>(mi.iCodeBase);
        g_e7CodeHi = g_e7CodeLo + mi.iCodeSize;
    }
    g_e7GameStackLo = reinterpret_cast<char *>(g_engineStackLo);
    g_e7GameStackHi = reinterpret_cast<char *>(g_engineStackLo + ENGINE_STACK);
    GameStartup::write("Shipwright", "Engine stack " + QByteArray::number(ENGINE_STACK / 1024) + " KB on the heap");
    e7_on_stack(argv, sohMainFn, reinterpret_cast<void *>(g_engineStackHi));
}

void e7_backup_game_config();

// state of the slide-out QWERTY: 1 open, 0 closed, -1 unknown (HWRM grip status,
// flip status as the fallback; 1 = open, 2 = closed)
static int keyboardSlide() {
#ifdef Q_OS_SYMBIAN
    if (QFile::exists("noslide")) return -1;     // debugging switch (emulator)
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
// screen to the TV by itself (640x360 -> 720p, an exact 2x); the game only
// adapts to it (touch buttons, screen timeout). Event driven, as in the sm64
// port: the accessory server notifies on the active scheduler (Qt's event
// loop), so there is no IPC round trip inside the frame loop. Needs no
// capabilities; where the monitor is missing (emulator) the state stays -1.
#ifdef Q_OS_SYMBIAN
class TvWatch : public MAccMonitorObserver {
public:
    TvWatch() : mon(0), state(-1) {
        if (QFile::exists("nohdmi")) return;     // debugging switch (emulator)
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

static int hdmiConnected() {
    static TvWatch *w = 0;
    if (!w) w = new TvWatch;
    return w->connected();
}

// keep the phone screen (and so the TV picture) from timing out
static void keepScreenOn() {
#ifdef Q_OS_SYMBIAN
    User::ResetInactivityTime();
#endif
}

/* ---------------------------------------------------------------------- */
/* section timing (e7_timing.h), averaged into perf.log by the perf meter  */

static double g_tMark[E7T_NMARKS];      // time of the latest mark of each kind
static int g_tLast = -1;                // latest mark kind
static double g_tSec[E7T_NMARKS];       // ms per section since the last report
static double g_tCpu[E7T_NMARKS];       // the game thread's own CPU ms in it
static double g_tMarkCpu[E7T_NMARKS];
extern "C" bool g_e7ClientArrays;   // gfx_opengl.cpp
static double g_tDur[E7T_NDUR];
static int g_tCount[E7T_NDUR];
static QMutex g_tLock;

// the calling thread's CPU time in ms (marks come from the game thread only)
static double threadCpuMs() {
#ifdef Q_OS_SYMBIAN
    TTimeIntervalMicroSeconds us;
    if (RThread().GetCpuTime(us) == KErrNone) return us.Int64() / 1000.0;
#endif
    return 0;
}

#ifdef Q_OS_SYMBIAN
static TThreadId g_gameTid;
static volatile bool g_haveGameTid = false;
#endif

void e7t_mark(int mark) {
#ifdef Q_OS_SYMBIAN
    if (!g_haveGameTid) { g_gameTid = RThread().Id(); g_haveGameTid = true; }
#endif
    const double now = e7_now_ms();
    const double cpu = threadCpuMs();
    if (g_tLast >= 0 && mark == g_tLast + 1) {
        g_tSec[g_tLast] += now - g_tMark[g_tLast];
        g_tCpu[g_tLast] += cpu - g_tMarkCpu[g_tLast];
    }
    g_tMark[mark] = now;
    g_tMarkCpu[mark] = cpu;
    g_tLast = mark;
}
void e7t_add(int slot, double ms) { QMutexLocker l(&g_tLock); g_tDur[slot] += ms; }
void e7t_count(int slot) { g_tCount[slot]++; }

// allocation counts per frame (-Wl,--wrap=malloc,...): the game side's heap
// traffic, all threads (unlocked counters: approximate)
static unsigned g_nMalloc, g_nFree, g_nRealloc, g_nMutex, g_nClock;

// file I/O during play (-Wl,--wrap=fread,read,fopen,open,...): libultraship
// loads resources from the .o2r archives on demand. All threads, unlocked.
static unsigned g_nRead, g_nOpen, g_nSeek, g_nStat;
static double g_readBytes, g_readMs, g_openMs, g_statMs;
extern "C" {
size_t __real_fread(void *, size_t, size_t, FILE *);
size_t __wrap_fread(void *p, size_t s, size_t n, FILE *f) {
    const double t = e7_now_ms();
    const size_t r = __real_fread(p, s, n, f);
    g_readMs += e7_now_ms() - t; g_nRead++; g_readBytes += double(r) * s;
    return r;
}
ssize_t __real_read(int, void *, size_t);
ssize_t __wrap_read(int fd, void *p, size_t n) {
    const double t = e7_now_ms();
    const ssize_t r = __real_read(fd, p, n);
    g_readMs += e7_now_ms() - t; g_nRead++; if (r > 0) g_readBytes += r;
    return r;
}
FILE *__real_fopen(const char *, const char *);
FILE *__wrap_fopen(const char *path, const char *mode) {
    const double t = e7_now_ms();
    FILE *r = __real_fopen(path, mode);
    g_openMs += e7_now_ms() - t; g_nOpen++;
    return r;
}
int __real_open(const char *, int, ...);
int __wrap_open(const char *path, int flags, int mode) {
    const double t = e7_now_ms();
    const int r = __real_open(path, flags, mode);
    g_openMs += e7_now_ms() - t; g_nOpen++;
    return r;
}
int __real_stat(const char *, struct stat *);
int __wrap_stat(const char *path, struct stat *st) {
    const double t = e7_now_ms();
    const int r = __real_stat(path, st);
    g_statMs += e7_now_ms() - t; g_nStat++;
    return r;
}
int __real_fseek(FILE *, long, int);
int __wrap_fseek(FILE *f, long o, int w) { g_nSeek++; return __real_fseek(f, o, w); }
int __real_fseeko(FILE *, off_t, int);
int __wrap_fseeko(FILE *f, off_t o, int w) { g_nSeek++; return __real_fseeko(f, o, w); }
off_t __real_lseek(int, off_t, int);
off_t __wrap_lseek(int fd, off_t o, int w) { g_nSeek++; return __real_lseek(fd, o, w); }
}
extern "C" void e7_spin_lock(void);
extern "C" void e7_spin_unlock(void);

#ifdef Q_OS_SYMBIAN
// Every thread on the phone with its CPU time since the last call (from
// NFSIISE): ours, the window server, the GL driver's, the idle "Null" thread
struct ThreadUse { qint64 us; QByteArray name; };
static QByteArray threadCpuReport(qint64 intervalMs) {
    static QHash<quint64, qint64> last;
    QList<ThreadUse> uses;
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
            if (err == KErrNotSupported) return " | thread cpu: not supported";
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
        ThreadUse u;
        u.us = used;
        u.name = full;
        uses.append(u);
    }
    last = now;
    if (uses.isEmpty() || intervalMs <= 0) return QByteArray();
    QByteArray out = " | cpu ms/s: busy " + QByteArray::number(totalUs / intervalMs)
        + (idleUs >= 0 ? " idle " + QByteArray::number(idleUs / intervalMs) : QByteArray());
    for (int n = 0; n < 8 && !uses.isEmpty(); ++n) {
        int best = 0;
        for (int i = 1; i < uses.size(); ++i)
            if (uses[i].us > uses[best].us) best = i;
        const ThreadUse u = uses.takeAt(best);
        if (u.us * 100 < intervalMs * 1000) break;   // under 10 ms/s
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


// A clock read cost ~90 us on the E7: libsymcxx's symcxx_clock_gettime (all
// game code and libstdc++'s steady_clock call it instead of clock_gettime)
// fakes CLOCK_MONOTONIC from gettimeofday under a pthread mutex. Monotonic
// time (frame pacing, timers, chrono) comes from the kernel's fast counter
// instead; other clocks go to the original. -Wl,--wrap=symcxx_clock_gettime
extern "C" int __real_symcxx_clock_gettime(clockid_t, struct timespec *);
extern "C" int __wrap_symcxx_clock_gettime(clockid_t id, struct timespec *ts) {
    g_nClock++;
#ifdef Q_OS_SYMBIAN
    if (id == CLOCK_MONOTONIC && ts) {
        static TInt freq = 0;
        static TBool up = ETrue;
        static TUint32 last = 0;
        static TUint64 high = 0;     // wraps of the 32-bit counter, in counts
        if (!freq) {
            if (HAL::Get(HALData::EFastCounterFrequency, freq) != KErrNone || freq <= 0) freq = -1;
            TInt countsUp = 1;
            if (HAL::Get(HALData::EFastCounterCountsUp, countsUp) == KErrNone) up = countsUp != 0;
        }
        if (freq > 0) {
            TUint64 counts;
            e7_spin_lock();               // e7_atomics.c: no kernel call
            TUint32 c = User::FastCounter();
            if (!up) c = ~c;
            if (c < last) high += TUint64(1) << 32;
            last = c;
            counts = high + c;
            e7_spin_unlock();
            ts->tv_sec = time_t(counts / TUint64(freq));
            ts->tv_nsec = long((counts % TUint64(freq)) * 1000000000ULL / TUint64(freq));
            return 0;
        }
    }
#endif
    return __real_symcxx_clock_gettime(id, ts);
}
extern "C" void *__real_malloc(size_t);
extern "C" void __real_free(void *);
extern "C" void *__real_realloc(void *, size_t);
extern "C" void *__real_calloc(size_t, size_t);
extern "C" int __real_pthread_mutex_lock(pthread_mutex_t *);
extern "C" void *__wrap_malloc(size_t n) { g_nMalloc++; return __real_malloc(n); }
extern "C" void __wrap_free(void *p) { if (p) g_nFree++; __real_free(p); }
extern "C" void *__wrap_realloc(void *p, size_t n) { g_nRealloc++; return __real_realloc(p, n); }
extern "C" void *__wrap_calloc(size_t a, size_t b) { g_nMalloc++; return __real_calloc(a, b); }
extern "C" int __wrap_pthread_mutex_lock(pthread_mutex_t *m) { g_nMutex++; return __real_pthread_mutex_lock(m); }

// one perf.log line of per-frame averages over n frames, then reset
extern "C" { extern long long g_e7TexBytes; extern unsigned g_e7TexOom, g_e7TexCount; extern unsigned g_e7ImGuiVtx, g_e7ImGuiSkipped; }
// ---- perf.log ----
// Always on, so it has to cost nothing: every 30 pictures the game thread copies the
// counters, and a low-priority thread turns them into text and appends it now and
// then (nolog.on: not at all). Until 4.7.20 the game thread formatted and wrote the
// file itself, one of the stutters it was there to find.
struct IoCounts { unsigned malloc, free, realloc, mutex, clock, read, open, seek, stat;
                  double readBytes, readMs, openMs, statMs; };
struct PerfRec {
    int n, state, scene, res, aa;
    float fps, work, maxWork, gpu, maxGpu, swap, tps;
    unsigned skipped;
    int hist[4];                    // pictures shown after <=55, <=75, <=105, more ms
    double sec[E7T_NMARKS], cpu[E7T_NMARKS], dur[E7T_NDUR];
    int count[E7T_NDUR];
    IoCounts c;
    unsigned glHits, glMisses, texCount, texOom, guiVtx, guiSkipped;
    long long texBytes;
};
extern "C" { extern unsigned g_e7ShadersMade; extern double g_e7ShaderMs; void e7shaders_save(void); }
// one picture that came late, with what the time went into
struct SlowRec {
    float at, ms, work, sec[6], cpu[6], audio, present, readMs, openMs, readKb;
    int scene, ticks, draws, texup, reads, opens, shaders; unsigned mallocs; float shaderMs;
};
enum { MAX_PERF = 64, MAX_SLOW = 64 };
static PerfRec g_perfRecs[MAX_PERF];
static SlowRec g_slowRecs[MAX_SLOW];
static int g_nPerf, g_nSlow, g_slowLost;
static QByteArray g_perfExtra;      // sample.on: the threads' CPU use
static QMutex g_perfLock;           // the records: held for a copy only
static bool g_logOn = true;         // nolog.on
static bool g_profile = false;      // sample.on: the sampling profiler, GPU timing, CPU use per thread

static IoCounts ioCounts() {
    const IoCounts c = { g_nMalloc, g_nFree, g_nRealloc, g_nMutex, g_nClock, g_nRead, g_nOpen, g_nSeek, g_nStat,
                         g_readBytes, g_readMs, g_openMs, g_statMs };
    return c;
}

// copies the counters since the last report, then resets them
static void e7t_take(PerfRec &r) {
    QMutexLocker l(&g_tLock);
    memcpy(r.sec, g_tSec, sizeof(g_tSec));
    memcpy(r.cpu, g_tCpu, sizeof(g_tCpu));
    memcpy(r.dur, g_tDur, sizeof(g_tDur));
    memcpy(r.count, g_tCount, sizeof(g_tCount));
    r.c = ioCounts();
    static unsigned h0, m0;
    const unsigned h = e7gl_shadow_hits(), m = e7gl_shadow_misses();
    r.glHits = h - h0; r.glMisses = m - m0;
    h0 = h; m0 = m;
    r.texCount = g_e7TexCount; r.texBytes = g_e7TexBytes; r.texOom = g_e7TexOom;
    r.guiVtx = g_e7ImGuiVtx; r.guiSkipped = g_e7ImGuiSkipped;
    g_nRead = g_nOpen = g_nSeek = g_nStat = 0;
    g_readBytes = 0;
    g_readMs = g_openMs = g_statMs = 0;
    g_nMalloc = g_nFree = g_nRealloc = g_nMutex = g_nClock = 0;
    memset(g_tSec, 0, sizeof(g_tSec));
    memset(g_tCpu, 0, sizeof(g_tCpu));
    memset(g_tDur, 0, sizeof(g_tDur));
    memset(g_tCount, 0, sizeof(g_tCount));
}

static QByteArray e7t_report(const PerfRec &r) {
    const int n = r.n;
    static const char *const secNames[] = { "game", "gui", "fast3d", "gui2", "post", "audiowait" };
    QByteArray out("   ");
    for (int i = 0; i < 6; i++)
        out += QByteArray(" ") + secNames[i] + " " + QByteArray::number(r.sec[i] / n, 'f', 1)
             + "/" + QByteArray::number(r.cpu[i] / n, 'f', 1);
    out += " | audiothread " + QByteArray::number(r.dur[E7T_AUDIO_THREAD] / n, 'f', 1);
    out += " zclear " + QByteArray::number(r.dur[E7T_GL_DRAWCALL] / n, 'f', 1)
         + " (" + QByteArray::number(double(r.count[E7T_GL_DRAWCALL]) / n, 'f', 1) + ")"
         + (g_e7ClientArrays ? " (client arrays)" : " (vbo)");
    out += " draws " + QByteArray::number(r.count[E7T_GL_DRAW] / n)
         + " texup " + QByteArray::number(double(r.count[E7T_TEX_UPLOAD]) / n, 'f', 1);
    out += " present " + QByteArray::number(r.dur[E7T_PRESENT] / n, 'f', 1);
    {
        static const char *const cn[] = { "bind", "active", "sampler", "prog", "unif", "vp", "sciss", "fbo", "blend", "depth" };
        out += " | calls";
        for (int i = 0; i < 10; i++) {
            out += QByteArray(" ") + cn[i] + " " + QByteArray::number(double(r.count[E7T_C_BIND + i]) / n, 'f', 1);
        }
    }
    out += " | malloc " + QByteArray::number(r.c.malloc / n) + " free " + QByteArray::number(r.c.free / n)
         + " realloc " + QByteArray::number(r.c.realloc / n) + " mutex " + QByteArray::number(r.c.mutex / n)
         + " clock " + QByteArray::number(r.c.clock / n)
         + " glget " + QByteArray::number(double(r.glHits) / n, 'f', 1) + "/" + QByteArray::number(double(r.glMisses) / n, 'f', 1)
         + " | tex " + QByteArray::number(r.texCount) + " " + QByteArray::number(double(r.texBytes) / 1048576.0, 'f', 1)
         + " MB oom " + QByteArray::number(r.texOom)
         + " | imgui vtx " + QByteArray::number(r.guiVtx) + " skipped " + QByteArray::number(r.guiSkipped)
         + " | file: reads " + QByteArray::number(double(r.c.read) / n, 'f', 1)
         + " " + QByteArray::number(double(r.c.readBytes) / n / 1024.0, 'f', 1) + " KB "
         + QByteArray::number(r.c.readMs / n, 'f', 1) + " ms, opens " + QByteArray::number(double(r.c.open) / n, 'f', 1)
         + " " + QByteArray::number(r.c.openMs / n, 'f', 1) + " ms, seeks " + QByteArray::number(double(r.c.seek) / n, 'f', 1)
         + ", stats " + QByteArray::number(double(r.c.stat) / n, 'f', 1) + " " + QByteArray::number(r.c.statMs / n, 'f', 1) + " ms";
    return out;
}

// 4_7_21: qmake can't pass a quoted string to the Symbian build
#define E7_STR2(x) #x
#define E7_STR(x) E7_STR2(x)

static QString dataDir();
static void perfLogFlush() {
    static QMutex fileLock;             // the log thread, or the game stopping
    static PerfRec recs[MAX_PERF];
    static SlowRec slow[MAX_SLOW];
    QMutexLocker f(&fileLock);
    e7shaders_save();               // the programs this session had to make, for the next one
    if (!g_logOn) return;
    int n, ns, lost;
    QByteArray extra;
    {
        QMutexLocker l(&g_perfLock);
        n = g_nPerf; ns = g_nSlow; lost = g_slowLost;
        memcpy(recs, g_perfRecs, n * sizeof(PerfRec));
        memcpy(slow, g_slowRecs, ns * sizeof(SlowRec));
        extra = g_perfExtra;
        g_perfExtra = QByteArray();
        g_nPerf = g_nSlow = g_slowLost = 0;
    }
    if (!n && !ns) return;
    QByteArray out;
    char line[640];
    for (int i = 0; i < n; i++) {
        const PerfRec &r = recs[i];
        snprintf(line, sizeof(line), "state %d scene %d res %d aa %d fps %.1f cpu %.1f (max %.1f) gpu %.1f (max %.1f) swap %.1f ticks %.1f skipped %u hist %d/%d/%d/%d\n",
                 r.state, r.scene, r.res, r.aa, r.fps, r.work, r.maxWork, r.gpu, r.maxGpu, r.swap, r.tps, r.skipped,
                 r.hist[0], r.hist[1], r.hist[2], r.hist[3]);
        out += line;
        out += e7t_report(r) + "\n";
    }
    for (int i = 0; i < ns; i++) {
        const SlowRec &r = slow[i];
        snprintf(line, sizeof(line), "late at %.1f s: %.0f ms (work %.0f) scene %d ticks %d | game %.0f/%.0f gui %.0f/%.0f fast3d %.0f/%.0f gui2 %.0f/%.0f post %.0f/%.0f audiowait %.0f/%.0f | audio %.0f present %.0f | draws %d texup %d shaders %d %.0f ms malloc %u | reads %d %.0f KB %.0f ms opens %d %.0f ms\n",
                 r.at, r.ms, r.work, r.scene, r.ticks, r.sec[0], r.cpu[0], r.sec[1], r.cpu[1], r.sec[2], r.cpu[2],
                 r.sec[3], r.cpu[3], r.sec[4], r.cpu[4], r.sec[5], r.cpu[5], r.audio, r.present,
                 r.draws, r.texup, r.shaders, r.shaderMs, r.mallocs, r.reads, r.readKb, r.readMs, r.opens, r.openMs);
        out += line;
    }
    if (lost) out += "late: " + QByteArray::number(lost) + " more not kept\n";
    out += extra;
    const QByteArray path = QDir::toNativeSeparators(dataDir() + "/perf.log").toLocal8Bit();
    static bool first = true;
    struct stat st;
    const bool fresh = first && __real_stat(path.constData(), &st) == 0 && st.st_size > 4 * 1024 * 1024;
    if (FILE *file = __real_fopen(path.constData(), fresh ? "w" : "a")) {
        if (first) out = "=== Shipwright " E7_STR(E7_VER) " ===\n" + out;
        first = false;
        fwrite(out.constData(), 1, out.size(), file);
        fclose(file);
    }
}

extern "C" void e7_background_thread_started(void) {
#ifdef Q_OS_SYMBIAN
    RThread().SetPriority(EPriorityMuchLess);
#endif
}

static void *perfLogMain(void *) {
    e7_background_thread_started();
    for (;;) {
        sleep(30);
        perfLogFlush();
    }
    return 0;
}

/* ---------------------------------------------------------------------- */
/* audio: the game's audio thread queues s16 PCM; the Qt thread feeds the */
/* device (QAudioOutput isn't thread-safe)                                 */

class AudioSink {
public:
    AudioSink() : out(0), dev(0), inRate(32000), outRate(32000), deviceBytes(0), phase(0) { last[0] = last[1] = 0; }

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
            // DevSound does 48k/44.1k; resample linearly if the game's rate is refused
            fmt.setFrequency(48000);
            if (!info.isFormatSupported(fmt)) fmt = info.nearestFormat(fmt);
        }
        inRate = rate;
        outRate = fmt.frequency();
        GameStartup::write("Shipwright", "Audio: game " + QByteArray::number(rate) + " Hz, device "
                           + QByteArray::number(outRate) + " Hz" + (rate != outRate ? " (resampled)" : ""));
        out = new QAudioOutput(info, fmt);
        out->setBufferSize(outRate * 4 / 8);   // ~125 ms
        dev = out->start();
        if (!dev) { delete out; out = 0; return false; }
        return true;
    }

    // game audio thread
    void write(const char *buf, int len) {
        QMutexLocker lock(&mutex);
        if (!out) return;
        if (outRate == inRate) pending.append(buf, len);
        else resampleAppend(reinterpret_cast<const qint16 *>(buf), len / 4);
    }

    // game audio thread: in input-rate bytes, which is what the game reasons in
    int queuedBytes() {
        QMutexLocker lock(&mutex);
        const qint64 total = pending.size() + deviceBytes;
        return int(total * inRate / outRate);
    }

    // Qt thread
    void pump() {
        QMutexLocker lock(&mutex);
        if (!out) return;
        deviceBytes = qMax(0, out->bufferSize() - out->bytesFree());
        const int n = qMin(out->bytesFree(), pending.size()) & ~3;
        if (n <= 0) return;
        const qint64 written = gameVolume ? gameVolume->write(dev, pending.constData(), n)
                                          : dev->write(pending.constData(), n);
        if (written > 0) pending.remove(0, int(written));
    }

    void suspend() { QMutexLocker lock(&mutex); if (out) out->suspend(); }
    void resume()  { QMutexLocker lock(&mutex); if (out) out->resume(); }

    void close() {
        QMutexLocker lock(&mutex);
        if (out) { out->stop(); delete out; out = 0; dev = 0; }
        pending.clear();
    }

private:
    // linear interpolation, keeps the fractional position across calls. phase is
    // relative to in[0]; -1..0 interpolates from the previous call's last frame
    // (dropping that span instead clicked and ran fast at every block boundary)
    // 16.16 fixed point; the output block is sized once and written in place
    void resampleAppend(const qint16 *in, int frames) {
        if (frames <= 0) return;
        const qint64 step = (qint64(inRate) << 16) / outRate;
        qint64 pos = qint64(floor(phase * 65536.0));
        const qint64 end = qint64(frames - 1) << 16;
        const int count = pos < end ? int((end - pos + step - 1) / step) : 0;
        const int at = pending.size();
        pending.resize(at + count * 4);
        qint16 *o = reinterpret_cast<qint16 *>(pending.data() + at);
        for (int k = 0; k < count; k++, pos += step) {
            const int i = int(pos >> 16), f = int(pos & 0xffff) >> 1;   // 15 bits: no int overflow
            const qint16 *a = i < 0 ? last : in + i * 2;
            const qint16 *b = in + (i + 1) * 2;
            o[k * 2]     = qint16(a[0] + (((b[0] - a[0]) * f) >> 15));
            o[k * 2 + 1] = qint16(a[1] + (((b[1] - a[1]) * f) >> 15));
        }
        phase = double(pos) / 65536.0 - frames;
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
    qint16 last[2];             // previous block's final frame, for resampleAppend
};

/* ---------------------------------------------------------------------- */
/* actions: what the player binds. Each one is sent to the game as the PC  */
/* set-1 scancode of libultraship's default N64 keyboard mapping          */

enum {
    // libultraship's default N64 keyboard mapping (ControllerDefaultMappings)
    SC_ESC = 0x01, SC_W = 0x11, SC_E = 0x12, SC_R = 0x13, SC_T = 0x14,
    SC_A = 0x1E, SC_S = 0x1F, SC_D = 0x20, SC_F = 0x21, SC_G = 0x22, SC_H = 0x23,
    SC_Z = 0x2C, SC_X = 0x2D, SC_C = 0x2E, SC_SPACE = 0x39,
    SC_UP = 0x148, SC_LEFT = 0x14B, SC_RIGHT = 0x14D, SC_DOWN = 0x150
};

struct ActionDef { const char *id; const char *title; int sc; int key1; int key2; };

// two key slots per action; defaults suit the E7 slide-out QWERTY: walk with
// the left hand (WASD) or the arrow keys, act with the right
static const ActionDef ACTIONS[] = {
    { "a",      "A (action / talk)",   SC_X,     Qt::Key_K,      Qt::Key_Space },
    { "b",      "B (sword / back)",    SC_C,     Qt::Key_J,      Qt::Key_Control },
    { "z",      "Z (target)",          SC_Z,     Qt::Key_L,      Qt::Key_Shift },
    { "left",   "Stick left",          SC_A,     Qt::Key_A,      Qt::Key_Left },
    { "right",  "Stick right",         SC_D,     Qt::Key_D,      Qt::Key_Right },
    { "up",     "Stick up",            SC_W,     Qt::Key_W,      Qt::Key_Up },
    { "down",   "Stick down",          SC_S,     Qt::Key_S,      Qt::Key_Down },
    { "start",  "Start (pause menu)",  SC_SPACE, Qt::Key_Return, Qt::Key_P },
    { "cdown",  "C-Down (item)",       SC_DOWN,  Qt::Key_N,      Qt::Key_M },
    { "cleft",  "C-Left (item)",       SC_LEFT,  Qt::Key_U,      0 },
    { "cright", "C-Right (item)",      SC_RIGHT, Qt::Key_O,      0 },
    { "cup",    "C-Up (look / Navi)",  SC_UP,    Qt::Key_I,      0 },
    { "r",      "R (shield)",          SC_R,     Qt::Key_E,      0 },
    { "l",      "L (map)",             SC_E,     Qt::Key_Q,      0 },
    { "dup",    "D-Up",                SC_T,     Qt::Key_T,      0 },
    { "ddown",  "D-Down",              SC_G,     Qt::Key_G,      0 },
    { "dleft",  "D-Left",              SC_F,     Qt::Key_F,      0 },
    { "dright", "D-Right",             SC_H,     Qt::Key_H,      0 }
};
static const int NACT = int(sizeof(ACTIONS) / sizeof(ACTIONS[0]));
enum { A_A, A_B, A_Z, A_LEFT, A_RIGHT, A_UP, A_DOWN, A_START, A_CDOWN, A_CLEFT, A_CRIGHT, A_CUP, A_R };

struct TouchBtn {
    const char *id;       // also the icon id
    int action;           // -1: opens the menu
    float defX, defY;     // centre in the virtual 640x360 space (stick on the left)
    float size;           // diameter, virtual pixels
    bool  fixed;          // not draggable, always opaque
};

// N64 layout: big A, B left of it, the four C buttons (items) as a diamond
// above them, Z (target) and R (shield) towards the middle for the thumb,
// Start at the top
static const TouchBtn TBTN[] = {
    { "A",      A_A,      574, 300,  88, false },
    { "B",      A_B,      474, 318,  68, false },
    { "CDOWN",  A_CDOWN,  540, 226,  54, false },
    { "CLEFT",  A_CLEFT,  486, 176,  54, false },
    { "CRIGHT", A_CRIGHT, 594, 176,  54, false },
    { "CUP",    A_CUP,    540, 126,  54, false },
    { "Z",      A_Z,      398, 300,  66, false },
    { "R",      A_R,      404, 214,  58, false },
    { "START",  A_START,  596,  44,  52, false },
    { "GEAR",   -1,        40,  40,  48, true  }
};
static const int NTB = int(sizeof(TBTN) / sizeof(TBTN[0]));

enum { AA_OFF = 0, AA_FXAA, AA_SSAA };

struct Config {
    int key[NACT][2];
    int touchMode;          // 0 off, 1 auto (buttons hidden while the keyboard is used), 2 always,
                            // 3 hidden (stick + buttons work, only the menu gear is drawn)
    int tvHide;             // 1: while an HDMI cable is in, act like touch mode "hidden"
    int opacity;            // 20..100
    int size;               // 60..140 %
    int swap;               // 0: stick left, buttons right; 1: mirrored
    float bx[NTB], by[NTB]; // button centres (unmirrored layout)
    int res;                // 3D resolution: 0 640x360, 1 480x270, 2 320x180
    int aa;                 // AA_OFF, AA_FXAA (post-process), AA_SSAA (1.5x supersampling)
    int texFilter;          // 0 N64 three-point, 1 smooth (bilinear), 2 pixelated
    int fps;                // 20 (the game's own rate), 30 or 60 (interpolated)
    int vibra;              // 1: phone vibration (the game's rumble)
    int vibraStrength;      // 10..100 %
    int perf;               // 1: perf meter on screen (perf.log is written either way)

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
        touchMode = 1; swap = 0; tvHide = 1;
        res = 0; aa = AA_FXAA; texFilter = 0; fps = 20; perf = 0;
        vibra = 1; vibraStrength = E7VIBRA_DEFAULT_STRENGTH;
    }

    void load(const QString &file) {
        QSettings s(file, QSettings::IniFormat);
        for (int i = 0; i < NACT; i++)
            for (int j = 0; j < 2; j++)
                key[i][j] = s.value(QString("keys/%1_%2").arg(ACTIONS[i].id).arg(j), key[i][j]).toInt();
        touchMode = qBound(0, s.value("touch/mode", touchMode).toInt(), 3);
        tvHide    = s.value("touch/tv_hide", tvHide).toInt() ? 1 : 0;
        opacity   = qBound(20, s.value("touch/opacity", opacity).toInt(), 100);
        size      = qBound(60, s.value("touch/size", size).toInt(), 140);
        swap      = s.value("touch/swap", swap).toInt() ? 1 : 0;
        for (int i = 0; i < NTB; i++) {
            bx[i] = s.value(QString("layout/%1_x").arg(TBTN[i].id), bx[i]).toDouble();
            by[i] = s.value(QString("layout/%1_y").arg(TBTN[i].id), by[i]).toDouble();
        }
        res        = qBound(0, s.value("video/res", res).toInt(), 2);
        aa         = qBound(int(AA_OFF), s.value("video/aa", aa).toInt(), int(AA_SSAA));
        texFilter  = qBound(0, s.value("video/tex_filter", texFilter).toInt(), 2);
        fps        = s.value("video/fps", fps).toInt();
        if (fps != 30 && fps != 60) fps = 20;
        perf       = s.value("debug/perf", perf).toInt() ? 1 : 0;
        vibra      = s.value("vibra/on", vibra).toInt() ? 1 : 0;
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
        s.setValue("touch/swap", swap);
        s.setValue("touch/tv_hide", tvHide);
        for (int i = 0; i < NTB; i++) {
            s.setValue(QString("layout/%1_x").arg(TBTN[i].id), bx[i]);
            s.setValue(QString("layout/%1_y").arg(TBTN[i].id), by[i]);
        }
        s.setValue("video/res", res);
        s.setValue("video/aa", aa);
        s.setValue("video/tex_filter", texFilter);
        s.setValue("video/fps", fps);
        s.setValue("debug/perf", perf);
        s.setValue("vibra/on", vibra);
        s.setValue("vibra/strength", vibraStrength);
        s.sync();
    }

    float resMul() const {
        static const float R[3] = { 1.0f, 0.75f, 0.5f };
        return R[res] * (aa == AA_SSAA ? 1.5f : 1.0f);
    }
};

static Config g_cfg;
static QString g_cfgFile;

static QString keyName(int k) {
    if (!k) return QString("-");
    switch (k) {
    case Qt::Key_Control: return "Ctrl";
    case Qt::Key_Shift:   return "Shift";
    case Qt::Key_Alt:     return "Alt";
    case Qt::Key_Return:  return "Enter";
    case Qt::Key_Enter:   return "Enter";
    case Qt::Key_Space:   return "Space";
    case Qt::Key_Up:      return "Up";
    case Qt::Key_Down:    return "Down";
    case Qt::Key_Left:    return "Left";
    case Qt::Key_Right:   return "Right";
    default: break;
    }
    const QString n = QKeySequence(k).toString();
    return n.isEmpty() ? QString("#%1").arg(k) : n;
}

// the last game input came from the keyboard: the game's button prompts show
// the bound keys (e7fe_button_label) instead of the N64 buttons
static bool g_showKeys;

/* ---------------------------------------------------------------------- */
/* key events to the game, refcounted: touch and keys can hold the same    */

struct KeyEvent { int sc; bool down; };
static QQueue<KeyEvent> g_keyQueue;
static QHash<int, int> g_keyRefs;

static void pressKey(int sc, bool down) {
    int &n = g_keyRefs[sc];
    if (down) {
        if (n++ == 0) { KeyEvent e = { sc, true }; g_keyQueue.enqueue(e); }
    } else if (n > 0) {
        if (--n == 0) { KeyEvent e = { sc, false }; g_keyQueue.enqueue(e); }
    }
}

static const char *scName(int sc) {
    for (int i = 0; i < NACT; i++)
        if (ACTIONS[i].sc == sc) return ACTIONS[i].title;
    return sc == SC_ESC ? "Esc" : "?";
}

/* ---------------------------------------------------------------------- */
/* GL helpers                                                              */

static const char *VS =
    "attribute vec2 pos; attribute vec2 uv; uniform vec2 scale; varying vec2 v;\n"
    "void main(){ v = uv; gl_Position = vec4(pos.x*scale.x-1.0, 1.0-pos.y*scale.y, 0.0, 1.0); }\n";
static const char *FS =
    "precision mediump float; varying vec2 v; uniform sampler2D tex; uniform float alpha;\n"
    "void main(){ vec4 c = texture2D(tex, v); gl_FragColor = vec4(c.rgb, c.a*alpha); }\n";

// FXAA ("FXAA 3.11 console"-style reduced filter): 4 diagonal taps + centre
// find the edge direction, 4 taps along it blend; 9 fetches
static const char *FXAA_VS =
    "attribute vec2 pos; attribute vec2 uv; uniform vec2 scale; uniform vec2 rcp;\n"
    "varying vec2 v; varying vec4 d0; varying vec4 d1;\n"
    "void main(){ v = uv;\n"
    "  d0 = vec4(uv - rcp, uv + vec2(rcp.x, -rcp.y));\n"
    "  d1 = vec4(uv + vec2(-rcp.x, rcp.y), uv + rcp);\n"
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

// Light edge AA (the default "Fast" mode, as in SpaghettiKart): FXAA's 4 taps along
// the edge are dependent reads, and the VideoCore's fill rate made the 9-tap
// filter cost ~26 ms a frame. Here every tap comes from a varying: 4 bilinear
// taps half a texel off on the diagonals (each one a 2x2 average) give a 3x3
// tent blur, blended in where the local contrast is high. 5 fetches.
// fxaa9.on picks the 9-tap filter above.
// The contrast is taken from green alone: against a full luminance the picture
// differs by 0.03 of 255 on average (under 1 for 99% of the pixels).
static const char *EDGEAA_FS =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "#define HP highp\n"
    "#else\n"
    "#define HP mediump\n"
    "#endif\n"
    "precision mediump float;\n"
    "uniform sampler2D tex;\n"
    "varying HP vec2 v; varying HP vec4 d0; varying HP vec4 d1;\n"
    "void main(){\n"
    "  vec3 m = texture2D(tex, v).rgb;\n"
    "  vec3 a = texture2D(tex, d0.xy).rgb;\n"
    "  vec3 b = texture2D(tex, d0.zw).rgb;\n"
    "  vec3 c = texture2D(tex, d1.xy).rgb;\n"
    "  vec3 d = texture2D(tex, d1.zw).rgb;\n"
    "  vec4 l = vec4(a.g, b.g, c.g, d.g);\n"
    "  float lM = m.g;\n"
    "  float lMax = max(lM, max(max(l.x, l.y), max(l.z, l.w)));\n"
    "  float lMin = min(lM, min(min(l.x, l.y), min(l.z, l.w)));\n"
    "  float k = clamp((lMax - lMin) * 4.0 - 0.15, 0.0, 1.0);\n"
    "  gl_FragColor = vec4(mix(m, (a + b + c + d) * 0.25, k), 1.0);\n"
    "}\n";
// the filter up to 4.7.22, for aatest.on
static const char *EDGEAA_OLD_FS =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "#define HP highp\n"
    "#else\n"
    "#define HP mediump\n"
    "#endif\n"
    "precision mediump float;\n"
    "uniform sampler2D tex;\n"
    "varying HP vec2 v; varying HP vec4 d0; varying HP vec4 d1;\n"
    "const vec3 L = vec3(0.299, 0.587, 0.114);\n"
    "void main(){\n"
    "  vec3 m = texture2D(tex, v).rgb;\n"
    "  vec3 a = texture2D(tex, d0.xy).rgb;\n"
    "  vec3 b = texture2D(tex, d0.zw).rgb;\n"
    "  vec3 c = texture2D(tex, d1.xy).rgb;\n"
    "  vec3 d = texture2D(tex, d1.zw).rgb;\n"
    "  vec4 l = vec4(dot(a, L), dot(b, L), dot(c, L), dot(d, L));\n"
    "  float lM = dot(m, L);\n"
    "  float lMax = max(lM, max(max(l.x, l.y), max(l.z, l.w)));\n"
    "  float lMin = min(lM, min(min(l.x, l.y), min(l.z, l.w)));\n"
    "  float k = clamp((lMax - lMin) * 4.0 - 0.15, 0.0, 1.0);\n"
    "  gl_FragColor = vec4(mix(m, (a + b + c + d) * 0.25, k), 1.0);\n"
    "}\n";

/* ---------------------------------------------------------------------- */
/* the game widget                                                         */

// menu pages (drawn into the GL surface: a native dialog kills the EGL context)
enum { PAGE_NONE = 0, PAGE_MAIN, PAGE_KEYS, PAGE_CAPTURE, PAGE_HELP };
enum { M_RESUME, M_TOUCH, M_OPACITY, M_SIZE, M_MOVE, M_SWAP, M_TV, M_KEYS, M_HELP,
       M_RES, M_AA, M_FILTER, M_FPS, M_PERF, M_VIBRA, M_VIBSTR, M_BRIGHT, M_QUIT, M_COUNT };

static QString dataDir();

#ifdef Q_OS_SYMBIAN
// The game's audio synthesis thread (OTRGlobals.cpp OTRAudio_Thread). One core:
// at the game thread's priority, waking it each frame pushed the game thread
// aside (29% of its blocked time in notify_one). One step below, it runs while
// the game thread waits on the GPU; the frame's end still waits for it.
// audiohi.on keeps the old priority.
extern "C" void e7_audio_thread_started(void)
{
    if (QFile::exists(dataDir() + "/audiohi.on")) {
        GameStartup::write("Shipwright", "audiohi.on: audio thread at normal priority");
        return;
    }
    RThread().SetPriority(EPriorityLess);
    GameStartup::write("Shipwright", "Audio thread priority lowered");
}
#endif
// e7/e7_prof_state.c
extern "C" int e7prof_state(void);   // 0 menus, 1 title demo, 2 save file
extern "C" int e7prof_scene(void);
extern "C" { extern unsigned g_e7GameTicks, g_e7SkippedDraws; }

class GameWidget;
static GameWidget *g_widget = 0;
static AudioSink *g_audio = 0;
static bool g_running = true;

#ifdef Q_OS_SYMBIAN
// The controller thread, with its Symbian thread id so the GUI side can tell
// whether it is still alive (a thread that dies leaves no trace in e7pad.log).
class SkGamepad : public E7Gamepad {
public:
    explicit SkGamepad(e7pad::MotionMode m) : E7Gamepad(m), tid(0) {}
    volatile TUint tid;
protected:
    void run() { tid = RThread().Id(); E7Gamepad::run(); }
};
#else
typedef E7Gamepad SkGamepad;
#endif

class GameWidget : public QGLWidget {
    Q_OBJECT
public:
    explicit GameWidget(const QGLFormat &fmt)
        : QGLWidget(fmt), gamepad(e7pad::TiltSteering), padStarted(false), padOff(false), padStatus(-1), started(false), active(true), glReady(false), touchSeen(false),
          editing(false), keyboardUsed(false), qualityDirty(true), frames(0),
          prog(0), uAlpha(0), fxaaProg(0), fxaa9(false), uFxaaRcp(0), frameTex(0), frameTexW(0), frameTexH(0), srcTex(0), aaCopy(false), menuTex(0),
          stickId(-1), sx(0), sy(0), kx(0), ky(0), editSel(-1),
          page(PAGE_NONE), sel(0), scroll(0), capAction(0), capSlot(0), menuDirty(true),
          menuTouchId(-1), menuDragged(false), menuLastY(0), menuStartX(0), menuStartY(0),
          helpFromMenu(false), slide(-1), slidePolledAt(-1000), tv(-1), tvPolledAt(-10000),
          perfLast(0), perfSkip(true), perfTexDirty(true), perfN(0), perfGpuN(0), perfFrameNo(0), perfWork(0), perfGpu(0), perfSwap(0),
          perfWall(0), perfMaxWork(0), perfMaxGpu(0), perfTex(0), perfTick(0), perfStart(e7_now_ms()) {
        memset(perfHist, 0, sizeof(perfHist));
        keepCounters();
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAttribute(Qt::WA_LockLandscapeOrientation);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setAutoBufferSwap(false);
        setFocusPolicy(Qt::StrongFocus);
        for (int i = 0; i < 4; i++) stickKey[i] = false;
        clock.start();
    }

    bool isActive() const { return active; }

    // end of a game frame: post-process, overlay, swap; the menu runs here
    // (the game loop is blocked while it is open, i.e. paused)
    void presentFrame() {
        if (page == PAGE_NONE && active) e7vibra_tick(); else e7vibra_stop();
        const double t0 = e7_now_ms();
        if (++frames == 300) e7_backup_game_config();   // started fine: keep its config
        if (frames == 1) { e7fe_trace("First frame presented"); traceFlush(); }
        else if (g_traceDirect && frames % 60 == 0 && frames <= 1800)   // a file write: ~20 ms
            GameStartup::write("Shipwright", "Frame " + QByteArray::number(frames)
                               + " at " + QByteArray::number(qint64(t0)) + " ms");
        if (qualityDirty) {
            qualityDirty = false;
            e7g_apply_quality(g_cfg.resMul(), g_cfg.texFilter, g_cfg.fps);
        }
        pollSlide();
        pollTv();
        e7_gl_foreign_begin();
        if (!glReady) initGL();
        beginDraw();
        if (page != PAGE_NONE) {
            srcTex = pictureTex();       // the backdrop of the menu
            e7_gl_foreign_end();
            runMenu();
            perfLast = e7_now_ms();
            perfSkip = true;             // this frame's time is the menu's
            return;
        }
        const bool edgeAa = g_cfg.aa == AA_FXAA && fxaaProg;
        if (edgeAa || g_e7GameTex) {
            srcTex = pictureTex();
            e7_gl_clear_window();
            if (edgeAa) edgeAaPass(fxaaProg, uFxaaRcp); else quadTex(srcTex, 0, 0, 640, 360, true);
        }
        g_e7WantGameTex = edgeAa && !aaCopy;
        if (frames == 150) aaTest();
        drawOverlay();
        if (g_cfg.perf) drawPerf();
        endDraw();
        e7_gl_foreign_end();
        // sample.on: drain the GPU before the swap every 8th picture so its time is
        // measurable. The game waits for it (a stutter), so never in normal play.
        const bool fin = g_profile && (++perfFrameNo & 7) == 0;
        const double t1 = e7_now_ms();
        if (fin) glFinish();
        const double t2 = e7_now_ms();
        swapBuffers();
        const double t3 = e7_now_ms();
        perfFrame(t0, t1, t2, t3, fin);
    }

    /* ---- perf meter ---- */
    void perfFrame(double t0, double t1, double t2, double t3, bool fin) {
        const unsigned tick = g_e7GameTicks;
        if (!perfSkip) {
            const float wall = float(t3 - perfLast);
            const float work = qMax(0.0f, float(t0 - perfLast) - e7_pace_sleep_ms) + float(t1 - t0);
            const float gpu = float(t2 - t1), swp = float(t3 - t2);
            perfN++;
            perfWork += work; perfSwap += swp; perfWall += wall;
            perfHist[wall <= 55 ? 0 : wall <= 75 ? 1 : wall <= 105 ? 2 : 3]++;
            if (fin) { perfGpu += gpu; perfGpuN++; perfMaxGpu = qMax(perfMaxGpu, gpu); }
            perfMaxWork = qMax(perfMaxWork, work);
            const int ticks = int(tick - perfTick);
            if (wall > 90 + 50 * qMax(0, ticks - 1)) slowFrame(t3, wall, work, ticks);
            if (perfN == 30) {
                const float n = perfN;
                const float fps = perfWall > 0 ? 1000.0f * n / perfWall : 0;
                if (g_cfg.perf) {
                    perfText = QString("%1 fps  CPU %2  max %3 ms")
                                   .arg(fps, 0, 'f', 1).arg(perfWork / n, 0, 'f', 1).arg(perfMaxWork, 0, 'f', 0);
                    if (g_profile) perfText += QString("  GPU %1").arg(perfGpu / qMax(1, perfGpuN), 0, 'f', 1);
                    perfTexDirty = true;
                }
                static unsigned ticks0, skips0;
                const unsigned skips = g_e7SkippedDraws;
                PerfRec r;
                r.n = perfN; r.state = e7prof_state(); r.scene = e7prof_scene();
                r.res = g_cfg.res; r.aa = g_cfg.aa;
                r.fps = fps; r.work = perfWork / n; r.maxWork = perfMaxWork;
                r.gpu = perfGpu / qMax(1, perfGpuN); r.maxGpu = perfMaxGpu; r.swap = perfSwap / n;
                r.tps = perfWall > 0 ? 1000.0f * (tick - ticks0) / perfWall : 0;
                r.skipped = skips - skips0;
                memcpy(r.hist, perfHist, sizeof(perfHist));
                ticks0 = tick; skips0 = skips;
                e7t_take(r);
                QByteArray extra;
#ifdef Q_OS_SYMBIAN
                if (g_profile) extra = "   " + threadCpuReport(qint64(perfWall)) + "\n";
#endif
                if (g_logOn) {
                    QMutexLocker l(&g_perfLock);
                    if (g_nPerf < MAX_PERF) g_perfRecs[g_nPerf++] = r;
                    if (extra.size()) g_perfExtra += extra;
                }
                perfN = 0; perfGpuN = 0;
                memset(perfHist, 0, sizeof(perfHist));
                perfWork = perfGpu = perfSwap = perfWall = perfMaxWork = perfMaxGpu = 0;
            }
        }
        keepCounters();
        perfTick = tick;
        perfSkip = false;
        perfLast = t3;
    }

    // the counters as they stand at the end of a picture, for slowFrame
    void keepCounters() {
        memcpy(lastSec, g_tSec, sizeof(lastSec));
        memcpy(lastCpu, g_tCpu, sizeof(lastCpu));
        lastAudio = g_tDur[E7T_AUDIO_THREAD]; lastPresent = g_tDur[E7T_PRESENT];
        lastDraws = g_tCount[E7T_GL_DRAW]; lastTexup = g_tCount[E7T_TEX_UPLOAD];
        lastIo = ioCounts();
        lastShaders = g_e7ShadersMade; lastShaderMs = g_e7ShaderMs;
    }

    void slowFrame(double t3, float wall, float work, int ticks) {
        SlowRec r;
        r.at = float(t3 - perfStart) / 1000; r.ms = wall; r.work = work;
        r.scene = e7prof_scene(); r.ticks = ticks;
        for (int i = 0; i < 6; i++) { r.sec[i] = g_tSec[i] - lastSec[i]; r.cpu[i] = g_tCpu[i] - lastCpu[i]; }
        r.audio = g_tDur[E7T_AUDIO_THREAD] - lastAudio; r.present = g_tDur[E7T_PRESENT] - lastPresent;
        r.draws = g_tCount[E7T_GL_DRAW] - lastDraws; r.texup = g_tCount[E7T_TEX_UPLOAD] - lastTexup;
        r.shaders = int(g_e7ShadersMade - lastShaders); r.shaderMs = g_e7ShaderMs - lastShaderMs;
        const IoCounts c = ioCounts();
        r.mallocs = c.malloc - lastIo.malloc;
        r.reads = int(c.read - lastIo.read); r.opens = int(c.open - lastIo.open);
        r.readKb = float(c.readBytes - lastIo.readBytes) / 1024;
        r.readMs = c.readMs - lastIo.readMs; r.openMs = c.openMs - lastIo.openMs;
        QMutexLocker l(&g_perfLock);
        if (g_nSlow < MAX_SLOW) g_slowRecs[g_nSlow++] = r; else g_slowLost++;
    }

    void drawPerf() {
        if (!perfTex) {
            glGenTextures(1, &perfTex);
            glBindTexture(GL_TEXTURE_2D, perfTex);
            setTexParams(GL_LINEAR);
            perfTexDirty = true;
        }
        if (perfTexDirty) {
            QImage img(320, 20, QImage::Format_ARGB32_Premultiplied);
            img.fill(0);
            QPainter p(&img);
            p.fillRect(0, 0, 320, 20, QColor(0, 0, 0, 170));
            QFont f = p.font();
            f.setPixelSize(13);
            f.setBold(true);
            p.setFont(f);
            p.setPen(QColor(255, 255, 120));
            p.drawText(QRect(4, 0, 316, 20), Qt::AlignVCenter | Qt::AlignLeft,
                       perfText.isEmpty() ? QString("perf meter: measuring...") : perfText);
            p.end();
            const QImage gl = QGLWidget::convertToGLFormat(img.convertToFormat(QImage::Format_ARGB32)).mirrored(false, true);
            glBindTexture(GL_TEXTURE_2D, perfTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 320, 20, 0, GL_RGBA, GL_UNSIGNED_BYTE, gl.constBits());
            perfTexDirty = false;
        }
        glEnable(GL_BLEND);
        glUniform1f(uAlpha, 1.0f);
        quadTex(perfTex, 0, 0, 320, 20, false);
        glDisable(GL_BLEND);
    }

    void pollPad() {
        if (!padStarted) {
            if (frames < 1) return;
            padStarted = true;
            if (QFile::exists(dataDir() + "/nopad.on")) {     // diagnostics: run without Bluetooth
                GameStartup::write("Shipwright", "nopad.on: controller listener off");
                padOff = true;
            } else {
                // the controller library's own log (Bluetooth listen/reconnect), next to the game's
                e7pad_set_log_file(QDir::toNativeSeparators(dataDir() + "/e7pad.log").toLocal8Bit().constData());
                GameStartup::write("Shipwright", "Starting controller listener");
                gamepad.setStackSize(64 * 1024);    // as GoldenEye; the default is 8 KB
                gamepad.start();
                GameStartup::write("Shipwright", "Controller listener thread started");
                padWatch.start();
            }
        }
        if (padOff) return;
        const bool wasConnected = gamepad.connected();
        const e7pad_state &pad = gamepad.sample();
        if (pad.status != padStatus) {
            padStatus = pad.status;
            GameStartup::write("Shipwright", "Controller status " + QByteArray::number(padStatus)
                               + " at frame " + QByteArray::number(frames));
        }
#ifdef Q_OS_SYMBIAN
        // every 5 s until connected: is the controller thread alive, what is it doing
        if (!pad.connected && padWatch.isValid() && padWatch.elapsed() > 5000) {
            padWatch.restart();
            QByteArray line = "Controller watch: status " + QByteArray::number(pad.status)
                              + " reports " + QByteArray::number(pad.reports);
            RThread t;
            if (!gamepad.tid) line += ", thread not running yet";
            else if (t.Open(TThreadId(gamepad.tid)) != KErrNone) line += ", thread gone";
            else {
                const TExitType et = t.ExitType();
                if (et == EExitPending) {
                    TTimeIntervalMicroSeconds cpu;
                    t.GetCpuTime(cpu);
                    line += ", thread alive, cpu " + QByteArray::number(int(cpu.Int64() / 1000)) + " ms, priority "
                            + QByteArray::number(int(t.Priority()));
                } else {
                    const TExitCategoryName cat = t.ExitCategory();
                    line += ", thread DIED type " + QByteArray::number(int(et)) + " "
                            + QString::fromUtf16(cat.Ptr(), cat.Length()).toLatin1() + " "
                            + QByteArray::number(t.ExitReason());
                }
                t.Close();
            }
            line += ", gui priority " + QByteArray::number(int(RThread().Priority()));
            GameStartup::write("Shipwright", line);
        }
#endif
        e7N64Tilt.update(gamepad, active && page == PAGE_NONE && !editing && !QApplication::activeModalWidget());
        if (pad.connected && !wasConnected && page == PAGE_NONE && !editing) releaseAll();
    }

public slots:
    void startGame() {
        GameStartup::write("Shipwright", "Entering game startup");
        if (started) return;
        started = true;
        makeCurrent();
        static char arg0[] = "Shipwright";
        static char *argv[] = { arg0, 0 };
        // returns only by exiting the process (the game calls _Exit when done).
        // The Bluetooth listener starts after the first frame (pollPad): started
        // here it kept the game from coming up, as it did in GoldenEye.
        if (FILE *f = fopen("trace.on", "rb")) { fclose(f); g_traceDirect = true; }
        e7fe_trace("Calling soh_main");
        runSohMain(argv);
        if (padStarted && !padOff) gamepad.stop();
        g_cfg.save(g_cfgFile);
        qApp->quit();
    }

protected:
    // the game draws everything; keep Qt from painting over it
    void initializeGL() { }
    void resizeGL(int, int) { }
    void paintGL() { }
    void paintEvent(QPaintEvent *) { }

    void closeEvent(QCloseEvent *e) { g_running = false; g_cfg.save(g_cfgFile); perfLogFlush(); e->accept(); }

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

    // single-touch fallback (EKA2L1); id 100 never collides with real touches
    void mousePressEvent(QMouseEvent *e)   { if (!touchSeen) touchDown(100, e->x(), e->y()); }
    void mouseMoveEvent(QMouseEvent *e)    { if (!touchSeen) touchMove(100, e->x(), e->y()); }
    void mouseReleaseEvent(QMouseEvent *)  { if (!touchSeen) touchUp(100); }

    static bool isMenuKey(int k) {
        return k == Qt::Key_Escape || k == Qt::Key_Back || k == Qt::Key_Menu ||
               k == Qt::Key_Context1 || k == Qt::Key_F1;
    }

    // the keypad/emulator Enter is the QWERTY Return
    static int normKey(int k) { return k == Qt::Key_Enter ? Qt::Key_Return : k; }

    void keyPressEvent(QKeyEvent *e) {
        const int k = normKey(e->key());
        if (page != PAGE_NONE) { menuKey(k); e->accept(); return; }
        if (e->isAutoRepeat()) { e->accept(); return; }
        if (isMenuKey(k)) {
            if (editing) endEdit(); else openMenu();
            e->accept();
            return;
        }
        if (g_cfg.touchMode == 1) keyboardUsed = true;
        g_showKeys = true;
        if (!heldKeys.contains(k)) {
            QList<int> scs;
            for (int i = 0; i < NACT; i++)
                if (g_cfg.key[i][0] == k || g_cfg.key[i][1] == k) scs << ACTIONS[i].sc;
            foreach (int sc, scs) pressKey(sc, true);
            heldKeys.insert(k, scs);
        }
        e->accept();
    }
    void keyReleaseEvent(QKeyEvent *e) {
        if (e->isAutoRepeat()) { e->accept(); return; }
        QHash<int, QList<int> >::iterator it = heldKeys.find(normKey(e->key()));
        if (it != heldKeys.end()) {
            foreach (int sc, it.value()) pressKey(sc, false);
            heldKeys.erase(it);
        }
        e->accept();
    }

private:
    /* ---- lifecycle ---- */
    SkGamepad gamepad;
    QElapsedTimer padWatch;
    bool padStarted, padOff;
    int padStatus;

    void setActive(bool on) {
        if (on == active) return;
        active = on;
        if (!on) perfLogFlush();   // the app may be closed from here
        if (!active) e7N64Tilt.update(gamepad, false);
        if (on) {
            if (g_audio && page == PAGE_NONE) g_audio->resume();
        } else {
            releaseAll();
            stopRumble();
            if (g_audio) g_audio->suspend();
            g_cfg.save(g_cfgFile);       // Symbian may close a background app at any time
            e7_backup_game_config();
        }
    }

    void releaseAll() {
        for (QHash<int, QList<int> >::const_iterator it = heldKeys.constBegin(); it != heldKeys.constEnd(); ++it)
            foreach (int sc, it.value()) pressKey(sc, false);
        heldKeys.clear();
        foreach (int id, touches.keys()) touchUp(id);
        touches.clear();
        stickId = -1;
        setStick(0, 0);
        foreach (int sc, g_keyRefs.keys())
            if (g_keyRefs.value(sc) > 0) { g_keyRefs[sc] = 1; pressKey(sc, false); }
    }

    void pollSlide() {
        const int now = int(clock.elapsed());
        if (now - slidePolledAt < 500) return;
        slidePolledAt = now;
        const int s = keyboardSlide();
        if (s < 0 || s == slide) return;
        const bool opened = (slide == 0 && s == 1);
        slide = s;
        keyboardUsed = (s == 1);            // "Auto" touch buttons follow the slide
        if (opened && page == PAGE_NONE && !editing) openMenu(PAGE_HELP);   // show the bindings
    }

    // the cable state is pushed by TvWatch (no IPC here); while it is in,
    // the screen timeout is reset every few seconds
    void pollTv(bool now_ = false) {
        const int t = hdmiConnected();
        if (t != tv) { tv = t; menuDirty = true; }
        const int now = int(clock.elapsed());
        if (tv == 1 && (now_ || now - tvPolledAt >= 4000)) {
            tvPolledAt = now;
            keepScreenOn();
        }
    }

    /* ---- menu ---- */
    void openMenu(int pg = PAGE_MAIN) {
        releaseAll();
        stopRumble();
        page = pg;
        pollTv(true);
        helpFromMenu = false;
        sel = 0;
        menuDirty = true;
        if (g_audio) g_audio->suspend();
    }

    void closeMenu() {
        page = PAGE_NONE;
        g_cfg.save(g_cfgFile);
        e7_backup_game_config();
        qualityDirty = true;
        if (g_audio) g_audio->resume();
    }

    // called from presentFrame with the frame grabbed: blocks (the game is
    // paused) until the menu is closed
    void runMenu() {
        menuDirty = true;
        while (page != PAGE_NONE && g_running) {
            if (menuDirty) presentMenu();
            QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
        }
        if (g_running && editing) {
            // "Move touch buttons" closed the menu: show the frame + the layout
            e7_gl_foreign_begin();
            beginDraw();
            quadTex(srcTex, 0, 0, 640, 360, true);
            drawOverlay();
            endDraw();
            e7_gl_foreign_end();
            swapBuffers();
        }
    }

    QString mainLabel(int i) const {
        static const char *tm[] = { "Off", "Auto", "Always", "Hidden" };
        static const char *res[] = { "640x360 (native)", "480x270", "320x180" };
        static const char *aa[] = { "Off", "Fast (edge)", "Supersample 1.5x" };
        static const char *flt[] = { "N64 (3-point)", "Smooth", "Pixelated" };
        switch (i) {
        case M_RESUME:  return "Resume";
        case M_TOUCH:   return QString("Touch buttons: %1").arg(tm[g_cfg.touchMode]);
        case M_OPACITY: return QString("Touch opacity: %1%").arg(g_cfg.opacity);
        case M_SIZE:    return QString("Touch size: %1%").arg(g_cfg.size);
        case M_MOVE:    return "Move touch buttons";
        case M_TV:      return QString("On TV%1: %2").arg(tv == 1 ? " (on)" : "")
                                                     .arg(g_cfg.tvHide ? "Hide buttons" : "Show buttons");
        case M_SWAP:    return g_cfg.swap ? "Stick right / Buttons left" : "Stick left / Buttons right";
        case M_KEYS:    return "Key bindings";
        case M_HELP:    return "Show keyboard controls";
        case M_RES:     return QString("Resolution: %1").arg(res[g_cfg.res]);
        case M_AA:      return QString("Anti-aliasing: %1").arg(aa[g_cfg.aa]);
        case M_FILTER:  return QString("Textures: %1").arg(flt[g_cfg.texFilter]);
        case M_FPS:     return QString("Frame rate: %1").arg(g_cfg.fps == 20 ? QString("20 (original)")
                                                                 : QString("%1 (interpolated)").arg(g_cfg.fps));
        case M_PERF:    return QString("Perf meter: %1").arg(g_cfg.perf ? "On" : "Off");
        case M_VIBRA:   return QString("Vibration: %1").arg(g_cfg.vibra ? "On" : "Off");
        case M_VIBSTR:  return QString("Vibration strength: %1%").arg(g_cfg.vibraStrength);
        case M_BRIGHT:  return QString("Brightness: %1").arg(e7brightness_name(e7brightness_level()));
        case M_QUIT:    return "Quit game";
        }
        return QString();
    }

    void mainAdjust(int i, int dir) {          // dir: +1 / -1 (taps use +1)
        switch (i) {
        case M_TOUCH:   g_cfg.touchMode = (g_cfg.touchMode + dir + 4) % 4; break;
        case M_TV:      g_cfg.tvHide ^= 1; break;
        case M_OPACITY: g_cfg.opacity += dir * 10; if (g_cfg.opacity > 100) g_cfg.opacity = 20; if (g_cfg.opacity < 20) g_cfg.opacity = 100; break;
        case M_SIZE:    g_cfg.size += dir * 10; if (g_cfg.size > 140) g_cfg.size = 60; if (g_cfg.size < 60) g_cfg.size = 140; break;
        case M_SWAP:    g_cfg.swap ^= 1; break;
        case M_RES:     g_cfg.res = (g_cfg.res + dir + 3) % 3; break;
        case M_AA:      g_cfg.aa = (g_cfg.aa + dir + 3) % 3; break;
        case M_FILTER:  g_cfg.texFilter = (g_cfg.texFilter + dir + 3) % 3; break;
        case M_FPS:     g_cfg.fps = g_cfg.fps == 20 ? 30 : g_cfg.fps == 30 ? 60 : 20; break;
        case M_PERF:    g_cfg.perf ^= 1; break;
        case M_VIBRA:   g_cfg.vibra ^= 1;
                        e7vibra_config(g_cfg.vibra, g_cfg.vibraStrength); e7vibra_preview(); break;
        case M_VIBSTR:  g_cfg.vibraStrength += dir * 10;
                        if (g_cfg.vibraStrength > 100) g_cfg.vibraStrength = 10;
                        if (g_cfg.vibraStrength < 10) g_cfg.vibraStrength = 100;
                        e7vibra_config(g_cfg.vibra, g_cfg.vibraStrength); e7vibra_preview(); break;
        case M_BRIGHT:  e7brightness_cycle(); break;   // Auto -> Low -> Mid -> High, saved
        }
        menuDirty = true;
    }

    void mainActivate(int i) {
        switch (i) {
        case M_RESUME: closeMenu(); break;
        case M_MOVE:   editing = true; editSel = -1; closeMenu(); break;
        case M_KEYS:   page = PAGE_KEYS; sel = 0; scroll = 0; menuDirty = true; break;
        case M_HELP:   page = PAGE_HELP; helpFromMenu = true; menuDirty = true; break;
        case M_QUIT:   g_cfg.save(g_cfgFile); perfLogFlush(); g_running = false; page = PAGE_NONE; break;
        default:       mainAdjust(i, 1); break;
        }
    }

    // geometry of the pages (virtual 640x360)
    enum { ROW_H = 36, KEYS_TOP = 44, KEYS_VISIBLE = 8 };
    QRect mainCell(int i) const { return QRect(10 + (i % 2) * 315, 22 + (i / 2) * 37, 305, 34); }
    QRect keysSlot(int row, int slot) const { return QRect(340 + slot * 150, KEYS_TOP + row * ROW_H - scroll + 2, 140, ROW_H - 4); }
    int keysMaxScroll() const { return qMax(0, NACT * ROW_H - KEYS_VISIBLE * ROW_H); }
    QRect backBtn() const { return QRect(10, 4, 150, 36); }
    QRect defBtn()  const { return QRect(480, 4, 150, 36); }
    QRect helpPanel()   const { return QRect(16, 6, 608, 348); }
    QRect helpEditBtn() const { return QRect(40, 304, 260, 40); }
    QRect helpOkBtn()   const { return QRect(340, 304, 260, 40); }

    void closeHelp() {
        if (helpFromMenu) { page = PAGE_MAIN; sel = M_HELP; menuDirty = true; }
        else closeMenu();
    }
    void helpToKeys() { page = PAGE_KEYS; sel = 0; scroll = 0; menuDirty = true; }

    void menuKey(int k) {
        if (page == PAGE_HELP) {        // any key continues; Backspace jumps to rebinding
            if (k == Qt::Key_Backspace) helpToKeys(); else closeHelp();
            return;
        }
        if (page == PAGE_CAPTURE) {
            if (isMenuKey(k) || k == Qt::Key_Context2) { page = PAGE_KEYS; menuDirty = true; return; }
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
        const bool back = isMenuKey(k);
        const bool ok = (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Space || k == Qt::Key_Select);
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

    void renderMenu(QImage &img) {
        img = QImage(640, 360, QImage::Format_ARGB32_Premultiplied);
        img.fill(0);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.fillRect(0, 0, 640, 360, QColor(8, 8, 14, 215));
        QFont f = p.font();
        f.setPixelSize(17);
        f.setBold(true);
        p.setFont(f);
        const QColor face(52, 58, 74, 235), hot(210, 120, 30, 240), line(255, 255, 255, 120);
        const QColor gold(255, 210, 140);

        if (page == PAGE_HELP) {
            const QRect pr = helpPanel();
            p.setPen(QPen(gold, 2));
            p.setBrush(QColor(22, 26, 36, 240));
            p.drawRoundedRect(pr, 12, 12);
            p.setPen(gold);
            p.drawText(QRect(pr.x(), pr.y() + 4, pr.width(), 26), Qt::AlignCenter, "Keyboard controls");
            QFont fs = f; fs.setPixelSize(14); fs.setBold(false);
            const int rows = (NACT + 1) / 2, top = pr.y() + 34, rh = 37;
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
            p.setPen(QPen(gold, 2)); p.setBrush(hot);
            p.drawRoundedRect(helpOkBtn(), 8, 8);
            p.setPen(QColor(255, 255, 255));
            p.drawText(helpEditBtn(), Qt::AlignCenter, "Change keys (Backspace)");
            p.drawText(helpOkBtn(), Qt::AlignCenter, "Play (any key)");
        } else if (page == PAGE_MAIN) {
            QFont fs = f; fs.setPixelSize(13); fs.setBold(false);
            p.setFont(fs);
            p.setPen(QColor(200, 205, 215));
            p.drawText(QRect(0, 2, 640, 18), Qt::AlignCenter, "Ship of Harkinian  -  paused");
            p.setFont(f);
            for (int i = 0; i < M_COUNT; i++) {
                const QRect r = mainCell(i);
                p.setPen(QPen(i == sel ? gold : line, 2));
                p.setBrush(i == sel ? hot : face);
                p.drawRoundedRect(r, 8, 8);
                p.setPen(QColor(255, 255, 255));
                p.drawText(r, Qt::AlignCenter, mainLabel(i));
            }
        } else if (page == PAGE_KEYS || page == PAGE_CAPTURE) {
            p.setPen(QPen(line, 2)); p.setBrush(face);
            p.drawRoundedRect(backBtn(), 8, 8);
            p.drawRoundedRect(defBtn(), 8, 8);
            p.setPen(QColor(255, 255, 255));
            p.drawText(backBtn(), Qt::AlignCenter, "< Back");
            p.drawText(defBtn(), Qt::AlignCenter, "Defaults");
            p.drawText(QRect(170, 4, 300, 36), Qt::AlignCenter, "Tap a key slot to rebind");
            p.setClipRect(0, KEYS_TOP, 640, KEYS_VISIBLE * ROW_H + 4);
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
            if (keysMaxScroll() > 0) {                              // scroll bar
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
                f.setPixelSize(14); f.setBold(false); p.setFont(f);
                p.drawText(QRect(90, 190, 460, 60), Qt::AlignCenter, "Backspace: clear     Menu / Esc: cancel\n(tap anywhere to cancel)");
            }
        }
        p.end();
    }

    void presentMenu() {
        QImage img;
        renderMenu(img);
        const QImage gl = QGLWidget::convertToGLFormat(img.convertToFormat(QImage::Format_ARGB32)).mirrored(false, true);
        e7_gl_foreign_begin();
        beginDraw();
        glBindTexture(GL_TEXTURE_2D, menuTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 640, 360, 0, GL_RGBA, GL_UNSIGNED_BYTE, gl.constBits());
        quadTex(srcTex, 0, 0, 640, 360, true);
        glEnable(GL_BLEND);
        quadTex(menuTex, 0, 0, 640, 360, false);
        glDisable(GL_BLEND);
        endDraw();
        e7_gl_foreign_end();
        swapBuffers();
        menuDirty = false;
    }

    /* ---- geometry in the virtual 640x360 space ---- */
    // the buttons take touches...
    bool buttonsVisible() const {
        if (g_cfg.touchMode == 0) return false;
        if (g_cfg.touchMode == 1 && (keyboardUsed || slide == 1)) return false;
        return true;
    }
    // ...and are drawn (hidden: only the menu gear, so a touch-only player can open the menu)
    bool buttonsHidden() const { return g_cfg.touchMode == 3 || (tv == 1 && g_cfg.tvHide); }
    bool stickActive() const { return g_cfg.touchMode != 0; }
    bool stickHalf(float x) const { return (x < 320) != (g_cfg.swap != 0); }

    float btnSize(int i) const { return TBTN[i].size * g_cfg.size / 100.0f; }
    // mirrored layout: everything flips, the menu button included (it would
    // sit under Start otherwise)
    float btnX(int i) const { return g_cfg.swap ? 640 - g_cfg.bx[i] : g_cfg.bx[i]; }
    float btnY(int i) const { return g_cfg.by[i]; }

    QPointF toVirtual(float x, float y) const { return QPointF(x * 640.0 / width(), y * 360.0 / height()); }

    int hitButton(const QPointF &p) const {
        for (int i = NTB - 1; i >= 0; i--) {
            const float r = btnSize(i) / 2 + 8;
            const float dx = p.x() - btnX(i), dy = p.y() - btnY(i);
            if (dx * dx + dy * dy <= r * r) return i;
        }
        return -1;
    }

    /* ---- touch ---- */
    struct Touch { int role; int btn; };    // 0 stick, 1 button, 2 edit drag

    // 8-way digital stick (the game reads the keys as full deflection): a dead
    // zone, then the nearest of 8 directions (45-degree sectors)
    void setStick(float dx, float dy) {
        const float T = 0.28f * 64;
        bool want[4] = { false, false, false, false };
        if (dx * dx + dy * dy > T * T) {
            const float ax = qAbs(dx), ay = qAbs(dy);
            const bool diag = ax > 0.414f * ay && ay > 0.414f * ax;   // tan(22.5)
            const bool horiz = diag || ax >= ay, vert = diag || ay > ax;
            want[0] = horiz && dx < 0; want[1] = horiz && dx > 0;
            want[2] = vert && dy < 0;  want[3] = vert && dy > 0;
        }
        static const int SC[4] = { SC_A, SC_D, SC_W, SC_S };
        for (int i = 0; i < 4; i++)
            if (want[i] != stickKey[i]) { stickKey[i] = want[i]; pressKey(SC[i], want[i]); }
    }

    void touchDown(int id, float x, float y) {
        const QPointF p = toVirtual(x, y);
        if (page != PAGE_NONE) {
            if (menuTouchId < 0) { menuTouchId = id; menuDragged = false; menuStartX = p.x(); menuStartY = menuLastY = p.y(); }
            return;
        }
        keyboardUsed = false;
        g_showKeys = false;
        const int b = hitButton(p);
        if (editing) {
            editSel = b;
            if (b >= 0 && !TBTN[b].fixed) {
                Touch t = { 2, b }; touches.insert(id, t);
                dragOff = QPointF(btnX(b) - p.x(), btnY(b) - p.y());
            } else if (b >= 0) {
                endEdit();              // the menu button ends editing
            }
            return;
        }
        if (b >= 0 && TBTN[b].action < 0) { releaseAll(); openMenu(); return; }   // the menu button, always
        if (gamepad.connected() || !stickActive()) return;
        if (b >= 0 && buttonsVisible()) {
            if (TBTN[b].action < 0) { releaseAll(); openMenu(); return; }
            Touch t = { 1, b }; touches.insert(id, t);
            pressKey(ACTIONS[TBTN[b].action].sc, true);
        } else if (stickHalf(p.x()) && stickId < 0) {
            Touch t = { 0, -1 }; touches.insert(id, t);
            stickId = id; sx = kx = p.x(); sy = ky = p.y();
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
        if (it.value().role == 0) {
            float dx = p.x() - sx, dy = p.y() - sy;
            const float len = qSqrt(dx * dx + dy * dy), R = 64;
            if (len > R) { dx *= R / len; dy *= R / len; }
            kx = sx + dx; ky = sy + dy;
            setStick(dx, dy);
        } else if (it.value().role == 2) {
            const int b = it.value().btn;
            const float vx = qBound<float>(28, float(p.x() + dragOff.x()), 612);
            g_cfg.bx[b] = g_cfg.swap ? 640 - vx : vx;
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
        if (it.value().role == 0) { stickId = -1; setStick(0, 0); }
        if (it.value().role == 1) pressKey(ACTIONS[TBTN[it.value().btn].action].sc, false);
        touches.erase(it);
    }

    void endEdit() { editing = false; editSel = -1; touches.clear(); g_cfg.save(g_cfgFile); }

    /* ---- drawing ---- */
    static GLuint compile(GLenum type, const char *src) {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, 0);
        glCompileShader(s);
        return s;
    }
    static GLuint link(const char *vs, const char *fs) {
        GLuint pr = glCreateProgram();
        glAttachShader(pr, compile(GL_VERTEX_SHADER, vs));
        glAttachShader(pr, compile(GL_FRAGMENT_SHADER, fs));
        glBindAttribLocation(pr, 0, "pos");
        glBindAttribLocation(pr, 1, "uv");
        glLinkProgram(pr);
        GLint ok = 0;
        glGetProgramiv(pr, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(pr); return 0; }
        glUseProgram(pr);
        glUniform1i(glGetUniformLocation(pr, "tex"), 0);
        glUniform2f(glGetUniformLocation(pr, "scale"), 2.0f / 640, 2.0f / 360);
        return pr;
    }
    static void setTexParams(GLint filter) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    void initGL() {
        fxaa9 = QFile::exists(dataDir() + "/fxaa9.on");
        aaCopy = QFile::exists(dataDir() + "/aacopy.on");   // draw into the window, copy it for the AA
        GameStartup::write("Shipwright", fxaa9 ? "AA: 9-tap FXAA (fxaa9.on)" : "AA: 5-tap edge AA");
        fxaaProg = link(FXAA_VS, fxaa9 ? FXAA_FS : EDGEAA_FS);      // no AA rather than no picture
        if (fxaaProg) uFxaaRcp = glGetUniformLocation(fxaaProg, "rcp");
        prog = link(VS, FS);
        uAlpha = glGetUniformLocation(prog, "alpha");
        glGenTextures(1, &menuTex);
        glBindTexture(GL_TEXTURE_2D, menuTex);
        setTexParams(GL_LINEAR);
        glGenTextures(1, &frameTex);
        glBindTexture(GL_TEXTURE_2D, frameTex);
        setTexParams(GL_LINEAR);
        glReady = true;
    }

    // inside e7_gl_foreign_begin/end: our program, window viewport, client arrays
    void beginDraw() {
        glViewport(0, 0, width(), height());
        glDisable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(prog);
        glUniform1f(uAlpha, 1.0f);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
    }
    void endDraw() {
        glDisableVertexAttribArray(0);
        glDisableVertexAttribArray(1);
        glDisable(GL_BLEND);
    }

    void edgeAaPass(GLuint p, GLint rcp) {
        glUseProgram(p);
        const float half = fxaa9 ? 1.0f : 0.5f;      // edge AA: half-texel diagonal taps
        glUniform2f(rcp, half / width(), half / height());
        glBindTexture(GL_TEXTURE_2D, srcTex);
        quadUV(0, 0, 640, 360, 0, 1, 1, 0);          // the picture is bottom-up
        glUseProgram(prog);
    }

    // The GPU time of the AA's steps, once: put aatest.on in the data folder (it is
    // removed), the result is in the startup log. ~1 s on the title.
    void aaTest() {
        const QString f = dataDir() + "/aatest.on";
        if (!QFile::exists(f)) return;
        QFile::remove(f);
        if (!frameTexW) grabFrame();
        if (!srcTex) srcTex = frameTex;
        const GLuint old = link(FXAA_VS, EDGEAA_OLD_FS), cur = link(FXAA_VS, EDGEAA_FS);
        if (!old || !cur) return;
        const GLint uOld = glGetUniformLocation(old, "rcp"), uCur = glGetUniformLocation(cur, "rcp");
        static const char *names[] = { "plain", "plain + copy", "old filter", "new filter",
                                       "copy + old filter, not cleared (4.7.22)" };
        for (int t = 0; t < 5; t++) {
            double t0 = 0;
            for (int i = 0; i < 9; i++) {
                if (i == 1) t0 = e7_now_ms();        // the first one warms up
                e7_gl_clear_window();
                if (t == 2) edgeAaPass(old, uOld);
                else if (t == 3) edgeAaPass(cur, uCur);
                else quadTex(srcTex, 0, 0, 640, 360, true);
                if (t == 1 || t == 4) grabFrame();
                if (t == 4) edgeAaPass(old, uOld);
                glFinish();
            }
            GameStartup::write("Shipwright", "aatest: " + QByteArray(names[t]) + " "
                               + QByteArray::number((e7_now_ms() - t0) / 8, 'f', 2) + " ms");
        }
        glDeleteProgram(old);
        glDeleteProgram(cur);
        glUseProgram(prog);
        // the window has the test's last picture: draw this one again
        e7_gl_clear_window();
        quadTex(srcTex, 0, 0, 640, 360, true);
        perfSkip = true;
    }

    // the finished picture as a texture: the one it was drawn into, else a copy
    GLuint pictureTex() {
        if (g_e7GameTex) return g_e7GameTex;
        grabFrame();
        return frameTex;
    }

    // the window's back buffer (the finished game frame) into frameTex
    void grabFrame() {
        const int w = width(), h = height();
        glBindTexture(GL_TEXTURE_2D, frameTex);
        if (w != frameTexW || h != frameTexH) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 0);
            frameTexW = w; frameTexH = h;
        }
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
    }

    void quadUV(float x, float y, float w, float h, float u0, float v0, float u1, float v1) {
        const GLfloat v[] = { x, y, u0, v0,  x + w, y, u1, v0,  x, y + h, u0, v1,  x + w, y + h, u1, v1 };
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, v);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, v + 2);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    void quad(float x, float y, float w, float h) { quadUV(x, y, w, h, 0, 0, 1, 1); }
    void quadTex(GLuint t, float x, float y, float w, float h, bool bottomUp) {
        glBindTexture(GL_TEXTURE_2D, t);
        if (bottomUp) quadUV(x, y, w, h, 0, 1, 1, 0); else quad(x, y, w, h);
    }

    // white line icons with a soft shadow, drawn in a 100x100 box around the centre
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
            p.setPen(QPen(c, 8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            if (id == "A" || id == "B" || id == "Z" || id == "R") {    // the button's letter
                QFont fnt = p.font();
                fnt.setBold(true);
                fnt.setPixelSize(id == "A" || id == "B" ? 72 : 64);
                p.setFont(fnt);
                p.setPen(c);
                p.drawText(QRectF(-50, -50, 100, 100), Qt::AlignCenter, id);
            } else if (id.startsWith("C")) {             // C buttons: a triangle
                const qreal a = id == "CDOWN" ? 90 : id == "CLEFT" ? 180 : id == "CRIGHT" ? 0 : 270;
                p.save();
                p.rotate(a);
                QPolygonF t;
                t << QPointF(36, 0) << QPointF(-22, -34) << QPointF(-22, 34);
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawPolygon(t);
                p.restore();
            } else if (id == "START") {                  // pause / start
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawRoundedRect(QRectF(-26, -32, 18, 64), 4, 4);
                p.drawRoundedRect(QRectF(8, -32, 18, 64), 4, 4);
            } else if (id == "GEAR") {                   // menu
                p.drawLine(QPointF(-34, -26), QPointF(34, -26));
                p.drawLine(QPointF(-34, 0), QPointF(34, 0));
                p.drawLine(QPointF(-34, 26), QPointF(34, 26));
            }
            p.restore();
        }
        p.restore();
    }

    GLuint shapeTex(const QString &label, int w, int h, bool pressed, bool selected) {
        const QString key = QString("%1|%2x%3|%4|%5").arg(label).arg(w).arg(h).arg(pressed).arg(selected);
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
            p.drawEllipse(r);
            QColor edge = pressed ? QColor(255, 200, 120, 255) : QColor(255, 255, 255, 210);
            if (selected) edge = QColor(120, 220, 255, 255);
            p.setPen(QPen(edge, 3));
            QColor fill(60, 66, 80, 150);
            if (label == "A") fill = QColor(40, 80, 200, 170);
            else if (label == "B") fill = QColor(30, 150, 60, 170);
            else if (label.startsWith("C")) fill = QColor(200, 160, 20, 160);
            else if (label == "START") fill = QColor(190, 40, 40, 160);
            p.setBrush(pressed ? QColor(230, 110, 20, 200) : fill);
            const QRectF f = r.adjusted(2, 2, -2, -2);
            p.drawEllipse(f);
            if (!label.isEmpty()) {
                const qreal pad = f.width() * 0.2;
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

    // The menu button is always drawn (and always opens the menu): with the
    // other buttons it is opaque; alone (controller, on TV, buttons hidden or
    // off) it is a little transparent.
    bool gearOnly() const { return !editing && (gamepad.connected() || buttonsHidden() || !buttonsVisible()); }

    void drawOverlay() {
        const bool buttons = editing || buttonsVisible();
        const bool stick = !editing && !gamepad.connected() && stickActive() && stickId >= 0 && !buttonsHidden();
        glEnable(GL_BLEND);
        const float op = g_cfg.opacity / 100.0f;
        if (editing) {
            glUniform1f(uAlpha, 1.0f);
            quadTex(shapeTex("#Drag the buttons.  Menu = done", 320, 32, false, false), 160, 6, 320, 32, false);
        }
        if (stick) {
            glUniform1f(uAlpha, op);
            quadTex(shapeTex("", 128, 128, false, false), sx - 64, sy - 64, 128, 128, false);
            quadTex(shapeTex("", 56, 56, true, false), kx - 28, ky - 28, 56, 56, false);
        }
        {
            for (int i = 0; i < NTB; i++) {
                if (!TBTN[i].fixed && (!buttons || gearOnly())) continue;
                const int s = int(btnSize(i) + 0.5f);
                bool pressed = false;
                if (!editing && TBTN[i].action >= 0)
                    pressed = g_keyRefs.value(ACTIONS[TBTN[i].action].sc, 0) > 0;
                const float fixedAlpha = gearOnly() ? 0.45f : 1.0f;
                glUniform1f(uAlpha, TBTN[i].fixed ? fixedAlpha : op);
                quadTex(shapeTex(QString::fromLatin1(TBTN[i].id), s, s, pressed, editing && i == editSel),
                        btnX(i) - s / 2.0f, btnY(i) - s / 2.0f, s, s, false);
            }
        }
        glUniform1f(uAlpha, 1.0f);
        glDisable(GL_BLEND);
    }

    QElapsedTimer clock;
    bool started, active, glReady, touchSeen, editing, keyboardUsed, qualityDirty;
    int frames;
    GLuint prog;
    GLint uAlpha;
    GLuint fxaaProg;
    bool fxaa9;
    GLint uFxaaRcp;
    GLuint frameTex;            // grabbed game frame (FXAA source, menu backdrop)
    int frameTexW, frameTexH;
    GLuint srcTex;              // what the AA pass and the menu read
    bool aaCopy;
    GLuint menuTex;
    QHash<int, QList<int> > heldKeys;   // Qt key -> scancodes it pressed
    QHash<int, Touch> touches;
    int stickId;
    float sx, sy, kx, ky;
    bool stickKey[4];
    int editSel;
    QPointF dragOff;
    QHash<QString, GLuint> texCache;
    // menu
    int page, sel, scroll, capAction, capSlot;
    bool menuDirty;
    int menuTouchId;
    bool menuDragged;
    float menuLastY, menuStartX, menuStartY;
    bool helpFromMenu;      // the controls panel returns to the menu, not the game
    int slide, slidePolledAt;
    int tv, tvPolledAt;         // HDMI cable: 1 in, 0 out, -1 unknown
    // perf meter
    double perfLast;
    bool perfSkip, perfTexDirty;
    int perfN, perfGpuN;
    unsigned perfFrameNo;
    float perfWork, perfGpu, perfSwap, perfWall, perfMaxWork, perfMaxGpu;
    QString perfText;
    GLuint perfTex;
    int perfHist[4];
    unsigned perfTick;
    double perfStart;       // for the log's "late at"
    double lastSec[6], lastCpu[6], lastAudio, lastPresent;
    int lastDraws, lastTexup;
    IoCounts lastIo;
    unsigned lastShaders;
    double lastShaderMs;
};

/* ---------------------------------------------------------------------- */
/* e7_frontend.h                                                            */

extern "C" {

void e7fe_render_size(uint32_t *w, uint32_t *h) {
    *w = g_widget ? g_widget->width() : 640;
    *h = g_widget ? g_widget->height() : 360;
}

void e7fe_name_thread(const char *prefix) {
#ifdef Q_OS_SYMBIAN
    static volatile int counter = 0;
    TBuf<32> name;
    name.Copy(TPtrC8((const TUint8 *)prefix));
    name.AppendNum(++counter);
    User::RenameThread(name);
#else
    Q_UNUSED(prefix);
#endif
}

// scancodes pressed in the current frame's drain: their release waits for the
// next frame, so a tap shorter than a frame still reaches the game
static QSet<int> g_downThisFrame;

void e7fe_poll_events(void) {
    g_downThisFrame.clear();
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    // in the background: sleep in the event loop instead of rendering
    while (g_running && g_widget && !g_widget->isActive()) {
        QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
    }
    if (g_widget) g_widget->pollPad();
    if (g_audio) g_audio->pump();
}

int e7fe_next_key(int *scancode, int *down) {
    if (g_keyQueue.isEmpty()) return 0;
    if (!g_keyQueue.head().down && g_downThisFrame.contains(g_keyQueue.head().sc)) return 0;
    const KeyEvent e = g_keyQueue.dequeue();
    if (e.down) g_downThisFrame.insert(e.sc);
    *scancode = e.sc;
    *down = e.down ? 1 : 0;
    return 1;
}

// the game's text and prompts: the first key bound to an action, as a short
// label for the game font (ASCII); 0 keeps the N64 button (touch in use)
int e7fe_button_label(const char *action, char *out, int max) {
    if (!out || max < 2) return 0;
    const bool keys = g_showKeys || g_cfg.touchMode == 0 || g_cfg.touchMode == 3;
    if (!keys) return 0;
    for (int i = 0; i < NACT; i++) {
        if (strcmp(ACTIONS[i].id, action) != 0) continue;
        const int k = g_cfg.key[i][0] ? g_cfg.key[i][0] : g_cfg.key[i][1];
        if (!k) return 0;
        const QByteArray n = keyName(k).toLatin1();
        int len = 0;
        for (; len < n.size() && len < max - 1; len++) {
            const char c = n[len];
            out[len] = (c >= ' ' && c <= '~') ? c : '?';
        }
        out[len] = 0;
        return len;
    }
    return 0;
}

// libultraship shows these in its own input editor
const char *e7fe_key_name(int scancode) { return scName(scancode); }

#ifdef Q_OS_SYMBIAN
static volatile int g_e7Scene = -1;    // for the sampler thread, set on the game thread
extern "C" int e7prof_scene(void);
#endif

void e7fe_swap_buffers(void) {
#ifdef Q_OS_SYMBIAN
    g_e7Scene = e7prof_scene();
#endif
    const double t0 = e7_now_ms();
    if (g_widget) g_widget->presentFrame();
    e7t_add(E7T_PRESENT, e7_now_ms() - t0);
    if (g_audio) g_audio->pump();
}

int e7fe_running(void) { return g_running ? 1 : 0; }

// Open C gives a new thread a tiny default stack (~8 KB). The game's audio
// thread puts ~14 KB of mix buffers on its stack and died on its first frame,
// leaving the game waiting for it forever (black screen). The nokia-cxx
// toolchain was meant to raise this (docker/cxx/symcxx_extra.c) but its image
// predates that change, so every pthread_create in this executable, libstdc++'s
// std::thread included, comes here (-Wl,--wrap=pthread_create).
//
// Each new thread also gets the VFP's RunFast mode (flush-to-zero, default
// NaN). Symbian starts threads in full IEEE mode, where every denormal traps to
// the kernel's VFP support code; the audio filters and Fast3D's T&L made the
// CPU take 6-8x the profiled time. The N64 ran with flush-to-zero too.
static bool g_fpRunFast = true;    // ieee.on in the data folder turns it off

static void setFpMode() {
#ifdef Q_OS_SYMBIAN
    if (g_fpRunFast) User::SetFloatingPointMode(EFpModeRunFast);
#endif
}

struct ThreadStart { void *(*fn)(void *); void *arg; };

static void *threadTrampoline(void *p) {
    ThreadStart start = *static_cast<ThreadStart *>(p);
    delete static_cast<ThreadStart *>(p);
    setFpMode();
    return start.fn(start.arg);
}

extern "C" int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
extern "C" int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                                     void *(*fn)(void *), void *arg) {
    static const size_t kMinStack = 256 * 1024;
    pthread_attr_t a;
    size_t size = 0;
    if (attr) memcpy(&a, attr, sizeof(a)); else pthread_attr_init(&a);
    if (pthread_attr_getstacksize(&a, &size) != 0 || size < kMinStack)
        pthread_attr_setstacksize(&a, kMinStack);
    ThreadStart *start = new ThreadStart;
    start->fn = fn;
    start->arg = arg;
    const int r = __real_pthread_create(thread, &a, threadTrampoline, start);
    if (r != 0) delete start;
    return r;
}

// Startup timeline for GameStartup/Shipwright.txt. Appending a line to that file
// costs ~20 ms on the phone (open, write, close), which made ~3 s of startup the
// log itself: keep the lines in memory and write them in a few batches.
// trace.on in the data folder: write each at once (finding a hang) and also log
// the steps of the first frames.
static QMutex g_traceLock;
static QByteArray g_traceBuf;
static volatile int g_traceLeft = 400;

extern "C++" {
static void traceFlush() {
    QByteArray out;
    {
        QMutexLocker l(&g_traceLock);
        out = g_traceBuf;
        g_traceBuf.clear();
    }
    if (out.isEmpty()) return;
    out.chop(1);
    GameStartup::write("Shipwright", out);
}
}

void e7fe_trace(const char *where) {
    if (g_traceLeft <= 0) return;   // called ~15 times a frame for nothing later on
    if (!g_traceDirect && (!strncmp(where, "frame:", 6) || !strncmp(where, "window:", 7)
                           || !strncmp(where, "audio thread: ", 14)))
        return;
    static double t0 = e7_now_ms();
    {
        QMutexLocker l(&g_traceLock);
        g_traceLeft--;
        g_traceBuf += QByteArray::number(qint64(e7_now_ms() - t0)) + " ms  " + where + "\n";
    }
    if (g_traceDirect || strstr(where, "InitOTR done") || strstr(where, "game state: ready")) traceFlush();
}

int e7fe_audio_open(int rate, int channels) {
    if (channels != 2) return 0;
    if (!g_audio) g_audio = new AudioSink;
    return g_audio->open(rate) ? 1 : 0;
}
void e7fe_audio_close(void) { if (g_audio) g_audio->close(); }
void e7fe_audio_write(const void *buf, int len) {
    if (g_audio) g_audio->write(static_cast<const char *>(buf), len);
}
int e7fe_audio_queued_bytes(void) { return g_audio ? g_audio->queuedBytes() : 0; }

} // extern "C"

/* ---------------------------------------------------------------------- */

class QuitOnTap : public QObject {
public:
    explicit QuitOnTap(QObject *parent) : QObject(parent) { }
protected:
    bool eventFilter(QObject *o, QEvent *e) {
        if (e->type() == QEvent::MouseButtonRelease || e->type() == QEvent::KeyRelease) qApp->quit();
        return QObject::eventFilter(o, e);
    }
};

// oot.o2r / oot-mq.o2r (made on a PC from your ROM), the config and the saves live here
static bool hasGameData(const QString &dir) {
    return QFile::exists(dir + "/oot.o2r") || QFile::exists(dir + "/oot-mq.o2r");
}

static QString dataDir() {
    const char *candidates[] = { "E:/data/Shipwright", "F:/data/Shipwright", "C:/data/Shipwright" };
    for (unsigned i = 0; i < sizeof(candidates) / sizeof(*candidates); i++) {
        if (hasGameData(candidates[i])) return candidates[i];
    }
    return "E:/data/Shipwright";
}

// soh.o2r (the port's own assets and shaders, no game data) is installed into
// the app's private folder; libultraship looks for it in the data folder
static bool installPortArchive(const QString &dir) {
    const QString src = QCoreApplication::applicationDirPath() + "/soh.o2r";
    const QString dst = dir + "/soh.o2r";
    if (!QFile::exists(src)) return QFileInfo(dst).size() > 0;
    if (QFileInfo(dst).size() == QFileInfo(src).size() &&
        QFileInfo(dst).lastModified() >= QFileInfo(src).lastModified())
        return QFileInfo(dst).size() > 0;
    if (QFile::exists(dst) && !QFile::remove(dst)) return false;
    return QFileInfo(src).size() > 0 && QFile::copy(src, dst);
}

// no game data: a plain screen that says how to get it (no GL needed)
static int showMissingData(QApplication &app, const QString &dir) {
    QLabel l;
    l.setWordWrap(true);
    l.setAlignment(Qt::AlignCenter);
    l.setStyleSheet("QLabel { background: #10121a; color: white; font-size: 18px; padding: 24px; }");
    l.setText(QString("<b>Ship of Harkinian: game data missing</b><br><br>"
                      "Make <b>oot.o2r</b> (or oot-mq.o2r) on a PC from your own Ocarina of Time ROM "
                      "and copy it to<br><b>%1</b><br><br>(see the README). Tap to exit.")
                  .arg(QDir::toNativeSeparators(dir)));
    l.showFullScreen();
    QObject::connect(&app, SIGNAL(lastWindowClosed()), &app, SLOT(quit()));
    QTimer::singleShot(30000, &app, SLOT(quit()));
    l.installEventFilter(new QuitOnTap(&app));
    return app.exec();
}

// libultraship's JSON config: a write cut short (the app killed in the
// background) leaves it empty or truncated, and parsing it throws, which can't
// be caught here (no unwinder into the game's frames) and kills the start-up.
// Check it before the game reads it; keep the last good copy as .bak.
static bool jsonLooksComplete(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QByteArray b = f.readAll().trimmed();
    return b.size() >= 2 && b.startsWith('{') && b.endsWith('}');
}

// absolute: Qt resolves relative paths against its own session path, not chdir()
static QString g_gameCfg;

static void checkGameConfig() {
    const QString cfg = g_gameCfg, bak = cfg + ".bak";
    if (!QFile::exists(cfg) || jsonLooksComplete(cfg)) return;
    QFile::remove(cfg);
    if (jsonLooksComplete(bak)) QFile::copy(bak, cfg);   // else the game writes defaults
}

void e7_backup_game_config() {
    const QString cfg = g_gameCfg, bak = cfg + ".bak";
    if (cfg.isEmpty() || !jsonLooksComplete(cfg)) return;
    QFile::remove(bak);
    QFile::copy(cfg, bak);
}

// one-off costs on this phone, logged at startup: calibrates the per-frame
// counts in perf.log against the qemu instruction model
#ifdef Q_OS_SYMBIAN
// Sampling profiler: in a save file a high-priority thread reads the game
// thread's registers every ~3 ms (RThread::Context: its PC when it was
// preempted, or where it sits blocked). The game thread's CPU-time delta
// marks each sample running or blocked; blocked samples also scan its stack
// for return addresses into our code. Dumped to samples.bin for
// e7/prof/samples.py (addresses mapped with the build's .sym).
enum { SAMPLE_WORDS = 12, MAX_SAMPLES = 6000 };
static TUint32 *g_samples;
extern "C" void *__real_malloc(size_t);

// modules.txt: the export range of each DLL the game thread may run in, so
// samples.py can name the "outside exe" samples. Only DLLs this process has
// already loaded (Qt, GL, Open C, Bluetooth, RemCon, vibra): loading another
// one runs its initialisation, and graphicsresource.dll's crashed the thread
// in EKA2L1. A few ordinals resolve to stubs elsewhere, so keep the cluster
// around the median.
static void writeModuleMap() {
    static const char *const dlls[] = {
        "libGLESv2.dll", "libEGL.dll", "euser.dll", "libc.dll", "libm.dll", "libpthread.dll",
        "libstdcpp.dll", "QtCore.dll", "QtGui.dll", "QtOpenGL.dll", "QtMultimedia.dll", "efsrv.dll",
        "ws32.dll", "hal.dll", "cone.dll", "eikcore.dll", "avkon.dll", "esock.dll", "bluetooth.dll",
        "remconcoreapi.dll", "remconinterfacebase.dll", "hwrmvibraclient.dll", "mmfdevsound.dll", 0 };
    enum { MAXORD = 4000 };
    TUint32 *addr = (TUint32 *)__real_malloc(MAXORD * 4);
    if (!addr) return;
    const QByteArray path = QDir::toNativeSeparators(dataDir() + "/modules.txt").toLocal8Bit();
    FILE *f = fopen(path.constData(), "w");
    if (!f) { __real_free(addr); return; }
    for (int i = 0; dlls[i]; i++) {
        TBuf<64> name;
        name.Copy(TPtrC8((const TUint8 *)dlls[i]));
        RLibrary lib;
        if (lib.Load(name) != KErrNone) continue;
        int count = 0, miss = 0;
        for (int ord = 1; ord <= MAXORD && miss < 32; ord++) {
            const TUint32 a = TUint32(lib.Lookup(ord));
            if (!a) { miss++; continue; }
            miss = 0;
            addr[count++] = a;
        }
        lib.Close();
        if (!count) continue;
        qSort(addr, addr + count);
        const TUint32 med = addr[count / 2];
        TUint32 mn = med, mx = med;
        int kept = 0;
        for (int k = 0; k < count; k++) {
            const TUint32 d = addr[k] > med ? addr[k] - med : med - addr[k];
            if (d > 0x800000) continue;
            if (addr[k] < mn) mn = addr[k];
            if (addr[k] > mx) mx = addr[k];
            kept++;
        }
        fprintf(f, "%s %08x %08x %d %d\n", dlls[i], (unsigned)mn, (unsigned)mx, kept, count);
        fflush(f);
    }
    fclose(f);
    __real_free(addr);
}

static void samplerMain() {
    RThread().SetPriority(EPriorityMuchMore);
    while (!g_haveGameTid || e7prof_state() != 2) User::After(500000);
    RThread game;
    if (game.Open(g_gameTid) != KErrNone) return;
    TModuleMemoryInfo mi;
    RProcess().GetMemoryInfo(mi);
    const TUint32 lo = mi.iCodeBase, hi = mi.iCodeBase + mi.iCodeSize;
    TThreadStackInfo si;
    const bool haveStack = game.StackInfo(si) == KErrNone;
    g_samples = (TUint32 *)__real_malloc(MAX_SAMPLES * SAMPLE_WORDS * 4);
    if (!g_samples) return;
    TInt freq = 0;
    HAL::Get(HALData::EFastCounterFrequency, freq);
    const QByteArray path = QDir::toNativeSeparators(dataDir() + "/samples.bin").toLocal8Bit();
    // Bursts of ~5 s, one every ~20 s of play, so one session covers several
    // scenes (a save starts in cutscenes and Link's house; the slow scenes come
    // later). Each sample carries the scene; samples.bin is rewritten after
    // every burst. Samples outside a save file (scene loads, title) are dropped.
    enum { BURST = 1200, GAP_S = 20 };
    int n = 0, bursts = 0;
    while (n < MAX_SAMPLES) {
        for (int t = 0; t < GAP_S * 2; ) {       // 20 s in a save file
            User::After(500000);
            if (e7prof_state() == 2) t++;
        }
        TTimeIntervalMicroSeconds cpu0;
        game.GetCpuTime(cpu0);
        TUint32 fc0 = User::FastCounter();
        const int end = qMin(int(MAX_SAMPLES), n + BURST);
        int tries = 0;
        while (n < end && tries++ < BURST * 4) {
            User::AfterHighRes(3000);
            TTimeIntervalMicroSeconds cpu1;
            game.GetCpuTime(cpu1);
            const TUint32 fc1 = User::FastCounter();
            const TUint32 wallUs = freq > 0 ? TUint32(TUint64(fc1 - fc0) * 1000000 / TUint64(freq)) : 0;
            const TUint32 cpuUs = TUint32(cpu1.Int64() - cpu0.Int64());
            cpu0 = cpu1; fc0 = fc1;
            if (e7prof_state() != 2) continue;
            TUint32 regs[32];
            TPtr8 d((TUint8 *)regs, sizeof(regs));
            game.Context(d);
            if (d.Length() < 16 * 4) continue;
            TUint32 *rec = g_samples + n * SAMPLE_WORDS;
            const int sc = g_e7Scene;
            rec[0] = qMin(wallUs, TUint32(0xffffff)) | (TUint32(sc & 0xff) << 24);   // SMP2: scene in the top byte
            rec[1] = cpuUs;
            rec[2] = regs[15]; rec[3] = regs[14];  // pc, lr
            // stack scan: the first return addresses into our code
            int k = 0;
            const TUint32 sp = regs[13];
            TUint32 top = 0;      // the stack the game thread is on: its own, or the engine's heap block
            if (haveStack && sp >= si.iLimit && sp < si.iBase) top = si.iBase;
            else if (g_engineStackHi && sp >= g_engineStackLo && sp < g_engineStackHi) top = TUint32(g_engineStackHi);
            if (top) {
                for (const TUint32 *w = (const TUint32 *)sp; w < (const TUint32 *)top && w < (const TUint32 *)sp + 2048 && k < 8; w++) {
                    const TUint32 v = *w;
                    if (v >= lo && v < hi && (v & 1) == 0) rec[4 + k++] = v;
                }
            }
            for (; k < 8; k++) rec[4 + k] = 0;
            n++;
        }
        bursts++;
        if (FILE *f = fopen(path.constData(), "wb")) {
            TUint32 hdr[4] = { 0x32504d53 /* SMP2 */, lo, mi.iCodeSize, TUint32(n) };
            fwrite(hdr, 4, 4, f);
            fwrite(g_samples, 4, n * SAMPLE_WORDS, f);
            fclose(f);
        }
        GameStartup::write("Shipwright", "Sampler burst " + QByteArray::number(bursts) + ": " + QByteArray::number(n)
                           + " samples, scene " + QByteArray::number(g_e7Scene) + ", code at 0x"
                           + QByteArray::number(uint(lo), 16) + " size " + QByteArray::number(uint(mi.iCodeSize)));
        if (bursts == 1) writeModuleMap();
    }
    game.Close();
}
static void *samplerEntry(void *) { samplerMain(); return 0; }
static void startSampler() {
    // Only when asked: a high-priority thread every 3 ms, then a file write, is felt
    // as stutters. It ran in every session until 4.7.20.
    if (!g_profile) return;
    pthread_t t;
    if (pthread_create(&t, 0, samplerEntry, 0) == 0) pthread_detach(t);
}
#endif

static void runMicroBench() {
    QByteArray r("bench:");
    double t = e7_now_ms();
    const double c0 = threadCpuMs();
    unsigned a = 1, b = 2;
    for (int i = 0; i < 20000000; i++) {     // 2 dependent ALU ops + loop
        a += b; b ^= a;
        __asm__ volatile("" : "+r"(a), "+r"(b));
    }
    double ms = e7_now_ms() - t;
    const double cpuMs = threadCpuMs() - c0;
    r += " alu20M " + QByteArray::number(ms, 'f', 1) + "ms (" + QByteArray::number(20000000.0 * 4 / (ms * 1000), 'f', 0) + " M ops/s)"
         + " threadcpu " + QByteArray::number(cpuMs, 'f', 1) + "ms";
    // the same loop for 1 s of wall time, sampled: does thread CPU time track the wall clock?
    {
        const double w0 = e7_now_ms(), k0 = threadCpuMs();
        while (e7_now_ms() - w0 < 1000) {
            for (int i = 0; i < 100000; i++) { a += b; b ^= a; __asm__ volatile("" : "+r"(a), "+r"(b)); }
        }
        r += " spin1s cpu " + QByteArray::number(threadCpuMs() - k0, 'f', 0) + "ms of " + QByteArray::number(e7_now_ms() - w0, 'f', 0);
    }
    t = e7_now_ms();
    for (int i = 0; i < 100000; i++) { void *p = malloc(64 + (i & 63)); __asm__ volatile("" :: "r"(p)); free(p); }
    r += " malloc+free " + QByteArray::number((e7_now_ms() - t) * 10, 'f', 2) + "us";
    t = e7_now_ms();
    double sink = 0;
    for (int i = 0; i < 100000; i++) sink += e7_now_ms();
    r += " clock " + QByteArray::number((e7_now_ms() - t) * 10, 'f', 2) + "us";
#ifdef Q_OS_SYMBIAN
    t = e7_now_ms();
    TUint32 fc = 0;
    for (int i = 0; i < 100000; i++) fc += User::FastCounter();
    r += " fastcounter " + QByteArray::number((e7_now_ms() - t) * 10, 'f', 2) + "us";
    {
        struct timespec ts;
        t = e7_now_ms();
        for (int i = 0; i < 100000; i++) __wrap_symcxx_clock_gettime(CLOCK_MONOTONIC, &ts);
        r += " clockwrap " + QByteArray::number((e7_now_ms() - t) * 10, 'f', 2) + "us";
    }
    if (fc == 1) r += "!";
#endif
    static char src[4096], dst[4096];
    t = e7_now_ms();
    for (int i = 0; i < 20000; i++) { memcpy(dst, src, 4096); __asm__ volatile("" :: "r"(dst) : "memory"); }
    ms = e7_now_ms() - t;
    r += " memcpy " + QByteArray::number(20000.0 * 4096 / (ms * 1000), 'f', 0) + "MB/s";
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    t = e7_now_ms();
    for (int i = 0; i < 100000; i++) { pthread_mutex_lock(&m); pthread_mutex_unlock(&m); }
    r += " mutex " + QByteArray::number((e7_now_ms() - t) * 10, 'f', 2) + "us";
    if (sink < 0) r += "!";
    GameStartup::write("Shipwright", r);
}

int main(int argc, char *argv[]) {
    GameStartup::write("Shipwright", "Entered main", QIODevice::Truncate);
    e7fe_trace("main");
    QApplication app(argc, argv);
    e7fe_trace("qt: application");
    e7brightness_init();        // fixed brightness while in front (common/e7brightness)
    GameVolume volume;
    gameVolume = &volume;
    volume.start(QDir::fromNativeSeparators(QApplication::applicationDirPath()) + "/shipwright-volume.ini");
    GameStartup::write("Shipwright", "QApplication created");

    e7fe_trace("qt: brightness, volume");
    // libultraship resolves its archives and config relative to the cwd here
    const QString dir = dataDir();
    QDir().mkpath(dir);
    if (!hasGameData(dir)) return showMissingData(app, dir);
    if (!installPortArchive(dir)) {
        GameStartup::write("Shipwright", "Could not install soh.o2r into " + dir.toLocal8Bit());
        QMessageBox::critical(0, "Shipwright",
            "Could not prepare soh.o2r in " + QDir::toNativeSeparators(dir)
            + ". Check available space and reinstall the game.");
        return 1;
    }
    e7fe_trace("qt: data files");
    GameStartup::write("Shipwright", "Data folder: " + dir.toLocal8Bit());
    g_fpRunFast = !QFile::exists(dir + "/ieee.on");
    setFpMode();
    GameStartup::write("Shipwright", g_fpRunFast ? "VFP RunFast mode" : "VFP IEEE mode (ieee.on)");
    if (QFile::exists(dataDir() + "/bench.on")) runMicroBench();   // ~1.5 s at every launch otherwise
#ifdef Q_OS_SYMBIAN
    g_profile = QFile::exists(dataDir() + "/sample.on");
    startSampler();
    if (QFile::exists(dataDir() + "/noglcache.on")) {
        e7gl_shadow_disable();
        GameStartup::write("Shipwright", "noglcache.on: GL state queries go to the driver");
    }
#endif
    if (chdir(QDir::toNativeSeparators(dir).toLocal8Bit().constData()) != 0) {
        GameStartup::write("Shipwright", "Could not set game working directory");
        return 1;
    }
    g_logOn = !QFile::exists(dir + "/nolog.on");
    pthread_t logThread;
    if (pthread_create(&logThread, 0, perfLogMain, 0) == 0) pthread_detach(logThread);
    g_cfgFile = dir + "/e7.ini";
    g_cfg.load(g_cfgFile);
    e7vibra_config(g_cfg.vibra, g_cfg.vibraStrength);
    g_gameCfg = dir + "/shipofharkinian.json";
    checkGameConfig();

    QGLFormat fmt;
    fmt.setDepth(true);
    fmt.setDepthBufferSize(16);
    fmt.setAlpha(false);
    fmt.setDoubleBuffer(true);
    fmt.setSwapInterval(0);         // the game paces frames itself

    e7fe_trace("qt: settings");
    GameStartup::write("Shipwright", "Creating OpenGL widget");
    GameWidget w(fmt);
    g_widget = &w;
    w.showFullScreen();
    e7fe_trace("qt: window");
    GameStartup::window("Shipwright", w);
    w.setFocus();

    // start once the native window exists and has its landscape size
    QTimer::singleShot(0, &w, SLOT(startGame()));
    QObject::connect(&app, SIGNAL(lastWindowClosed()), &app, SLOT(quit()));
    const int rc = app.exec();
    perfLogFlush();
    g_widget = 0;
    return rc;
}

#include "main.moc"
