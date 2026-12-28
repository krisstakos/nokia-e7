#include "torrent.h"
#include "bencode.h"
#include "session.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QTimer>
#include <QUrl>
#include <limits.h>

static const int kMetaPiece = 16384;
static qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
static QByteArray sha1(const QByteArray &d) { return QCryptographicHash::hash(d, QCryptographicHash::Sha1); }

Torrent::Torrent(Session *session, QObject *parent)
    : QObject(parent), m_session(session), m_hasMeta(false), m_state(Stopped), m_paused(true), m_queued(false), m_dirty(true),
      m_sequential(false), m_completedAnnounced(false), m_startedSent(false), m_haveCount(0),
      m_totalWantedBytes(0), m_doneWantedBytes(0), m_endgame(false),
      m_trackerKey(quint32(qrand()) ^ (quint32(qrand()) << 15)), m_checkTimer(new QTimer(this)), m_checkPos(0),
      m_trustResume(false), m_metaSize(0), m_downloaded(0), m_uploaded(0), m_prevDownloaded(0), m_prevUploaded(0),
      m_wasted(0), m_lastDown(0), m_lastUp(0), m_downRate(0), m_upRate(0), m_added(nowMs() / 1000), m_completedAt(0),
      m_ticks(0), m_lastDht(0), m_optimistic(0)
{
    m_checkTimer->setInterval(5);
    connect(m_checkTimer, SIGNAL(timeout()), this, SLOT(checkStep()));
}

Torrent::~Torrent()
{
    foreach (PeerConnection *p, m_peers) { p->setHandler(0); delete p; }
    m_peers.clear();
}

// ---- setup -------------------------------------------------------------------------------
bool Torrent::initFromMeta(const MetaInfo &meta, const QString &saveDir)
{
    m_meta = meta;
    m_infoHash = meta.infoHash;
    m_hasMeta = true;
    m_saveDir = saveDir;
    for (int tier = 0; tier < meta.trackers.size(); ++tier)
        foreach (const QString &u, meta.trackers.at(tier)) {
            Tracker *t = new Tracker(u, tier, this);
            connect(t, SIGNAL(announced(Tracker*)), this, SLOT(trackerAnnounced(Tracker*)));
            connect(t, SIGNAL(peersReceived(QList<PeerAddr>)), this, SLOT(trackerPeers(QList<PeerAddr>)));
            m_trackers << t;
        }
    setupMeta();
    return true;
}

void Torrent::initFromMagnet(const MagnetLink &m, const QString &saveDir)
{
    m_infoHash = m.infoHash;
    m_magnetName = m.name;
    m_saveDir = saveDir;
    foreach (const QString &u, m.trackers) addTracker(u);
    QList<PeerAddr> peers;
    foreach (const QString &hp, m.peers) {
        int c = hp.lastIndexOf(':');
        QHostAddress a;
        if (c > 0 && a.setAddress(hp.left(c))) peers << PeerAddr(a, quint16(hp.mid(c + 1).toUInt()));
    }
    addPeers(peers, 'M');
}

void Torrent::addTracker(const QString &url)
{
    QString u = url.trimmed();
    if (u.isEmpty()) return;
    foreach (Tracker *t, m_trackers) if (t->url() == u) return;
    if (!u.startsWith("http://", Qt::CaseInsensitive) && !u.startsWith("https://", Qt::CaseInsensitive)
        && !u.startsWith("udp://", Qt::CaseInsensitive)) return;
    Tracker *t = new Tracker(u, m_trackers.size(), this);
    connect(t, SIGNAL(announced(Tracker*)), this, SLOT(trackerAnnounced(Tracker*)));
    connect(t, SIGNAL(peersReceived(QList<PeerAddr>)), this, SLOT(trackerPeers(QList<PeerAddr>)));
    m_trackers << t;
    m_dirty = true;
}

void Torrent::setupMeta()
{
    m_storage.setup(&m_meta, m_saveDir);
    int n = m_meta.numPieces;
    m_have = QBitArray(n);
    m_haveCount = 0;
    if (m_filePrio.size() != m_meta.files.size()) m_filePrio = QVector<int>(m_meta.files.size(), 1);
    rebuildWanted();
    rebuildAvailability();
}

void Torrent::rebuildWanted()
{
    m_wantedPieces = QBitArray(m_meta.numPieces);
    for (int i = 0; i < m_meta.files.size(); ++i) {
        const FileEntry &f = m_meta.files.at(i);
        if (f.pad || f.length == 0 || m_filePrio.value(i, 1) <= 0) continue;
        int first = int(f.offset / m_meta.pieceLength);
        int last = int((f.offset + f.length - 1) / m_meta.pieceLength);
        for (int p = first; p <= last; ++p) m_wantedPieces.setBit(p);
    }
    recountWantedBytes();
}

void Torrent::recountWantedBytes()
{
    m_totalWantedBytes = m_doneWantedBytes = 0;
    for (int i = 0; i < m_meta.numPieces; ++i) {
        if (!m_wantedPieces.testBit(i)) continue;
        const int length = m_meta.pieceSize(i);
        m_totalWantedBytes += length;
        if (m_have.testBit(i)) m_doneWantedBytes += length;
    }
}

void Torrent::markPieceVerified(int piece)
{
    m_have.setBit(piece);
    ++m_haveCount;
    if (m_wantedPieces.testBit(piece)) m_doneWantedBytes += m_meta.pieceSize(piece);
}

void Torrent::rebuildAvailability()
{
    m_avail = QVector<int>(m_meta.numPieces, 0);
    foreach (PeerConnection *p, m_peers) {
        if (p->state() != PeerConnection::Active) continue;
        initPeerBitfield(p);
        const QBitArray &h = p->have();
        for (int i = 0; i < h.size() && i < m_avail.size(); ++i) if (h.testBit(i)) m_avail[i]++;
    }
}

void Torrent::initPeerBitfield(PeerConnection *p)
{
    if (!m_hasMeta) return;
    int n = m_meta.numPieces;
    QBitArray &h = p->have();
    if (h.size() == n) return;
    if (h.size() == 0) { h = QBitArray(n); p->setHaveCount(0); return; }
    h.resize(n);   // bitfield arrived before we had the metadata
    p->setHaveCount(h.count(true));
}

