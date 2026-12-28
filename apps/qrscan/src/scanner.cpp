#include "scanner.h"
#include "camerabackend.h"
#include "decoder.h"
#include "safety.h"

#include <QPainter>

ScannerItem::ScannerItem(QDeclarativeItem *parent)
    : QDeclarativeItem(parent), m_camera(0), m_decoder(0), m_active(false), m_running(false), m_zoom(0),
      m_light(false), m_snapping(false), m_frameDirty(false), m_decodeMs(0), m_decodeCpuMs(0), m_frames(0),
      m_previewFrames(0), m_paintedFrames(0), m_fps(0), m_previewFps(0), m_paintFps(0), m_perfTicks(0), m_paintMs(0), m_paintCount(0)
{
    setFlag(QGraphicsItem::ItemHasNoContents, false);
    qRegisterMetaType<QPolygonF>("QPolygonF");   // crosses threads in found()
    m_decoder = new QrDecoder(this);
    connect(m_decoder, SIGNAL(found(QString,QPolygonF,QSize,bool)), this, SLOT(onFound(QString,QPolygonF,QSize,bool)),
            Qt::QueuedConnection);
    connect(m_decoder, SIGNAL(stillMissed()), this, SLOT(onStillMissed()), Qt::QueuedConnection);
    connect(m_decoder, SIGNAL(decodeTime(int,int,QSize)), this, SLOT(onDecodeTime(int,int,QSize)), Qt::QueuedConnection);
    // Normal priority: at low priority the decoder only got what the preview,
    // the camera and the window server left over (~900 ms per frame).
    m_decoder->start(QThread::NormalPriority);
    // Long enough to see the green outline, short enough not to feel slow.
    m_hitTimer.setSingleShot(true);
    m_hitTimer.setInterval(150);
    connect(&m_hitTimer, SIGNAL(timeout()), this, SLOT(reportHit()));
    m_fpsClock.start();
}

ScannerItem::~ScannerItem()
{
    if (m_camera) m_camera->stop();
    m_decoder->shutdown();
}

void ScannerItem::setActive(bool on)
{
    if (on == m_active) return;
    m_active = on;
    if (on) {
        m_hit.clear();
        m_hitTimer.stop();
        m_resumed.start();
        if (!m_error.isEmpty()) { m_error.clear(); emit errorChanged(); }
        if (!m_camera) {
            m_camera = CameraBackend::create(this);
            m_camera->setDecoder(m_decoder);
            connect(m_camera, SIGNAL(frame(QImage)), this, SLOT(onFrame(QImage)));
            connect(m_camera, SIGNAL(decodeFrame(QImage)), this, SLOT(onDecodeFrame(QImage)));
            connect(m_camera, SIGNAL(still(QImage)), this, SLOT(onStill(QImage)));
            connect(m_camera, SIGNAL(failed(QString)), this, SLOT(onFailed(QString)));
            connect(m_camera, SIGNAL(infoChanged()), this, SIGNAL(infoChanged()));
        }
        m_camera->start();
    } else {
        // Keep the last frame on screen; free the camera for other apps.
        if (m_camera) m_camera->stop();
        setSnapping(false);
        if (m_light) { m_light = false; emit lightChanged(); }
        if (m_running) { m_running = false; emit runningChanged(); }
    }
    emit activeChanged();
}

int ScannerItem::zoomLevels() const { return m_camera ? m_camera->zoomLevels() : 1; }

void ScannerItem::setZoom(int level)
{
    level = qBound(0, level, qMax(0, zoomLevels() - 1));
    if (level == m_zoom) return;
    m_zoom = level;
    if (m_camera) m_camera->setZoomLevel(level);
    emit zoomChanged();
}

bool ScannerItem::hasLight() const { return m_camera && m_camera->hasLight(); }

void ScannerItem::setLight(bool on)
{
    if (on == m_light) return;
    m_light = on;
    if (m_camera) m_camera->setLight(on);
    emit lightChanged();
}

void ScannerItem::setSnapping(bool on)
{
    if (on == m_snapping) return;
    m_snapping = on;
    emit snappingChanged();
}

void ScannerItem::snap()
{
    if (!m_camera || !m_running || m_snapping) return;
    setSnapping(true);
    m_camera->snap();
}

QString ScannerItem::info() const
{
    QString s = m_camera ? m_camera->info() : QString();
    const QString off = guardSummary();
    if (!off.isEmpty()) s += (s.isEmpty() ? "" : " · ") + off;
    if (m_previewFps)
        s += QString("%1preview %2 fps, shown %3").arg(s.isEmpty() ? "" : " · ").arg(m_previewFps).arg(m_paintFps);
    if (m_decodeSize.isValid())
        s += QString("%1decode %2x%3 %4 ms · %5/s").arg(s.isEmpty() ? "" : " · ")
                 .arg(m_decodeSize.width()).arg(m_decodeSize.height()).arg(m_decodeMs).arg(m_fps);
    return s;
}

void ScannerItem::onFrame(const QImage &image)
{
    if (!m_active) return;
    if (!m_running) {
        m_running = true;
        if (m_zoom && m_camera) m_camera->setZoomLevel(m_zoom);
        if (m_light && m_camera) m_camera->setLight(true);
        emit runningChanged();
        emit infoChanged();
    }
    m_frame = image;
    m_frameDirty = true;
    ++m_previewFrames;
    tickStats();
    // Without a separate decode stream, decode the preview itself.
    if (!m_camera->decodeStream() && !m_hitTimer.isActive() && !m_snapping) m_decoder->submit(image);
    update();
}

