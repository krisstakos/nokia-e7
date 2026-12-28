#include "torrentapp.h"
#include "httpclient.h"
#include "session.h"
#include "torrent.h"
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QNetworkConfigurationManager>
#include <QNetworkSession>
#include <QTimer>
#include <QUrl>

// ---- model -------------------------------------------------------------------------------
TorrentModel::TorrentModel(Session *s, QObject *parent) : QAbstractListModel(parent), m_session(s)
{
    QHash<int, QByteArray> r;
    r[HashRole] = "hash"; r[NameRole] = "name"; r[StateRole] = "state"; r[StateTextRole] = "stateText";
    r[ProgressRole] = "progress"; r[SizeRole] = "size"; r[DoneRole] = "done"; r[DownRateRole] = "downRate";
    r[UpRateRole] = "upRate"; r[PeersRole] = "peers"; r[SeedsRole] = "seeds"; r[EtaRole] = "eta";
    r[RatioRole] = "ratio"; r[ErrorRole] = "error"; r[PausedRole] = "paused"; r[HasMetaRole] = "hasMeta";
    r[MetaProgressRole] = "metaProgress"; r[SequentialRole] = "sequential"; r[QueuedRole] = "queued";
    setRoleNames(r);
    connect(s, SIGNAL(torrentAdded(Torrent*)), this, SLOT(added(Torrent*)));
    connect(s, SIGNAL(torrentRemoved(QString)), this, SLOT(removed(QString)));
}

int TorrentModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_list.size();
}

QVariant TorrentModel::data(const QModelIndex &index, int role) const
{
    Torrent *t = m_list.value(index.row());
    if (!t) return QVariant();
    switch (role) {
    case HashRole: return t->hashHex();
    case NameRole: return t->name();
    case StateRole: {
        static const char *s[] = { "stopped", "metadata", "checking", "downloading", "seeding", "error" };
        if (t->state() == Torrent::Stopped && t->isQueued()) return QString("queued");
        return QString::fromLatin1(s[t->state()]);
    }
    case StateTextRole: return t->stateText();
    case ProgressRole: return t->progress();
    case SizeRole: return double(t->hasMetadata() ? t->totalWanted() : 0);
    case DoneRole: return double(t->doneWanted());
    case DownRateRole: return t->downRate();
    case UpRateRole: return t->upRate();
    case PeersRole: return t->connectedPeers();
    case SeedsRole: return t->connectedSeeds();
    case EtaRole: return t->etaSeconds();
    case RatioRole: return t->ratio();
    case ErrorRole: return t->errorText();
    case PausedRole: return t->isPaused() && !t->isQueued();
    case HasMetaRole: return t->hasMetadata();
    case MetaProgressRole: return t->metadataProgress();
    case SequentialRole: return t->sequential();
    case QueuedRole: return t->isQueued();
    }
    return QVariant();
}

void TorrentModel::refresh()
{
    if (!m_list.isEmpty()) emit dataChanged(index(0), index(m_list.size() - 1));
}

void TorrentModel::added(Torrent *t)
{
    beginInsertRows(QModelIndex(), 0, 0);   // newest first
    m_list.prepend(t);
    endInsertRows();
    emit countChanged();
}

void TorrentModel::removed(const QString &hex)
{
    for (int i = 0; i < m_list.size(); ++i) {
        if (m_list.at(i)->hashHex() != hex) continue;
        beginRemoveRows(QModelIndex(), i, i);
        m_list.removeAt(i);
        endRemoveRows();
        emit countChanged();
        return;
    }
}

// ---- controller --------------------------------------------------------------------------
TorrentApp::TorrentApp(const QString &dataDir, QObject *parent)
    : QObject(parent), m_session(new Session(dataDir, this)), m_mgr(0), m_net(0), m_online(false), m_started(false)
{
    m_model = new TorrentModel(m_session, this);
    connect(m_session, SIGNAL(torrentAdded(Torrent*)), this, SLOT(onAdded(Torrent*)));
    connect(m_session, SIGNAL(addFailed(QString)), this, SIGNAL(toast(QString)));
    connect(m_session, SIGNAL(message(QString)), this, SIGNAL(toast(QString)));
    connect(m_session, SIGNAL(upnpChanged()), this, SIGNAL(upnpChanged()));
    QTimer *t = new QTimer(this);
    connect(t, SIGNAL(timeout()), this, SLOT(onTick()));
    t->start(1000);
}

TorrentApp::~TorrentApp()
{
    m_session->shutdown();
}

void TorrentApp::start()
{
    connectNetwork();
}

