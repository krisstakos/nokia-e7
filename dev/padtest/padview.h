/*
 * The Pad Test screen (640x360 landscape, QPainter): connection state and
 * device, both sticks, triggers, D-pad/hat, 32 buttons, every other parsed
 * field, the raw HID report in hex, and touch buttons for the actions.
 *
 * Keys (E7 QWERTY): P pick, R reconnect, L listen, D disconnect,
 * M demo pad, Y gyro test, Z recenter, Enter connect/disconnect, Q / Backspace exit.
 */
#ifndef PADVIEW_H
#define PADVIEW_H

#include <QImage>
#include <QRect>
#include <QWidget>
#include <QElapsedTimer>

#include "e7pad.h"
#include "padmotion.h"

class PadCommands : public QObject {
    void customEvent(QEvent *);
};

class PadView : public QWidget {
    friend class PadCommands;
    PadCommands *m_commands;
public:
    explicit PadView(PadCommands *commands, QWidget *parent = 0);

protected:
    void paintEvent(QPaintEvent *);
    void timerEvent(QTimerEvent *);
    void mousePressEvent(QMouseEvent *);
    void mouseReleaseEvent(QMouseEvent *);
    void keyPressEvent(QKeyEvent *);

private:
    enum Action { PICK, RECONNECT, LISTEN, DISCONNECT, DIAG, DEMO, GYRO, EXIT, NACTIONS };
    void run(int action);
    QRect actionRect(int i) const;

    void paintScreen(QPainter &p);
    void recenterMotion();

    QElapsedTimer m_sample, m_tickGap;
    QElapsedTimer m_gyroTest, m_lastMotionSample;
    QString m_gyroStatus;
#ifdef Q_OS_SYMBIAN
    QElapsedTimer m_lastWake;
#endif
    int m_ticks, m_uiHz;
    QImage m_buf;           // drawn here by the raster engine (always antialiased), then blitted
    int m_pressed;          // touch button held down, -1 none
    bool m_motionPressed;
    e7pad_state m_st;
    e7pad_debug m_dbg;
    PadMotion m_motion;
};

#endif