// ---- resume ------------------------------------------------------------------------------
QVariantMap Torrent::resumeData() const
{
    QVariantMap r;
    r["info_hash"] = m_infoHash;
    r["save_path"] = m_saveDir.toUtf8();
    r["paused"] = qlonglong(m_paused && !m_queued ? 1 : 0);
    r["sequential"] = qlonglong(m_sequential ? 1 : 0);
    r["added"] = m_added;
    r["completed"] = m_completedAt;
    r["uploaded"] = uploadedTotal();
    r["downloaded"] = downloadedTotal();
    if (!m_magnetName.isEmpty()) r["name"] = m_magnetName.toUtf8();
    QVariantList tr;
    foreach (Tracker *t, m_trackers) tr << t->url().toUtf8();
    r["trackers"] = tr;
    if (m_hasMeta) {
        const QBitArray &h = m_trustResume ? m_resumeHave : m_have;   // not started yet: keep what was loaded
        // Mid-check the bitfield is incomplete: leave it out so the next start rechecks.
        if (m_trustResume || m_state != Checking) {
            QByteArray b((h.size() + 7) / 8, 0);
            for (int i = 0; i < h.size(); ++i) if (h.testBit(i)) b[i / 8] = char(b.at(i / 8) | (0x80 >> (i % 8)));
            r["have"] = b;
        }
        QVariantList pr;
        foreach (int p, m_filePrio) pr << qlonglong(p);
        r["prio"] = pr;
    }
    QVariantList known;
    int n = 0;
    for (QHash<QString, Known>::const_iterator it = m_known.constBegin(); it != m_known.constEnd() && n < 100; ++it) {
        if (it->fails || it->banned || it->source == 'I') continue;
        known << compactPeer(it->addr.ip, it->addr.port);
        ++n;
    }
    r["peers"] = known;
    return r;
}

void Torrent::loadResume(const QVariantMap &r)
{
    m_paused = Bencode::integer(r, "paused") != 0;
    m_sequential = Bencode::integer(r, "sequential") != 0;
    m_added = Bencode::integer(r, "added", m_added);
    m_completedAt = Bencode::integer(r, "completed");
    m_prevUploaded = Bencode::integer(r, "uploaded");
    m_prevDownloaded = Bencode::integer(r, "downloaded");
    if (m_magnetName.isEmpty()) m_magnetName = QString::fromUtf8(Bencode::bytes(r, "name"));
    foreach (const QVariant &u, Bencode::list(r, "trackers")) addTracker(QString::fromUtf8(u.toByteArray()));
    QList<PeerAddr> peers;
    foreach (const QVariant &c, Bencode::list(r, "peers")) peers += parseCompactPeers(c.toByteArray());
    addPeers(peers, 'R');
    if (!m_hasMeta) return;
    QVariantList pr = Bencode::list(r, "prio");
    if (pr.size() == m_meta.files.size()) {
        for (int i = 0; i < pr.size(); ++i) m_filePrio[i] = int(pr.at(i).toLongLong());
        rebuildWanted();
    }
    QByteArray b = Bencode::bytes(r, "have");
    if (b.size() == (m_meta.numPieces + 7) / 8) {
        m_resumeHave = QBitArray(m_meta.numPieces);
        for (int i = 0; i < m_meta.numPieces; ++i)
            if (uchar(b.at(i / 8)) & (0x80 >> (i % 8))) m_resumeHave.setBit(i);
        m_trustResume = true;
    }
}

// ---- lifecycle ---------------------------------------------------------------------------
void Torrent::setState(State s)
{
    if (m_state == s) return;
    m_state = s;
    m_dirty = true;
    emit changed();
}

void Torrent::fail(const QString &why)
{
    m_error = why;
    stop();
    m_paused = true;
    setState(Error);
}

void Torrent::start()
{
    m_paused = false;
    m_queued = false;
    m_error.clear();
    m_dirty = true;
    if (!m_hasMeta) {
        setState(FetchingMetadata);
        announceAll(m_startedSent ? QString() : QString("started"), true);
        m_startedSent = true;
        m_lastDht = 0;
        connectPeers();
        return;
    }
    if (m_state == Downloading || m_state == Seeding) return;
    if (m_trustResume) {
        // Fast resume: accept the saved bitfield if every claimed piece is on disk
        // with the right size; otherwise fall back to hashing everything.
        m_checkSizes.clear();
        for (int i = 0; i < m_meta.files.size(); ++i) m_checkSizes << m_storage.fileSizeOnDisk(i);
        bool ok = true;
        for (int i = 0; ok && i < m_meta.numPieces; ++i)
            if (m_resumeHave.testBit(i) && !pieceOnDisk(i)) ok = false;
        m_trustResume = false;
        if (ok) {
            m_have = m_resumeHave;
            m_haveCount = m_have.count(true);
            recountWantedBytes();
            m_resumeHave.clear();
            startDownloading();
            return;
        }
    }
    forceRecheck();
}

void Torrent::forceRecheck()
{
    if (!m_hasMeta) return;
    // Peers that were trading with us saw the old bitfield: reconnect them later.
    // (After fetching metadata we had nothing yet, so they can stay.)
    if (m_state == Downloading || m_state == Seeding) {
        QList<PeerConnection *> copy1_ = m_peers;
        foreach (PeerConnection *p, copy1_) p->close(tr("rechecking"));
    }
    m_partials.clear();
    m_have = QBitArray(m_meta.numPieces);
    m_haveCount = 0;
    m_doneWantedBytes = 0;
    m_storage.closeAll();
    m_checkSizes.clear();
    for (int i = 0; i < m_meta.files.size(); ++i) m_checkSizes << m_storage.fileSizeOnDisk(i);
    m_checkPos = 0;
    m_paused = false;
    setState(Checking);
    m_checkTimer->start();
}

bool Torrent::pieceOnDisk(int piece) const
{
    qint64 start = qint64(piece) * m_meta.pieceLength;
    qint64 end = start + m_meta.pieceSize(piece);
    for (int i = 0; i < m_meta.files.size(); ++i) {
        const FileEntry &f = m_meta.files.at(i);
        if (f.offset >= end) break;
        if (f.offset + f.length <= start || f.pad || f.length == 0) continue;
        qint64 need = qMin(end, f.offset + f.length) - f.offset;
        if (m_checkSizes.value(i, -1) < need) return false;
    }
    return true;
}

void Torrent::checkStep()
{
    if (m_state != Checking) { m_checkTimer->stop(); return; }
    QElapsedTimer t;
    t.start();
    int n = m_meta.numPieces;
    while (m_checkPos < n && t.elapsed() < 12) {
        int i = m_checkPos++;
        if (!pieceOnDisk(i)) continue;
        QByteArray d;
        QString err;
        if (!m_storage.readPiece(i, &d, &err)) continue;
        if (sha1(d) == m_meta.pieceHash(i)) markPieceVerified(i);
    }
    emit changed();
    if (m_checkPos >= n) {
        m_checkTimer->stop();
        m_storage.closeAll();
        startDownloading();
    }
}

