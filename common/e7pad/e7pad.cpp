/* Bluetooth gamepads, core: shared state, settings, demo pad, debug log.
 * See e7pad.h. */
#include "e7pad.h"
#include "e7pad_hid.h"
#include "e7pad_timer.h"
#include "e7pad_internal.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QEvent>
#include <QElapsedTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QTimerEvent>
#include <QtDebug>

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

using namespace e7pad;

namespace {

QMutex g_lock(QMutex::Recursive);
QElapsedTimer g_clock;

bool g_inited = false;
e7pad_state g_state;              // what e7pad_poll hands out
e7pad_debug g_debug;
HidMap g_map;                     // parsed descriptor of the connected pad
HidMap g_demoMap;
const float kDefaultDeadzone = 0.12f;
e7pad_stick_settings g_sticks = { 1, { kDefaultDeadzone, kDefaultDeadzone }, { 1.0f, 1.0f } };
struct StickCalibration {
    float x, y, peak, deadzone;
    qint64 started;
    int samples;
};
StickCalibration g_calibration[E7PAD_STICKS];
bool g_demo = false;
int  g_statusBeforeDemo = E7PAD_IDLE;
qint64 g_rateStart = 0;
unsigned int g_rateCount = 0;
unsigned int g_sessionReports = 0;
qint64 g_previousReport = 0, g_maxGap = 0;

QByteArray g_rememberAddr, g_rememberName;
bool g_rememberIncoming = false;
bool g_listenMode = false;
bool g_autoReconnect = false;
bool g_wantLink = false;          // user asked for a connection; cleared by e7pad_disconnect
int  g_retryDelay = 3000;
FILE *g_logFile = 0;
int g_outputKind = E7PAD_OUT_NONE;    // rumble/light format of the connected pad

qint64 now()
{
    // Called with g_lock held. Extend the low word for deadlines and logs.
    static quint32 previous = 0;
    static qint64 monotonic = 0;
    if (!g_clock.isValid()) g_clock.start();
    const quint32 elapsed = quint32(g_clock.elapsed());
    const qint32 step = elapsedMilliseconds(elapsed - previous);
    if (step > 0) {
        monotonic += step;
        previous = elapsed;
    }
    return monotonic;
}

void applySticks(unsigned axes, qint64 time, bool learn)
{
    for (int stick = 0; stick < E7PAD_STICKS; ++stick) {
        const unsigned present = (axes >> (2 * stick)) & 3u;
        if (!present) continue;
        float &x = g_state.axes[2 * stick];
        float &y = g_state.axes[2 * stick + 1];
        StickCalibration &cal = g_calibration[stick];
        if (g_sticks.auto_deadzone && learn && present == 3 && !cal.deadzone) {
            const float distance = sqrtf(x * x + y * y);
            const float dx = x - cal.x, dy = y - cal.y;
            if (distance > 0.24f) {
                cal.samples = 0;
            } else if (!cal.samples || dx * dx + dy * dy > 0.07f * 0.07f) {
                cal.x = x;
                cal.y = y;
                cal.peak = distance;
                cal.started = time;
                cal.samples = 1;
            } else {
                cal.peak = qMax(cal.peak, distance);
                if (++cal.samples >= 4 && time - cal.started >= 350)
                    cal.deadzone = qMax(0.08f, cal.peak + 0.04f);
            }
        }
        const float dz = g_sticks.auto_deadzone
            ? (learn && cal.deadzone ? cal.deadzone : kDefaultDeadzone)
            : g_sticks.deadzone[stick];
        applyStickResponse(x, y, dz, g_sticks.sensitivity[stick]);
    }
}

const char *statusName(int s)
{
    switch (s) {
    case E7PAD_UNAVAILABLE: return "Bluetooth not available";
    case E7PAD_IDLE: return "Not connected";
    case E7PAD_PICKING: return "Choosing device";
    case E7PAD_CONNECTING: return "Connecting";
    case E7PAD_LISTENING: return "Waiting for the pad to connect";
    case E7PAD_CONNECTED: return "Connected";
    case E7PAD_DEMO: return "Demo pad";
    }
    return "?";
}

void copyStr(char *dst, int n, const QByteArray &s)
{
    int l = s.size() < n - 1 ? s.size() : n - 1;
    memcpy(dst, s.constData(), l);
    dst[l] = 0;
}

void updateStatusLine()
{
    const char *base = statusName(g_state.status);
    if (g_state.status == E7PAD_CONNECTED && g_outputKind != E7PAD_OUT_NONE)
        snprintf(g_debug.status, sizeof(g_debug.status), "%s (%s: rumble, lights)", base,
                 g_outputKind == E7PAD_OUT_DS3 ? "DualShock 3" : "DualShock 4");
    else if (g_state.status == E7PAD_CONNECTED && !g_map.valid())
        snprintf(g_debug.status, sizeof(g_debug.status), "%s (no descriptor yet: raw only)", base);
    else
        snprintf(g_debug.status, sizeof(g_debug.status), "%s", base);
}

QSettings *settings()
{
    static QSettings *s = 0;
    if (!s) s = new QSettings(QSettings::IniFormat, QSettings::UserScope, "e7pad", "e7pad");
    return s;
}

QByteArray toHex(const unsigned char *d, int n) { return QByteArray((const char *)d, n).toHex(); }

/* retries the remembered pad while disconnected (main thread) */
class Reconnector : public QObject {
public:
    Reconnector() : m_timer(0) {}
    void schedule(int ms) {
        cancel();
        m_timer = startTimer(ms);
    }
    void cancel() { if (m_timer) killTimer(m_timer); m_timer = 0; }
protected:
    void timerEvent(QTimerEvent *) {
        cancel();
        QMutexLocker l(&g_lock);
        if (!g_wantLink || !g_autoReconnect) return;
        if (g_state.status != E7PAD_IDLE || g_demo) return;
        if (g_listenMode) {
            l.unlock();
            btListen();
            return;
        }
        if (g_rememberAddr.isEmpty()) return;
        coreLog("auto-reconnect to %s", g_rememberAddr.constData());
        QByteArray a = g_rememberAddr, n = g_rememberName;
        l.unlock();
        btConnect(a.constData(), n.constData());
    }
private:
    int m_timer;
};
Reconnector *g_reconnector = 0;

/* rumble / player light: any thread sets what it wants, the main thread
 * sends it (the transport only sends changes) */
int g_rumbleStrong = 0, g_rumbleWeak = 0;   // 0..255
qint64 g_rumbleUntil = 0;                   // now() deadline, 0 = until changed
int g_player = 1;
bool g_outputPosted = false;

class OutputPump : public QObject {
public:
    OutputPump() : m_timer(0) {}
    void post() { QCoreApplication::postEvent(this, new QEvent(QEvent::User)); }
protected:
    void customEvent(QEvent *) { send(); }
    void timerEvent(QTimerEvent *) { send(); }
private:
    void send()
    {
        if (m_timer) { killTimer(m_timer); m_timer = 0; }
        int s, w, p;
        {
            QMutexLocker l(&g_lock);
            g_outputPosted = false;
            if (g_rumbleUntil) {
                qint64 left = g_rumbleUntil - now();
                if (left <= 0) { g_rumbleStrong = g_rumbleWeak = 0; g_rumbleUntil = 0; }
                else m_timer = startTimer((int)left);
            }
            s = g_rumbleStrong; w = g_rumbleWeak; p = g_player;
        }
        btOutput(s, w, p);
    }
    int m_timer;
};
OutputPump *g_output = 0;

void postOutput()   /* g_lock held */
{
    if (g_output && !g_outputPosted) { g_outputPosted = true; g_output->post(); }
}

/* demo pad: a fake report for kDemoDescriptor, animated by time */
void demoReport()
{
    float t = (float)now() / 1000.0f;
    unsigned char r[10];
    r[0] = 1;
    int step = (int)(t * 4.0f) % 20;
    unsigned int btn = step < 16 ? (1u << step) : (step == 16 ? 0x0003u : step == 17 ? 0x0F00u : 0);
    r[1] = (unsigned char)btn; r[2] = (unsigned char)(btn >> 8);
    int hatStep = (int)(t * 2.0f) % 12;
    r[3] = (unsigned char)(hatStep < 8 ? hatStep : 8);   /* 8 = out of range = centred */
    r[4] = (unsigned char)(128 + 127 * cosf(t * 1.7f));
    r[5] = (unsigned char)(128 + 127 * sinf(t * 1.7f));
    r[6] = (unsigned char)(128 + 120 * sinf(t * 0.9f));
    r[7] = (unsigned char)(128 + 120 * sinf(t * 2.3f));
    r[8] = (unsigned char)(255.0f * (0.5f + 0.5f * sinf(t * 1.1f)));
    r[9] = (unsigned char)(255.0f * (fmodf(t * 0.5f, 1.0f)));
    g_debug.report_len = sizeof(r);
    memcpy(g_debug.report, r, sizeof(r));
    applySticks(g_demoMap.decode(r, sizeof(r), &g_state, &g_debug, 0), 0, false);
    g_state.reports++;
    g_debug.rate = 60.0f;
}

} // namespace

