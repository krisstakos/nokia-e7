#include "gamepadoverlay.h"

#include <QPainter>
#include <QSettings>
#include <QStringList>
#include <qmath.h>

// GameStream button flags (Limelight.h)
enum {
    F_UP = 0x0001, F_DOWN = 0x0002, F_LEFT = 0x0004, F_RIGHT = 0x0008,
    F_START = 0x0010, F_BACK = 0x0020, F_LS = 0x0040, F_RS = 0x0080,
    F_LB = 0x0100, F_RB = 0x0200, F_GUIDE = 0x0400,
    F_A = 0x1000, F_B = 0x2000, F_X = 0x4000, F_Y = 0x8000
};

static PadControl ctl(const char *id, const char *label, int kind, int flag,
                      double cx, double cy, double size, bool visible = true)
{
    PadControl c;
    c.id = id; c.label = QString::fromUtf8(label); c.kind = kind; c.flag = flag;
    c.cx = cx; c.cy = cy; c.size = size; c.visible = visible;
    return c;
}

// Default layout for a 16:9 landscape screen (E7: 640x360).
static QList<PadControl> defaultLayout()
{
    QList<PadControl> l;
    l << ctl("ls", "", PadControl::Stick, 0, 0.15, 0.70, 0.36)
      << ctl("dpad", "", PadControl::DPad, 0, 0.10, 0.33, 0.26)
      << ctl("rs", "", PadControl::Stick, 1, 0.64, 0.80, 0.28)
      << ctl("a", "A", PadControl::Button, F_A, 0.875, 0.74, 0.13)
      << ctl("b", "B", PadControl::Button, F_B, 0.95, 0.56, 0.13)
      << ctl("x", "X", PadControl::Button, F_X, 0.80, 0.56, 0.13)
      << ctl("y", "Y", PadControl::Button, F_Y, 0.875, 0.38, 0.13)
      << ctl("lb", "LB", PadControl::Button, F_LB, 0.09, 0.07, 0.11)
      << ctl("lt", "LT", PadControl::Trigger, 0, 0.24, 0.07, 0.11)
      << ctl("rt", "RT", PadControl::Trigger, 1, 0.76, 0.07, 0.11)
      << ctl("rb", "RB", PadControl::Button, F_RB, 0.91, 0.07, 0.11)
      << ctl("back", "Back", PadControl::Button, F_BACK, 0.385, 0.07, 0.10)
      << ctl("menu", "Menu", PadControl::Menu, 0, 0.50, 0.07, 0.10)
      << ctl("start", "Start", PadControl::Button, F_START, 0.615, 0.07, 0.10)
      << ctl("l3", "L3", PadControl::Button, F_LS, 0.30, 0.50, 0.11, false)
      << ctl("r3", "R3", PadControl::Button, F_RS, 0.70, 0.50, 0.11, false)
      << ctl("guide", "Home", PadControl::Button, F_GUIDE, 0.50, 0.25, 0.11, false);
    return l;
}

quint32 GamepadOverlay::supportedButtons()
{
    return F_UP | F_DOWN | F_LEFT | F_RIGHT | F_START | F_BACK | F_LS | F_RS
         | F_LB | F_RB | F_GUIDE | F_A | F_B | F_X | F_Y;
}

GamepadOverlay::GamepadOverlay(QObject *parent)
    : QObject(parent), m_enabled(true), m_opacity(0.5), m_selected(-1), m_dragging(false)
{
    m_controls = defaultLayout();
    load();
}

void GamepadOverlay::setEnabled(bool on)
{
    m_enabled = on;
    if (!on)
        releaseAll();
    save();
    emit changed();
}

void GamepadOverlay::setOpacity(double o)
{
    m_opacity = qBound(0.1, o, 1.0);
    save();
    emit changed();
}

// Stored as "id:cx,cy,size,visible;..." so a later version can add controls
// without losing the user's positions for the existing ones.
void GamepadOverlay::load()
{
    QSettings s;
    m_enabled = s.value("pad/enabled", true).toBool();
    m_opacity = qBound(0.1, s.value("pad/opacity", 0.5).toDouble(), 1.0);
    QStringList items = s.value("pad/layout").toString().split(';', QString::SkipEmptyParts);
    foreach (const QString &item, items) {
        QString id = item.section(':', 0, 0);
        QStringList v = item.section(':', 1).split(',');
        if (v.size() != 4)
            continue;
        for (int i = 0; i < m_controls.size(); i++) {
            if (m_controls[i].id != id)
                continue;
            m_controls[i].cx = qBound(0.0, v[0].toDouble(), 1.0);
            m_controls[i].cy = qBound(0.0, v[1].toDouble(), 1.0);
            m_controls[i].size = qBound(0.06, v[2].toDouble(), 0.6);
            m_controls[i].visible = v[3] == "1";
        }
    }
}

