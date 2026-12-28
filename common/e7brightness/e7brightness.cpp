#include "e7brightness.h"
#include "e7brightness_p.h"
#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QTimer>
#include <stdio.h>

#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#include <hwrmlight.h>
#endif

// The light is set for kHoldMs at a time and renewed every kRenewMs while
// the phone saw user activity within kIdleS. Idle longer: no renewal, the
// light falls back to the phone's own state and its screen timeout applies.
static const int kRenewMs = 5000;
static const int kHoldMs = 8000;
static const int kIdleS = 60;

static void (*g_log)(const char *) = 0;
static void logLine(const QString &s)
{
    if (g_log) g_log(s.toUtf8().constData());
    else qDebug("%s", s.toUtf8().constData());
}

static QString iniPath()
{
    // Symbian: the app's private folder; desktop: next to the binary.
    return QDir(QCoreApplication::applicationDirPath()).filePath("brightness.ini");
}

E7Brightness *E7Brightness::instance()
{
    static E7Brightness *b = 0;
    if (!b) b = new E7Brightness;   // parented to the app, deleted at exit
    return b;
}

E7Brightness::E7Brightness()
    : QObject(QCoreApplication::instance()), m_level(0), m_reserved(false), m_light(0)
{
    m_timer = new QTimer(this);
    m_timer->setInterval(kRenewMs);
    connect(m_timer, SIGNAL(timeout()), this, SLOT(renew()));
}

E7Brightness::~E7Brightness()
{
    release();
#ifdef Q_OS_SYMBIAN
    delete m_light;
#endif
}

void E7Brightness::apply(int percent)
{
    percent = percent <= 0 ? 0 : qBound(1, percent, 100);
    if (percent == m_level) return;
    m_level = percent;
    if (!m_level) { m_timer->stop(); release(); return; }
    m_timer->start();
    renew();
}

bool E7Brightness::active() const
{
#ifdef Q_OS_SYMBIAN
    return User::InactivityTime().Int() < kIdleS;
#else
    return true;
#endif
}

void E7Brightness::renew()
{
    if (!m_level || !active()) return;
#ifdef Q_OS_SYMBIAN
    if (!m_light) {
        TRAPD(err, m_light = CHWRMLight::NewL());
        if (err != KErrNone) { logLine(QString("brightness: no light API (%1)").arg(err)); m_timer->stop(); return; }
    }
    if (!m_reserved) {
        // Not forced: the phone releases the light when another app is in
        // front and reserves it again for us when we return.
        TRAPD(err, m_light->ReserveLightL(CHWRMLight::EPrimaryDisplay, EFalse, EFalse));
        if (err != KErrNone) { logLine(QString("brightness: reserve failed (%1)").arg(err)); return; }
        m_reserved = true;
        logLine(QString("brightness: fixed at %1%").arg(m_level));
    }
    TRAPD(err, m_light->LightOnL(CHWRMLight::EPrimaryDisplay, kHoldMs, m_level, EFalse));
    if (err != KErrNone) logLine(QString("brightness: set failed (%1)").arg(err));
#endif
}

void E7Brightness::release()
{
#ifdef Q_OS_SYMBIAN
    if (m_light && m_reserved) {
        m_light->ReleaseLight(CHWRMLight::EPrimaryDisplay);
        logLine("brightness: back to the phone's setting");
    }
#endif
    m_reserved = false;
}

// ---------------------------------------------------------------- C API

static const int kPresets[] = { 0, 30, 60, 100 };

void e7brightness_set_logger(void (*log)(const char *)) { g_log = log; }

void e7brightness_apply(int percent) { E7Brightness::instance()->apply(percent); }

int e7brightness_level(void) { return E7Brightness::instance()->level(); }

void e7brightness_init(void)
{
    QSettings s(iniPath(), QSettings::IniFormat);
    e7brightness_apply(s.value("level", E7BRIGHTNESS_DEFAULT).toInt());
}

void e7brightness_set(int percent)
{
    e7brightness_apply(percent);
    QSettings s(iniPath(), QSettings::IniFormat);
    s.setValue("level", e7brightness_level());
}

int e7brightness_cycle(void)
{
    const int cur = e7brightness_level();
    int next = kPresets[0];
    for (int i = 0; i < 4; ++i)
        if (kPresets[i] > cur) { next = kPresets[i]; break; }
    e7brightness_set(next);
    return next;
}

const char *e7brightness_name(int percent)
{
    static char buf[8];
    switch (percent) {
    case 0: return "Auto";
    case 30: return "Low";
    case 60: return "Mid";
    case 100: return "High";
    }
    sprintf(buf, "%d%%", percent);
    return buf;
}
