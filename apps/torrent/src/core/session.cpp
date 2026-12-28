#include "session.h"
#include "mse.h"
#include "upnp.h"
#include "bencode.h"
#include "dht.h"
#include "httpclient.h"
#include "torrent.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QRegExp>
#include <QUrl>

// Holds incoming connections until their handshake says which torrent they want.
class IncomingHandler : public PeerHandler
{
public:
    explicit IncomingHandler(Session *s) : m_s(s) {}
    void peerHandshake(PeerConnection *p) { m_s->incomingHandshake(p); }
    void peerExtHandshake(PeerConnection *, const QVariantMap &) {}
    void peerChoke(PeerConnection *, bool) {}
    void peerInterested(PeerConnection *, bool) {}
    void peerHave(PeerConnection *, int) {}
    void peerBitfield(PeerConnection *) {}
    void peerRequest(PeerConnection *, const BlockRequest &) {}
    void peerCancel(PeerConnection *, const BlockRequest &) {}
    void peerPiece(PeerConnection *, int, int, const QByteArray &) {}
    void peerExtended(PeerConnection *, int, const QByteArray &) {}
    void peerDhtPort(PeerConnection *, quint16) {}
    QByteArray mseInfoHash(const QByteArray &req2) { return m_s->mseInfoHash(req2); }
    void peerClosed(PeerConnection *p, const QString &)
    {
        m_s->m_pending.removeAll(p);
        p->deleteLater();
    }
private:
    Session *m_s;
};

static QString writeFileAtomic(const QString &path, const QByteArray &data)
{
    QString tmp = path + ".tmp";
    QFile f(tmp);
    if (!f.open(QIODevice::WriteOnly)) return f.errorString();
    if (f.write(data) != data.size()) { QString e = f.errorString(); f.close(); QFile::remove(tmp); return e; }
    f.close();
    QFile::remove(path);
    if (!QFile::rename(tmp, path)) return "rename failed";
    return QString();
}