/* ---- called by the transport ------------------------------------------- */

void e7pad::coreLog(const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    QMutexLocker l(&g_lock);
    for (int i = 0; i + 1 < E7PAD_DEBUG_LOG; ++i)
        memcpy(g_debug.log[i], g_debug.log[i + 1], sizeof(g_debug.log[i]));
    snprintf(g_debug.log[E7PAD_DEBUG_LOG - 1], sizeof(g_debug.log[0]), "%s", line);
    if (g_logFile) {
        fprintf(g_logFile, "%8.3f %s\n", (double)now() / 1000.0, line);
        fflush(g_logFile);  // always: a watchdog kill (NFS) must not lose the last lines
    }
    qDebug("e7pad: %s", line);
}

void e7pad::coreStatus(int status)
{
    QMutexLocker l(&g_lock);
    int old = g_state.status;
    if (g_demo) g_statusBeforeDemo = status;
    else g_state.status = status;
    if (status != E7PAD_CONNECTED) {
        g_state.motion_valid = 0;
        if (!g_demo) g_state.connected = 0;
        if (status == E7PAD_IDLE && old == E7PAD_CONNECTED) {
            coreLog("disconnected: %u reports, max gap %d ms, last input %d ms ago",
                    g_sessionReports, (int)g_maxGap, g_sessionReports ? (int)(now() - g_previousReport) : -1);
        }
    }
    updateStatusLine();
    if (status == E7PAD_IDLE && g_wantLink && g_autoReconnect && (g_listenMode || !g_rememberAddr.isEmpty()) && g_reconnector) {
        g_reconnector->schedule(g_retryDelay);
        g_retryDelay = g_retryDelay * 2 > 20000 ? 20000 : g_retryDelay * 2;
    }
}

