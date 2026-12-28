// Hardware H.264 decoding for the E7: Symbian DevVideo (CMMFDevVideoPlay)
// driving the Broadcom BCM2727 "IVE" decoder hardware device, with the Nokia
// NGA post-processor putting decoded frames on a graphics surface that is set
// as the background of our native window. No pixel ever touches the CPU.
//
// moonlight-common-c calls submit() from its own decoder thread; DevVideo is
// an active-object API owned by the GUI thread, so access units are queued
// and fed to DevVideo from the GUI thread.
#ifndef VIDEODECODER_H
#define VIDEODECODER_H

#include <QByteArray>
#include <QMutex>
#include <QObject>
#include <QQueue>
#include <QStringList>

class QWidget;
class DevVideoBackend;

class VideoDecoder : public QObject
{
    Q_OBJECT
public:
    explicit VideoDecoder(QWidget *videoWindow, QObject *parent = 0);
    ~VideoDecoder();

    // Thread-safe, any thread.
    // Returns false when the queue overflowed and an IDR frame is needed.
    bool submit(const QByteArray &accessUnit, bool idr);

    // Stats, any thread.
    int framesIn() const { return m_framesIn; }
    int framesWritten() const { return m_framesWritten; }
    int framesDropped() const { return m_framesDropped; }

public slots:
    // GUI thread. setup() blocks the caller via BlockingQueuedConnection.
    bool setup(int width, int height, int fps);
    void stop();

signals:
    void log(const QString &line);
    void fatal(const QString &reason);
    void surfaceShown(bool shown);   // the video surface is now (no longer) the window background

private slots:
    void pump();

private:
    friend class DevVideoBackend;
    void backendLog(const QString &s) { emit log(s); }

    QWidget *m_window;
    DevVideoBackend *m_backend;
    QMutex m_lock;
    QQueue<QByteArray> m_queue;
    bool m_needIdr;
    bool m_pumpPosted;
    volatile int m_framesIn, m_framesWritten, m_framesDropped;
};

#endif
