// Mainline DHT (BEP 5), IPv4: routing table of k-buckets, iterative
// get_peers lookups with announce_peer, and answers to other nodes' queries.
#ifndef DHT_H
#define DHT_H

#include <QObject>
#include <QHash>
#include <QHostInfo>
#include <QMap>
#include <QSet>
#include <QVector>
#include <QVariant>
#include "peeraddr.h"

class QUdpSocket;
class QTimer;

class Dht : public QObject
{
    Q_OBJECT
public:
    explicit Dht(QObject *parent = 0);
    ~Dht();

    bool start(quint16 port);
    void stop();
    bool isRunning() const { return m_sock != 0; }

    // Find peers for a torrent; announces our port to the closest nodes when
    // announcePort != 0. Results arrive (incrementally) via peersFound().
    void getPeers(const QByteArray &infoHash, quint16 announcePort);
    void addNode(const QHostAddress &ip, quint16 port);   // pings it
    int nodeCount() const;

    QByteArray saveState() const;
    void loadState(const QByteArray &state);

signals:
    void peersFound(const QByteArray &infoHash, const QList<PeerAddr> &peers);

private slots:
    void readPending();
    void tick();
    void routerResolved(const QHostInfo &info);

private:
    struct Node {
        QByteArray id;
        QHostAddress ip;
        quint16 port;
        qint64 lastSeen;
        int fails;
    };
    struct Cand {
        QByteArray id;
        QHostAddress ip;
        quint16 port;
        int state;          // 0 new, 1 queried, 2 responded, 3 failed
        QByteArray token;
    };
    struct Lookup {
        int id;
        QByteArray target;
        bool getPeers;
        quint16 announcePort;
        QMap<QByteArray, Cand> cands;   // key: hex XOR distance (sorts closest first)
        QSet<QString> seen;
        int inFlight;
        int queries;
        qint64 started;
        bool done;
    };
    struct Pending {
        int lookup;         // -1 for pings
        QByteArray candKey;
        QHostAddress ip;
        quint16 port;
        qint64 sent;
    };

    void send(const QHostAddress &ip, quint16 port, const QVariantMap &msg);
    void query(const QHostAddress &ip, quint16 port, const QByteArray &method, const QVariantMap &args,
               int lookup, const QByteArray &candKey);
    void handleQuery(const QVariantMap &m, const QHostAddress &ip, quint16 port);
    void handleResponse(const QVariantMap &m, const QHostAddress &ip, quint16 port);
    void insertNode(const QByteArray &id, const QHostAddress &ip, quint16 port);
    void nodeFailed(const QHostAddress &ip, quint16 port);
    QList<Node> closest(const QByteArray &target, int n) const;
    QByteArray compactNodes(const QList<Node> &nodes) const;
    void seedLookup(Lookup &l);
    void addCand(Lookup &l, const QByteArray &id, const QHostAddress &ip, quint16 port);
    void step(int lookupId);
    void finishLookup(Lookup &l);
    QByteArray tokenFor(const QHostAddress &ip, const QByteArray &secret) const;
    int bucketIndex(const QByteArray &id) const;
    void bootstrap();

    QByteArray m_id;
    QUdpSocket *m_sock;
    QTimer *m_timer;
    QVector<QList<Node> > m_buckets;
    QHash<QByteArray, Pending> m_pending;
    QMap<int, Lookup> m_lookups;
    int m_nextLookup;
    quint16 m_tid;
    QByteArray m_secret, m_prevSecret;
    qint64 m_secretTime;
    QList<PeerAddr> m_routers;
    QHash<QByteArray, QList<PeerAddr> > m_store;   // announces we received
    qint64 m_lastBootstrap;
};

#endif