void GamepadOverlay::save() const
{
    QStringList items;
    foreach (const PadControl &c, m_controls)
        items << QString("%1:%2,%3,%4,%5").arg(c.id).arg(c.cx, 0, 'f', 4).arg(c.cy, 0, 'f', 4)
                     .arg(c.size, 0, 'f', 4).arg(c.visible ? 1 : 0);
    QSettings s;
    s.setValue("pad/enabled", m_enabled);
    s.setValue("pad/opacity", m_opacity);
    s.setValue("pad/layout", items.join(";"));
}

void GamepadOverlay::resetLayout()
{
    m_controls = defaultLayout();
    m_selected = -1;
    save();
    emit changed();
}

QRectF GamepadOverlay::rectOf(const PadControl &c, const QSize &s) const
{
    double h = c.size * s.height();
    double w = h * c.wide();
    return QRectF(c.cx * s.width() - w / 2, c.cy * s.height() - h / 2, w, h);
}

// Sticks and the D-pad get a larger touch area than they draw.
int GamepadOverlay::hit(const QPointF &pos, const QSize &s, bool includeHidden) const
{
    int best = -1;
    double bestDist = 1e9;
    for (int i = 0; i < m_controls.size(); i++) {
        const PadControl &c = m_controls[i];
        if (!c.visible && !includeHidden)
            continue;
        QRectF r = rectOf(c, s);
        double grow = (c.kind == PadControl::Stick || c.kind == PadControl::DPad) ? 1.3 : 1.15;
        QPointF d = pos - r.center();
        double rx = r.width() / 2 * grow, ry = r.height() / 2 * grow;
        double n = (d.x() * d.x()) / (rx * rx) + (d.y() * d.y()) / (ry * ry);
        if (n <= 1.0 && n < bestDist) {
            bestDist = n;
            best = i;
        }
    }
    return best;
}

// ---- play ---------------------------------------------------------------

bool GamepadOverlay::touchDown(int touchId, const QPointF &pos, const QSize &s)
{
    if (!m_enabled)
        return false;
    int i = hit(pos, s, false);
    if (i < 0)
        return false;
    if (m_controls[i].kind == PadControl::Menu) {
        emit menuRequested();
        return true;
    }
    m_touchControl[touchId] = i;
    m_touchPos[touchId] = pos;
    updateControl(i, pos, s, true);
    return true;
}

void GamepadOverlay::touchMove(int touchId, const QPointF &pos, const QSize &s)
{
    if (!m_touchControl.contains(touchId))
        return;
    m_touchPos[touchId] = pos;
    updateControl(m_touchControl[touchId], pos, s, true);
}

void GamepadOverlay::touchUp(int touchId)
{
    if (!m_touchControl.contains(touchId))
        return;
    int i = m_touchControl.take(touchId);
    m_touchPos.remove(touchId);
    // Another finger may still hold the same control.
    if (!m_touchControl.values().contains(i)) {
        m_stickVec.remove(i);
        m_dpadDir.remove(i);
    }
    recompute();
}

void GamepadOverlay::releaseAll()
{
    m_touchControl.clear();
    m_touchPos.clear();
    m_stickVec.clear();
    m_dpadDir.clear();
    recompute();
}

void GamepadOverlay::updateControl(int i, const QPointF &pos, const QSize &s, bool down)
{
    const PadControl &c = m_controls[i];
    QRectF r = rectOf(c, s);
    QPointF d = pos - r.center();
    double radius = r.height() / 2;
    if (c.kind == PadControl::Stick && down) {
        QPointF v(d.x() / radius, d.y() / radius);
        double len = qSqrt(v.x() * v.x() + v.y() * v.y());
        if (len > 1.0)
            v /= len;
        m_stickVec[i] = v;
    } else if (c.kind == PadControl::DPad && down) {
        quint16 dir = 0;
        if (qSqrt(d.x() * d.x() + d.y() * d.y()) > radius * 0.25) {
            // 8 sectors: diagonals press two directions
            double a = qAtan2(-d.y(), d.x()) * 180.0 / M_PI;   // 0 = right, 90 = up
            if (a < 0) a += 360;
            if (a < 67.5 || a >= 292.5) dir |= F_RIGHT;
            if (a >= 22.5 && a < 157.5) dir |= F_UP;
            if (a >= 112.5 && a < 247.5) dir |= F_LEFT;
            if (a >= 202.5 && a < 337.5) dir |= F_DOWN;
        }
        m_dpadDir[i] = dir;
    }
    recompute();
}

