#ifndef SENSORBRIDGE_H
#define SENSORBRIDGE_H

#include <QObject>
#include <QAccelerometer>
#include <QGeoPositionInfoSource>

QTM_USE_NAMESPACE

// Exposes accelerometer + GPS readings to QML as plain properties.
class SensorBridge : public QObject
{
    Q_OBJECT
    Q_PROPERTY(qreal x READ x NOTIFY accelChanged)
    Q_PROPERTY(qreal y READ y NOTIFY accelChanged)
    Q_PROPERTY(qreal z READ z NOTIFY accelChanged)
    Q_PROPERTY(QString position READ position NOTIFY positionChanged)
public:
    explicit SensorBridge(QObject *parent = 0);
    qreal x() const { return m_x; }
    qreal y() const { return m_y; }
    qreal z() const { return m_z; }
    QString position() const { return m_position; }

signals:
    void accelChanged();
    void positionChanged();

private slots:
    void onAccel();
    void onPosition(const QGeoPositionInfo &info);

private:
    QAccelerometer *m_accel;
    QGeoPositionInfoSource *m_gps;
    qreal m_x, m_y, m_z;
    QString m_position;
};

#endif