Session::Session(const QString &dataDir, QObject *parent)
    : QObject(parent), m_dataDir(dataDir), m_port(0), m_server(0), m_incoming(new IncomingHandler(this)),
      m_dht(0), m_upnp(0), m_tick(new QTimer(this)), m_pump(new QTimer(this)), m_dlBudget(0), m_ulBudget(0), m_ticks(0), m_started(false)
{
    qsrand(uint(QDateTime::currentMSecsSinceEpoch() & 0xffffffff) ^ uint(quintptr(this)));
    QDir().mkpath(m_dataDir + "/torrents");
    m_peerId = "-E70200-";
    static const char alnum[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    while (m_peerId.size() < 20) m_peerId += alnum[qrand() % 62];
    connect(m_tick, SIGNAL(timeout()), this, SLOT(tick()));
    connect(m_pump, SIGNAL(timeout()), this, SLOT(pump()));
    loadSettings();
}

Session::~Session()
{
    foreach (PeerConnection *p, m_pending) { p->setHandler(0); delete p; }
    delete m_incoming;
}

// ---- settings ----------------------------------------------------------------------------
void Session::loadSettings()
{
    QSettings s(m_dataDir + "/settings.ini", QSettings::IniFormat);
    SessionSettings d;
#ifdef Q_OS_SYMBIAN
    d.downloadDir = QDir("E:/").exists() ? "E:/Torrents" : "C:/Data/Torrents";
#else
    d.downloadDir = QDir::homePath() + "/Downloads/E7Torrent";
#endif
    m_settings.downloadDir = s.value("downloadDir", d.downloadDir).toString();
    m_settings.port = quint16(s.value("port", 0).toUInt());
    if (!m_settings.port) {
        m_settings.port = quint16(20000 + qrand() % 40000);
        s.setValue("port", m_settings.port);
    }
    m_settings.maxPeersPerTorrent = s.value("maxPeers", d.maxPeersPerTorrent).toInt();
    m_settings.maxActiveDownloads = s.value("maxActive", d.maxActiveDownloads).toInt();
    m_settings.uploadSlots = s.value("uploadSlots", d.uploadSlots).toInt();
    m_settings.downloadLimitKiB = s.value("dlLimit", 0).toInt();
    m_settings.uploadLimitKiB = s.value("ulLimit", 0).toInt();
    m_settings.dht = s.value("dht", true).toBool();
    m_settings.pex = s.value("pex", true).toBool();
    m_settings.seedRatio = s.value("seedRatio", 0.0).toDouble();
    m_settings.verifyTls = s.value("verifyTls", true).toBool();
    m_settings.encryption = qBound(0, s.value("encryption", d.encryption).toInt(), 2);
    m_settings.upnp = s.value("upnp", d.upnp).toBool();
    HttpRequest::setVerifyPeer(m_settings.verifyTls);
}

void Session::setSettings(const SessionSettings &ns)
{
    SessionSettings old = m_settings;
    m_settings = ns;
    if (m_settings.uploadSlots < 1) m_settings.uploadSlots = 1;
    if (m_settings.maxPeersPerTorrent < 5) m_settings.maxPeersPerTorrent = 5;
    QSettings s(m_dataDir + "/settings.ini", QSettings::IniFormat);
    s.setValue("downloadDir", m_settings.downloadDir);
    s.setValue("port", m_settings.port);
    s.setValue("maxPeers", m_settings.maxPeersPerTorrent);
    s.setValue("maxActive", m_settings.maxActiveDownloads);
    s.setValue("uploadSlots", m_settings.uploadSlots);
    s.setValue("dlLimit", m_settings.downloadLimitKiB);
    s.setValue("ulLimit", m_settings.uploadLimitKiB);
    s.setValue("dht", m_settings.dht);
    s.setValue("pex", m_settings.pex);
    s.setValue("seedRatio", m_settings.seedRatio);
    s.setValue("verifyTls", m_settings.verifyTls);
    s.setValue("encryption", m_settings.encryption);
    s.setValue("upnp", m_settings.upnp);
    HttpRequest::setVerifyPeer(m_settings.verifyTls);
    if (!m_started) return;
    if (old.port != m_settings.port) listen();
    else if (old.upnp != m_settings.upnp) updateUpnp();
    if (old.dht != m_settings.dht || old.port != m_settings.port) {
        if (m_settings.dht) {
            if (!m_dht) {
                m_dht = new Dht(this);
                connect(m_dht, SIGNAL(peersFound(QByteArray,QList<PeerAddr>)), this, SLOT(dhtPeers(QByteArray,QList<PeerAddr>)));
                QFile f(m_dataDir + "/dht.dat");
                if (f.open(QIODevice::ReadOnly)) m_dht->loadState(f.readAll());
            }
            m_dht->start(m_port);
        } else if (m_dht) {
            writeFileAtomic(m_dataDir + "/dht.dat", m_dht->saveState());
            m_dht->stop();
        }
    }
    scheduleQueue();
}

// ---- lifecycle ---------------------------------------------------------------------------
void Session::listen()
{
    if (m_server) { m_server->close(); delete m_server; m_server = 0; }
    m_server = new QTcpServer(this);
    connect(m_server, SIGNAL(newConnection()), this, SLOT(onNewConnection()));
    m_port = m_settings.port;
    if (!m_server->listen(QHostAddress::Any, m_port)) {
        // Taken: try a few others, keep the first that works.
        for (int i = 0; i < 10; ++i) {
            quint16 p = quint16(20000 + qrand() % 40000);
            if (m_server->listen(QHostAddress::Any, p)) { m_port = p; m_settings.port = p; break; }
        }
    }
    if (!m_server->isListening()) emit message(tr("Cannot accept incoming connections: %1").arg(m_server->errorString()));
    updateUpnp();
}

void Session::updateUpnp()
{
    bool want = m_started && m_settings.upnp && isListening();
    if (!want) {
        if (m_upnp) m_upnp->stop();
        return;
    }
    if (!m_upnp) {
        m_upnp = new Upnp(this);
        connect(m_upnp, SIGNAL(changed()), this, SIGNAL(upnpChanged()));
    }
    m_upnp->start(m_port);
}

QString Session::upnpStatus() const
{
    if (!m_settings.upnp) return tr("Off");
    return m_upnp ? m_upnp->status() : tr("Waiting for the network");
}

bool Session::isListening() const { return m_server && m_server->isListening(); }

void Session::start()
{
    if (m_started) return;
    m_started = true;
    listen();
    if (m_settings.dht) {
        m_dht = new Dht(this);
        connect(m_dht, SIGNAL(peersFound(QByteArray,QList<PeerAddr>)), this, SLOT(dhtPeers(QByteArray,QList<PeerAddr>)));
        QFile f(m_dataDir + "/dht.dat");
        if (f.open(QIODevice::ReadOnly)) m_dht->loadState(f.readAll());
        if (!m_dht->start(m_port)) emit message(tr("DHT could not open UDP port %1").arg(m_port));
    }
    loadAll();
    m_tick->start(1000);
    m_pump->start(250);
}

void Session::shutdown()
{
    if (!m_started) return;
    m_tick->stop();
    m_pump->stop();
    foreach (Torrent *t, m_torrents) {
        bool wasPaused = t->isPaused();
        saveResume(t);   // keeps the user's paused state
        if (!wasPaused) t->stop();
    }
    if (m_dht) writeFileAtomic(m_dataDir + "/dht.dat", m_dht->saveState());
    if (m_upnp) m_upnp->stop(1500);   // remove the port forward; the lease expires anyway
    m_started = false;
}

QString Session::resumePath(Torrent *t, const char *ext) const
{
    return m_dataDir + "/torrents/" + t->hashHex() + "." + QString::fromLatin1(ext);
}

void Session::saveResume(Torrent *t)
{
    if (t->hasMetadata() && !QFile::exists(resumePath(t, "torrent")))
        writeFileAtomic(resumePath(t, "torrent"), t->meta().toTorrentFile());
    if (!t->hasMetadata()) {
        QFile f(resumePath(t, "magnet"));
        if (f.open(QIODevice::WriteOnly)) f.write(t->magnetUri().toUtf8());
    }
    writeFileAtomic(resumePath(t, "resume"), Bencode::encode(t->resumeData()));
    t->clearDirty();
}

void Session::loadAll()
{
    QDir d(m_dataDir + "/torrents");
    QStringList seen;
    QFileInfoList entries = d.entryInfoList(QStringList() << "*.torrent" << "*.magnet", QDir::Files, QDir::Time | QDir::Reversed);
    foreach (const QFileInfo &fi, entries) {
        QString hex = fi.baseName();
        if (seen.contains(hex)) continue;
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly)) continue;
        QByteArray data = f.readAll();
        QVariantMap resume;
        QFile rf(d.filePath(hex + ".resume"));
        if (rf.open(QIODevice::ReadOnly)) {
            QVariant v;
            if (Bencode::decode(rf.readAll(), &v) && v.type() == QVariant::Map) resume = v.toMap();
        }
        QString saveDir = QString::fromUtf8(Bencode::bytes(resume, "save_path"));
        if (saveDir.isEmpty()) saveDir = m_settings.downloadDir;
        Torrent *t = new Torrent(this, this);
        if (fi.suffix() == "torrent") {
            MetaInfo mi;
            QString err;
            if (!mi.parseTorrent(data, &err)) { delete t; continue; }
            t->initFromMeta(mi, saveDir);
        } else {
            if (QFile::exists(d.filePath(hex + ".torrent"))) { delete t; continue; }   // metadata arrived later
            MagnetLink ml;
            if (!MagnetLink::parse(QString::fromUtf8(data), &ml, 0)) { delete t; continue; }
            t->initFromMagnet(ml, saveDir);
        }
        seen << hex;
        t->loadResume(resume);
        bool paused = t->isPaused();
        setupTorrent(t, true);
        if (!paused) t->setQueued(true);
    }
    scheduleQueue();
}