void GamepadOverlay::recompute()
{
    PadState st;
    foreach (int i, m_touchControl.values()) {
        const PadControl &c = m_controls[i];
        switch (c.kind) {
        case PadControl::Button:
            st.buttons |= c.flag;
            break;
        case PadControl::Trigger:
            (c.flag ? st.rt : st.lt) = 0xFF;
            break;
        case PadControl::DPad:
            st.buttons |= m_dpadDir.value(i);
            break;
        case PadControl::Stick: {
            QPointF v = m_stickVec.value(i);
            short x = short(qBound(-32767.0, v.x() * 32767.0, 32767.0));
            short y = short(qBound(-32767.0, -v.y() * 32767.0, 32767.0));   // up is positive
            if (c.flag) { st.rx = x; st.ry = y; } else { st.lx = x; st.ly = y; }
            break;
        }
        default:
            break;
        }
    }
    bool diff = st != m_state;
    m_state = st;
    if (diff)
        emit stateChanged();
    emit changed();
}

// ---- drawing ------------------------------------------------------------

void GamepadOverlay::paint(QPainter &p, const QSize &s, bool editing) const
{
    if (!m_enabled && !editing)
        return;
    p.setRenderHint(QPainter::Antialiasing, true);
    const int a = int(m_opacity * 255);
    QList<int> held = m_touchControl.values();

    for (int i = 0; i < m_controls.size(); i++) {
        const PadControl &c = m_controls[i];
        if (!c.visible && !editing)
            continue;
        QRectF r = rectOf(c, s);
        bool pressed = held.contains(i);
        QColor line(255, 255, 255, c.visible ? a : a / 2);
        QColor fill(255, 255, 255, pressed ? qMin(255, a) * 2 / 3 : a / 5);
        QPen pen(line, editing && i == m_selected ? 3 : 2);
        if (!c.visible)
            pen.setStyle(Qt::DashLine);
        if (editing && i == m_selected)
            pen.setColor(QColor(74, 163, 255));
        p.setPen(pen);
        p.setBrush(fill);

        switch (c.kind) {
        case PadControl::Stick: {
            p.drawEllipse(r);
            QPointF v = m_stickVec.value(i);
            double tr = r.height() * 0.22;
            QPointF ctr = r.center() + QPointF(v.x() * (r.width() / 2 - tr), v.y() * (r.height() / 2 - tr));
            p.setBrush(QColor(255, 255, 255, pressed ? a : a / 2));
            p.drawEllipse(ctr, tr, tr);
            break;
        }
        case PadControl::DPad: {
            // a plus sign; the held direction(s) light up
            double w = r.width() / 3;
            quint16 dir = m_dpadDir.value(i);
            QRectF arms[4] = {
                QRectF(r.left() + w, r.top(), w, w),            // up
                QRectF(r.left() + w, r.bottom() - w, w, w),     // down
                QRectF(r.left(), r.top() + w, w, w),            // left
                QRectF(r.right() - w, r.top() + w, w, w)        // right
            };
            quint16 flags[4] = { F_UP, F_DOWN, F_LEFT, F_RIGHT };
            p.setBrush(QColor(255, 255, 255, a / 5));
            p.drawRect(QRectF(r.left() + w, r.top() + w, w, w));
            for (int k = 0; k < 4; k++) {
                p.setBrush(QColor(255, 255, 255, (dir & flags[k]) ? qMin(255, a) * 2 / 3 : a / 5));
                p.drawRoundedRect(arms[k], 3, 3);
            }
            break;
        }
        case PadControl::Button:
        case PadControl::Trigger:
        case PadControl::Menu:
            if (c.wide() > 1.0)
                p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
            else
                p.drawEllipse(r);
            break;
        }
        if (!c.label.isEmpty()) {
            QFont f = p.font();
            f.setPixelSize(qMax(10, int(r.height() * (c.label.size() > 2 ? 0.34 : 0.42))));
            f.setBold(true);
            p.setFont(f);
            p.setPen(QColor(255, 255, 255, qMin(255, a + 60)));
            p.drawText(r, Qt::AlignCenter, c.label);
        }
    }

    if (!editing)
        return;

    if (m_dragging)
        return;   // keep the view clear while moving a control

    // Editor bar
    static const char *names[] = { "Size −", "Size +", "Opacity −", "Opacity +", "Hide", "Reset", "Done" };
    QList<QRectF> bs = editorButtons(s);
    QFont f = p.font();
    f.setPixelSize(15);
    f.setBold(true);
    p.setFont(f);
    for (int k = 0; k < bs.size(); k++) {
        QString t = QString::fromUtf8(names[k]);
        if (k == 4 && m_selected >= 0 && !m_controls[m_selected].visible)
            t = "Show";
        bool active = k >= 2 || m_selected >= 0;
        p.setPen(QColor(255, 255, 255, active ? 230 : 90));
        p.setBrush(k == 6 ? QColor(46, 158, 68, 230) : QColor(40, 44, 50, 230));
        p.drawRoundedRect(bs[k], 6, 6);
        p.drawText(bs[k], Qt::AlignCenter, t);
    }
    QString hint = m_selected >= 0
        ? QString("%1: drag to move - opacity %2%").arg(m_controls[m_selected].id.toUpper()).arg(int(m_opacity * 100 + 0.5))
        : QString("Tap a control to select it, drag to move it - opacity %1%").arg(int(m_opacity * 100 + 0.5));
    f.setBold(true);
    f.setPixelSize(15);
    p.setFont(f);
    p.setPen(QColor(255, 255, 255, 200));
    bool barTop = bs[0].top() < s.height() / 2;
    p.drawText(QRectF(0, barTop ? bs[0].bottom() + 2 : bs[0].top() - 22, s.width(), 20), Qt::AlignCenter, hint);
}