void Torrent::startDownloading()
{
    bool done = allWantedDone();
    if (done && !m_completedAt) m_completedAt = nowMs() / 1000;
    if (m_haveCount == m_meta.numPieces) m_completedAnnounced = true;   // don't send "completed" for old news
    setState(done ? Seeding : Downloading);
    announceAll(m_startedSent ? QString() : QString("started"), true);
    m_startedSent = true;
    m_lastDht = 0;
    foreach (PeerConnection *p, m_peers) {
        if (p->state() != PeerConnection::Active) continue;
        // Connected while we were fetching metadata / checking: tell them what we have.
        for (int i = 0; m_haveCount && i < m_meta.numPieces; ++i) if (m_have.testBit(i)) p->sendHave(i);
        updateInterest(p);
    }
    connectPeers();
    m_dirty = true;
}

void Torrent::stop()
{
    m_checkTimer->stop();
    bool wasActive = m_state == Downloading || m_state == Seeding || m_state == FetchingMetadata;
    m_paused = true;
    if (wasActive) {
        foreach (Tracker *t, m_trackers)
            if (t->status() == Tracker::Ok) t->announce(announceParams("stopped"));
            else t->cancel();
    }
    m_startedSent = false;
    QList<PeerConnection *> copy2_ = m_peers;
    foreach (PeerConnection *p, copy2_) p->close(tr("stopped"));
    for (QMap<int, Partial>::iterator it = m_partials.begin(); it != m_partials.end(); ++it)
        for (int b = 0; b < it->numBlocks; ++b) if (it->blocks[b] == 1) it->blocks[b] = 0;
    m_storage.closeAll();
    m_downRate = m_upRate = 0;
    if (m_state != Error) setState(Stopped);
    m_dirty = true;
}

bool Torrent::removeData()
{
    if (!m_hasMeta) return true;
    return m_storage.removeFiles();
}

// ---- stats -------------------------------------------------------------------------------
QString Torrent::name() const
{
    if (m_hasMeta) return m_meta.name;
    if (!m_magnetName.isEmpty()) return m_magnetName;
    return hashHex();
}

QString Torrent::stateText() const
{
    switch (m_state) {
    case Stopped: return m_queued ? tr("Queued") : allWantedDone() && m_hasMeta ? tr("Completed") : tr("Paused");
    case FetchingMetadata: return tr("Getting metadata");
    case Checking: return tr("Checking");
    case Downloading: return connectedPeers() ? tr("Downloading") : tr("Looking for peers");
    case Seeding: return m_haveCount == m_meta.numPieces ? tr("Seeding") : tr("Finished");
    case Error: return tr("Error");
    }
    return QString();
}

qint64 Torrent::totalWanted() const { return m_totalWantedBytes; }

qint64 Torrent::doneWanted() const { return m_doneWantedBytes; }

qint64 Torrent::haveBytes() const
{
    if (!m_hasMeta) return 0;
    qint64 n = qint64(m_haveCount) * m_meta.pieceLength;
    if (m_haveCount && m_have.testBit(m_meta.numPieces - 1))
        n -= m_meta.pieceLength - m_meta.pieceSize(m_meta.numPieces - 1);
    return n;
}

double Torrent::progress() const
{
    if (m_state == Checking && m_hasMeta) return double(m_checkPos) / m_meta.numPieces;
    if (!m_hasMeta) return 0;
    qint64 w = totalWanted();
    return w ? double(doneWanted()) / double(w) : 1.0;
}

double Torrent::metadataProgress() const
{
    if (m_hasMeta) return 1;
    if (m_metaGot.isEmpty()) return 0;
    int got = 0;
    foreach (quint8 g, m_metaGot) got += g;
    return double(got) / m_metaGot.size();
}

double Torrent::ratio() const
{
    qint64 d = downloadedTotal();
    if (d <= 0) d = haveBytes();
    return d > 0 ? double(uploadedTotal()) / double(d) : 0;
}

int Torrent::etaSeconds() const
{
    if (m_state != Downloading || m_downRate < 1) return -1;
    qint64 left = totalWanted() - doneWanted();
    return int(qMin(qint64(left / m_downRate), qint64(INT_MAX)));
}

int Torrent::connectedPeers() const
{
    int n = 0;
    foreach (PeerConnection *p, m_peers) if (p->state() == PeerConnection::Active) ++n;
    return n;
}

int Torrent::connectedSeeds() const
{
    int n = 0;
    foreach (PeerConnection *p, m_peers) if (p->state() == PeerConnection::Active && p->isSeed()) ++n;
    return n;
}

int Torrent::swarmSeeds() const
{
    int n = -1;
    foreach (Tracker *t, m_trackers) n = qMax(n, t->seeders());
    return n;
}

int Torrent::swarmLeechers() const
{
    int n = -1;
    foreach (Tracker *t, m_trackers) n = qMax(n, t->leechers());
    return n;
}

bool Torrent::allWantedDone() const
{
    return m_hasMeta && m_totalWantedBytes == m_doneWantedBytes;
}

bool Torrent::hasUnstartedPiece() const
{
    for (int i = 0; i < m_meta.numPieces; ++i)
        if (m_wantedPieces.testBit(i) && !m_have.testBit(i) && !m_partials.contains(i)) return true;
    return false;
}

QVariantList Torrent::filesInfo() const
{
    QVariantList out;
    if (!m_hasMeta) return out;
    for (int i = 0; i < m_meta.files.size(); ++i) {
        const FileEntry &f = m_meta.files.at(i);
        if (f.pad) continue;
        qint64 done = 0;
        if (f.length > 0) {
            int first = int(f.offset / m_meta.pieceLength);
            int last = int((f.offset + f.length - 1) / m_meta.pieceLength);
            for (int p = first; p <= last; ++p) {
                if (!m_have.testBit(p)) continue;
                qint64 ps = qint64(p) * m_meta.pieceLength, pe = ps + m_meta.pieceSize(p);
                done += qMin(pe, f.offset + f.length) - qMax(ps, f.offset);
            }
        }
        QVariantMap m;
        m["index"] = i;
        QString path = f.path;
        if (m_meta.files.size() > 1 && path.startsWith(m_meta.name + "/")) path = path.mid(m_meta.name.size() + 1);
        m["path"] = path;
        m["size"] = double(f.length);
        m["done"] = double(done);
        m["wanted"] = m_filePrio.value(i, 1) > 0;
        m["fullPath"] = m_storage.saveDir().isEmpty() ? QString() : m_saveDir + "/" + f.path;
        out << m;
    }
    return out;
}

