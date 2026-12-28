#ifndef QRSCAN_DECODER_H
#define QRSCAN_DECODER_H

#include <QThread>
#include <QMutex>
#include <QWaitCondition>
#include <QImage>
#include <QPolygonF>

struct quirc;

// Runs quirc on a worker thread. Only the newest frame is kept: frames that
// arrive while one is being decoded replace each other, so the decoder never
// falls behind the camera. A still photo is never replaced by a frame and is
// tried harder (sharpened, half size, inverted).
class QrDecoder : public QThread
{
    Q_OBJECT
public:
    explicit QrDecoder(QObject *parent = 0);
    ~QrDecoder();

    void submit(const QImage &frame);
    void submitStill(const QImage &photo);
    bool isIdle();      // any thread: nothing queued or being decoded
    void shutdown();

    // The payload as text: UTF-8 when it is valid UTF-8, else Latin-1.
    static QString payloadText(const QByteArray &bytes);
    // Synchronous decode (tests). Empty when nothing was found.
    static QString decodeImage(const QImage &image);

signals:
    // corners: the code's outline in frame pixels.
    void found(const QString &text, const QPolygonF &corners, const QSize &frameSize, bool still);
    void stillMissed();
    void decodeTime(int ms, int cpuMs, const QSize &frameSize);

protected:
    void run();

private:
    QMutex m_lock;
    QWaitCondition m_wake;
    QImage m_pending;
    QImage m_still;
    bool m_working;
    bool m_quit;
};

#endif
