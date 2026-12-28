// One tracker: HTTP(S) announce (BEP 3/23, compact) or UDP (BEP 15).
#ifndef TRACKER_H
#define TRACKER_H

#include <QObject>
#include <QHostInfo>
#include "peeraddr.h"

class HttpRequest;
class QUdpSocket;
class QTimer;

struct AnnounceParams {
    QByteArray infoHash;
    QByteArray peerId;
    quint16 port;
    qint64 uploaded;
    qint64 downloaded;
    qint64 left;
    QString event;      // "", "started", "completed", "stopped"
    int numWant;
    quint32 key;
    AnnounceParams() : port(0), uploaded(0), downloaded(0), left(0), numWant(50), key(0) {}
};

class Tracker : public QObject
{
    Q_OBJECT
public:
    enum Status { Idle, Working, Ok, Failed };
    explicit Tracker(const QString &url, int tier, QObject *parent = 0);
    ~Tracker();

    void announce(const AnnounceParams &p);
    void cancel();

    QString url() const { return m_url; }
    int tier() const { return m_tier; }
    Status status() const { return m_status; }
    QString message() const { return m_message; }
    int interval() const { return m_interval; }   // seconds
    int seeders() const { return m_seeders; }
    int leechers() const { return m_leechers; }
    int lastPeers() const { return m_lastPeers; }
    int failures() const { return m_failures; }
    qint64 nextAnnounceMs() const { return m_next; }   // QDateTime ms since epoch
    void setNextAnnounceMs(qint64 t) { m_next = t; }
    bool isUdp() const { return m_url.startsWith("udp://", Qt::CaseInsensitive); }

signals:
    void peersReceived(const QList<PeerAddr> &peers);
    void announced(Tracker *t);

private slots:
    void httpDone(HttpRequest *r);
    void udpLookup(const QHostInfo &info);
    void udpRead();
    void udpTimeout();

private:
    void done(bool ok, const QString &msg);
    void udpSend();

    QString m_url;
    int m_tier;
    Status m_status;
    QString m_message;
    int m_interval;
    int m_seeders, m_leechers, m_lastPeers, m_failures;
    qint64 m_next;
    AnnounceParams m_params;
    HttpRequest *m_http;
    // UDP
    QUdpSocket *m_udp;
    QTimer *m_udpTimer;
    QHostAddress m_udpAddr;
    quint16 m_udpPort;
    int m_lookupId;
    quint64 m_connId;
    qint64 m_connIdTime;
    quint32 m_txn;
    int m_udpAttempt;
    bool m_udpConnecting;
};

#endif