void Torrent::setFileWanted(int index, bool wanted)
{
    if (index < 0 || index >= m_filePrio.size()) return;
    m_filePrio[index] = wanted ? 1 : 0;
    rebuildWanted();
    foreach (PeerConnection *p, m_peers) if (p->state() == PeerConnection::Active) updateInterest(p);
    if (m_state == Seeding && !allWantedDone()) setState(Downloading);
    else if (m_state == Downloading && allWantedDone()) setState(Seeding);
    m_dirty = true;
    emit changed();
}

void Torrent::setAllFilesWanted(bool wanted)
{
    for (int i = 0; i < m_filePrio.size(); ++i) m_filePrio[i] = wanted ? 1 : 0;
    if (!m_filePrio.isEmpty()) setFileWanted(0, wanted);
}

QVariantList Torrent::trackersInfo() const
{
    QVariantList out;
    qint64 now = nowMs();
    foreach (Tracker *t, m_trackers) {
        QVariantMap m;
        m["url"] = t->url();
        static const char *st[] = { "idle", "working", "ok", "error" };
        m["status"] = QString::fromLatin1(st[t->status()]);
        m["message"] = t->message();
        m["seeds"] = t->seeders();
        m["leechers"] = t->leechers();
        m["next"] = t->nextAnnounceMs() > now ? int((t->nextAnnounceMs() - now) / 1000) : 0;
        out << m;
    }
    int dht = 0, pex = 0, other = 0;
    for (QHash<QString, Known>::const_iterator it = m_known.constBegin(); it != m_known.constEnd(); ++it) {
        if (it->source == 'D') ++dht;
        else if (it->source == 'X') ++pex;
        else if (it->source != 'T') ++other;
    }
    if (!m_meta.isPrivate) {
        QVariantMap d;
        d["url"] = QString("DHT");
        d["status"] = QString(m_session->dhtEnabled() ? "ok" : "idle");
        d["message"] = m_session->dhtEnabled() ? tr("%n peers found", "", dht) : tr("off");
        d["seeds"] = -1; d["leechers"] = -1; d["next"] = 0;
        out << d;
        QVariantMap x;
        x["url"] = QString("PEX");
        x["status"] = QString(m_session->pexEnabled() ? "ok" : "idle");
        x["message"] = m_session->pexEnabled() ? tr("%n peers found", "", pex) : tr("off");
        x["seeds"] = -1; x["leechers"] = -1; x["next"] = 0;
        out << x;
    }
    return out;
}

QVariantList Torrent::peersInfo() const
{
    QVariantList out;
    foreach (PeerConnection *p, m_peers) {
        if (p->state() != PeerConnection::Active) continue;
        QVariantMap m;
        m["addr"] = p->addr().ip.toString();
        m["client"] = p->client();
        m["progress"] = p->have().size() ? double(p->haveCount()) / p->have().size() : 0.0;
        m["down"] = p->downRate();
        m["up"] = p->upRate();
        m["flags"] = p->flags();
        out << m;
    }
    return out;
}

QString Torrent::magnetUri() const
{
    QString s = "magnet:?xt=urn:btih:" + hashHex();
    s += "&dn=" + QString::fromLatin1(QUrl::toPercentEncoding(name()));
    foreach (Tracker *t, m_trackers) s += "&tr=" + QString::fromLatin1(QUrl::toPercentEncoding(t->url()));
    return s;
}

// ---- trackers / peers --------------------------------------------------------------------
AnnounceParams Torrent::announceParams(const QString &event) const
{
    AnnounceParams a;
    a.infoHash = m_infoHash;
    a.peerId = m_session->peerId();
    a.port = m_session->listenPort();
    a.uploaded = m_uploaded;
    a.downloaded = m_downloaded;
    a.left = m_hasMeta ? qMax(qint64(0), m_meta.totalLength - haveBytes()) : 16384;
    a.event = event;
    a.numWant = event == "stopped" ? 0 : 60;
    a.key = m_trackerKey;
    return a;
}

void Torrent::announceAll(const QString &event, bool force)
{
    qint64 now = nowMs();
    foreach (Tracker *t, m_trackers) {
        if (t->status() == Tracker::Working) continue;
        if (!force && t->nextAnnounceMs() > now) continue;
        t->announce(announceParams(event));
    }
}

void Torrent::forceAnnounce()
{
    if (m_paused) return;
    announceAll(QString(), true);
    m_lastDht = 0;
}

void Torrent::trackerAnnounced(Tracker *) { emit changed(); }

void Torrent::trackerPeers(const QList<PeerAddr> &peers) { addPeers(peers, 'T'); }

void Torrent::addPeers(const QList<PeerAddr> &peers, char source)
{
    foreach (const PeerAddr &a, peers) {
        if (a.port == 0 || a.ip.isNull()) continue;
        QString k = a.key();
        if (m_known.contains(k)) continue;
        if (m_known.size() >= 1500) break;
        Known kn = { a, source, 0, 0, false, false, false, false };
        m_known.insert(k, kn);
    }
    if (!m_paused && peers.size()) connectPeers();
}

void Torrent::connectPeers()
{
    if (m_paused || !(m_state == FetchingMetadata || m_state == Downloading || m_state == Seeding)) return;
    int maxPeers = m_session->maxPeers();
    if (m_state == Seeding) maxPeers = qMax(4, maxPeers / 2);
    int halfOpen = 0;
    foreach (PeerConnection *p, m_peers) if (p->state() == PeerConnection::Connecting) ++halfOpen;
    int budget = qMin(qMin(8, maxPeers - m_peers.size()), 10 - halfOpen);
    if (budget <= 0) return;
    qint64 now = nowMs();
    static const int backoff[] = { 0, 30, 120, 600, 1800 };
    QList<QString> cands;
    for (QHash<QString, Known>::iterator it = m_known.begin(); it != m_known.end(); ++it) {
        Known &k = it.value();
        if (k.connected || k.banned || k.fails >= 5 || k.source == 'I') continue;
        if (k.seed && m_state == Seeding) continue;
        if (now - k.lastAttempt < qint64(backoff[k.fails]) * 1000 && k.lastAttempt) continue;
        cands << it.key();
        if (cands.size() >= budget * 4) break;
    }
    for (int i = 0; i < budget && !cands.isEmpty(); ++i) {
        QString key = cands.takeAt(qrand() % cands.size());
        Known &k = m_known[key];
        k.connected = true;
        k.lastAttempt = now;
        PeerConnection *p = new PeerConnection(k.addr, 0, this);
        p->setHandler(this);
        int enc = m_session->settings().encryption;
        if (enc == PeerConnection::EncRequire || (enc == PeerConnection::EncPrefer && !k.plainOnly))
            p->setMseOutgoing(m_infoHash);
        m_peers << p;
        p->connectToPeer();
    }
}