void e7pad::coreDevice(const char *addr, const char *name)
{
    QMutexLocker l(&g_lock);
    copyStr(g_state.addr, sizeof(g_state.addr), QByteArray(addr));
    copyStr(g_state.name, sizeof(g_state.name), QByteArray(name && *name ? name : addr));
    g_map.clear();
    memset(g_calibration, 0, sizeof(g_calibration));
    g_state.motion_valid = 0;
    g_debug.descriptor_len = 0;
    g_debug.vid = g_debug.pid = -1;
    g_debug.report_len = 0;
    /* descriptor seen on an earlier connection: usable before SDP answers */
    QByteArray hex = settings()->value(QString("desc_%1").arg(QString(addr))).toByteArray();
    if (!hex.isEmpty()) {
        QByteArray d = QByteArray::fromHex(hex);
        int vid = settings()->value(QString("vid_%1").arg(QString(addr)), -1).toInt();
        int pid = settings()->value(QString("pid_%1").arg(QString(addr)), -1).toInt();
        if (g_map.parse((const unsigned char *)d.constData(), d.size())) {
            g_map.applyQuirk(findQuirk(vid, pid));
            g_debug.descriptor_len = d.size();
            g_debug.vid = vid; g_debug.pid = pid;
            coreLog("cached descriptor: %d bytes, %d fields", d.size(), g_map.nfields);
        }
    }
}