Torrent *Session::setupTorrent(Torrent *t, bool paused)
{
    m_torrents << t;
    connect(t, SIGNAL(dhtAnnounceRequested()), this, SLOT(torrentWantsDht()));
    connect(t, SIGNAL(finished()), this, SLOT(onTorrentFinished()));
    connect(t, SIGNAL(metadataReceived()), this, SLOT(onMetadata()));
    emit torrentAdded(t);
    if (!paused) t->setQueued(true);   // scheduleQueue() starts it when there's room
    saveResume(t);
    return t;
}

// ---- adding ------------------------------------------------------------------------------
Torrent *Session::find(const QByteArray &infoHash) const
{
    foreach (Torrent *t, m_torrents) if (t->infoHash() == infoHash) return t;
    return 0;
}

Torrent *Session::findHex(const QString &hex) const
{
    return find(QByteArray::fromHex(hex.toLatin1()));
}

Torrent *Session::addTorrentFile(const QByteArray &data, QString *error, bool paused)
{
    MetaInfo mi;
    if (!mi.parseTorrent(data, error)) return 0;
    if (Torrent *e = find(mi.infoHash)) {
        if (error) *error = tr("Already in the list: %1").arg(e->name());
        return e;
    }
    Torrent *t = new Torrent(this, this);
    t->initFromMeta(mi, m_settings.downloadDir);
    writeFileAtomic(m_dataDir + "/torrents/" + mi.infoHashHex() + ".torrent", data);
    setupTorrent(t, paused);
    scheduleQueue();
    return t;
}