bool Torrent::acceptIncoming(PeerConnection *p)
{
    if (m_paused || !(m_state == FetchingMetadata || m_state == Downloading || m_state == Seeding)) return false;
    if (m_peers.size() >= m_session->maxPeers() + 5) return false;
    if (p->remoteId() == m_session->peerId()) return false;
    foreach (PeerConnection *q, m_peers) if (q->remoteId() == p->remoteId()) return false;
    p->setParent(this);
    p->setHandler(this);
    m_peers << p;
    Known kn = { p->addr(), 'I', 0, nowMs(), true, false, false, false };
    m_known.insert(p->addr().key(), kn);
    p->sendHandshake(m_infoHash, m_session->peerId());
    // Our handshake answers one that already arrived, so the bitfield would leave in
    // the same packet. Transmission 4 doesn't parse bytes that came with the
    // handshake until more data arrives (a seeder sends none), so send the rest
    // a moment later.
    initPeerBitfield(p);
    m_hello << QPointer<PeerConnection>(p);
    QTimer::singleShot(100, this, SLOT(sendHellos()));
    return true;
}

void Torrent::sendHellos()
{
    QList<QPointer<PeerConnection> > list = m_hello;
    m_hello.clear();
    foreach (const QPointer<PeerConnection> &p, list)
        if (p && p->state() == PeerConnection::Active && m_peers.contains(p)) sendOpening(p);
}

void Torrent::peerHandshake(PeerConnection *p)
{
    if (p->state() == PeerConnection::Handshaking) {   // our outgoing connect went through
        p->sendHandshake(m_infoHash, m_session->peerId());
        return;
    }
    if (p->infoHash() != m_infoHash) { p->close(tr("wrong torrent")); return; }
    if (p->remoteId() == m_session->peerId()) {
        m_known[p->addr().key()].banned = true;   // ourselves
        p->close(tr("connected to self"));
        return;
    }
    foreach (PeerConnection *q, m_peers)
        if (q != p && q->state() == PeerConnection::Active && q->remoteId() == p->remoteId()) {
            p->close(tr("duplicate"));
            return;
        }
    afterHandshake(p);
}

void Torrent::afterHandshake(PeerConnection *p)
{
    sendOpening(p);
    initPeerBitfield(p);
}

void Torrent::sendOpening(PeerConnection *p)
{
    // BEP 3: the bitfield must be the first message after the handshake.
    if (m_hasMeta && m_haveCount > 0) p->sendBitfield(m_have);
    if (p->supportsExtensions()) sendExtHandshake(p);
    if (p->supportsDht() && m_session->dhtEnabled() && !m_meta.isPrivate) p->sendPort(m_session->listenPort());
}

void Torrent::sendExtHandshake(PeerConnection *p)
{
    QVariantMap m, ids;
    ids["ut_metadata"] = qlonglong(PeerConnection::ExtMetadata);
    if (m_session->pexEnabled() && !m_meta.isPrivate) ids["ut_pex"] = qlonglong(PeerConnection::ExtPex);
    m["m"] = ids;
    m["v"] = QByteArray("E7 Torrent 0.2");
    m["p"] = qlonglong(m_session->listenPort());
    m["reqq"] = qlonglong(250);
    if (m_session->settings().encryption != PeerConnection::EncOff) m["e"] = qlonglong(1);   // prefers encryption
    if (m_hasMeta) m["metadata_size"] = qlonglong(m_meta.infoRaw.size());
    if (p->addr().ip.protocol() == QAbstractSocket::IPv4Protocol) m["yourip"] = compactPeer(p->addr().ip, 0).left(4);
    p->sendExtHandshake(m);
}

void Torrent::peerExtHandshake(PeerConnection *p, const QVariantMap &)
{
    if (p->incoming() && p->listenPort()) {
        PeerAddr a(p->addr().ip, p->listenPort());
        if (!m_known.contains(a.key())) {
            Known kn = { a, 'X', 0, nowMs(), true, false, false, false };
            m_known.insert(a.key(), kn);
        }
    }
    if (!m_hasMeta) requestMetadata(p);
}

void Torrent::peerChoke(PeerConnection *p, bool choked)
{
    if (choked) returnRequests(p);
    else fillRequests(p);
}

void Torrent::peerInterested(PeerConnection *p, bool interested)
{
    if (!interested || !p->amChoking) return;
    int unchoked = 0;
    foreach (PeerConnection *q, m_peers) if (!q->amChoking) ++unchoked;
    if (unchoked < m_session->uploadSlots()) p->sendChoke(false);
}

void Torrent::peerHave(PeerConnection *p, int piece)
{
    if (!m_hasMeta || piece >= m_meta.numPieces) return;
    m_avail[piece]++;
    if (!p->amInterested && m_wantedPieces.testBit(piece) && !m_have.testBit(piece)
        && (m_state == Downloading)) {
        p->sendInterested(true);
    }
    if (m_state == Seeding && p->isSeed()) p->close(tr("both seeds"));
}

void Torrent::peerBitfield(PeerConnection *p)
{
    if (!m_hasMeta) return;
    const QBitArray &h = p->have();
    for (int i = 0; i < h.size() && i < m_avail.size(); ++i) if (h.testBit(i)) m_avail[i]++;
    if (m_state == Seeding && p->isSeed()) { p->close(tr("both seeds")); return; }
    updateInterest(p);
}

void Torrent::updateInterest(PeerConnection *p)
{
    bool want = false;
    if (m_hasMeta && m_state == Downloading) {
        const QBitArray &h = p->have();
        int n = qMin(h.size(), m_meta.numPieces);
        for (int i = 0; i < n && !want; ++i)
            if (h.testBit(i) && m_wantedPieces.testBit(i) && !m_have.testBit(i)) want = true;
    }
    p->sendInterested(want);
    if (want) fillRequests(p);
}

void Torrent::peerRequest(PeerConnection *p, const BlockRequest &r)
{
    if (p->amChoking || !m_hasMeta) return;
    if (r.piece < 0 || r.piece >= m_meta.numPieces || !m_have.testBit(r.piece)) return;
    if (r.offset < 0 || r.offset + r.length > m_meta.pieceSize(r.piece)) return;
    if (p->peerRequests.size() >= 256) return;
    p->peerRequests << r;
    serveUploads(p);
}

