#ifndef E7PAD_MOTION_H
#define E7PAD_MOTION_H

#include <QElapsedTimer>
#include <math.h>
#include "e7pad.h"
#include "e7pad_sixaxis.h"
#include "e7pad_timer.h"

namespace e7pad {

// TiltMove: both tilt axes together, like a second stick (roll a ball)
enum MotionMode { NoMotion, TiltSteering, GyroAim, TiltMove };

struct MotionSettings {
    explicit MotionSettings(MotionMode mode)
        : enabled(mode == TiltMove), inverted(false), deadzone(mode == GyroAim ? 10 : 3),
          sensitivity(100) {}

    bool enabled, inverted;
    int deadzone, sensitivity;  // degrees (tilt) or degrees/sec (gyro), and gain in percent
};

class GameMotion {
public:
    explicit GameMotion(MotionMode mode)
        : mode(mode), settings(mode), calibrated(false), tiltAim(false), reports(0), samples(0),
          center(0), filtered(0), minimum(0), maximum(0), sum(0),
          pitchValid(false), pitchEngaged(false), pitch(0), lastAimPitch(0),
          leanCenter(0), lean(0), leanMin(0), leanMax(0), leanSum(0) {}

    MotionMode type() const { return mode; }
    const MotionSettings &config() const { return settings; }
    bool usingTiltAim() const { return tiltAim; }

    void configure(const MotionSettings &next, bool recenter = false)
    {
        if (recenter || next.enabled != settings.enabled) reset();
        settings = next;
    }

    void reset()
    {
        calibrated = false;
        tiltAim = false;
        pitchValid = pitchEngaged = false;
        lastReport.invalidate();
        settling.invalidate();
    }

    void update(const e7pad_state &pad)
    {
        if (mode == NoMotion || !settings.enabled) return;
        if (!pad.connected || !pad.motion_valid) {
            reset();
            return;
        }
        if (lastReport.isValid() && reports > pad.reports) reset();
        if (lastReport.isValid() && reports == pad.reports) return;

        const int gap = lastReport.isValid() ? elapsedMilliseconds(lastReport.elapsed()) : 0;
        reports = pad.reports;
        lastReport.start();

        // Match Padtest's roll direction. A right-edge dip is positive.
        const float ax = 512.0f - pad.accel[0], ay = 512.0f - pad.accel[1], az = 512.0f - pad.accel[2];
        const float yz = ay * ay + az * az;
        if (mode == GyroAim) {
            updateAimPitch(ax, ay, az, gap);
            if ((!calibrated || tiltAim) && sixaxisGyroUsable(pad.gyro) && hasSixaxisCalibration(pad.addr)) {
                center = KCalibratedSixaxisGyroZero;
                filtered = pad.gyro;
                calibrated = true;
                tiltAim = false;
                return;
            }
        }
        const bool tilt = mode == TiltSteering || mode == TiltMove || tiltAim;
        if (tilt && ax * ax + yz < 144.0f) {
            calibrated = false;
            settling.invalidate();
            return;
        }
        const float value = tilt ? atan2f(ax, sqrtf(yz)) * 57.29578f : float(pad.gyro);
        // TiltMove only: a lowered trigger edge is positive (forward), as in Padtest's padmotion.h
        const float leanNow = mode == TiltMove ? atan2f(ay, sqrtf(ax * ax + az * az)) * 57.29578f : 0;

        if (calibrated) {
            // Modest filtering at the game poll rate. Discard filter history after a gap.
            const float smoothing = tilt ? qBound(0.1f, 0.025f * gap, 1.0f)
                                         : float(gap) / (25.0f + gap);
            filtered += (gap > 120 ? 1.0f : smoothing) * (value - filtered);
            lean += (gap > 120 ? 1.0f : smoothing) * (leanNow - lean);
            return;
        }

        // The original Sixaxis gyro can spike at rest. Average a short window
        // as Padtest does. Use the tighter stability check for tilt posture.
        const bool tiltMoved = tilt &&
            (gap > 120 || qMax(maximum, value) - qMin(minimum, value) > 4.0f ||
             qMax(leanMax, leanNow) - qMin(leanMin, leanNow) > 4.0f);
        if (!settling.isValid() || gap > 600 || tiltMoved) {
            settling.start();
            minimum = maximum = value;
            samples = 1;
            sum = value;
            leanMin = leanMax = leanSum = leanNow;
            return;
        }
        minimum = qMin(minimum, value);
        maximum = qMax(maximum, value);
        sum += value;
        leanMin = qMin(leanMin, leanNow);
        leanMax = qMax(leanMax, leanNow);
        leanSum += leanNow;
        ++samples;
        const int settlingMs = tilt ? 400 : 600;
        if (samples >= 8 && elapsedMilliseconds(settling.elapsed()) >= settlingMs) {
            // Some Bluetooth pads report a gyro word pinned near zero.
            // Use gravity-based roll for aim when the gyro sits at this rail.
            if (!tilt && maximum <= 8.0f) {
                tiltAim = true;
                settling.invalidate();
                return;
            }
            center = filtered = sum / samples;
            leanCenter = lean = leanSum / samples;
            calibrated = true;
        }
    }