Torrent *Session::addMagnet(const QString &uri, QString *error, bool paused)
{
    MagnetLink ml;
    if (!MagnetLink::parse(uri, &ml, error)) return 0;
    if (Torrent *e = find(ml.infoHash)) {
        foreach (const QString &u, ml.trackers) e->addTracker(u);
        if (error) *error = tr("Already in the list: %1").arg(e->name());
        return e;
    }
    Torrent *t = new Torrent(this, this);
    t->initFromMagnet(ml, m_settings.downloadDir);
    setupTorrent(t, paused);
    scheduleQueue();
    return t;
}

void Session::addFromUrl(const QString &url)
{
    HttpRequest *r = new HttpRequest(this);
    connect(r, SIGNAL(finished(HttpRequest*)), this, SLOT(urlFetched(HttpRequest*)));
    r->get(url.trimmed().toUtf8(), 60000);
    emit message(tr("Downloading .torrent…"));
}

void Session::urlFetched(HttpRequest *r)
{
    r->deleteLater();
    if (r->status() != 200) {
        emit addFailed(r->status() ? tr("Server answered HTTP %1").arg(r->status()) : r->error());
        return;
    }
    QString err;
    Torrent *t = addTorrentFile(r->body(), &err);
    if (!t || !err.isEmpty()) emit addFailed(err);
}

void Session::add(const QString &textIn)
{
    QString text = textIn.trimmed();
    QString err;
    if (text.startsWith("magnet:", Qt::CaseInsensitive)) {
        Torrent *t = addMagnet(text, &err);
        if (!t || !err.isEmpty()) emit addFailed(err);
    } else if (text.startsWith("http://", Qt::CaseInsensitive) || text.startsWith("https://", Qt::CaseInsensitive)) {
        addFromUrl(text);
    } else if (QRegExp("^[0-9a-fA-F]{40}$").exactMatch(text)) {
        Torrent *t = addMagnet("magnet:?xt=urn:btih:" + text, &err);
        if (!t || !err.isEmpty()) emit addFailed(err);
    } else {
        QString path = text.startsWith("file://") ? QUrl(text).toLocalFile() : text;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            emit addFailed(tr("Not a magnet link, URL or .torrent file"));
            return;
        }
        if (f.size() > 20 * 1024 * 1024) { emit addFailed(tr("File too large for a .torrent")); return; }
        Torrent *t = addTorrentFile(f.readAll(), &err);
        if (!t || !err.isEmpty()) emit addFailed(err);
    }
}

void Session::remove(Torrent *t, bool deleteFiles)
{
    if (!m_torrents.contains(t)) return;
    t->stop();
    if (deleteFiles) t->removeData();
    QString hex = t->hashHex();
    QFile::remove(resumePath(t, "torrent"));
    QFile::remove(resumePath(t, "resume"));
    QFile::remove(resumePath(t, "magnet"));
    m_torrents.removeAll(t);
    emit torrentRemoved(hex);
    t->deleteLater();
    scheduleQueue();
}

// ---- incoming ----------------------------------------------------------------------------
void Session::onNewConnection()
{
    while (m_server->hasPendingConnections()) {
        QTcpSocket *s = m_server->nextPendingConnection();
        if (m_pending.size() > 20) { s->abort(); s->deleteLater(); continue; }
        PeerConnection *p = new PeerConnection(PeerAddr(s->peerAddress(), s->peerPort()), s, this);
        p->setIncomingPolicy(m_settings.encryption);
        p->setHandler(m_incoming);
        m_pending << p;
    }
}

void Session::incomingHandshake(PeerConnection *p)
{
    m_pending.removeAll(p);
    Torrent *t = find(p->infoHash());
    if (!t || !t->acceptIncoming(p)) {
        p->setHandler(0);
        p->close(QString());
        p->deleteLater();
    }
}