void Torrent::peerCancel(PeerConnection *p, const BlockRequest &r)
{
    p->peerRequests.removeAll(r);
}

void Torrent::serveUploads(PeerConnection *p)
{
    while (!p->peerRequests.isEmpty() && p->pendingWrite() < 96 * 1024 && !p->amChoking) {
        BlockRequest r = p->peerRequests.first();
        if (!m_session->takeUpload(r.length)) break;
        p->peerRequests.removeFirst();
        QByteArray d;
        QString err;
        if (!m_storage.read(qint64(r.piece) * m_meta.pieceLength + r.offset, r.length, &d, &err)) {
            fail(err);
            return;
        }
        p->sendPiece(r.piece, r.offset, d);
        m_uploaded += r.length;
    }
}

// ---- downloading -------------------------------------------------------------------------
void Torrent::fillRequests(PeerConnection *p)
{
    if (!m_hasMeta || m_state != Downloading || p->state() != PeerConnection::Active
        || p->peerChoking || !p->amInterested)
        return;
    // Pipeline depth: about 2 s worth of data at the peer's current rate.
    int depth = qBound(8, 2 + int(p->downRate() * 2 / BlockSize), qMax(8, p->maxRequests * 2));
    qint64 now = nowMs();
    while (p->requests.size() < depth) {
        if (!m_session->takeDownload(BlockSize)) break;
        BlockRequest r;
        if (!pickBlock(p, &r)) { m_session->refundDownload(BlockSize); break; }
        r.time = now;
        p->requests << r;
        p->sendRequest(r);
    }
}

bool Torrent::pickBlock(PeerConnection *p, BlockRequest *r)
{
    const QBitArray &ph = p->have();
    if (ph.size() != m_meta.numPieces) return false;
    // 1. continue a piece already in progress
    for (QMap<int, Partial>::iterator it = m_partials.begin(); it != m_partials.end(); ++it) {
        int piece = it.key();
        if (!ph.testBit(piece) || !m_wantedPieces.testBit(piece)) continue;
        for (int b = 0; b < it->numBlocks; ++b) {
            if (it->blocks[b] != 0) continue;
            it->blocks[b] = 1;
            r->piece = piece;
            r->offset = b * BlockSize;
            r->length = qMin(BlockSize, m_meta.pieceSize(piece) - r->offset);
            return true;
        }
    }
    // 2. start a new piece: rarest first (or lowest index in sequential mode)
    int best = -1, bestAvail = INT_MAX, ties = 0;
    int scanEnd = m_meta.numPieces;
    for (int i = 0; i < scanEnd; ++i) {
        if (!ph.testBit(i) || !m_wantedPieces.testBit(i) || m_have.testBit(i) || m_partials.contains(i)) continue;
        if (m_sequential) { best = i; break; }
#ifdef Q_OS_SYMBIAN
        // Prefer nearby pieces on FAT. A distant write can synchronously zero-fill
        // a large gap when the file grows. Keep rarest-first within a small window.
        if (best < 0) scanEnd = qMin(scanEnd, i + qMax(1, int((1024 * 1024) / m_meta.pieceLength)));
#endif
        int a = m_avail.value(i);
        if (a < bestAvail) { best = i; bestAvail = a; ties = 1; }
        else if (a == bestAvail && qrand() % (++ties) == 0) best = i;
    }
    if (best >= 0) {
        Partial np;
        np.numBlocks = (m_meta.pieceSize(best) + BlockSize - 1) / BlockSize;
        np.received = 0;
        np.blocks = QVector<quint8>(np.numBlocks, 0);
        np.blocks[0] = 1;
        m_partials.insert(best, np);
        r->piece = best;
        r->offset = 0;
        r->length = qMin(BlockSize, m_meta.pieceSize(best));
        return true;
    }
    // 3. endgame: everything left is requested; ask this peer too
    if (hasUnstartedPiece()) return false;
    for (QMap<int, Partial>::iterator it = m_partials.begin(); it != m_partials.end(); ++it) {
        int piece = it.key();
        if (!ph.testBit(piece) || !m_wantedPieces.testBit(piece)) continue;
        for (int b = 0; b < it->numBlocks; ++b) {
            if (it->blocks[b] != 1) continue;
            BlockRequest c = { piece, b * BlockSize, qMin(BlockSize, m_meta.pieceSize(piece) - b * BlockSize), 0 };
            if (p->requests.contains(c)) continue;
            *r = c;
            return true;
        }
    }
    return false;
}

void Torrent::returnRequests(PeerConnection *p)
{
    foreach (const BlockRequest &r, p->requests) {
        QMap<int, Partial>::iterator it = m_partials.find(r.piece);
        if (it == m_partials.end()) continue;
        int b = r.offset / BlockSize;
        if (b >= it->numBlocks || it->blocks[b] != 1) continue;
        bool other = false;
        foreach (PeerConnection *q, m_peers)
            if (q != p && q->requests.contains(r)) { other = true; break; }
        if (!other) it->blocks[b] = 0;
    }
    p->requests.clear();
}

void Torrent::peerPiece(PeerConnection *p, int piece, int offset, const QByteArray &data)
{
    BlockRequest key = { piece, offset, data.size(), 0 };
    p->requests.removeAll(key);
    if (!m_hasMeta || piece < 0 || piece >= m_meta.numPieces || m_have.testBit(piece)) { m_wasted += data.size(); return; }
    QMap<int, Partial>::iterator it = m_partials.find(piece);
    if (it == m_partials.end() || offset % BlockSize) { m_wasted += data.size(); return; }
    int b = offset / BlockSize;
    if (b >= it->numBlocks || data.size() != qMin(BlockSize, m_meta.pieceSize(piece) - offset)) return;
    if (it->blocks[b] == 2) { m_wasted += data.size(); return; }
    QString err;
    if (!m_storage.write(qint64(piece) * m_meta.pieceLength + offset, data, &err)) { fail(err); return; }
    it->blocks[b] = 2;
    it->received++;
    it->sources.insert(p->addr().ip.toString());
    m_downloaded += data.size();
    // endgame duplicates
    foreach (PeerConnection *q, m_peers)
        if (q != p && q->requests.removeAll(key)) q->sendCancel(key);
    if (it->received == it->numBlocks) pieceComplete(piece);
    if (m_state == Downloading) fillRequests(p);
}