void e7pad::coreConnected()
{
    QMutexLocker l(&g_lock);
    g_retryDelay = 3000;
    g_rememberIncoming = g_listenMode;
    settings()->setValue("incoming", g_rememberIncoming);
    g_rememberAddr = QByteArray(g_state.addr);
    g_rememberName = QByteArray(g_state.name);
    settings()->setValue("addr", QString(g_rememberAddr));
    settings()->setValue("name", QString::fromUtf8(g_rememberName));
    g_rateStart = now(); g_rateCount = 0;
    g_sessionReports = 0; g_maxGap = 0; g_debug.rate = 0;
    if (!g_demo) g_state.connected = 1;
    coreLog("connected to %s (%s)", g_state.name, g_state.addr);
    coreStatus(E7PAD_CONNECTED);
}

void e7pad::coreDescriptor(const unsigned char *desc, int len, int vid, int pid)
{
    QMutexLocker l(&g_lock);
    coreLog("SDP: descriptor %d bytes, vid %04x pid %04x", len, vid & 0xFFFF, pid & 0xFFFF);
    if (len > 0) {
        QByteArray hex = toHex(desc, len);
        for (int i = 0; i < hex.size(); i += 64)
            coreLog("desc %s", hex.mid(i, 64).constData());
        HidMap m;
        if (m.parse(desc, len)) {
            m.applyQuirk(findQuirk(vid, pid));
            g_map = m;
            g_debug.descriptor_len = len;
            settings()->setValue(QString("desc_%1").arg(QString(g_state.addr)), QString(hex));
            coreLog("parsed %d input fields%s", m.nfields, m.usesReportIds() ? " (report IDs)" : "");
        } else {
            coreLog("descriptor has no usable input fields");
        }
    }
    g_debug.vid = vid; g_debug.pid = pid;
    settings()->setValue(QString("vid_%1").arg(QString(g_state.addr)), vid);
    settings()->setValue(QString("pid_%1").arg(QString(g_state.addr)), pid);
    updateStatusLine();
}

void e7pad::coreOutputKind(int kind)
{
    QMutexLocker l(&g_lock);
    g_outputKind = kind;
    updateStatusLine();
}

void e7pad::coreReport(const unsigned char *r, int len)
{
    QMutexLocker l(&g_lock);
    if (!g_debug.report_len && g_logFile) {
        coreLog("in %s", toHex(r, len > 49 ? 49 : len).constData());
    }
    if (g_demo) return;
    g_debug.report_len = len;
    memcpy(g_debug.report, r, len < (int)sizeof(g_debug.report) ? len : (int)sizeof(g_debug.report));
    const qint64 t = now();
    if (g_map.valid())
        applySticks(g_map.decode(r, len, &g_state, &g_debug, 0), t, true);
    const bool ds3 = g_outputKind == E7PAD_OUT_DS3 &&
        (g_debug.vid < 0 || g_debug.pid < 0 ||
         (g_debug.vid == 0x054C && g_debug.pid == 0x0268));
    if (ds3) decodeSixaxisTriggers(r, len, &g_state);
    g_state.motion_valid = ds3 && decodeSixaxisMotion(r, len, &g_state);
    g_state.reports++;
    g_rateCount++;
    if (g_sessionReports && t - g_previousReport > g_maxGap) g_maxGap = t - g_previousReport;
    g_previousReport = t;
    ++g_sessionReports;
    if (t - g_rateStart >= 1000) {
        g_debug.rate = g_rateCount * 1000.0f / (float)(t - g_rateStart);
        g_rateStart = t; g_rateCount = 0;
    }
}

/* ---- public API -------------------------------------------------------- */