void ScannerItem::onDecodeFrame(const QImage &grey)
{
    if (m_active && !m_hitTimer.isActive() && !m_snapping) m_decoder->submit(grey);
}

void ScannerItem::onStill(const QImage &grey)
{
    if (!m_active) { setSnapping(false); return; }
    m_decoder->submitStill(grey);
}

void ScannerItem::onStillMissed()
{
    if (!m_snapping) return;
    setSnapping(false);
    emit snapMissed();
}

void ScannerItem::onDecodeTime(int ms, int cpuMs, const QSize &size)
{
    m_decodeMs = ms;
    m_decodeCpuMs = cpuMs;
    m_decodeSize = size;
    ++m_frames;
    tickStats();
}

// Once a second: frame rates for the info line; every 5 s also to the log.
void ScannerItem::tickStats()
{
    const int el = m_fpsClock.elapsed();
    if (el < 1000) return;
    m_fps = (m_frames * 1000 + el / 2) / el;
    m_previewFps = (m_previewFrames * 1000 + el / 2) / el;
    m_paintFps = (m_paintedFrames * 1000 + el / 2) / el;
    m_frames = m_previewFrames = m_paintedFrames = 0;
    m_fpsClock.restart();
    if (++m_perfTicks % 5 == 0) {
        qrLog(QString("perf: preview %1 fps, shown %2 fps, paint %3 ms, decode %4x%5 %6 ms (cpu %7 ms), %8 decodes/s")
                  .arg(m_previewFps).arg(m_paintFps)
                  .arg(m_paintCount ? m_paintMs / m_paintCount : 0)
                  .arg(m_decodeSize.width()).arg(m_decodeSize.height()).arg(m_decodeMs).arg(m_decodeCpuMs).arg(m_fps));
        m_paintMs = m_paintCount = 0;
    }
    emit infoChanged();
}

void ScannerItem::onFailed(const QString &message)
{
    if (m_snapping) {   // a failed photo: keep scanning, just say so
        setSnapping(false);
        if (m_running) { emit snapMissed(); return; }
    }
    m_error = message;
    emit errorChanged();
    if (m_running) { m_running = false; emit runningChanged(); }
}

void ScannerItem::onFound(const QString &text, const QPolygonF &corners, const QSize &frameSize, bool still)
{
    if (!m_active || m_hitTimer.isActive()) return;
    if (still) setSnapping(false);
    // The code that was just shown is probably still in view after "Scan again".
    if (!still && text == m_lastText && m_resumed.elapsed() < 2500) return;
    m_hit = corners;
    m_hitFrame = frameSize;
    m_hitText = text;
    m_hitTimer.start();
    update();
}

void ScannerItem::reportHit()
{
    if (!m_active) return;
    m_lastText = m_hitText;
    setActive(false);
    emit decoded(m_hitText);
}

QRectF ScannerItem::frameRect() const
{
    if (m_frame.isNull()) return QRectF();
    const qreal sx = width() / m_frame.width(), sy = height() / m_frame.height();
    const qreal s = qMax(sx, sy);
    const qreal w = m_frame.width() * s, h = m_frame.height() * s;
    return QRectF((width() - w) / 2, (height() - h) / 2, w, h);
}

void ScannerItem::paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *)
{
    p->fillRect(QRectF(0, 0, width(), height()), Qt::black);
    if (m_frame.isNull()) return;
    QTime t;
    t.start();
    struct PaintTimer {   // adds this paint's time to the stats, however we leave
        QTime &t; int &acc; int &n;
        ~PaintTimer() { acc += t.elapsed(); ++n; }
    } timer = { t, m_paintMs, m_paintCount };
    if (m_frameDirty) {
        // One upload to the GPU per new frame. Drawing the QImage itself would
        // convert it again on every repaint, and anything moving on top of
        // the preview repaints it.
        m_pixmap = QPixmap::fromImage(m_frame);
        m_frameDirty = false;
        ++m_paintedFrames;
    }
    const QRectF r = frameRect();
    p->save();
    p->setClipRect(QRectF(0, 0, width(), height()));
    // 1:1 when the preview matches the screen: a plain copy, no filtering.
    const bool unscaled = qFuzzyCompare(r.width(), (qreal)m_frame.width());
    p->setRenderHint(QPainter::SmoothPixmapTransform, !unscaled);
    p->drawPixmap(unscaled ? QRectF(r.topLeft().toPoint(), r.size()) : r, m_pixmap, QRectF(m_pixmap.rect()));
    if (!m_hit.isEmpty() && m_hitFrame.width() > 0 && m_hitFrame.height() > 0) {
        // The decode frame (video or photo) may have another shape than the
        // preview: assume the same centre and the same field of view across
        // the narrower dimension.
        const qreal fa = qreal(m_hitFrame.width()) / m_hitFrame.height();
        const qreal ra = r.width() / r.height();
        QRectF target = r;
        if (fa > ra) { const qreal h = r.width() / fa; target = QRectF(r.x(), r.center().y() - h / 2, r.width(), h); }
        else if (fa < ra) { const qreal w = r.height() * fa; target = QRectF(r.center().x() - w / 2, r.y(), w, r.height()); }
        const qreal s = target.width() / m_hitFrame.width();
        QPolygonF poly;
        foreach (const QPointF &pt, m_hit) poly << QPointF(target.x() + pt.x() * s, target.y() + pt.y() * s);
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(QPen(QColor("#3ddc84"), 5));
        p->setBrush(QColor(61, 220, 132, 70));
        p->drawPolygon(poly);
    }
    p->restore();
}