void Torrent::pieceComplete(int piece)
{
    QByteArray d;
    QString err;
    if (!m_storage.readPiece(piece, &d, &err)) { fail(err); return; }
    Partial part = m_partials.take(piece);
    if (sha1(d) != m_meta.pieceHash(piece)) {
        m_wasted += d.size();
        // Single source: that peer sent bad data. Several: everyone gets a strike.
        QList<PeerConnection *> copy3_ = m_peers;
        foreach (PeerConnection *q, copy3_) {
            if (!part.sources.contains(q->addr().ip.toString())) continue;
            if (part.sources.size() == 1 || ++q->hashFailures >= 3) {
                m_known[q->addr().key()].banned = true;
                q->close(tr("sent corrupt data"));
            }
        }
        return;
    }
    markPieceVerified(piece);
    m_dirty = true;
    foreach (PeerConnection *q, m_peers) {
        if (q->state() != PeerConnection::Active) continue;
        if (!m_hello.contains(QPointer<PeerConnection>(q))) q->sendHave(piece);   // else the bitfield has it
        if (q->amInterested) {
            // Still interesting? Only re-check peers that had this piece.
            if (q->have().size() > piece && q->have().testBit(piece)) updateInterest(q);
        }
    }
    if (allWantedDone()) {
        m_completedAt = nowMs() / 1000;
        foreach (PeerConnection *q, m_peers) { returnRequests(q); q->sendInterested(false); }
        m_partials.clear();
        setState(Seeding);
        m_storage.closeAll();
        if (m_haveCount == m_meta.numPieces && !m_completedAnnounced) {
            m_completedAnnounced = true;
            announceAll("completed", true);
        }
        emit finished();
        QList<PeerConnection *> copy4_ = m_peers;
        foreach (PeerConnection *q, copy4_)
            if (q->isSeed()) q->close(tr("both seeds"));
    }
}

void Torrent::peerClosed(PeerConnection *p, const QString &)
{
    if (m_hasMeta) {
        returnRequests(p);
        const QBitArray &h = p->have();
        if (h.size() == m_avail.size())
            for (int i = 0; i < h.size(); ++i) if (h.testBit(i) && m_avail[i] > 0) m_avail[i]--;
    }
    QHash<QString, Known>::iterator it = m_known.find(p->addr().key());
    if (it != m_known.end()) {
        it->connected = false;
        if (p->isSeed()) it->seed = true;
        if (p->mseTried() && !p->encrypted() && p->tcpConnected() && !it->plainOnly
            && m_session->settings().encryption == PeerConnection::EncPrefer) {
            it->plainOnly = true;                           // no MSE there: retry in plaintext now
            it->lastAttempt = 0;
        } else if (p->remoteId().isEmpty()) ++it->fails;   // never got a handshake
        else it->fails = 0;
        if (it->source == 'I') m_known.erase(it);           // ephemeral port: can't reconnect
    }
    m_peers.removeAll(p);
    m_pexSent.remove(p);
    if (m_optimistic == p) m_optimistic = 0;
    p->deleteLater();
}

void Torrent::peerDhtPort(PeerConnection *p, quint16 port)
{
    if (!m_meta.isPrivate) m_session->dhtAddNode(p->addr().ip, port);
}

void Torrent::peerExtended(PeerConnection *p, int id, const QByteArray &payload)
{
    if (id == PeerConnection::ExtMetadata) handleMetadataMsg(p, payload);
    else if (id == PeerConnection::ExtPex) handlePex(p, payload);
}

// ---- ut_metadata (BEP 9) -----------------------------------------------------------------
void Torrent::requestMetadata(PeerConnection *p)
{
    int eid = p->extId("ut_metadata");
    if (m_hasMeta || !eid || p->metadataSize() <= 0) return;
    if (!m_metaSize) {
        m_metaSize = p->metadataSize();
        int pieces = (m_metaSize + kMetaPiece - 1) / kMetaPiece;
        m_metaBuf = QByteArray(m_metaSize, 0);
        m_metaReq = QVector<qint64>(pieces, 0);
        m_metaGot = QVector<quint8>(pieces, 0);
    }
    if (p->metadataSize() != m_metaSize) return;
    qint64 now = nowMs();
    int asked = 0;
    for (int i = 0; i < m_metaReq.size() && asked < 3; ++i) {
        if (m_metaGot[i] || (m_metaReq[i] && now - m_metaReq[i] < 15000)) continue;
        QVariantMap m;
        m["msg_type"] = qlonglong(0);
        m["piece"] = qlonglong(i);
        p->sendExtended(eid, Bencode::encode(m));
        m_metaReq[i] = now;
        ++asked;
    }
}

void Torrent::handleMetadataMsg(PeerConnection *p, const QByteArray &payload)
{
    QVariant v;
    int used = 0;
    if (!Bencode::decode(payload, &v, 0, 0, 0, &used) || v.type() != QVariant::Map) return;
    QVariantMap m = v.toMap();
    int type = int(Bencode::integer(m, "msg_type", -1));
    int piece = int(Bencode::integer(m, "piece", -1));
    int eid = p->extId("ut_metadata");
    if (type == 0) {   // request
        if (!eid) return;
        QVariantMap r;
        r["piece"] = qlonglong(piece);
        if (m_hasMeta && piece >= 0 && piece * kMetaPiece < m_meta.infoRaw.size()) {
            r["msg_type"] = qlonglong(1);
            r["total_size"] = qlonglong(m_meta.infoRaw.size());
            p->sendExtended(eid, Bencode::encode(r) + m_meta.infoRaw.mid(piece * kMetaPiece, kMetaPiece));
        } else {
            r["msg_type"] = qlonglong(2);
            p->sendExtended(eid, Bencode::encode(r));
        }
        return;
    }
    if (m_hasMeta || !m_metaSize || piece < 0 || piece >= m_metaGot.size()) return;
    if (type == 2) { m_metaReq[piece] = 0; return; }
    if (type != 1) return;
    QByteArray data = payload.mid(used);
    int expect = qMin(kMetaPiece, m_metaSize - piece * kMetaPiece);
    if (data.size() != expect) return;
    memcpy(m_metaBuf.data() + piece * kMetaPiece, data.constData(), size_t(expect));
    m_metaGot[piece] = 1;
    m_metaReq[piece] = -1;
    emit changed();
    foreach (quint8 g, m_metaGot) if (!g) { requestMetadata(p); return; }

    if (sha1(m_metaBuf) != m_infoHash) {
        // Someone sent garbage: start over.
        m_metaReq.fill(0);
        m_metaGot.fill(0);
        requestMetadata(p);
        return;
    }
    MetaInfo meta;
    QString err;
    if (!meta.parseInfo(m_metaBuf, &err)) { fail(err); return; }
    QStringList urls;
    foreach (Tracker *t, m_trackers) urls << t->url();
    if (!urls.isEmpty()) meta.trackers << urls;
    m_meta = meta;
    m_hasMeta = true;
    m_metaBuf.clear();
    m_filePrio.clear();
    setupMeta();
    emit metadataReceived();
    emit changed();
    // Peers: (re)send the extension handshake with metadata_size, refresh interest.
    foreach (PeerConnection *q, m_peers) if (q->state() == PeerConnection::Active && q->supportsExtensions()) sendExtHandshake(q);
    forceRecheck();   // fast when nothing is on disk yet
}

