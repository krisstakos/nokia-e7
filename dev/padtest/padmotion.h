#ifndef PADMOTION_H
#define PADMOTION_H

#include <QQuaternion>
#include <QVector3D>
#include <math.h>
#include "e7pad_sixaxis.h"

class PadMotion {
public:
    PadMotion() { reset(); }

    void reset(int gyroZero = 0)
    {
        m_pose = QQuaternion();
        m_up = m_previousUp = QVector3D();
        m_previousGyro = m_quietGyro = 0;
        m_gyroBias = gyroZero;
        m_rate = m_heading = 0;
        m_quietMs = 0;
        m_gyroReady = gyroZero > 0;
    }

    const QQuaternion &pose() const { return m_pose; }

    void update(const unsigned short *accel, int gyro, int elapsedMs)
    {
        // The model's face points along Y and its trigger edge points along -Z.
        const QVector3D gravity(accel[0] - 512, 512 - accel[2], 512 - accel[1]);
        const float strength = gravity.length();
        const QVector3D up = gravity.normalized();
        const float trust = e7pad::sixaxisGravityTrust(strength);
        const bool stationary = trust > 0.8f && (up - m_previousUp).lengthSquared() < 0.0016f &&
                                qAbs(gyro - m_previousGyro) <= 6 && elapsedMs <= 120;
        m_previousUp = up;
        m_previousGyro = gyro;
        const float dt = qBound(0, elapsedMs, 65) * 0.001f;

        // A gyro at either rail supplies no usable yaw. Keep tilt available.
        if (!e7pad::sixaxisGyroUsable(gyro) || elapsedMs > 120) {
            m_quietMs = 0;
            m_rate = 0;
        } else if (!m_gyroReady) {
            if (!stationary || qAbs(gyro - m_quietGyro) > 6) m_quietMs = 0;
            if (!m_quietMs) m_gyroBias = m_quietGyro = gyro;
            if (stationary) {
                const int sampleMs = qBound(0, elapsedMs, 65);
                m_quietMs += sampleMs;
                if (m_quietMs)
                    m_gyroBias += float(sampleMs) / m_quietMs * (gyro - m_gyroBias);
                m_gyroReady = m_quietMs >= 600;
            }
        } else {
            const float delta = gyro - m_gyroBias;
            if (stationary && fabsf(delta) < 6.0f)
                m_gyroBias += dt * 0.4f * delta;
            const float rate = fabsf(delta) <= 3.0f ? 0.0f : e7pad::sixaxisYawRate(gyro, m_gyroBias);
            const float previousRate = m_rate;
            m_rate += dt / (0.025f + dt) * (rate - m_rate);
            // Use the face-axis gyro to drive heading around the preview's vertical.
            m_heading += 0.5f * (previousRate + m_rate) * dt;
            if (m_heading > 180.0f) m_heading -= 360.0f;
            if (m_heading < -180.0f) m_heading += 360.0f;
        }

        const QVector3D vertical(0, 1, 0);
        if (trust > 0) {
            if (m_up.isNull()) m_up = up;
            const float weight = trust * dt / (0.12f + dt);
            // Interpolate the up direction along the sphere, including full flips.
            const QQuaternion correction = rotationBetween(m_up, up);
            m_up = QQuaternion::slerp(QQuaternion(), correction, weight).rotatedVector(m_up).normalized();
        }
        const QQuaternion tilt = m_up.isNull() ? QQuaternion() : rotationBetween(m_up, vertical);
        m_pose = QQuaternion::fromAxisAndAngle(vertical, m_heading) * tilt;
    }

private:
    static QQuaternion rotationBetween(const QVector3D &from, const QVector3D &to)
    {
        QVector3D axis = QVector3D::crossProduct(from, to);
        const float dot = QVector3D::dotProduct(from, to);
        const float sine = axis.length();
        if (sine <= 0.0001f) {
            if (dot >= 0) return QQuaternion();
            axis = QVector3D::crossProduct(from, QVector3D(1, 0, 0));
            if (axis.lengthSquared() < 1e-8f) axis = QVector3D(0, 0, 1);
        }
        return QQuaternion::fromAxisAndAngle(axis.normalized(), atan2f(sine, dot) * 57.29578f);
    }

    QQuaternion m_pose;
    QVector3D m_up, m_previousUp;
    int m_previousGyro, m_quietGyro, m_quietMs;
    float m_gyroBias, m_rate, m_heading;
    bool m_gyroReady;
};

#endif