void e7pad_init(void)
{
    QMutexLocker l(&g_lock);
    if (g_inited) return;
    g_inited = true;
    memset(&g_state, 0, sizeof(g_state));
    memset(&g_debug, 0, sizeof(g_debug));
    g_state.hat = -1;
    g_debug.vid = g_debug.pid = -1;
    g_demoMap.parse(kDemoDescriptor, kDemoDescriptorLen);
    g_rememberAddr = settings()->value("addr").toString().toLatin1();
    // Older builds saved incoming pads without a name. Verify the DS3 descriptor too.
    g_rememberName = settings()->value("name").toString().toUtf8();
    const bool legacyDs3 = !g_rememberAddr.isEmpty() && g_rememberName == g_rememberAddr &&
        settings()->value(QString("desc_%1").arg(QString(g_rememberAddr))).toByteArray()
            .startsWith("05010904a101a102850175089501150026ff00810375019513");
    g_rememberIncoming = settings()->value("incoming", legacyDs3).toBool();
    g_state.status = btAvailable() ? E7PAD_IDLE : E7PAD_UNAVAILABLE;
    if (!g_reconnector) g_reconnector = new Reconnector;
    if (!g_output) g_output = new OutputPump;
    updateStatusLine();
    if (!g_rememberAddr.isEmpty()) {
        copyStr(g_state.addr, sizeof(g_state.addr), g_rememberAddr);
        copyStr(g_state.name, sizeof(g_state.name), g_rememberName);
    }
}

void e7pad_shutdown(void)
{
    {
        QMutexLocker l(&g_lock);
        g_wantLink = false;
        if (g_reconnector) g_reconnector->cancel();
    }
    btShutdown();
    settings()->sync();
    QMutexLocker l(&g_lock);
    if (g_logFile) { fclose(g_logFile); g_logFile = 0; }
}

void e7pad_pick(void)
{
    e7pad_init();
    {
        QMutexLocker l(&g_lock);
        if (g_state.status == E7PAD_UNAVAILABLE) return;
        g_wantLink = false;
        if (g_reconnector) g_reconnector->cancel();
    }
    btDisconnect();
    {
        QMutexLocker l(&g_lock);
        g_wantLink = true;
        g_retryDelay = 3000;
        g_listenMode = false;
    }
    btPick();
}

int e7pad_reconnect(void)
{
    e7pad_init();
    QByteArray a, n;
    {
        QMutexLocker l(&g_lock);
        if (g_rememberAddr.isEmpty() || g_state.status == E7PAD_UNAVAILABLE) return 0;
        a = g_rememberAddr; n = g_rememberName;
        g_wantLink = false;
        if (g_reconnector) g_reconnector->cancel();
    }
    btDisconnect();
    {
        QMutexLocker l(&g_lock);
        g_wantLink = true;
        g_retryDelay = 3000;
        g_listenMode = g_rememberIncoming;
    }
    if (g_listenMode) btListen();
    else btConnect(a.constData(), n.constData());
    return 1;
}

void e7pad_listen(void)
{
    e7pad_init();
    {
        QMutexLocker l(&g_lock);
        if (g_state.status == E7PAD_LISTENING) return;
        if (g_state.status == E7PAD_UNAVAILABLE) return;
        g_wantLink = false;
        if (g_reconnector) g_reconnector->cancel();
    }
    btDisconnect();
    {
        QMutexLocker l(&g_lock);
        g_wantLink = true;
        g_listenMode = true;
        g_retryDelay = 3000;
    }
    btListen();
}

void e7pad_stop_hid(void)
{
    e7pad_init();
    e7pad_disconnect();
    btStopHid();
}

void e7pad_diagnose(void)
{
    btDiagnose();
}

void e7pad_disconnect(void)
{
    {
        QMutexLocker l(&g_lock);
        g_wantLink = false;
        if (g_reconnector) g_reconnector->cancel();
    }
    btDisconnect();
}

void e7pad_forget(void)
{
    QMutexLocker l(&g_lock);
    g_rememberIncoming = false;
    settings()->remove("incoming");
    g_rememberAddr.clear();
    g_rememberName.clear();
    settings()->remove("addr");
    settings()->remove("name");
    settings()->sync();
}

void e7pad_set_autoreconnect(int on)
{
    QMutexLocker l(&g_lock);
    g_autoReconnect = on != 0;
}

