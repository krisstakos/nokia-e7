#ifndef E7PAD_GAME_H
#define E7PAD_GAME_H

#include <QThread>
#include <QPointF>
#include <QAtomicInt>
#include <string.h>
#include "e7pad.h"
#include "e7pad_motion.h"

class QWidget;

namespace e7pad {
void installGamepadSettings(QObject *owner, GameMotion &motion);
void showGamepadSettings(QWidget *parent, GameMotion &motion, bool motionFirst);
void setMotionEnabled(GameMotion &motion, bool on);     // remembered; the pose now is the new neutral
}

/* DualShock 3 Button page order. Axes remain normalized and analog. */
enum E7PadButton {
    PadSelect = 1u << 0, PadL3 = 1u << 1, PadR3 = 1u << 2, PadStart = 1u << 3,
    PadUp = 1u << 4, PadRight = 1u << 5, PadDown = 1u << 6, PadLeft = 1u << 7,
    PadL2 = 1u << 8, PadR2 = 1u << 9, PadL1 = 1u << 10, PadR1 = 1u << 11,
    PadTriangle = 1u << 12, PadCircle = 1u << 13, PadCross = 1u << 14, PadSquare = 1u << 15
};

class E7Gamepad : public QThread {
public:
    explicit E7Gamepad(e7pad::MotionMode motionMode = e7pad::NoMotion) : motionInput(motionMode) {
        memset(&state, 0, sizeof(state));
        e7pad::installGamepadSettings(this, motionInput);
    }
    ~E7Gamepad() { stop(); }

    void stop() {
        quit();
        wait();
        memset(&state, 0, sizeof(state));
        motionInput.reset();
        aimClock.invalidate();
    }

    bool connected() const { return state.connected != 0; }
    const e7pad::GameMotion &motion() const { return motionInput; }
    float aimPitchDelta(bool engaged) { return motionInput.aimPitchDelta(engaged); }
    bool aimEngaged(bool gameplay) const {
        return gameplay && state.connected && (state.buttons & PadL2) && motionInput.ready();
    }
    QPointF aimDelta(bool engaged) {
        const int ms = aimClock.isValid() ? e7pad::elapsedMilliseconds(aimClock.restart()) : 0;
        if (!aimClock.isValid()) aimClock.start();
        const float pitch = motionInput.aimPitchDelta(engaged);
        const float yaw = engaged ? motionInput.aimRate() * qMin(ms, 65) * 0.001f : 0;
        return QPointF(yaw, pitch);
    }
    void showSettings(QWidget *parent, bool motionFirst = false) {
        e7pad::showGamepadSettings(parent, motionInput, motionFirst);
    }

    void setMotionEnabled(bool on) { e7pad::setMotionEnabled(motionInput, on); }

    const e7pad_state &sample() {
        e7pad_try_snapshot(&state, 0);
        motionInput.update(state);
        return state;
    }

protected:
    void run() {
        e7pad_init();
        e7pad_set_autoreconnect(1);
        e7pad_listen();
        exec();
        e7pad_shutdown();
    }

private:
    e7pad_state state;
    e7pad::GameMotion motionInput;
    QElapsedTimer aimClock;
};

// Publish tilt to engine threads while keeping the physical stick responsive.
class E7TiltSteering {
public:
    E7TiltSteering() : tilt(Unavailable) {}
    void update(const E7Gamepad &gamepad, bool gameplay) {
        const e7pad::GameMotion &motion = gamepad.motion();
        const int value = gameplay && motion.ready() ? int(motion.steering(0) * 32767) : Unavailable;
        tilt.fetchAndStoreOrdered(value);
    }
    float axis(float stick) {
        const int value = tilt.fetchAndAddOrdered(0);
        return value == Unavailable || fabsf(stick) >= 0.08f ? stick : value / 32767.0f;
    }
private:
    enum { Unavailable = 32768 };
    QAtomicInt tilt;
};

#endif
