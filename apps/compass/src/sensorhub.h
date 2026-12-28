#ifndef SENSORHUB_H
#define SENSORHUB_H

#include <QObject>
#include <QSettings>
#include <QCompass>
#include <QAccelerometer>

class QTimer;
QTM_USE_NAMESPACE

// Compass + accelerometer for QML, smoothed and turned into the screen's frame
// (x right, y up, z out of the glass; heading = where the top of the screen points).
class SensorHub : public QObject
{
    Q_OBJECT
    Q_PROPERTY(qreal heading READ heading NOTIFY compassChanged)
    Q_PROPERTY(qreal calibration READ calibration NOTIFY compassChanged)
    Q_PROPERTY(bool hasCompass READ hasCompass NOTIFY compassChanged)
    Q_PROPERTY(qreal gx READ gx NOTIFY accelChanged)
    Q_PROPERTY(qreal gy READ gy NOTIFY accelChanged)
    Q_PROPERTY(qreal gz READ gz NOTIFY accelChanged)
    Q_PROPERTY(bool hasAccel READ hasAccel NOTIFY accelChanged)
    Q_PROPERTY(int screenRotation READ screenRotation WRITE setScreenRotation NOTIFY screenRotationChanged)
    Q_PROPERTY(int axisRotation READ axisRotation WRITE setAxisRotation NOTIFY axisRotationChanged)
public:
    explicit SensorHub(QObject *parent = 0);

    qreal heading() const;
    qreal calibration() const { return m_calibration; }
    bool hasCompass() const { return m_hasCompass; }
    qreal gx() const;
    qreal gy() const;
    qreal gz() const { return m_g[2]; }
    bool hasAccel() const { return m_hasAccel; }
    int screenRotation() const { return m_screenRotation; }
    void setScreenRotation(int rotation);
    int axisRotation() const { return m_rot; }
    void setAxisRotation(int r);

    Q_INVOKABLE QVariant setting(const QString &key, const QVariant &def) const;
    Q_INVOKABLE void setSetting(const QString &key, const QVariant &value);
    // Screenshots / simulator: fixed readings, real sensors stopped.
    Q_INVOKABLE void setFake(qreal heading, qreal x, qreal y, qreal z);

signals:
    void compassChanged();
    void accelChanged();
    void axisRotationChanged();
    void screenRotationChanged();

protected:
    bool eventFilter(QObject *o, QEvent *e);

private slots:
    void onCompass();
    void onAccel();
    void keepAwake();

private:
    void start();
    void stop();
    int rotation() const { return m_fake ? 0 : (m_screenRotation + m_rot) & 3; }

    QCompass *m_compass;
    QAccelerometer *m_accel;
    QTimer *m_awake;
    QSettings m_settings;
    int m_screenRotation, m_rot;
    bool m_fake, m_hasCompass, m_hasAccel, m_primed;
    qreal m_hs, m_hc;          // smoothed heading as a unit vector (no 359->0 jump)
    qreal m_heading, m_calibration;
    qreal m_g[3];
};

#endif