void TorrentApp::connectNetwork()
{
    if (m_online) return;
    if (!m_mgr) m_mgr = new QNetworkConfigurationManager(this);
    if (!(m_mgr->capabilities() & QNetworkConfigurationManager::NetworkSessionRequired)) {
        m_online = true;
        m_networkName = tr("Network");
        emit networkChanged();
        if (!m_started) { m_started = true; m_session->start(); }
        return;
    }
    // Symbian: pick an access point. Prefer a known Wi-Fi network, else the
    // default connection (the phone may ask).
    QNetworkConfiguration cfg;
    foreach (const QNetworkConfiguration &c, m_mgr->allConfigurations(QNetworkConfiguration::Discovered))
        if (c.bearerName() == "WLAN" && c.type() == QNetworkConfiguration::InternetAccessPoint) { cfg = c; break; }
    if (!cfg.isValid()) cfg = m_mgr->defaultConfiguration();
    if (m_net) { m_net->disconnect(this); m_net->deleteLater(); }
    m_net = new QNetworkSession(cfg, this);
    connect(m_net, SIGNAL(opened()), this, SLOT(onSessionOpened()));
    connect(m_net, SIGNAL(error(QNetworkSession::SessionError)), this, SLOT(onSessionError()));
    m_networkName = tr("Connecting…");
    emit networkChanged();
    m_net->open();
}

void TorrentApp::onSessionOpened()
{
    m_online = true;
    m_networkName = m_net->configuration().name();
    emit networkChanged();
    if (!m_started) { m_started = true; m_session->start(); }
}

void TorrentApp::onSessionError()
{
    // No access point picked (or none configured, as in emulators): run the
    // engine anyway. Sockets then use the phone's default connection, and the
    // network label offers a retry.
    m_online = false;
    m_networkName = tr("No access point (tap to retry)");
    emit networkChanged();
    emit toast(tr("No connection: %1").arg(m_net->errorString()));
    if (!m_started) { m_started = true; m_session->start(); }
}

bool TorrentApp::eventFilter(QObject *o, QEvent *e)
{
    if (e->type() == QEvent::FileOpen) {
        QString f = static_cast<QFileOpenEvent *>(e)->file();
        if (!f.isEmpty()) add(f);
        return true;
    }
    return QObject::eventFilter(o, e);
}

QObject *TorrentApp::torrents() const { return m_model; }
double TorrentApp::downRate() const { return m_session->downRate(); }
double TorrentApp::upRate() const { return m_session->upRate(); }

QString TorrentApp::status() const
{
    if (!m_online) return m_networkName.isEmpty() ? tr("Offline") : m_networkName;
    return m_networkName + " · " + m_session->statusLine();
}

void TorrentApp::onTick()
{
    m_model->refresh();
    emit ticked();
}

void TorrentApp::onAdded(Torrent *t)
{
    emit torrentAdded(t->hashHex());
}

Torrent *TorrentApp::find(const QString &hash) const { return m_session->findHex(hash); }

void TorrentApp::add(const QString &text)
{
    if (text.trimmed().isEmpty()) return;
    m_session->add(text);
}

void TorrentApp::pause(const QString &hash) { if (Torrent *t = find(hash)) { m_session->pause(t); m_model->refresh(); } }
void TorrentApp::resume(const QString &hash) { if (Torrent *t = find(hash)) { m_session->resume(t); m_model->refresh(); } }

void TorrentApp::pauseAll()
{
    foreach (Torrent *t, m_session->torrents()) if (!t->isPaused() || t->isQueued()) m_session->pause(t);
    m_model->refresh();
}

void TorrentApp::resumeAll()
{
    foreach (Torrent *t, m_session->torrents()) if (t->isPaused() && !t->isQueued()) m_session->resume(t);
    m_model->refresh();
}

void TorrentApp::remove(const QString &hash, bool deleteFiles)
{
    if (Torrent *t = find(hash)) m_session->remove(t, deleteFiles);
}

void TorrentApp::recheck(const QString &hash) { if (Torrent *t = find(hash)) t->forceRecheck(); }
void TorrentApp::announce(const QString &hash) { if (Torrent *t = find(hash)) t->forceAnnounce(); }
void TorrentApp::setSequential(const QString &hash, bool on) { if (Torrent *t = find(hash)) t->setSequential(on); }

