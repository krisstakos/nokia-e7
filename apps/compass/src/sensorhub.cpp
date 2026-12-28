#include "sensorhub.h"
#include <QApplication>
#include <QEvent>
#include <QTimer>
#include <qmath.h>
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#endif

static const qreal HEADING_ALPHA = 0.18;   // low-pass weights per reading
static const qreal ACCEL_ALPHA   = 0.12;

SensorHub::SensorHub(QObject *parent)
    : QObject(parent), m_compass(new QCompass(this)), m_accel(new QAccelerometer(this)),
      m_awake(new QTimer(this)), m_screenRotation(0),
      m_rot(m_settings.value("axisCorrection", 0).toInt() & 3),
      m_fake(false), m_hasCompass(false), m_hasAccel(false), m_primed(false),
      m_hs(0), m_hc(1), m_heading(0), m_calibration(0)
{
    m_g[0] = 0; m_g[1] = 0; m_g[2] = 9.81;
    connect(m_compass, SIGNAL(readingChanged()), this, SLOT(onCompass()));
    connect(m_accel, SIGNAL(readingChanged()), this, SLOT(onAccel()));
    // A level is no use if the backlight goes off mid-measurement.
    connect(m_awake, SIGNAL(timeout()), this, SLOT(keepAwake()));
    m_awake->setInterval(4000);
    qApp->installEventFilter(this);   // pause the sensors in the background
    start();
}

void SensorHub::start()
{
    if (m_fake) return;
    m_hasCompass = m_compass->start();
    m_hasAccel = m_accel->start();
    m_awake->start();
    emit compassChanged();
    emit accelChanged();
}

void SensorHub::stop()
{
    m_compass->stop();
    m_accel->stop();
    m_awake->stop();
}

bool SensorHub::eventFilter(QObject *o, QEvent *e)
{
    if (o == qApp) {
        if (e->type() == QEvent::ApplicationActivate) start();
        else if (e->type() == QEvent::ApplicationDeactivate) stop();
    }
    return QObject::eventFilter(o, e);
}

void SensorHub::keepAwake()
{
#ifdef Q_OS_SYMBIAN
    User::ResetInactivityTime();
#endif
}

void SensorHub::setAxisRotation(int r)
{
    r &= 3;
    if (r == m_rot) return;
    m_rot = r;
    m_settings.setValue("axisCorrection", r);
    emit axisRotationChanged();
    emit compassChanged();
    emit accelChanged();
}

void SensorHub::setScreenRotation(int rotation)
{
    rotation &= 3;
    if (rotation == m_screenRotation) return;
    m_screenRotation = rotation;
    emit screenRotationChanged();
    emit compassChanged();
    emit accelChanged();
}

qreal SensorHub::heading() const
{
    const qreal angle = m_heading - 90 * rotation();
    return angle < 0 ? angle + 360 : angle;
}

qreal SensorHub::gx() const
{
    const int turn = rotation();
    return (turn & 2 ? -1 : 1) * m_g[turn & 1];
}

qreal SensorHub::gy() const
{
    const int turn = (rotation() + 1) & 3;
    return (turn & 2 ? -1 : 1) * m_g[turn & 1];
}

void SensorHub::onCompass()
{
    if (m_fake) return;
    QCompassReading *r = m_compass->reading();
    if (!r) return;
    const qreal h = r->azimuth() * M_PI / 180.0;
    if (!m_primed) {
        m_hs = qSin(h); m_hc = qCos(h); m_primed = true;
    } else {
        m_hs += HEADING_ALPHA * (qSin(h) - m_hs);
        m_hc += HEADING_ALPHA * (qCos(h) - m_hc);
    }
    qreal deg = qAtan2(m_hs, m_hc) * 180.0 / M_PI;
    if (deg < 0) deg += 360.0;
    m_heading = deg;
    m_calibration = r->calibrationLevel();
    m_hasCompass = true;
    emit compassChanged();
}

void SensorHub::onAccel()
{
    if (m_fake) return;
    QAccelerometerReading *r = m_accel->reading();
    if (!r) return;
    const qreal s[3] = { r->x(), r->y(), r->z() };
    for (int i = 0; i < 3; ++i) m_g[i] += ACCEL_ALPHA * (s[i] - m_g[i]);
    m_hasAccel = true;
    emit accelChanged();
}

QVariant SensorHub::setting(const QString &key, const QVariant &def) const
{
    return m_settings.value(key, def);
}

void SensorHub::setSetting(const QString &key, const QVariant &value)
{
    m_settings.setValue(key, value);
}

void SensorHub::setFake(qreal heading, qreal x, qreal y, qreal z)
{
    m_fake = true;
    stop();
    m_heading = heading; m_calibration = 1;
    m_g[0] = x; m_g[1] = y; m_g[2] = z;
    m_hasCompass = m_hasAccel = true;
    emit compassChanged();
    emit accelChanged();
}
