#include "dialprovider.h"
#include <QPainter>
#include <QPixmap>

QPixmap DialProvider::requestPixmap(const QString &id, QSize *size, const QSize &requestedSize)
{
    int d = id.toInt();
    if (requestedSize.width() > 0) d = requestedSize.width();
    if (d <= 0) d = 300;
    if (size) *size = QSize(d, d);

    QPixmap pm(d, d);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.translate(d / 2.0, d / 2.0);

    const qreal R = d / 2.0;
    const qreal outer = R - d * 0.10;        // ticks start here, numbers go outside
    const qreal majorLen = d * 0.065;

    // Ticks every 2 degrees, longer every 10, brightest every 30.
    for (int deg = 0; deg < 360; deg += 2) {
        const bool major = deg % 30 == 0, mid = deg % 10 == 0;
        const qreal len = major ? majorLen : mid ? d * 0.05 : d * 0.035;
        QColor c(255, 255, 255, major ? 255 : mid ? 215 : 130);
        p.setPen(QPen(c, major ? d * 0.009 : mid ? d * 0.006 : d * 0.004, Qt::SolidLine, Qt::FlatCap));
        p.save();
        p.rotate(deg);
        p.drawLine(QPointF(0, -outer), QPointF(0, -outer + len));
        p.restore();
    }

    // Degree numbers, upright relative to the card.
    QFont f;
    f.setPixelSize(qRound(d * 0.052));
    p.setFont(f);
    p.setPen(QColor(235, 235, 235));
    const qreal numR = outer + d * 0.045;
    for (int deg = 0; deg < 360; deg += 30) {
        p.save();
        p.rotate(deg);
        QRectF box(-d * 0.08, -numR - d * 0.035, d * 0.16, d * 0.07);
        p.drawText(box, Qt::AlignCenter, QString::number(deg));
        p.restore();
    }

    // Red north mark just inside the ticks.
    const qreal t = outer - majorLen - d * 0.012;
    QPolygonF tri;
    tri << QPointF(0, -t) << QPointF(d * 0.022, -t + d * 0.04) << QPointF(-d * 0.022, -t + d * 0.04);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 59, 48));
    p.drawPolygon(tri);
    return pm;
}