    float steering(float stick) const
    {
        // Intentional stick movement takes over immediately from tilt.
        if (mode != TiltSteering || !ready() || fabsf(stick) >= 0.08f) return stick;
        return qBound(-1.0f, response(filtered - center) / (30.0f - settings.deadzone), 1.0f);
    }

    // TiltMove: the tilt away from the neutral pose as a stick, right and
    // forward positive, length 0..1. 25 degrees is full. False: no tilt now.
    bool tiltStick(float *x, float *y) const
    {
        *x = *y = 0;
        if (mode != TiltMove || !ready()) return false;
        const float dx = filtered - center, dy = lean - leanCenter, angle = sqrtf(dx * dx + dy * dy);
        if (angle <= settings.deadzone) return true;
        const float amount = qMin(1.0f, (angle - settings.deadzone) * settings.sensitivity * 0.01f / (25.0f - settings.deadzone));
        *x = dx / angle * (settings.inverted ? -amount : amount);
        *y = dy / angle * amount;
        return true;
    }

    float aimRate() const
    {
        if (mode != GyroAim || !ready()) return 0;
        if (tiltAim) {
            // A held tilt pans the view. Returning to the neutral pose stops it.
            return response(qBound(-150.0f, (filtered - center) * 5.0f, 150.0f));
        }
        // Raw yaw rises counter-clockwise. Mouse X rises to the right.
        return response(qBound(-360.0f, -sixaxisYawRate(filtered, center), 360.0f));
    }

    float aimPitchDelta(bool engaged)
    {
        const bool active = engaged && ready() && !tiltAim && pitchValid;
        const float delta = active && pitchEngaged ? pitch - lastAimPitch : 0;
        pitchEngaged = active;
        lastAimPitch = pitch;
        return delta * settings.sensitivity / 100.0f;
    }

    bool ready() const
    {
        return settings.enabled && calibrated && lastReport.isValid() &&
               elapsedMilliseconds(lastReport.elapsed()) <= (mode == GyroAim ? 250 : 120);
    }

private:
    void updateAimPitch(float ax, float ay, float az, int gap)
    {
        if (gap > 120) pitchValid = pitchEngaged = false;
        const float horizontalSquared = ax * ax + az * az;
        const float trust = sixaxisGravityTrust(sqrtf(horizontalSquared + ay * ay));
        if (trust <= 0.0f) return;
        // A raised trigger edge moves the view up (negative mouse Y).
        const float measured = atan2f(ay, sqrtf(horizontalSquared)) * 57.29578f;
        if (!pitchValid) {
            pitch = measured;
            pitchValid = true;
        } else {
            const int dt = qMin(gap, 65);
            pitch += trust * dt / (120.0f + dt) * (measured - pitch);
        }
    }

    float response(float value) const
    {
        const float amount = qMax(0.0f, fabsf(value) - settings.deadzone);
        const bool reverse = (value < 0) != settings.inverted;
        return amount * settings.sensitivity * (reverse ? -0.01f : 0.01f);
    }

    MotionMode mode;
    MotionSettings settings;
    bool calibrated, tiltAim;
    unsigned reports, samples;
    QElapsedTimer lastReport, settling;
    float center, filtered, minimum, maximum, sum;
    bool pitchValid, pitchEngaged;
    float pitch, lastAimPitch;
    float leanCenter, lean, leanMin, leanMax, leanSum;
};

} // namespace e7pad

#endif
