#ifndef HLSCLIENT_H
#define HLSCLIENT_H

#include <QObject>
#include <QUrl>
#include <QList>
#include <QMap>
#include <QTime>
#include <QStringList>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

// HLS client: master playlist -> variants; media playlist -> MPEG-TS segments.
// Live and VOD, AES-128 segment encryption, manual redirects (Qt 4.7 doesn't
// follow them). Segments are fetched one at a time and only while the consumer
// grants credit (requestNext), so VOD doesn't download the whole film at once.
class HlsClient : public QObject
{
    Q_OBJECT
public:
    struct Variant {
        int bandwidth, width, height;
        QString codecs, name;
        QUrl url;
        Variant() : bandwidth(0), width(0), height(0) {}
        QString describe() const;
    };

    explicit HlsClient(QObject *parent = 0);
    void setUserAgent(const QByteArray &ua) { m_userAgent = ua; }

    void loadMaster(const QUrl &url);       // -> variantsReady()
    void startMedia(const QUrl &url);       // -> segment()...
    void stop();
    void requestNext();                     // consumer wants one more segment
    QList<Variant> variants() const { return m_variants; }
    bool isLive() const { return !m_endList; }
    int downloadKbps() const { return m_kbps; }
    int segmentsDone() const { return m_segmentsDone; }
    double targetDuration() const { return m_targetDuration; }

signals:
    void variantsReady();
    void segment(const QByteArray &ts, bool discontinuity, qint64 seq, double duration);
    void finished();                        // VOD reached the end
    void error(const QString &message);

private slots:
    void onReply();
    void reloadPlaylist();

private:
    enum Kind { Master, Media, Key, Segment };
    struct Seg {
        qint64 seq; QUrl url; double duration; bool disc;
        bool encrypted; QUrl keyUrl; QByteArray iv;   // iv empty = use sequence number
    };
    QNetworkReply *get(const QUrl &url, Kind kind, int redirects = 0);
    void parseMaster(const QString &text, const QUrl &base);
    void parseMedia(const QString &text, const QUrl &base);
    void pump();
    void segmentDone(const QByteArray &data);

    QNetworkAccessManager *m_nam;
    QTimer *m_reload;
    QByteArray m_userAgent;
    QList<Variant> m_variants;
    QUrl m_mediaUrl;
    QList<Seg> m_queue;
    QMap<QString, QByteArray> m_keys;
    qint64 m_nextSeq, m_lastQueued;
    double m_targetDuration;
    bool m_endList, m_loading, m_downloading, m_credit, m_running, m_pendingDisc;
    Seg m_current;
    int m_retries, m_kbps, m_segmentsDone, m_generation;
    QTime m_segTimer;
};

#endif