QList<QRectF> GamepadOverlay::editorButtons(const QSize &s) const
{
    QList<QRectF> l;
    const int n = 7, gap = 4, h = 38;
    double w = (s.width() - gap * (n + 1)) / double(n);
    bool top = m_selected >= 0 && m_controls[m_selected].cy >= 0.5;
    double y = top ? gap : s.height() - gap - h;
    for (int k = 0; k < n; k++)
        l << QRectF(gap + k * (w + gap), y, w, h);
    return l;
}

// ---- editor -------------------------------------------------------------

bool GamepadOverlay::editDown(const QPointF &pos, const QSize &s)
{
    QList<QRectF> bs = editorButtons(s);
    for (int k = 0; k < bs.size(); k++) {
        if (!bs[k].contains(pos))
            continue;
        switch (k) {
        case 0: case 1:
            if (m_selected >= 0) {
                PadControl &c = m_controls[m_selected];
                c.size = qBound(0.06, c.size * (k == 0 ? 0.88 : 1.14), 0.6);
            }
            break;
        case 2: m_opacity = qBound(0.1, m_opacity - 0.1, 1.0); break;
        case 3: m_opacity = qBound(0.1, m_opacity + 0.1, 1.0); break;
        case 4:
            if (m_selected >= 0)
                m_controls[m_selected].visible = !m_controls[m_selected].visible;
            break;
        case 5:
            m_controls = defaultLayout();
            m_selected = -1;
            break;
        case 6:
            m_selected = -1;
            save();
            emit changed();
            return true;
        }
        save();
        emit changed();
        return false;
    }
    m_selected = hit(pos, s, true);
    if (m_selected >= 0) {
        const PadControl &c = m_controls[m_selected];
        m_dragOffset = QPointF(c.cx * s.width(), c.cy * s.height()) - pos;
        m_dragging = true;
    }
    emit changed();
    return false;
}

void GamepadOverlay::editMove(const QPointF &pos, const QSize &s)
{
    if (!m_dragging || m_selected < 0)
        return;
    QPointF c = pos + m_dragOffset;
    m_controls[m_selected].cx = qBound(0.0, double(c.x()) / s.width(), 1.0);
    m_controls[m_selected].cy = qBound(0.0, double(c.y()) / s.height(), 1.0);
    emit changed();
}

void GamepadOverlay::editUp()
{
    if (m_dragging)
        save();
    m_dragging = false;
    emit changed();     // bring the editor bar back
}
