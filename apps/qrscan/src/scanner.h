#ifndef QRSCAN_SCANNER_H
#define QRSCAN_SCANNER_H

#include <QDeclarativeItem>
#include <QImage>
#include <QPixmap>
#include <QPolygonF>
#include <QTime>
#include <QTimer>

class CameraBackend;
class QrDecoder;

// "QrScanner" in QML: the live viewfinder, decoded in the background.
// While active, the camera runs; decoded() fires once per new code, then
// the scanner pauses (active goes false) until QML resumes it.
class ScannerItem : public QDeclarativeItem
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(int zoomLevels READ zoomLevels NOTIFY runningChanged)
    Q_PROPERTY(int zoom READ zoom WRITE setZoom NOTIFY zoomChanged)
    Q_PROPERTY(bool hasLight READ hasLight NOTIFY infoChanged)
    Q_PROPERTY(bool light READ light WRITE setLight NOTIFY lightChanged)
    Q_PROPERTY(bool snapping READ snapping NOTIFY snappingChanged)
    Q_PROPERTY(QString info READ info NOTIFY infoChanged)
public:
    explicit ScannerItem(QDeclarativeItem *parent = 0);
    ~ScannerItem();

    bool active() const { return m_active; }
    void setActive(bool on);
    bool running() const { return m_running; }
    QString error() const { return m_error; }
    int zoomLevels() const;
    int zoom() const { return m_zoom; }
    void setZoom(int level);
    bool hasLight() const;
    bool light() const { return m_light; }
    void setLight(bool on);
    bool snapping() const { return m_snapping; }
    QString info() const;

    // Take a still photo (sharper than the preview on fixed-focus phones) and decode it.
    Q_INVOKABLE void snap();

    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *);

signals:
    void activeChanged();
    void runningChanged();
    void errorChanged();
    void zoomChanged();
    void lightChanged();
    void snappingChanged();
    void infoChanged();
    void decoded(const QString &text);
    void snapMissed();      // the photo had no readable code

private slots:
    void onFrame(const QImage &image);
    void onDecodeFrame(const QImage &grey);
    void onStill(const QImage &grey);
    void onFailed(const QString &message);
    void onFound(const QString &text, const QPolygonF &corners, const QSize &frameSize, bool still);
    void onStillMissed();
    void onDecodeTime(int ms, int cpuMs, const QSize &size);
    void reportHit();

private:
    QRectF frameRect() const;   // where the preview is drawn (fills the item, cropped)
    void setSnapping(bool on);
    void tickStats();

    CameraBackend *m_camera;
    QrDecoder *m_decoder;
    bool m_active;
    bool m_running;
    QString m_error;
    int m_zoom;
    bool m_light;
    bool m_snapping;
    QImage m_frame;             // newest preview frame
    QPixmap m_pixmap;           // the same, on the GPU: made once per painted frame
    bool m_frameDirty;
    QPolygonF m_hit;            // outline of the found code, in decode-frame pixels
    QSize m_hitFrame;
    QString m_hitText;
    QTimer m_hitTimer;          // shows the outline briefly before decoded()
    QString m_lastText;         // just scanned: ignored for a moment after resuming
    QTime m_resumed;
    // diagnostics
    int m_decodeMs;
    int m_decodeCpuMs;
    QSize m_decodeSize;
    int m_frames;               // decoded in the last second
    int m_previewFrames;        // arrived in the last second
    int m_paintedFrames;        // shown in the last second
    QTime m_fpsClock;
    int m_fps, m_previewFps, m_paintFps;
    int m_perfTicks;
    int m_paintMs, m_paintCount;   // time spent painting, over 5 s
};

#endif
