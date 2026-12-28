#include "sensorbridge.h"

SensorBridge::SensorBridge(QObject *parent)
    : QObject(parent), m_accel(new QAccelerometer(this)),
      m_gps(QGeoPositionInfoSource::createDefaultSource(this)),
      m_x(0), m_y(0), m_z(0), m_position(tr("waiting for GPS..."))
{
    connect(m_accel, SIGNAL(readingChanged()), this, SLOT(onAccel()));
    m_accel->start();

    if (m_gps) {
        connect(m_gps, SIGNAL(positionUpdated(QGeoPositionInfo)),
                this, SLOT(onPosition(QGeoPositionInfo)));
        m_gps->startUpdates();
    } else {
        m_position = tr("no positioning source");
    }
}

void SensorBridge::onAccel()
{
    QAccelerometerReading *r = m_accel->reading();
    m_x = r->x(); m_y = r->y(); m_z = r->z();
    emit accelChanged();
}

void SensorBridge::onPosition(const QGeoPositionInfo &info)
{
    const QGeoCoordinate c = info.coordinate();
    m_position = QString("%1, %2").arg(c.latitude(), 0, 'f', 5).arg(c.longitude(), 0, 'f', 5);
    emit positionChanged();
}
