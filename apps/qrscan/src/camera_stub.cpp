// Simulator/desktop: no camera. Shows the picture from $QRSCAN_TEST_IMAGE
// (or the bundled sample) drifting over a grey "desk", at 10 frames a second.
#include "camerabackend.h"

#include <QBasicTimer>
#include <QTimerEvent>
#include <QPainter>
#include <qmath.h>

namespace {

class StubCamera : public CameraBackend
{
public:
    explicit StubCamera(QObject *parent) : CameraBackend(parent), m_t(0), m_zoom(0)
    {
        QString path = QString::fromLocal8Bit(qgetenv("QRSCAN_TEST_IMAGE"));
        m_picture.load(path.isEmpty() ? QString(":/test/sample.png") : path);
    }

    void start() { m_timer.start(100, this); }
    void stop() { m_timer.stop(); }
    int zoomLevels() const { return 3; }
    void setZoomLevel(int level) { m_zoom = level; }
    bool hasLight() const { return true; }
    void snap() { if (!m_last.isNull()) emit still(m_last.convertToFormat(QImage::Format_RGB32)); }
    QString info() const { return "simulator test picture"; }

protected:
    void timerEvent(QTimerEvent *e)
    {
        if (e->timerId() != m_timer.timerId()) return;
        ++m_t;
        QImage img(640, 480, QImage::Format_RGB32);
        img.fill(qRgb(120, 116, 110));
        if (!m_picture.isNull()) {
            QPainter p(&img);
            const qreal scale = 1.0 + 0.5 * m_zoom;
            QSizeF sz(m_picture.size());
            sz.scale(QSizeF(260, 260) * scale, Qt::KeepAspectRatio);
            const QPointF c(320 + 30 * qSin(m_t * 0.15), 240 + 20 * qCos(m_t * 0.11));
            p.drawImage(QRectF(c - QPointF(sz.width() / 2, sz.height() / 2), sz), m_picture);
        }
        m_last = img;
        emit frame(img);
    }

private:
    QBasicTimer m_timer;
    QImage m_picture;
    QImage m_last;
    int m_t;
    int m_zoom;
};

} // namespace

CameraBackend *CameraBackend::create(QObject *parent) { return new StubCamera(parent); }
