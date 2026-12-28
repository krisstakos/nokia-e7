#ifndef LINECHART_H
#define LINECHART_H

#include <QDeclarativeItem>
#include <QVariantList>
#include <QColor>

// Price line with a fading fill and an optional dotted baseline (the previous
// close), drawn natively: QML 1 has no Canvas. Used for the big chart, the
// list sparklines and the widget.
class LineChart : public QDeclarativeItem
{
    Q_OBJECT
    Q_PROPERTY(QVariantList values READ values WRITE setValues NOTIFY changed)
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY changed)
    Q_PROPERTY(qreal lineWidth READ lineWidth WRITE setLineWidth NOTIFY changed)
    Q_PROPERTY(bool fill READ fill WRITE setFill NOTIFY changed)
    // NaN/undefined = none. Also widens the range so the line is visible.
    Q_PROPERTY(qreal baseline READ baseline WRITE setBaseline NOTIFY changed)
    Q_PROPERTY(bool grid READ grid WRITE setGrid NOTIFY changed)
    // Scrubbing: index of the highlighted point, -1 for none.
    Q_PROPERTY(int marker READ marker WRITE setMarker NOTIFY changed)
    Q_PROPERTY(qreal minValue READ minValue NOTIFY changed)
    Q_PROPERTY(qreal maxValue READ maxValue NOTIFY changed)
public:
    explicit LineChart(QDeclarativeItem *parent = 0);

    QVariantList values() const { return m_values; }
    void setValues(const QVariantList &v);
    QColor color() const { return m_color; }
    void setColor(const QColor &c) { m_color = c; emit changed(); update(); }
    qreal lineWidth() const { return m_lineWidth; }
    void setLineWidth(qreal w) { m_lineWidth = w; emit changed(); update(); }
    bool fill() const { return m_fill; }
    void setFill(bool f) { m_fill = f; emit changed(); update(); }
    qreal baseline() const { return m_baseline; }
    void setBaseline(qreal b);
    bool grid() const { return m_grid; }
    void setGrid(bool g) { m_grid = g; emit changed(); update(); }
    int marker() const { return m_marker; }
    void setMarker(int m) { if (m != m_marker) { m_marker = m; emit changed(); update(); } }
    qreal minValue() const { return m_min; }
    qreal maxValue() const { return m_max; }

    // Index of the point nearest to x (for scrubbing), or -1.
    Q_INVOKABLE int indexAt(qreal x) const;
    // y of a value / x of an index, in item coordinates (for labels).
    Q_INVOKABLE qreal yOf(qreal value) const;
    Q_INVOKABLE qreal xOf(int index) const;

    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *);

signals:
    void changed();

private:
    void recompute();
    QVariantList m_values;
    QList<qreal> m_v;
    QColor m_color;
    qreal m_lineWidth;
    bool m_fill;
    qreal m_baseline;
    bool m_grid;
    int m_marker;
    qreal m_min, m_max;
};

#endif
