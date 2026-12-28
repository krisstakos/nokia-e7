// One torrent: metadata (from a .torrent or fetched over ut_metadata for a
// magnet), the piece picker, peers, trackers, storage and resume data.
#ifndef TORRENT_H
#define TORRENT_H

#include <QObject>
#include <QPointer>
#include <QBitArray>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QStringList>
#include <QVector>
#include <QVariantMap>
#include "metainfo.h"
#include "peerconnection.h"
#include "storage.h"
#include "tracker.h"

class Session;
class QTimer;

class Torrent : public QObject, public PeerHandler
{
    Q_OBJECT
public:
    enum State { Stopped, FetchingMetadata, Checking, Downloading, Seeding, Error };
    static const int BlockSize = 16384;

    Torrent(Session *session, QObject *parent = 0);
    ~Torrent();

    // Set up from a .torrent or magnet; then start()/stop().
    bool initFromMeta(const MetaInfo &meta, const QString &saveDir);
    void initFromMagnet(const MagnetLink &m, const QString &saveDir);
    void loadResume(const QVariantMap &r);   // before start()
    QVariantMap resumeData() const;
    void start();
    void stop();
    void forceRecheck();
    void forceAnnounce();
    bool removeData();

    // ---- read-only state for the UI ----
    QByteArray infoHash() const { return m_infoHash; }
    QString hashHex() const { return QString::fromLatin1(m_infoHash.toHex()); }
    QString name() const;
    State state() const { return m_state; }
    QString stateText() const;
    QString errorText() const { return m_error; }
    bool hasMetadata() const { return m_hasMeta; }
    bool isPaused() const { return m_paused; }
    bool isQueued() const { return m_queued; }
    void setQueued(bool q) { m_queued = q; m_dirty = true; emit changed(); }
    bool isComplete() const { return m_hasMeta && allWantedDone(); }
    const MetaInfo &meta() const { return m_meta; }
    QString saveDir() const { return m_saveDir; }
    qint64 totalWanted() const;          // bytes of wanted pieces
    qint64 doneWanted() const;           // bytes we have of those
    qint64 totalSize() const { return m_hasMeta ? m_meta.totalLength : 0; }
    qint64 haveBytes() const;
    double progress() const;             // 0..1 of wanted, or check progress while checking
    double downRate() const { return m_downRate; }
    double upRate() const { return m_upRate; }
    qint64 downloadedTotal() const { return m_downloaded + m_prevDownloaded; }
    qint64 uploadedTotal() const { return m_uploaded + m_prevUploaded; }
    double ratio() const;
    int etaSeconds() const;              // -1 = unknown
    int connectedPeers() const;
    int connectedSeeds() const;
    int knownPeers() const { return m_known.size(); }
    int swarmSeeds() const;              // from trackers, -1 unknown
    int swarmLeechers() const;
    bool sequential() const { return m_sequential; }
    void setSequential(bool on) { m_sequential = on; m_dirty = true; }
    qint64 addedTime() const { return m_added; }
    qint64 completedTime() const { return m_completedAt; }
    double metadataProgress() const;

    QVariantList filesInfo() const;      // [{index, path, size, done, wanted}]
    void setFileWanted(int index, bool wanted);
    void setAllFilesWanted(bool wanted);
    QVariantList trackersInfo() const;   // [{url, status, message, seeds, peers, next}]
    QVariantList peersInfo() const;      // [{addr, client, progress, down, up, flags}]
    void addTracker(const QString &url);
    QString magnetUri() const;

    // From the session
    void addPeers(const QList<PeerAddr> &peers, char source);
    bool acceptIncoming(PeerConnection *p);
    void tick();                         // once a second
    void pump();                         // 4x a second: requests and uploads within the rate budget
    bool dirty() const { return m_dirty; }
    void clearDirty() { m_dirty = false; }