// ---- PEX (BEP 11) ------------------------------------------------------------------------
void Torrent::handlePex(PeerConnection *, const QByteArray &payload)
{
    if (m_meta.isPrivate || !m_session->pexEnabled()) return;
    QVariant v;
    if (!Bencode::decode(payload, &v) || v.type() != QVariant::Map) return;
    QList<PeerAddr> added = parseCompactPeers(Bencode::bytes(v.toMap(), "added"));
    if (added.size() > 100) added = added.mid(0, 100);
    addPeers(added, 'X');
}

void Torrent::sendPex()
{
    if (m_meta.isPrivate || !m_session->pexEnabled()) return;
    QSet<QString> current;
    QHash<QString, PeerAddr> addrs;
    foreach (PeerConnection *p, m_peers) {
        if (p->state() != PeerConnection::Active) continue;
        PeerAddr a = p->incoming() ? PeerAddr(p->addr().ip, p->listenPort()) : p->addr();
        if (!a.port || a.ip.protocol() != QAbstractSocket::IPv4Protocol) continue;
        current.insert(a.key());
        addrs.insert(a.key(), a);
    }
    foreach (PeerConnection *p, m_peers) {
        int eid = p->extId("ut_pex");
        if (p->state() != PeerConnection::Active || !eid) continue;
        QSet<QString> &sent = m_pexSent[p];
        QByteArray added, flags, dropped;
        QString self = p->incoming() ? PeerAddr(p->addr().ip, p->listenPort()).key() : p->addr().key();
        foreach (const QString &k, current) {
            if (k == self || sent.contains(k) || added.size() >= 50 * 6) continue;
            added += compactPeer(addrs[k].ip, addrs[k].port);
            flags += char(0);
            sent.insert(k);
        }
        QSet<QString> copy5_ = sent;
        foreach (const QString &k, copy5_) {
            if (current.contains(k)) continue;
            int c = k.lastIndexOf(':');
            dropped += compactPeer(QHostAddress(k.left(c)), quint16(k.mid(c + 1).toUInt()));
            sent.remove(k);
        }
        if (added.isEmpty() && dropped.isEmpty()) continue;
        QVariantMap m;
        m["added"] = added;
        m["added.f"] = flags;
        m["dropped"] = dropped;
        p->sendExtended(eid, Bencode::encode(m));
    }
}

// ---- periodic ----------------------------------------------------------------------------
void Torrent::chokeRound()
{
    QList<QPair<double, PeerConnection *> > cands;
    foreach (PeerConnection *p, m_peers) {
        if (p->state() != PeerConnection::Active || !p->peerInterested) continue;
        double rate = m_state == Seeding ? p->upRate() : p->downRate();
        cands << qMakePair(rate, p);
    }
    qSort(cands.begin(), cands.end(), qGreater<QPair<double, PeerConnection *> >());
    int nSlots = m_session->uploadSlots();
    QSet<PeerConnection *> unchoke;
    for (int i = 0; i < cands.size() && i < nSlots; ++i) unchoke.insert(cands.at(i).second);
    // optimistic unchoke, rotated every 30 s
    if (m_ticks % 30 < 10 || !m_optimistic || !m_peers.contains(m_optimistic)) {
        QList<PeerConnection *> rest;
        for (int i = nSlots; i < cands.size(); ++i) rest << cands.at(i).second;
        m_optimistic = rest.isEmpty() ? 0 : rest.at(qrand() % rest.size());
    }
    if (m_optimistic) unchoke.insert(m_optimistic);
    foreach (PeerConnection *p, m_peers) {
        if (p->state() != PeerConnection::Active) continue;
        p->sendChoke(!unchoke.contains(p));
    }
}

void Torrent::checkSeedLimit()
{
    double limit = m_session->seedRatio();
    if (m_state == Seeding && limit > 0 && ratio() >= limit) {
        stop();
        emit changed();
    }
}

void Torrent::pump()
{
    if (m_state != Downloading && m_state != Seeding) return;
    foreach (PeerConnection *p, m_peers) {
        if (p->state() != PeerConnection::Active) continue;
        if (m_state == Downloading) fillRequests(p);
        serveUploads(p);
    }
}

void Torrent::tick()
{
    ++m_ticks;
    if (m_paused || m_state == Stopped || m_state == Error) { m_downRate = m_upRate = 0; return; }
    qint64 now = nowMs();
    double d = double(m_downloaded - m_lastDown), u = double(m_uploaded - m_lastUp);
    m_lastDown = m_downloaded;
    m_lastUp = m_uploaded;
    m_downRate = m_downRate * 0.6 + d * 0.4;
    m_upRate = m_upRate * 0.6 + u * 0.4;
    if (m_state == Checking) return;

    QList<PeerConnection *> copy6_ = m_peers;
    foreach (PeerConnection *p, copy6_) {
        if (p->state() != PeerConnection::Active) continue;
        p->tickRates(1.0);
        // Requests that took too long go back to the pool; the peer is snubbed.
        bool late = false;
        foreach (const BlockRequest &r, p->requests) if (now - r.time > 45000) { late = true; break; }
        if (late || (!p->requests.isEmpty() && !p->peerChoking && p->lastPieceTime && now - p->lastPieceTime > 60000)) {
            p->snubbed = true;
            returnRequests(p);
        }
        // Idle connections: nobody interested on either side for 3 minutes.
        if (!p->amInterested && !p->peerInterested && now - p->connectedAt > 180000 && m_peers.size() > 10)
            p->close(tr("idle"));
    }

    if (!m_hasMeta) {
        foreach (PeerConnection *p, m_peers)
            if (p->state() == PeerConnection::Active) requestMetadata(p);
    }

    if (m_ticks % 10 == 0) chokeRound();
    if (m_ticks % 60 == 30) sendPex();
    announceAll(QString(), false);
    if (!m_meta.isPrivate && m_session->dhtEnabled()) {
        qint64 every = connectedPeers() < 5 ? 5 * 60000 : 15 * 60000;
        if (!m_lastDht || now - m_lastDht > every) {
            m_lastDht = now;
            emit dhtAnnounceRequested();
        }
    }
    connectPeers();
    checkSeedLimit();
}
