/* Pad Test screen: see padview.h. */
#include "padview.h"
#include "e7pad_internal.h"
#include "e7pad_timer.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMatrix4x4>
#include <QMouseEvent>
#include <QPainter>

#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#endif

#include <math.h>
#include <string.h>

namespace {

const QColor kBg(0x15, 0x18, 0x1d);
const QColor kPanel(0x22, 0x27, 0x2f);
const QColor kLine(0x3a, 0x42, 0x4e);
const QColor kText(0xe6, 0xea, 0xef);
const QColor kDim(0x8a, 0x93, 0xa0);
const QColor kOn(0x3f, 0xd0, 0x7a);
const QColor kAccent(0x4a, 0x9e, 0xff);
const QColor kWarn(0xf2, 0xa3, 0x3a);
const QColor kErr(0xe0, 0x55, 0x55);
const QRect kMotionBlock(174, 159, 108, 57);

const char *const kActionNames[] = { "Pick", "Reconnect", "Listen", "Disconnect", "Diag", "Demo", "Gyro test", "Exit" };

QColor statusColor(int s)
{
    switch (s) {
    case E7PAD_CONNECTED: return kOn;
    case E7PAD_DEMO: return kAccent;
    case E7PAD_PICKING: case E7PAD_CONNECTING: case E7PAD_LISTENING: return kWarn;
    case E7PAD_UNAVAILABLE: return kErr;
    }
    return kDim;
}

QFont pxFont(int px, bool bold = false, bool mono = false)
{
    QFont f(mono ? "Courier" : "Nokia Sans");
    if (mono) f.setStyleHint(QFont::TypeWriter);
    f.setPixelSize(px);
    f.setBold(bold);
    f.setStyleStrategy(QFont::PreferAntialias);
    return f;
}

// a rounded box on whole pixels: a 1 px border drawn on the half pixel stays crisp
void box(QPainter &p, const QRect &r, qreal radius, const QColor &fill, const QColor &border)
{
    p.setPen(border.isValid() ? QPen(border, 1) : QPen(Qt::NoPen));
    p.setBrush(fill);
    p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

void label(QPainter &p, const QRect &r, const QString &s, const QColor &c, const QFont &f,
           int align = Qt::AlignCenter)
{
    p.setFont(f);
    p.setPen(c);
    p.drawText(r, align, s);
}

void drawStick(QPainter &p, const QPointF &c, qreal r, float x, float y, const char *name)
{
    p.setPen(QPen(kLine, 2));
    p.setBrush(kPanel);
    p.drawEllipse(c, r, r);
    p.setPen(QPen(kLine, 1, Qt::DashLine));
    p.drawLine(QPointF(c.x() - r + 4, c.y()), QPointF(c.x() + r - 4, c.y()));
    p.drawLine(QPointF(c.x(), c.y() - r + 4), QPointF(c.x(), c.y() + r - 4));
    // the dead-zone-free travel ring
    p.setPen(QPen(kLine.lighter(130), 1));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(c, r - 10, r - 10);
    const bool moved = x != 0.0f || y != 0.0f;
    const QPointF d(c.x() + x * (r - 10), c.y() + y * (r - 10));
    if (moved) {
        p.setPen(QPen(kOn.darker(150), 3, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(c, d);
    }
    p.setPen(QPen(kBg, 2));
    p.setBrush(moved ? kOn : kDim);
    p.drawEllipse(d, 10, 10);
    label(p, QRect(int(c.x() - r), int(c.y() - r), 24, 20), name, kDim, pxFont(15, true), Qt::AlignLeft | Qt::AlignTop);
    label(p, QRect(int(c.x() - r), int(c.y() + r + 3), int(2 * r), 18),
          QString("%1  %2").arg(x, 5, 'f', 2).arg(y, 5, 'f', 2), kText, pxFont(14, false, true));
}

void drawTrigger(QPainter &p, const QRect &r, float v, const char *name)
{
    box(p, r, r.height() / 2.0, kPanel, kLine);
    if (v > 0.0f) {
        const int w = qMax(r.height(), int(r.width() * v + 0.5f));
        box(p, QRect(r.x(), r.y(), w, r.height()), r.height() / 2.0, v > 0.02f ? kOn : kDim, QColor());
    }
    const QFont f = pxFont(14, true);
    label(p, r.adjusted(10, 0, -10, 0), name, v > 0.5f ? kBg : kText, f, Qt::AlignVCenter | Qt::AlignLeft);
    label(p, r.adjusted(10, 0, -10, 0), QString::number(v, 'f', 2), v > 0.85f ? kBg : kText, f,
          Qt::AlignVCenter | Qt::AlignRight);
}

void drawDpad(QPainter &p, const QPoint &c, unsigned dpad, int hat)
{
    const int a = 26, w = 28;    // arm length, arm width
    struct Arm { unsigned bit; QRect r; } arms[4] = {
        { E7PAD_UP,    QRect(c.x() - w / 2, c.y() - w / 2 - a, w, a + 4) },
        { E7PAD_DOWN,  QRect(c.x() - w / 2, c.y() + w / 2 - 4, w, a + 4) },
        { E7PAD_LEFT,  QRect(c.x() - w / 2 - a, c.y() - w / 2, a + 4, w) },
        { E7PAD_RIGHT, QRect(c.x() + w / 2 - 4, c.y() - w / 2, a + 4, w) },
    };
    for (int i = 0; i < 4; ++i)
        box(p, arms[i].r, 5, (dpad & arms[i].bit) ? kOn : kPanel, kLine);
    box(p, QRect(c.x() - w / 2, c.y() - w / 2, w, w), 0, kPanel, QColor());
    static const char *const dirs[] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
    label(p, QRect(c.x() - 60, c.y() + a + w / 2 + 4, 120, 18),
          hat < 0 ? QString("hat  -") : QString("hat %1  %2").arg(hat).arg(dirs[hat & 7]), kText,
          pxFont(14, false, true));
}

void drawMotionBlock(QPainter &p, const QQuaternion &orientation)
{
    const QPointF center(228, 188);
    box(p, kMotionBlock, 8, kPanel, kLine);

    QMatrix4x4 pose;
    pose.rotate(44, 1, 0, 0);
    pose.rotate(orientation);

    static const QVector3D vertices[] = {
        QVector3D(-25, -5, -13), QVector3D(25, -5, -13),
        QVector3D(25, -5, 13), QVector3D(-25, -5, 13),
        QVector3D(-25, 5, -13), QVector3D(25, 5, -13),
        QVector3D(25, 5, 13), QVector3D(-25, 5, 13),
        // An arrow on the top face marks the trigger edge.
        QVector3D(-7, 5, 6), QVector3D(0, 5, -8), QVector3D(7, 5, 6)
    };
    QPointF screen[sizeof(vertices) / sizeof(vertices[0])];
    for (unsigned i = 0; i < sizeof(vertices) / sizeof(vertices[0]); ++i) {
        const QVector3D v = pose.map(vertices[i]);
        screen[i] = center + QPointF(v.x(), -v.y());
    }

    static const int faces[][4] = {
        { 0, 1, 2, 3 }, { 0, 4, 5, 1 }, { 1, 5, 6, 2 },
        { 3, 2, 6, 7 }, { 0, 3, 7, 4 }, { 4, 7, 6, 5 }
    };
    const QColor colors[] = {
        kAccent.darker(200), kAccent.darker(155), kAccent.darker(140),
        kAccent.darker(170), kAccent.darker(140), kAccent
    };
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    for (unsigned i = 0; i < sizeof(faces) / sizeof(faces[0]); ++i) {
        const int *f = faces[i];
        const QPointF a = screen[f[1]] - screen[f[0]];
        const QPointF b = screen[f[2]] - screen[f[0]];
        if (a.x() * b.y() - a.y() * b.x() >= 0) continue;
        const QPointF face[] = { screen[f[0]], screen[f[1]], screen[f[2]], screen[f[3]] };
        p.setPen(kBg);
        p.setBrush(colors[i]);
        p.drawPolygon(face, 4);
        if (f[0] == 4) {
            const QPointF arrow[] = { screen[8], screen[9], screen[10] };
            p.setPen(Qt::NoPen);
            p.setBrush(kText);
            p.drawPolygon(arrow, 3);
        }
    }
    p.restore();
}

} // namespace

PadView::PadView(PadCommands *commands, QWidget *parent)
    : QWidget(parent), m_pressed(-1), m_motionPressed(false)
{
#ifdef Q_OS_SYMBIAN
    setAttribute(Qt::WA_LockLandscapeOrientation);
#endif
    m_commands = commands;
    setAttribute(Qt::WA_OpaquePaintEvent);
    setFocusPolicy(Qt::StrongFocus);
    setWindowTitle("Pad Test");
    memset(&m_st, 0, sizeof(m_st));
    memset(&m_dbg, 0, sizeof(m_dbg));
    m_ticks = m_uiHz = 0;
    m_sample.start();
    m_tickGap.start();
    startTimer(33);
}

// 640x360: header 0-38 | sticks, d-pad, fields 38-224 | buttons 230-282 |
// raw report 284-302 | touch bar 306-360 (54 px tall, about 7.5 mm on the E7)
QRect PadView::actionRect(int i) const
{
    const int gap = 8, h = 50;
    const int w = (width() - gap * (NACTIONS + 1)) / NACTIONS;
    return QRect(gap + i * (w + gap), height() - h - 6, w, h);
}

void PadView::run(int a)
{
    if (a == EXIT) { qApp->quit(); return; }
    if (a == GYRO) m_gyroTest.start();
    QCoreApplication::postEvent(m_commands, new QEvent(QEvent::Type(QEvent::User + a)));
    update();
}

void PadCommands::customEvent(QEvent *event)
{
    switch (int(event->type()) - QEvent::User) {
    case PadView::PICK: e7pad_set_demo(0); e7pad_pick(); break;
    case PadView::RECONNECT: e7pad_set_demo(0); e7pad_reconnect(); break;
    case PadView::LISTEN: e7pad_set_demo(0); e7pad_listen(); break;
    case PadView::DISCONNECT: e7pad_disconnect(); break;
    case PadView::DIAG: e7pad_set_demo(0); e7pad_diagnose(); break;
    case PadView::DEMO: e7pad_set_demo(!e7pad_demo()); break;
#ifdef PADTEST_GYRO_PROBE
    case PadView::GYRO: e7pad::btProbeGyro(); break;
#endif
    }
}

void PadView::timerEvent(QTimerEvent *)
{
    // Release the link on a long UI stall, including a suspend/resume.
    const qint32 gap = e7pad::elapsedMilliseconds(m_tickGap.restart());
    if (gap > 500 && m_st.status == E7PAD_CONNECTED) {
        e7pad::coreLog("UI stalled for %d ms; closing controller link", int(gap));
        run(DISCONNECT);
    }
#ifdef Q_OS_SYMBIAN
    // Bluetooth reports do not reset the phone's inactivity timer.
    if (isActiveWindow() && (!m_lastWake.isValid() ||
        e7pad::elapsedMilliseconds(m_lastWake.elapsed()) >= 3000)) {
        User::ResetInactivityTime();
        m_lastWake.start();
    }
#endif
    ++m_ticks;
    const qint32 elapsed = e7pad::elapsedMilliseconds(m_sample.elapsed());
    if (elapsed >= 1000) {
        m_uiHz = int((1000LL * m_ticks + elapsed / 2) / elapsed);
        m_ticks = 0;
        m_sample.restart();
    }
    const e7pad_state previous = m_st;
    if (!e7pad_try_snapshot(&m_st, &m_dbg)) return;
    bool recenterGyro = false;
    if (m_gyroTest.isValid()) {
        for (int i = E7PAD_DEBUG_LOG - 1; i >= 0; --i) {
            const char *line = m_dbg.log[i];
            if (strncmp(line, "gyro test: ", 11) || strstr(line, " measured ")) continue;
            const QString status = QString::fromUtf8(line + 11);
            recenterGyro = status != m_gyroStatus && status.startsWith("Responding");
            m_gyroStatus = status;
            break;
        }
    }
    const QQuaternion oldPose = m_motion.pose();
    if (!m_st.motion_valid || recenterGyro || !previous.motion_valid ||
        previous.status != m_st.status || previous.reports > m_st.reports) {
        recenterMotion();
    }
    if (m_st.motion_valid && (!m_lastMotionSample.isValid() || previous.reports != m_st.reports)) {
        const int dt = m_lastMotionSample.isValid() ? e7pad::elapsedMilliseconds(m_lastMotionSample.elapsed()) : 0;
        m_lastMotionSample.start();
        m_motion.update(m_st.accel, m_st.gyro, dt);
    }
    const QQuaternion poseChange = m_motion.pose() - oldPose;
    const bool motionChanged = poseChange.lengthSquared() > 1e-8f;
    if (elapsed < 1000 && previous.status == m_st.status &&
        previous.buttons == m_st.buttons && previous.dpad == m_st.dpad &&
        previous.hat == m_st.hat &&
        !memcmp(previous.axes, m_st.axes, sizeof(m_st.axes)) &&
        !memcmp(previous.triggers, m_st.triggers, sizeof(m_st.triggers)) &&
        !motionChanged && previous.motion_valid == m_st.motion_valid &&
        (!m_st.motion_valid || (previous.gyro == m_st.gyro &&
         !memcmp(previous.accel, m_st.accel, sizeof(m_st.accel)))) &&
        !m_st.triggers[0] && !m_st.triggers[1]) return;
    /* rumble test: LT drives the big motor, RT the small one; the pad's
     * button 1..4 (first held) picks the player light */
    if (e7pad_can_rumble()) {
        e7pad_rumble(m_st.triggers[E7PAD_LT], m_st.triggers[E7PAD_RT], 300);
        for (int b = 0; b < 4; ++b)
            if (m_st.buttons & (1u << b)) { e7pad_set_player(b + 1); break; }
    }
    update();
}

void PadView::recenterMotion()
{
    int gyroZero = 0;
    if (m_st.motion_valid && e7pad::hasSixaxisCalibration(m_st.addr))
        gyroZero = e7pad::KCalibratedSixaxisGyroZero;
    m_motion.reset(gyroZero);
    m_lastMotionSample.invalidate();
    if (m_st.motion_valid) update();
}

void PadView::mousePressEvent(QMouseEvent *e)
{
    m_pressed = -1;
    m_motionPressed = m_st.motion_valid && kMotionBlock.contains(e->pos());
    for (int i = 0; i < NACTIONS; ++i)
        if (actionRect(i).contains(e->pos())) m_pressed = i;
    update();
}

void PadView::mouseReleaseEvent(QMouseEvent *e)
{
    int a = m_pressed;
    m_pressed = -1;
    if (m_motionPressed && kMotionBlock.contains(e->pos())) recenterMotion();
    m_motionPressed = false;
    if (a >= 0 && actionRect(a).contains(e->pos())) run(a);
    update();
}

void PadView::keyPressEvent(QKeyEvent *e)
{
    switch (e->key()) {
    case Qt::Key_P: case Qt::Key_C: run(PICK); break;
    case Qt::Key_R: run(RECONNECT); break;
    case Qt::Key_L: run(LISTEN); break;
    case Qt::Key_G: run(DIAG); break;
    case Qt::Key_Y: run(GYRO); break;
    case Qt::Key_Z: recenterMotion(); break;
    case Qt::Key_D: run(DISCONNECT); break;
    case Qt::Key_M: case Qt::Key_S: run(DEMO); break;
    case Qt::Key_Q: case Qt::Key_Backspace: case Qt::Key_Escape: run(EXIT); break;
    case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Select:
        if (m_st.status == E7PAD_CONNECTED || m_st.status == E7PAD_CONNECTING
            || m_st.status == E7PAD_LISTENING) run(DISCONNECT);
        else if (e7pad_has_remembered()) run(RECONNECT);
        else run(PICK);
        break;
    default: QWidget::keyPressEvent(e); break;
    }
}

void PadView::paintEvent(QPaintEvent *)
{
    if (m_buf.size() != size())
        m_buf = QImage(size(), QImage::Format_ARGB32_Premultiplied);
    {
        QPainter b(&m_buf);
        b.setRenderHint(QPainter::Antialiasing, !m_st.connected);
        b.setRenderHint(QPainter::TextAntialiasing);
        paintScreen(b);
    }
    QPainter p(this);
    p.drawImage(0, 0, m_buf);
}

void PadView::paintScreen(QPainter &p)
{
    p.fillRect(rect(), kBg);
    const int W = width();

    // ---- header: state, device and ids, report rate
    const QColor sc = statusColor(m_st.status);
    p.setPen(Qt::NoPen);
    p.setBrush(sc);
    p.drawEllipse(QPointF(18, 19), 7, 7);
    const QString head = QString::fromUtf8(m_dbg.status);
    p.setFont(pxFont(17, true));
    const int hw = p.fontMetrics().width(head);
    label(p, QRect(32, 0, hw + 4, 38), head, sc, pxFont(17, true), Qt::AlignVCenter | Qt::AlignLeft);
    QString dev;
    if (m_st.name[0]) dev = QString::fromUtf8(m_st.name);
    if (m_st.addr[0] && strcmp(m_st.name, m_st.addr) != 0) dev += QString("   %1").arg(m_st.addr);
    if (m_dbg.vid >= 0)
        dev += QString("   %1:%2").arg(m_dbg.vid & 0xFFFF, 4, 16, QChar('0')).arg(m_dbg.pid & 0xFFFF, 4, 16, QChar('0'));
    label(p, QRect(32 + hw + 16, 0, W - hw - 48 - 120, 38), dev, kText, pxFont(15),
          Qt::AlignVCenter | Qt::AlignLeft);
    label(p, QRect(W - 124, 0, 112, 20), QString("%1 rep/s").arg(m_dbg.rate, 0, 'f', 0), kDim, pxFont(15),
          Qt::AlignVCenter | Qt::AlignRight);
    label(p, QRect(W - 124, 19, 112, 18), QString("4.7.25  UI %1 Hz").arg(m_uiHz), kDim, pxFont(13),
          Qt::AlignVCenter | Qt::AlignRight);
    p.setPen(QPen(kLine, 1));
    p.drawLine(QPointF(0, 38.5), QPointF(W, 38.5));

    // ---- triggers over the sticks
    drawTrigger(p, QRect(16, 46, 150, 24), m_st.triggers[E7PAD_LT], "LT");
    drawTrigger(p, QRect(W - 166, 46, 150, 24), m_st.triggers[E7PAD_RT], "RT");
    drawStick(p, QPointF(98, 138), 58, m_st.axes[E7PAD_LX], m_st.axes[E7PAD_LY], "L");
    drawStick(p, QPointF(W - 98, 138), 58, m_st.axes[E7PAD_RX], m_st.axes[E7PAD_RY], "R");

    // ---- centre: d-pad, then every parsed field (raw value + range)
    drawDpad(p, QPoint(228, m_st.motion_valid ? 96 : 124), m_st.dpad, m_st.hat);
    const QRect list(286, 46, 184, 176);
    box(p, list, 8, kPanel, kLine);
    const QFont ff = pxFont(13, false, true);
    int y = list.y() + 6;
    int shown = 0;
    for (int i = 0; i < m_dbg.nfields && y + 15 <= list.bottom() - 4; ++i) {
        const e7pad_field &f = m_dbg.fields[i];
        const QColor c = f.kind == 3 ? kWarn : kText;
        QString v = f.kind == 2 ? QString("%1").arg((unsigned)f.raw, 8, 16, QChar('0')) : QString("%1").arg(f.raw);
        label(p, QRect(list.x() + 8, y, 54, 15), QString::fromLatin1(f.name), c, ff, Qt::AlignVCenter | Qt::AlignLeft);
        if (f.kind == 2 || f.max <= f.min) {
            label(p, QRect(list.x() + 60, y, list.width() - 68, 15), v, c, ff, Qt::AlignVCenter | Qt::AlignRight);
        } else {
            label(p, QRect(list.x() + 60, y, 36, 15), v, c, ff, Qt::AlignVCenter | Qt::AlignRight);
            const QRect bar(list.x() + 102, y + 4, list.width() - 110, 8);
            box(p, bar, 4, kLine, QColor());
            float t = (float)(f.raw - f.min) / (float)(f.max - f.min);
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            if (t > 0)
                box(p, QRect(bar.x(), bar.y(), qMax(8, int(bar.width() * t + 0.5f)), bar.height()), 4,
                    f.kind == 3 ? kWarn : kAccent, QColor());
        }
        y += 16;
        ++shown;
    }
    if (!shown)
        label(p, list.adjusted(10, 0, -10, 0),
              m_st.status == E7PAD_CONNECTED ? "No report descriptor.\nSee the raw report below."
                                             : "Fields show here once\na pad sends input.",
              kDim, pxFont(14), Qt::AlignCenter | Qt::TextWordWrap);

    if (m_st.motion_valid) {
        drawMotionBlock(p, m_motion.pose());
        const QRect motion(16, 217, 270, 14);
        label(p, motion, QString("Accel X %1  Y %2  Z %3   Gyro raw %4")
              .arg(m_st.accel[0]).arg(m_st.accel[1]).arg(m_st.accel[2]).arg(m_st.gyro),
              kText, pxFont(12, false, true), Qt::AlignVCenter | Qt::AlignLeft);
    }

    // ---- 32 buttons, 2 rows of 16
    const int gap = 4, bh = 24;
    const int bw = (W - 32 - 15 * gap) / 16;
    const int bx0 = (W - (16 * bw + 15 * gap)) / 2;
    const QFont bf = pxFont(13, true);
    for (int i = 0; i < 32; ++i) {
        const QRect r(bx0 + (i % 16) * (bw + gap), 232 + (i / 16) * (bh + gap), bw, bh);
        const bool on = (m_st.buttons >> i) & 1u;
        box(p, r, 6, on ? kOn : kPanel, on ? kOn : kLine);
        label(p, r, QString::number(i + 1), on ? kBg : kDim, bf);
    }

    // ---- raw report, newest log line
    const int n = m_dbg.report_len < (int)sizeof(m_dbg.report) ? m_dbg.report_len : (int)sizeof(m_dbg.report);
    const QString hex = QString::fromLatin1(QByteArray(
        reinterpret_cast<const char *>(m_dbg.report), n).toHex());
    QString raw = n ? QString("raw %1B #%2: %3").arg(m_dbg.report_len).arg(m_st.reports).arg(hex)
                    : QString::fromUtf8(m_dbg.log[E7PAD_DEBUG_LOG - 1]);
    if (n && m_dbg.descriptor_len) raw = QString("desc %1B  ").arg(m_dbg.descriptor_len) + raw;
    if (m_gyroTest.isValid() && e7pad::elapsedMilliseconds(m_gyroTest.elapsed()) < 22000)
        raw = m_gyroStatus;
    p.setFont(pxFont(12, false, true));
    raw = p.fontMetrics().elidedText(raw, Qt::ElideRight, W - 32);
    label(p, QRect(16, 286, W - 32, 16), raw, kDim, pxFont(12, false, true), Qt::AlignVCenter | Qt::AlignLeft);

    // ---- touch buttons
    const QFont af = pxFont(14, true);
    for (int i = 0; i < NACTIONS; ++i) {
        const QRect r = actionRect(i);
        const bool down = i == m_pressed;
        const bool active = i == DEMO && m_st.status == E7PAD_DEMO;
        QColor fill = down ? kAccent.darker(130) : active ? kAccent.darker(170) : kPanel;
        box(p, r, 12, fill, down || active ? kAccent : kLine);
        label(p, r, kActionNames[i], i == EXIT ? kErr : kText, af);
    }
}
