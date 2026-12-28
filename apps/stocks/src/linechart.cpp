#include "linechart.h"
#include <QPainter>
#include <QPainterPath>
#include <QLinearGradient>
#include <math.h>
#include <qnumeric.h>

static bool isNan(qreal v) { return v != v; }

LineChart::LineChart(QDeclarativeItem *parent)
    : QDeclarativeItem(parent), m_color(QColor("#30d158")), m_lineWidth(2), m_fill(true),
      m_baseline(qQNaN()), m_grid(false), m_marker(-1), m_min(0), m_max(1)
{
    setFlag(QGraphicsItem::ItemHasNoContents, false);
    // Keep the rendered chart as an image (a GPU image on OpenVG): scrolling
    // the watchlist then just draws it, instead of rebuilding and stroking the
    // path every frame. Every setter calls update(), which redraws it.
    setCacheMode(QGraphicsItem::DeviceCoordinateCache);
}

void LineChart::setValues(const QVariantList &v)
{
    m_values = v;
    m_v.clear();
    foreach (const QVariant &x, v) m_v.append(x.toDouble());
    recompute();
    emit changed();
    update();
}

void LineChart::setBaseline(qreal b)
{
    m_baseline = b;
    recompute();
    emit changed();
    update();
}

void LineChart::recompute()
{
    if (m_v.isEmpty()) { m_min = 0; m_max = 1; return; }
    m_min = m_max = m_v.first();
    foreach (qreal x, m_v) { m_min = qMin(m_min, x); m_max = qMax(m_max, x); }
    if (!isNan(m_baseline) && m_baseline > 0) {
        m_min = qMin(m_min, m_baseline);
        m_max = qMax(m_max, m_baseline);
    }
    if (m_max - m_min < 1e-9) { m_max += 1; m_min -= 1; }
}

qreal LineChart::xOf(int i) const
{
    const int n = m_v.size();
    return n < 2 ? width() / 2 : width() * i / (n - 1);
}

qreal LineChart::yOf(qreal value) const
{
    const qreal pad = m_lineWidth + 1;
    return pad + (height() - 2 * pad) * (m_max - value) / (m_max - m_min);
}

int LineChart::indexAt(qreal x) const
{
    const int n = m_v.size();
    if (!n) return -1;
    if (n == 1 || width() <= 0) return 0;
    const int i = int(x / width() * (n - 1) + 0.5);
    return qBound(0, i, n - 1);
}

void LineChart::paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *)
{
    const int n = m_v.size();
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);

    if (m_grid) {
        p->setPen(QPen(QColor(255, 255, 255, 28), 1));
        for (int k = 1; k < 4; ++k) {
            const qreal y = int(height() * k / 4) + 0.5;
            p->drawLine(QPointF(0, y), QPointF(width(), y));
        }
    }
    if (n >= 2) {
        QPainterPath line;
        line.moveTo(xOf(0), yOf(m_v.at(0)));
        for (int i = 1; i < n; ++i)
            line.lineTo(xOf(i), yOf(m_v.at(i)));
        if (m_fill) {
            QPainterPath area = line;
            area.lineTo(xOf(n - 1), height());
            area.lineTo(xOf(0), height());
            area.closeSubpath();
            QLinearGradient g(0, 0, 0, height());
            QColor top = m_color; top.setAlpha(90);
            QColor bottom = m_color; bottom.setAlpha(0);
            g.setColorAt(0, top);
            g.setColorAt(1, bottom);
            p->fillPath(area, g);
        }
        if (!isNan(m_baseline) && m_baseline > 0) {
            QPen dots(QColor(255, 255, 255, 110), 1, Qt::DotLine);
            p->setPen(dots);
            const qreal y = int(yOf(m_baseline)) + 0.5;
            p->drawLine(QPointF(0, y), QPointF(width(), y));
        }
        QPen pen(m_color, m_lineWidth);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p->setPen(pen);
        p->setBrush(Qt::NoBrush);
        p->drawPath(line);

        if (m_marker >= 0 && m_marker < n) {
            const qreal x = xOf(m_marker);
            p->setPen(QPen(QColor(255, 255, 255, 140), 1));
            p->drawLine(QPointF(x, 0), QPointF(x, height()));
            p->setPen(QPen(Qt::black, 2));
            p->setBrush(m_color);
            p->drawEllipse(QPointF(x, yOf(m_v.at(m_marker))), 5, 5);
        }
    }
    p->restore();
}