QByteArray Session::mseInfoHash(const QByteArray &req2) const
{
    foreach (Torrent *t, m_torrents)
        if (Mse::sha1("req2", t->infoHash()) == req2) return t->infoHash();
    return QByteArray();
}

// ---- rate limits -------------------------------------------------------------------------
bool Session::takeDownload(int bytes)
{
    if (m_settings.downloadLimitKiB <= 0) return true;
    if (m_dlBudget < bytes) return false;
    m_dlBudget -= bytes;
    return true;
}

void Session::refundDownload(int bytes)
{
    if (m_settings.downloadLimitKiB > 0) m_dlBudget += bytes;
}

bool Session::takeUpload(int bytes)
{
    if (m_settings.uploadLimitKiB <= 0) return true;
    if (m_ulBudget < bytes) return false;
    m_ulBudget -= bytes;
    return true;
}

void Session::pump()
{
    // Refill a quarter second's worth; allow bursts of up to one second.
    double dl = m_settings.downloadLimitKiB * 1024.0, ul = m_settings.uploadLimitKiB * 1024.0;
    m_dlBudget = qMin(m_dlBudget + dl / 4, qMax(dl, 16384.0));
    m_ulBudget = qMin(m_ulBudget + ul / 4, qMax(ul, 16384.0));
    foreach (Torrent *t, m_torrents) t->pump();
}

void Session::tick()
{
    ++m_ticks;
    foreach (Torrent *t, m_torrents) {
        t->tick();
        if (t->dirty() && m_ticks % 30 == 0) saveResume(t);
    }
    if (m_dht && m_ticks % 600 == 0) writeFileAtomic(m_dataDir + "/dht.dat", m_dht->saveState());
    if (m_ticks % 5 == 0) scheduleQueue();
}

void Session::scheduleQueue()
{
    // Downloads beyond maxActiveDownloads wait; seeding never counts.
    if (!m_started) return;
    int limit = m_settings.maxActiveDownloads;
    int active = 0;
    foreach (Torrent *t, m_torrents) {
        Torrent::State s = t->state();
        if (s == Torrent::Downloading || s == Torrent::FetchingMetadata || s == Torrent::Checking) ++active;
    }
    foreach (Torrent *t, m_torrents) {
        if (!t->isQueued()) continue;
        if (t->isComplete()) { t->start(); continue; }   // seeding doesn't take a slot
        if (limit > 0 && active >= limit) continue;
        t->start();
        ++active;
    }
}

void Session::resume(Torrent *t)
{
    if (!t->isPaused()) return;
    t->setQueued(true);
    scheduleQueue();
    saveResume(t);
}

void Session::pause(Torrent *t)
{
    t->stop();
    t->setQueued(false);
    saveResume(t);
    scheduleQueue();
}

void Session::dhtAddNode(const QHostAddress &ip, quint16 port)
{
    if (m_dht) m_dht->addNode(ip, port);
}

void Session::torrentWantsDht()
{
    Torrent *t = qobject_cast<Torrent *>(sender());
    if (t && m_dht && m_settings.dht) m_dht->getPeers(t->infoHash(), m_port);
}

void Session::dhtPeers(const QByteArray &infoHash, const QList<PeerAddr> &peers)
{
    if (Torrent *t = find(infoHash)) t->addPeers(peers, 'D');
}

void Session::onTorrentFinished()
{
    Torrent *t = qobject_cast<Torrent *>(sender());
    if (!t) return;
    saveResume(t);
    emit torrentFinished(t);
    emit message(tr("Finished: %1").arg(t->name()));
}

void Session::onMetadata()
{
    Torrent *t = qobject_cast<Torrent *>(sender());
    if (!t) return;
    QFile::remove(resumePath(t, "magnet"));
    saveResume(t);
}

// ---- totals ------------------------------------------------------------------------------
double Session::downRate() const
{
    double r = 0;
    foreach (Torrent *t, m_torrents) r += t->downRate();
    return r;
}

double Session::upRate() const
{
    double r = 0;
    foreach (Torrent *t, m_torrents) r += t->upRate();
    return r;
}

int Session::dhtNodes() const { return m_dht && m_dht->isRunning() ? m_dht->nodeCount() : -1; }

QString Session::statusLine() const
{
    QString s = isListening() ? tr("Port %1").arg(m_port) : tr("Not listening");
    int n = dhtNodes();
    s += n >= 0 ? tr(" · DHT %n nodes", "", n) : tr(" · DHT off");
    return s;
}