void e7pad_set_demo(int on)
{
    e7pad_init();
    QMutexLocker l(&g_lock);
    if ((on != 0) == g_demo) return;
    g_demo = on != 0;
    if (g_demo) {
        g_statusBeforeDemo = g_state.status;
        g_state.status = E7PAD_DEMO;
        g_state.motion_valid = 0;
        g_state.connected = 1;
        coreLog("demo pad on (kDemoDescriptor through the HID parser)");
    } else {
        g_state.status = g_statusBeforeDemo;
        g_state.connected = g_state.status == E7PAD_CONNECTED;
        g_state.buttons = 0; g_state.dpad = 0; g_state.hat = -1;
        memset(g_state.axes, 0, sizeof(g_state.axes));
        memset(g_state.triggers, 0, sizeof(g_state.triggers));
        g_debug.nfields = 0; g_debug.report_len = 0;
        coreLog("demo pad off");
    }
    updateStatusLine();
}

int e7pad_demo(void)
{
    QMutexLocker l(&g_lock);
    return g_demo;
}

void e7pad_set_deadzone(float dz)
{
    QMutexLocker l(&g_lock);
    g_sticks.auto_deadzone = 0;
    for (int i = 0; i < E7PAD_STICKS; ++i)
        g_sticks.deadzone[i] = qBound(0.0f, dz, 0.5f);
}

void e7pad_get_stick_settings(e7pad_stick_settings *out)
{
    QMutexLocker l(&g_lock);
    *out = g_sticks;
}

void e7pad_set_stick_settings(const e7pad_stick_settings *settings)
{
    QMutexLocker l(&g_lock);
    g_sticks.auto_deadzone = settings->auto_deadzone != 0;
    for (int i = 0; i < E7PAD_STICKS; ++i) {
        g_sticks.deadzone[i] = qBound(0.0f, settings->deadzone[i], 0.5f);
        g_sticks.sensitivity[i] = qBound(0.25f, settings->sensitivity[i], 3.0f);
    }
    memset(g_calibration, 0, sizeof(g_calibration));
}

void e7pad_set_log_file(const char *path)
{
    QMutexLocker l(&g_lock);
    if (g_logFile) { fclose(g_logFile); g_logFile = 0; }
    if (path && *path) {
        g_logFile = fopen(path, "a");
        if (g_logFile) fprintf(g_logFile, "---- e7pad log ----\n");
    }
}

int e7pad_try_snapshot(e7pad_state *state, e7pad_debug *debug)
{
    if (!g_lock.tryLock()) return 0;
    if (g_demo) demoReport();
    *state = g_state;
    if (debug) *debug = g_debug;
    g_lock.unlock();
    return 1;
}

int e7pad_poll(e7pad_state *out)
{
    QMutexLocker l(&g_lock);
    if (g_demo) demoReport();
    if (out) *out = g_state;
    return g_state.connected;
}

int e7pad_has_remembered(void)
{
    QMutexLocker l(&g_lock);
    return !g_rememberAddr.isEmpty();
}

void e7pad_get_debug(e7pad_debug *out)
{
    QMutexLocker l(&g_lock);
    if (out) *out = g_debug;
}

int e7pad_can_rumble(void)
{
    QMutexLocker l(&g_lock);
    return !g_demo && g_state.status == E7PAD_CONNECTED && g_outputKind != E7PAD_OUT_NONE;
}

void e7pad_rumble(float strong, float weak, int ms)
{
    QMutexLocker l(&g_lock);
    int s = (int)((strong < 0.0f ? 0.0f : strong > 1.0f ? 1.0f : strong) * 255.0f + 0.5f);
    int w = (int)((weak < 0.0f ? 0.0f : weak > 1.0f ? 1.0f : weak) * 255.0f + 0.5f);
    qint64 until = (ms > 0 && (s || w)) ? now() + ms : 0;
    if (s == g_rumbleStrong && w == g_rumbleWeak && !until && !g_rumbleUntil) return;
    g_rumbleStrong = s; g_rumbleWeak = w; g_rumbleUntil = until;
    postOutput();
}

void e7pad_set_player(int n)
{
    QMutexLocker l(&g_lock);
    n = n < 1 ? 1 : n > 4 ? 4 : n;
    if (n == g_player) return;
    g_player = n;
    postOutput();
}
