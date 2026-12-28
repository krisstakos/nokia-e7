#ifndef STREAMENGINE_H
#define STREAMENGINE_H

#include <QObject>
#include <QStringList>
#include <QUrl>
#include "tsdemux.h"
#include "rtspserver.h"
#include "h264.h"

class HlsClient;
class QTimer;

// HLS URL in, rtsp://127.0.0.1 out. Everything the QML diagnostics show.
class StreamEngine : public QObject, public TsSink
{
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QStringList variants READ variants NOTIFY variantsChanged)
    Q_PROPERTY(QString videoInfo READ videoInfo NOTIFY changed)
    Q_PROPERTY(QString audioInfo READ audioInfo NOTIFY changed)
    Q_PROPERTY(QString netInfo READ netInfo NOTIFY changed)
    Q_PROPERTY(QString rtspState READ rtspState NOTIFY changed)
    Q_PROPERTY(QString rtspUrl READ rtspUrl CONSTANT)
    Q_PROPERTY(QString playerUrl READ playerUrl NOTIFY readyChanged)   // empty until the stream is described
    Q_PROPERTY(bool latm READ latm WRITE setLatm NOTIFY changed)
    Q_PROPERTY(int burstMs READ burstMs WRITE setBurstMs NOTIFY changed)
    Q_PROPERTY(QString dataDir READ dataDir CONSTANT)
public:
    explicit StreamEngine(QObject *parent = 0);
    bool startServer(quint16 port);

    QString status() const { return m_status; }
    QStringList variants() const { return m_variantNames; }
    QString videoInfo() const { return m_videoInfo; }
    QString audioInfo() const { return m_audioInfo; }
    QString netInfo() const { return m_netInfo; }
    QString rtspState() const { return m_server->state(); }
    QString rtspUrl() const { return m_server->url(); }
    QString playerUrl() const { return m_ready ? m_server->url() : QString(); }
    bool latm() const { return m_latm; }
    void setLatm(bool on) { m_latm = on; emit changed(); }
    int burstMs() const { return m_burstMs; }
    void setBurstMs(int ms) { m_burstMs = ms; m_server->setBurstMs(ms); emit changed(); }
    QString dataDir() const { return m_dataDir; }

    Q_INVOKABLE void load(const QString &url);
    Q_INVOKABLE void playVariant(int index);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void saveSegment() { m_saveNext = true; }

    // TsSink
    void tsProgram(int videoType, int audioType);
    void tsVideo(qint64 pts, qint64 dts, const QByteArray &annexB);
    void tsAudio(qint64 pts, const QByteArray &payload, int streamType);

signals:
    void changed();
    void variantsChanged();
    void readyChanged();
    void autoPlay();                 // single-variant playlists start straight away

private slots:
    void onVariants();
    void onSegment(const QByteArray &ts, bool discontinuity, qint64 seq, double duration);
    void onHlsError(const QString &msg);
    void onFinished();
    void poll();

private:
    struct Timeline {
        qint64 last, offset;
        bool rebase;
        Timeline() { reset(); }
        void reset() { last = -1; offset = 0; rebase = false; }
        qint64 map(qint64 raw, qint64 step);
    };
    void setStatus(const QString &s);
    void tryConfigure();
    void resetStream();

    HlsClient *m_hls;
    RtspServer *m_server;
    TsDemuxer m_demux;
    QTimer *m_poll;
    QString m_dataDir, m_status, m_videoInfo, m_audioInfo, m_netInfo;
    QStringList m_variantNames;
    bool m_ready, m_latm, m_saveNext, m_videoStarted;
    int m_burstMs, m_segments, m_variantKbps;
    int m_videoType, m_audioType;
    QByteArray m_sps, m_pps;
    SpsInfo m_spsInfo;
    RtspServer::Config m_cfg;
    bool m_haveAudioCfg;
    Timeline m_vTl, m_aTl;
    qint64 m_videoBytes, m_firstVideoTs, m_lastVideoTs;
};

#endif
