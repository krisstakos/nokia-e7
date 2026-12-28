/* Phone vibration for the game ports: see e7vibra.h. */
#include "e7vibra.h"

#include <QElapsedTimer>
#include <QMutex>
#include <QThread>

#ifdef Q_OS_SYMBIAN
#include <hwrmvibra.h>
#endif

namespace {

QMutex g_lock;                    // guards the shared state below (games call from their threads)
QElapsedTimer g_clock;

int  g_enabled = 1;
int  g_strength = E7VIBRA_DEFAULT_STRENGTH;

int    g_motorOn = 0;             // the motor as the game left it
qint64 g_motorSince = 0;          // when it was last switched on
qint64 g_motorOnMs = 0;           // time it spent on since the last tick

qint64 g_pulseUntil = 0;
int    g_pulseLevel = 0;

// main thread only
QThread *g_owner = 0;
qint64 g_lastTick = -1;
float  g_motorLevel = 0.0f;       // smoothed motor duty, 0..1
int    g_hwLevel = 0;             // what the hardware runs at now (0 = off)
qint64 g_hwUntil = 0;             // when that vibration ends by itself
qint64 g_hwRetryAt = 0;           // after an error (vibration off in the phone's profile)

#ifdef Q_OS_SYMBIAN
CHWRMVibra *g_vibra = 0;
bool g_vibraFailed = false;
#endif

qint64 now()
{
    if (!g_clock.isValid()) g_clock.start();
    return g_clock.elapsed();
}

bool onOwnerThread()
{
    QThread *t = QThread::currentThread();
    if (!g_owner) g_owner = t;
    return g_owner == t;
}

// level 0..100 for `ms`; 0 stops. Returns false if the hardware refused.
bool hwSet(int level, int ms)
{
#ifdef Q_OS_SYMBIAN
    if (g_vibraFailed) return false;
    if (!g_vibra) {
        TRAPD(err, g_vibra = CHWRMVibra::NewL());
        if (err != KErrNone || !g_vibra) { g_vibra = 0; g_vibraFailed = true; return false; }
    }
    if (level <= 0) {
        TRAPD(err, g_vibra->StopVibraL());
        return err == KErrNone;
    }
    // leaves with KErrAccessDenied while vibration is off in the profile
    TRAPD(err, g_vibra->StartVibraL(ms, level));
    return err == KErrNone;
#else
    Q_UNUSED(level); Q_UNUSED(ms);
    return true;
#endif
}

void hwStop(qint64 t)
{
    if (g_hwLevel > 0 && t < g_hwUntil) hwSet(0, 0);
    g_hwLevel = 0;
    g_hwUntil = 0;
}

} // namespace

extern "C" {

void e7vibra_config(int enabled, int strength)
{
    QMutexLocker l(&g_lock);
    g_enabled = enabled ? 1 : 0;
    g_strength = qBound(10, strength, 100);
}

int e7vibra_enabled(void) { QMutexLocker l(&g_lock); return g_enabled; }
int e7vibra_strength(void) { QMutexLocker l(&g_lock); return g_strength; }

void e7vibra_motor(int on)
{
    QMutexLocker l(&g_lock);
    on = on ? 1 : 0;
    if (on == g_motorOn) return;
    const qint64 t = now();
    if (g_motorOn) g_motorOnMs += t - g_motorSince;
    else g_motorSince = t;
    g_motorOn = on;
}

void e7vibra_pulse(int ms, int level)
{
    if (ms <= 0 || level <= 0) return;
    QMutexLocker l(&g_lock);
    const qint64 t = now();
    level = qMin(level, 100);
    if (t >= g_pulseUntil) g_pulseLevel = 0;      // the last one is over
    g_pulseLevel = qMax(g_pulseLevel, level);
    g_pulseUntil = qMax(g_pulseUntil, t + ms);
}

void e7vibra_tick(void)
{
    if (!onOwnerThread()) return;

    float pulse, motor;
    qint64 pulseLeft, t;
    int enabled, strength;
    {
        QMutexLocker l(&g_lock);
        t = now();
        if (g_motorOn) { g_motorOnMs += t - g_motorSince; g_motorSince = t; }
        const qint64 span = g_lastTick < 0 ? 0 : t - g_lastTick;
        float duty = span > 0 ? qMin(1.0f, float(g_motorOnMs) / float(span)) : float(g_motorOn);
        g_motorOnMs = 0;
        g_lastTick = t;
        // average over a few frames (the games pulse the motor to set its
        // strength); after a pause (menu, loading) start afresh
        g_motorLevel = span > 250 ? duty : 0.5f * (g_motorLevel + duty);
        if (g_motorLevel < 0.04f) g_motorLevel = 0.0f;
        motor = g_motorLevel;
        pulseLeft = g_pulseUntil - t;
        pulse = pulseLeft > 0 ? g_pulseLevel / 100.0f : 0.0f;
        enabled = g_enabled;
        strength = g_strength;
    }

    const float level = qMax(motor, pulse);
    if (!enabled || level < 0.05f || t < g_hwRetryAt) { hwStop(t); return; }

    // the E7's motor barely turns below ~20
    const int hw = qBound(1, int(20.0f + 80.0f * level * strength / 100.0f + 0.5f), 100);
    // a motor kept on is renewed while it runs (so it stops by itself if the
    // game stalls); a pulse runs exactly as long as asked
    const bool motorLed = motor >= pulse;
    const int ms = motorLed ? 400 : int(qMax<qint64>(20, pulseLeft));
    const qint64 until = t + ms;
    const bool renew = motorLed ? until > g_hwUntil + 150 : until > g_hwUntil + 30;
    if (qAbs(hw - g_hwLevel) < 6 && t < g_hwUntil && !renew) return;

    if (hwSet(hw, ms)) {
        g_hwLevel = hw;
        g_hwUntil = until;
    } else {
        g_hwLevel = 0;
        g_hwUntil = 0;
        g_hwRetryAt = t + 2000;
    }
}

void e7vibra_stop(void)
{
    {
        QMutexLocker l(&g_lock);
        g_pulseUntil = 0;
        g_pulseLevel = 0;
        g_motorOnMs = 0;
        g_motorLevel = 0.0f;
        g_lastTick = -1;
    }
    if (onOwnerThread()) hwStop(now());
}

void e7vibra_preview(void)
{
    {
        QMutexLocker l(&g_lock);
        if (!g_enabled) return;
    }
    g_hwRetryAt = 0;                 // the user may have just switched it on in the profile
    e7vibra_pulse(180, 100);
    e7vibra_tick();
}

int e7vibra_debug_level(void) { return g_hwLevel; }

} // extern "C"
