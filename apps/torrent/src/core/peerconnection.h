// One BitTorrent peer over TCP: handshake, BEP 10 extension handshake,
// message framing and the per-connection state. Decisions (what to request,
// whom to unchoke) are made by the owning Torrent through PeerHandler.
#ifndef PEERCONNECTION_H
#define PEERCONNECTION_H

#include <QObject>
#include <QBitArray>
#include <QList>
#include <QVariantMap>
#include "peeraddr.h"
#include "mse.h"

class QTcpSocket;
class QTimer;
class PeerConnection;

struct BlockRequest {
    int piece;
    int offset;
    int length;
    qint64 time;     // ms, when requested
    bool operator==(const BlockRequest &o) const { return piece == o.piece && offset == o.offset && length == o.length; }
};

class PeerHandler
{
public:
    virtual ~PeerHandler() {}
    virtual void peerHandshake(PeerConnection *p) = 0;               // the remote handshake arrived
    virtual void peerExtHandshake(PeerConnection *p, const QVariantMap &m) = 0;
    virtual void peerChoke(PeerConnection *p, bool choked) = 0;
    virtual void peerInterested(PeerConnection *p, bool interested) = 0;
    virtual void peerHave(PeerConnection *p, int piece) = 0;
    virtual void peerBitfield(PeerConnection *p) = 0;                 // p->have() replaced
    virtual void peerRequest(PeerConnection *p, const BlockRequest &r) = 0;
    virtual void peerCancel(PeerConnection *p, const BlockRequest &r) = 0;
    virtual void peerPiece(PeerConnection *p, int piece, int offset, const QByteArray &data) = 0;
    virtual void peerExtended(PeerConnection *p, int id, const QByteArray &payload) = 0;
    virtual void peerDhtPort(PeerConnection *p, quint16 port) = 0;
    virtual void peerClosed(PeerConnection *p, const QString &why) = 0;
    // Incoming encrypted connection: which torrent has SHA1("req2", info-hash) == req2?
    virtual QByteArray mseInfoHash(const QByteArray &req2) { Q_UNUSED(req2); return QByteArray(); }
};

class PeerConnection : public QObject
{
    Q_OBJECT
public:
    enum State { Connecting, Handshaking, Active, Closed };
    // Our extension message ids (what peers must use when sending to us).
    enum { ExtMetadata = 1, ExtPex = 2 };
    // Protocol encryption policy (MSE/PE).
    enum Encryption { EncOff = 0, EncPrefer = 1, EncRequire = 2 };

    // Outgoing: socket == 0, call connectToPeer(). Incoming: an accepted socket.
    PeerConnection(const PeerAddr &addr, QTcpSocket *socket, QObject *parent = 0);
    ~PeerConnection();

    void setHandler(PeerHandler *h) { m_handler = h; }
    void connectToPeer(int timeoutMs = 10000);
    // Outgoing: run the MSE handshake for this torrent before the BitTorrent one.
    void setMseOutgoing(const QByteArray &infoHash) { m_skey = infoHash; }
    // Incoming: what to accept (EncOff: plaintext only, EncRequire: encrypted only).
    void setIncomingPolicy(int enc) { m_policy = enc; }
    void sendHandshake(const QByteArray &infoHash, const QByteArray &peerId);
    void close(const QString &why);

    // ---- messages ----
    void sendKeepAlive();
    void sendChoke(bool choke);
    void sendInterested(bool interested);
    void sendHave(int piece);
    void sendBitfield(const QBitArray &have);
    void sendRequest(const BlockRequest &r);
    void sendCancel(const BlockRequest &r);
    void sendPiece(int piece, int offset, const QByteArray &data);
    void sendExtHandshake(const QVariantMap &m);
    void sendExtended(int remoteId, const QByteArray &payload);
    void sendPort(quint16 port);

    // ---- state ----
    State state() const { return m_state; }
    bool incoming() const { return m_incoming; }
    PeerAddr addr() const { return m_addr; }
    QByteArray infoHash() const { return m_infoHash; }      // from the remote handshake
    QByteArray remoteId() const { return m_remoteId; }
    QString client() const;
    bool supportsExtensions() const { return m_extProto; }
    bool encrypted() const { return m_encrypted; }
    bool mseTried() const { return m_mseTried; }      // we started an MSE handshake
    bool tcpConnected() const { return m_tcpUp; }
    bool supportsDht() const { return m_dht; }
    int extId(const char *name) const { return m_extIds.value(QLatin1String(name), 0); }
    int metadataSize() const { return m_metadataSize; }
    quint16 listenPort() const { return m_listenPort; }

    QBitArray &have() { return m_have; }
    int haveCount() const { return m_haveCount; }
    void setHaveCount(int n) { m_haveCount = n; }
    bool isSeed() const { return m_have.size() > 0 && m_haveCount == m_have.size(); }

    bool amChoking, amInterested, peerChoking, peerInterested;
    QList<BlockRequest> requests;       // ours, waiting for data
    QList<BlockRequest> peerRequests;   // theirs, waiting to be served
    int maxRequests;                    // pipeline depth (from reqq / adaptive)
    qint64 lastPieceTime;               // ms
    qint64 connectedAt;                 // ms
    qint64 lastOptimistic;
    int hashFailures;
    bool snubbed;
    QString flags() const;              // like uTorrent's peer flags column

    // ---- transfer accounting ----
    qint64 downloaded() const { return m_down; }
    qint64 uploaded() const { return m_up; }
    double downRate() const { return m_downRate; }
    double upRate() const { return m_upRate; }
    void tickRates(double seconds);
    qint64 pendingWrite() const;

private slots:
    void onConnected();
    void onReadyRead();
    void onDisconnected();
    void onError();
    void onIdle();

private:
    void write(const QByteArray &b);
    void sendMessage(char id, const QByteArray &payload = QByteArray());
    bool processMessage(const char *p, int len);
    bool mseStep();          // advances the MSE handshake; false if the connection closed
    void writeRaw(const QByteArray &b);

    PeerHandler *m_handler;
    QTcpSocket *m_sock;
    QTimer *m_timer;
    QTimer *m_readContinuation;
    bool m_remoteClosed;
    PeerAddr m_addr;
    State m_state;
    bool m_incoming;
    bool m_sentHandshake;
    bool m_extProto, m_dht;
    QByteArray m_buf;
    QByteArray m_infoHash, m_remoteId;
    QString m_clientName;
    QMap<QString, int> m_extIds;
    int m_metadataSize;
    quint16 m_listenPort;
    QBitArray m_have;
    int m_haveCount;
    qint64 m_down, m_up, m_downTick, m_upTick;
    double m_downRate, m_upRate;
    qint64 m_lastRecv, m_lastSend;

    // ---- MSE ----
    enum MseState { MseNone, MseInitWaitY, MseInitWaitVC, MseInitWaitPadD,
                    MseRespWaitY, MseRespWaitReq1, MseRespWaitProvide, MseDone };
    MseState m_mse;
    int m_policy;
    bool m_plain;            // incoming: decided on a plaintext handshake
    bool m_mseTried, m_encrypted, m_tcpUp;
    QByteArray m_skey, m_dhPriv, m_secret, m_sync;
    Rc4 m_in, m_out;
};

#endif
