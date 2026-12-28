// The engine: all torrents, the listen socket, DHT, rate limits, settings
// and resume files. UI-agnostic (the CLI test tool uses it directly).
#ifndef SESSION_H
#define SESSION_H

#include <QObject>
#include <QList>
#include <QStringList>
#include "peeraddr.h"

class QTcpServer;
class QTimer;
class Torrent;
class Upnp;
class Dht;
class PeerConnection;
class HttpRequest;
class IncomingHandler;

struct SessionSettings {
    QString downloadDir;
    quint16 port;            // 0 = pick a random high port once and keep it
    int maxPeersPerTorrent;
    int maxActiveDownloads;  // others queue (0 = no limit)
    int uploadSlots;
    int downloadLimitKiB;    // 0 = unlimited
    int uploadLimitKiB;
    bool dht;
    bool pex;
    double seedRatio;        // stop seeding at this ratio (0 = never)
    bool verifyTls;
    int encryption;          // PeerConnection::EncOff / EncPrefer / EncRequire
    bool upnp;               // map the listening port on the router (UPnP IGD)
    SessionSettings() : port(0), maxPeersPerTorrent(40), maxActiveDownloads(3), uploadSlots(4),
                        downloadLimitKiB(0), uploadLimitKiB(0), dht(true), pex(true), seedRatio(0), verifyTls(true),
                        encryption(1), upnp(true) {}
};

class Session : public QObject
{
    Q_OBJECT
public:
    // `dataDir` holds resume files, DHT state and the session's settings.
    explicit Session(const QString &dataDir, QObject *parent = 0);
    ~Session();

    SessionSettings settings() const { return m_settings; }
    void setSettings(const SessionSettings &s);   // applies and saves
    void loadSettings();

    void start();            // listen, DHT, load saved torrents
    void shutdown();         // save resume data, send "stopped"

    // Adding. Errors come back in *error; duplicates return the existing torrent.
    Torrent *addTorrentFile(const QByteArray &data, QString *error, bool paused = false);
    Torrent *addMagnet(const QString &uri, QString *error, bool paused = false);
    void addFromUrl(const QString &url);   // http(s) .torrent; reports via torrentAdded/addFailed
    // Accepts a magnet link, an http(s) URL or a local .torrent path.
    Q_INVOKABLE void add(const QString &text);
    void remove(Torrent *t, bool deleteFiles);
    void resume(Torrent *t);   // start now, or queue behind maxActiveDownloads
    void pause(Torrent *t);

    QList<Torrent *> torrents() const { return m_torrents; }
    Torrent *find(const QByteArray &infoHash) const;
    Torrent *findHex(const QString &hex) const;

    // ---- used by Torrent ----
    QByteArray peerId() const { return m_peerId; }
    quint16 listenPort() const { return m_port; }
    bool isListening() const;
    int maxPeers() const { return m_settings.maxPeersPerTorrent; }
    int uploadSlots() const { return m_settings.uploadSlots; }
    bool pexEnabled() const { return m_settings.pex; }
    bool dhtEnabled() const { return m_settings.dht; }
    double seedRatio() const { return m_settings.seedRatio; }
    bool takeDownload(int bytes);
    void refundDownload(int bytes);
    bool takeUpload(int bytes);
    void dhtAddNode(const QHostAddress &ip, quint16 port);
    Dht *dht() const { return m_dht; }
    void saveResume(Torrent *t);
    QString dataDir() const { return m_dataDir; }

    // Totals for the UI
    double downRate() const;
    double upRate() const;
    int dhtNodes() const;
    QString statusLine() const;
    QString upnpStatus() const;     // "Port 6881 open on 1.2.3.4", "No UPnP router found", …

signals:
    void torrentAdded(Torrent *t);
    void torrentRemoved(const QString &hashHex);
    void addFailed(const QString &error);
    void torrentFinished(Torrent *t);
    void message(const QString &text);
    void upnpChanged();

private slots:
    void onNewConnection();
    void tick();
    void pump();
    void urlFetched(HttpRequest *r);
    void dhtPeers(const QByteArray &infoHash, const QList<PeerAddr> &peers);
    void torrentWantsDht();
    void onTorrentFinished();
    void onMetadata();

private:
    friend class IncomingHandler;
    void incomingHandshake(PeerConnection *p);
    QByteArray mseInfoHash(const QByteArray &req2) const;
    void listen();
    void updateUpnp();
    Torrent *setupTorrent(Torrent *t, bool paused);
    void loadAll();
    void scheduleQueue();
    QString resumePath(Torrent *t, const char *ext) const;

    QString m_dataDir;
    SessionSettings m_settings;
    QByteArray m_peerId;
    quint16 m_port;
    QTcpServer *m_server;
    IncomingHandler *m_incoming;
    QList<PeerConnection *> m_pending;   // incoming, before their handshake
    QList<Torrent *> m_torrents;
    Dht *m_dht;
    Upnp *m_upnp;
    QTimer *m_tick;
    QTimer *m_pump;
    double m_dlBudget, m_ulBudget;
    int m_ticks;
    bool m_started;
};

#endif