QVariantMap TorrentApp::details(const QString &hash) const
{
    QVariantMap m;
    Torrent *t = find(hash);
    if (!t) return m;
    const MetaInfo &mi = t->meta();
    m["name"] = t->name();
    m["hash"] = t->hashHex();
    m["stateText"] = t->stateText();
    m["error"] = t->errorText();
    m["paused"] = t->isPaused() || t->isQueued();
    m["hasMeta"] = t->hasMetadata();
    m["size"] = double(t->totalSize());
    m["wanted"] = double(t->totalWanted());
    m["done"] = double(t->doneWanted());
    m["downloaded"] = double(t->downloadedTotal());
    m["uploaded"] = double(t->uploadedTotal());
    m["ratio"] = t->ratio();
    m["pieces"] = mi.numPieces;
    m["pieceLength"] = double(mi.pieceLength);
    m["files"] = mi.files.size();
    m["comment"] = mi.comment;
    m["createdBy"] = mi.createdBy;
    m["created"] = double(mi.creationDate);
    m["isPrivate"] = mi.isPrivate;
    m["saveDir"] = QDir::toNativeSeparators(t->saveDir());
    m["added"] = double(t->addedTime()) * 1000;
    m["completed"] = double(t->completedTime()) * 1000;
    m["sequential"] = t->sequential();
    m["magnet"] = t->magnetUri();
    m["swarmSeeds"] = t->swarmSeeds();
    m["swarmLeechers"] = t->swarmLeechers();
    m["known"] = t->knownPeers();
    return m;
}

QVariantList TorrentApp::files(const QString &hash) const
{
    Torrent *t = find(hash);
    return t ? t->filesInfo() : QVariantList();
}

QVariantList TorrentApp::trackers(const QString &hash) const
{
    Torrent *t = find(hash);
    return t ? t->trackersInfo() : QVariantList();
}

QVariantList TorrentApp::peers(const QString &hash) const
{
    Torrent *t = find(hash);
    return t ? t->peersInfo() : QVariantList();
}

void TorrentApp::setFileWanted(const QString &hash, int index, bool wanted)
{
    if (Torrent *t = find(hash)) t->setFileWanted(index, wanted);
}

void TorrentApp::setAllFilesWanted(const QString &hash, bool wanted)
{
    if (Torrent *t = find(hash)) t->setAllFilesWanted(wanted);
}

void TorrentApp::addTracker(const QString &hash, const QString &url)
{
    if (Torrent *t = find(hash)) { t->addTracker(url); t->forceAnnounce(); }
}

QVariantMap TorrentApp::settings() const
{
    SessionSettings s = m_session->settings();
    QVariantMap m;
    m["downloadDir"] = s.downloadDir;
    m["port"] = int(s.port);
    m["maxPeers"] = s.maxPeersPerTorrent;
    m["maxActive"] = s.maxActiveDownloads;
    m["uploadSlots"] = s.uploadSlots;
    m["dlLimit"] = s.downloadLimitKiB;
    m["ulLimit"] = s.uploadLimitKiB;
    m["dht"] = s.dht;
    m["pex"] = s.pex;
    m["seedRatio"] = s.seedRatio;
    m["verifyTls"] = s.verifyTls;
    m["encryption"] = s.encryption;
    m["upnp"] = s.upnp;
    return m;
}

QString TorrentApp::upnpStatus() const
{
    return m_session->upnpStatus();
}

void TorrentApp::saveSettings(const QVariantMap &m)
{
    SessionSettings s = m_session->settings();
    if (m.contains("downloadDir")) s.downloadDir = m["downloadDir"].toString();
    if (m.contains("port")) s.port = quint16(qBound(1024, m["port"].toInt(), 65535));
    if (m.contains("maxPeers")) s.maxPeersPerTorrent = qBound(5, m["maxPeers"].toInt(), 200);
    if (m.contains("maxActive")) s.maxActiveDownloads = qBound(0, m["maxActive"].toInt(), 20);
    if (m.contains("uploadSlots")) s.uploadSlots = qBound(1, m["uploadSlots"].toInt(), 20);
    if (m.contains("dlLimit")) s.downloadLimitKiB = qMax(0, m["dlLimit"].toInt());
    if (m.contains("ulLimit")) s.uploadLimitKiB = qMax(0, m["ulLimit"].toInt());
    if (m.contains("dht")) s.dht = m["dht"].toBool();
    if (m.contains("pex")) s.pex = m["pex"].toBool();
    if (m.contains("seedRatio")) s.seedRatio = qMax(0.0, m["seedRatio"].toDouble());
    if (m.contains("verifyTls")) s.verifyTls = m["verifyTls"].toBool();
    if (m.contains("encryption")) s.encryption = qBound(0, m["encryption"].toInt(), 2);
    if (m.contains("upnp")) s.upnp = m["upnp"].toBool();
    m_session->setSettings(s);
    emit settingsChanged();
}

QString TorrentApp::clipboardText() const
{
    return QApplication::clipboard()->text().trimmed();
}

void TorrentApp::copyText(const QString &text)
{
    QApplication::clipboard()->setText(text);
    emit toast(tr("Copied"));
}

bool TorrentApp::openPath(const QString &path)
{
    if (!QFileInfo(path).exists()) { emit toast(tr("Not downloaded yet")); return false; }
    bool ok = QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    if (!ok) emit toast(tr("No app to open this file"));
    return ok;
}

QString TorrentApp::tlsInfo() const { return HttpRequest::tlsInfo(); }