    // ---- PeerHandler ----
    void peerHandshake(PeerConnection *p);
    void peerExtHandshake(PeerConnection *p, const QVariantMap &m);
    void peerChoke(PeerConnection *p, bool choked);
    void peerInterested(PeerConnection *p, bool interested);
    void peerHave(PeerConnection *p, int piece);
    void peerBitfield(PeerConnection *p);
    void peerRequest(PeerConnection *p, const BlockRequest &r);
    void peerCancel(PeerConnection *p, const BlockRequest &r);
    void peerPiece(PeerConnection *p, int piece, int offset, const QByteArray &data);
    void peerExtended(PeerConnection *p, int id, const QByteArray &payload);
    void peerDhtPort(PeerConnection *p, quint16 port);
    void peerClosed(PeerConnection *p, const QString &why);

signals:
    void changed();                      // state/name/metadata changed (rates: poll)
    void finished();                     // all wanted pieces downloaded
    void metadataReceived();
    void dhtAnnounceRequested();         // the session runs the DHT lookup

private slots:
    void checkStep();
    void sendHellos();
    void trackerAnnounced(Tracker *t);
    void trackerPeers(const QList<PeerAddr> &peers);

private:
    void sendOpening(PeerConnection *p);
    QList<QPointer<PeerConnection> > m_hello;   // incoming: opening messages not sent yet

    struct Partial {
        int numBlocks;
        int received;
        QVector<quint8> blocks;   // 0 free, 1 requested, 2 received
        QSet<QString> sources;    // peers that sent blocks (for hash-fail bans)
    };
    struct Known {
        PeerAddr addr;
        char source;              // 'T' tracker, 'D' DHT, 'X' PEX, 'I' incoming, 'M' magnet
        int fails;
        qint64 lastAttempt;
        bool connected;
        bool banned;
        bool plainOnly;           // MSE was refused: connect in plaintext
        bool seed;                // had everything last time: useless while we seed
    };

    void setState(State s);
    void fail(const QString &why);
    void setupMeta();
    void rebuildWanted();
    void recountWantedBytes();
    void markPieceVerified(int piece);
    void rebuildAvailability();
    void startDownloading();
    void connectPeers();
    void announceAll(const QString &event, bool force);
    AnnounceParams announceParams(const QString &event) const;
    void sendExtHandshake(PeerConnection *p);
    void initPeerBitfield(PeerConnection *p);
    void updateInterest(PeerConnection *p);
    void fillRequests(PeerConnection *p);
    bool pickBlock(PeerConnection *p, BlockRequest *r);
    void returnRequests(PeerConnection *p);
    void pieceComplete(int piece);
    void serveUploads(PeerConnection *p);
    void chokeRound();
    void requestMetadata(PeerConnection *p);
    void handleMetadataMsg(PeerConnection *p, const QByteArray &payload);
    void handlePex(PeerConnection *p, const QByteArray &payload);
    void sendPex();
    bool allWantedDone() const;
    bool pieceOnDisk(int piece) const;
    void afterHandshake(PeerConnection *p);
    bool hasUnstartedPiece() const;
    void checkSeedLimit();

    Session *m_session;
    QByteArray m_infoHash;
    QString m_magnetName;
    QStringList m_magnetTrackers;
    MetaInfo m_meta;
    bool m_hasMeta;
    Storage m_storage;
    QString m_saveDir;
    State m_state;
    bool m_paused;
    bool m_queued;
    QString m_error;
    bool m_dirty;
    bool m_sequential;
    bool m_completedAnnounced;
    bool m_startedSent;

    QBitArray m_have;
    int m_haveCount;
    QBitArray m_wantedPieces;
    qint64 m_totalWantedBytes;
    qint64 m_doneWantedBytes;
    QVector<int> m_filePrio;     // 0 skip, 1 normal
    QVector<int> m_avail;
    QMap<int, Partial> m_partials;
    bool m_endgame;

    QList<PeerConnection *> m_peers;
    QHash<QString, Known> m_known;
    QHash<PeerConnection *, QSet<QString> > m_pexSent;
    QList<Tracker *> m_trackers;
    quint32 m_trackerKey;

    // checking
    QTimer *m_checkTimer;
    int m_checkPos;
    QVector<qint64> m_checkSizes;
    QBitArray m_resumeHave;
    bool m_trustResume;

    // metadata (magnet)
    QByteArray m_metaBuf;
    int m_metaSize;
    QVector<qint64> m_metaReq;   // per 16 KiB piece: 0 missing, -1 have, else request time
    QVector<quint8> m_metaGot;

    // stats
    qint64 m_downloaded, m_uploaded, m_prevDownloaded, m_prevUploaded, m_wasted;
    qint64 m_lastDown, m_lastUp;
    double m_downRate, m_upRate;
    qint64 m_added, m_completedAt;
    int m_ticks;
    qint64 m_lastDht;
    PeerConnection *m_optimistic;
};

#endif
