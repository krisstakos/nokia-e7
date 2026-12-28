#include "localsend.h"
#include "httpserver.h"
#include "json.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QBuffer>
#include <QSettings>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>
#include <QUuid>
#include <QNetworkInterface>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QNetworkSession>
#include <QNetworkConfigurationManager>
#include <QNetworkProxy>
#include <QSslConfiguration>
#include <QDebug>

static const quint16 kPort = 53317;
static const char *kMulticast = "224.0.0.167";
static const char *kApi = "/api/localsend/v2/";
static const int kScanParallel = 16;
static const int kHistoryMax = 60;

static QString peerBase(const QString &protocol, const QHostAddress &ip, int port)
{
    QString host = ip.toString();
    if (ip.protocol() == QAbstractSocket::IPv6Protocol) {
        const Q_IPV6ADDR bytes = ip.toIPv6Address();
        bool mapped = bytes[10] == 0xff && bytes[11] == 0xff;
        for (int i = 0; i < 10 && mapped; ++i)
            mapped = bytes[i] == 0;
        if (mapped) {
            const quint32 address = (quint32(bytes[12]) << 24) | (quint32(bytes[13]) << 16)
                                  | (quint32(bytes[14]) << 8) | quint32(bytes[15]);
            host = QHostAddress(address).toString();
        } else {
            host = "[" + host + "]";
        }
    }
    return QString("%1://%2:%3").arg(protocol, host).arg(port);
}

static QString uid()
{
    QString s = QUuid::createUuid().toString();
    return s.mid(1, s.size() - 2);
}

static QString mimeFor(const QString &name)
{
    static const char *map[][2] = {
        {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"png", "image/png"}, {"gif", "image/gif"},
        {"bmp", "image/bmp"}, {"webp", "image/webp"}, {"svg", "image/svg+xml"},
        {"mp4", "video/mp4"}, {"3gp", "video/3gpp"}, {"mkv", "video/x-matroska"}, {"avi", "video/x-msvideo"},
        {"mov", "video/quicktime"}, {"wmv", "video/x-ms-wmv"},
        {"mp3", "audio/mpeg"}, {"aac", "audio/aac"}, {"m4a", "audio/mp4"}, {"wav", "audio/wav"},
        {"ogg", "audio/ogg"}, {"amr", "audio/amr"}, {"wma", "audio/x-ms-wma"}, {"flac", "audio/flac"},
        {"txt", "text/plain"}, {"html", "text/html"}, {"htm", "text/html"}, {"csv", "text/csv"},
        {"pdf", "application/pdf"}, {"zip", "application/zip"}, {"apk", "application/vnd.android.package-archive"},
        {"sis", "application/vnd.symbian.install"}, {"sisx", "x-epoc/x-sisx-app"},
        {"doc", "application/msword"}, {"docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document"},
        {"xls", "application/vnd.ms-excel"}, {"xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"},
        {"ppt", "application/vnd.ms-powerpoint"}, {"pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation"},
        {"vcf", "text/vcard"}, {"jar", "application/java-archive"},
    };
    QString ext = QFileInfo(name).suffix().toLower();
    for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); ++i)
        if (ext == QLatin1String(map[i][0])) return QLatin1String(map[i][1]);
    return "application/octet-stream";
}

// A peer's file name, made safe for FAT/Symbian. Subfolders ("dir/a.jpg",
// sent with folders) are kept, minus anything that climbs out.
static QString safeName(const QString &in)
{
    QStringList parts;
    foreach (QString p, QString(in).replace('\\', '/').split('/', QString::SkipEmptyParts)) {
        if (p == "." || p == "..") continue;
        QString out;
        for (int i = 0; i < p.size(); ++i) {
            QChar c = p.at(i);
            out.append(c.unicode() < 32 || QString("<>:\"|?*").contains(c) ? QChar('_') : c);
        }
        out = out.trimmed();
        while (out.endsWith('.')) out.chop(1);
        if (!out.isEmpty()) parts << out.left(120);
    }
    return parts.isEmpty() ? QString("file") : parts.join("/");
}

LocalSend::LocalSend(QObject *parent)
    : QObject(parent), m_quickSave(false), m_httpOnly(false), m_online(false), m_http(0), m_udp(0), m_announceBurst(0),
      m_nam(0), m_mgr(0), m_session(0), m_scanTotal(0), m_scanDone(0), m_inFlight(0),
      m_dir(None), m_state(Finished), m_dirty(false)
{
    qsrand(uint(QDateTime::currentDateTime().toTime_t()) ^ uint(quintptr(this)));
    QSettings s;
    m_fingerprint = s.value("fingerprint").toString();
    if (m_fingerprint.isEmpty()) {
        m_fingerprint = uid().remove('-');
        s.setValue("fingerprint", m_fingerprint);
    }
    m_alias = s.value("alias").toString();
    if (m_alias.isEmpty()) {
        m_alias = randomAlias();
        s.setValue("alias", m_alias);
    }
    m_quickSave = s.value("quickSave", false).toBool();
    m_httpOnly = s.value("httpOnly", false).toBool();
    QString def;
#ifdef Q_OS_SYMBIAN
    // E: is the E7's 16 GB mass memory; F: a memory card on phones that have one.
    def = QDir("E:/").exists() ? "E:/LocalSend" : "C:/Data/LocalSend";
#else
    def = QDir::homePath() + "/LocalSend";
#endif
    m_saveDir = s.value("saveDir", def).toString();
    m_history = Json::parse(s.value("history").toByteArray()).toList();

    m_flush = new QTimer(this);
    m_flush->setInterval(250);
    m_flush->setSingleShot(true);
    connect(m_flush, SIGNAL(timeout()), this, SLOT(flushTransfer()));

    m_announceTimer = new QTimer(this);
    m_announceTimer->setSingleShot(true);
    connect(m_announceTimer, SIGNAL(timeout()), this, SLOT(announce()));
}

LocalSend::~LocalSend()
{
    for (int i = 0; i < m_files.size(); ++i) delete m_files[i].file;
}

QString LocalSend::randomAlias() const
{
    static const char *adj[] = {"Nice", "Smart", "Clever", "Brave", "Calm", "Quick", "Happy", "Shiny",
                                "Cosmic", "Silent", "Sunny", "Lucky", "Bold", "Witty", "Mellow", "Swift"};
    static const char *fruit[] = {"Mango", "Kiwi", "Banana", "Cherry", "Peach", "Lemon", "Plum", "Apple",
                                  "Papaya", "Grape", "Melon", "Lime", "Apricot", "Pear", "Fig", "Coconut"};
    return QString("%1 %2").arg(adj[qrand() % 16]).arg(fruit[qrand() % 16]);
}

QString LocalSend::deviceModel() const
{
    return "Nokia E7";
}

void LocalSend::setAlias(const QString &a)
{
    QString t = a.trimmed();
    if (t.isEmpty() || t == m_alias) return;
    m_alias = t.left(40);
    QSettings().setValue("alias", m_alias);
    emit settingsChanged();
    announce();
}

void LocalSend::setSaveDir(const QString &d)
{
    if (d.isEmpty() || d == m_saveDir) return;
    m_saveDir = d;
    QSettings().setValue("saveDir", d);
    emit settingsChanged();
}

void LocalSend::setQuickSave(bool q)
{
    if (q == m_quickSave) return;
    m_quickSave = q;
    QSettings().setValue("quickSave", q);
    emit settingsChanged();
}

void LocalSend::setHttpOnly(bool enabled)
{
    if (m_httpOnly == enabled) return;
    m_httpOnly = enabled;
    QSettings().setValue("httpOnly", enabled);
    emit settingsChanged();
}

QString LocalSend::formatSize(double b) const
{
    if (b < 1024) return QString::number(qint64(b)) + " B";
    if (b < 1024 * 1024) return QString::number(b / 1024, 'f', b < 10240 ? 1 : 0) + " KB";
    if (b < 1024.0 * 1024 * 1024) return QString::number(b / 1048576, 'f', 1) + " MB";
    return QString::number(b / 1073741824.0, 'f', 2) + " GB";
}

// ---------------------------------------------------------------------------
// network bring-up

void LocalSend::start()
{
    if (m_session || m_http) return;
    m_mgr = new QNetworkConfigurationManager(this);
    if (m_mgr->capabilities() & QNetworkConfigurationManager::NetworkSessionRequired) {
        // LocalSend only makes sense on WLAN: prefer a WLAN access point in
        // range, so the phone doesn't ask (or worse, pick packet data).
        QNetworkConfiguration cfg;
        foreach (const QNetworkConfiguration &c, m_mgr->allConfigurations(QNetworkConfiguration::Discovered)) {
            if (c.bearerName() == "WLAN" && c.type() == QNetworkConfiguration::InternetAccessPoint) { cfg = c; break; }
        }
        if (!cfg.isValid()) cfg = m_mgr->defaultConfiguration();
        m_session = new QNetworkSession(cfg, this);
        connect(m_session, SIGNAL(opened()), this, SLOT(onSessionOpened()));
        connect(m_session, SIGNAL(error(QNetworkSession::SessionError)), this, SLOT(onSessionError()));
        m_netError = tr("Connecting to Wi-Fi...");
        emit networkChanged();
        m_session->open();
        return;
    }
    startServices();
}

void LocalSend::onSessionOpened()
{
    startServices();
}

void LocalSend::onSessionError()
{
    m_netError = tr("No Wi-Fi: %1").arg(m_session->errorString());
    m_online = false;
    emit networkChanged();
}

void LocalSend::detectIp()
{
    QList<QHostAddress> cands;
    if (m_session && m_session->interface().isValid())
        foreach (const QNetworkAddressEntry &e, m_session->interface().addressEntries()) cands << e.ip();
    cands << QNetworkInterface::allAddresses();
    m_ip = QHostAddress();
    foreach (const QHostAddress &a, cands) {
        if (a.protocol() != QAbstractSocket::IPv4Protocol || a == QHostAddress::LocalHost) continue;
        QString s = a.toString();
        if (s.startsWith("169.254.")) continue;
        // Docker / VPN style addresses lose to the usual home LAN ranges.
        bool lan = s.startsWith("192.168.") || s.startsWith("10.");
        if (m_ip.isNull() || (lan && !m_ip.toString().startsWith("192.168."))) m_ip = a;
        if (s.startsWith("192.168.")) break;
    }
}

void LocalSend::startServices()
{
    if (!m_nam) {
        m_nam = new QNetworkAccessManager(this);
        m_nam->setProxy(QNetworkProxy::NoProxy);
        if (m_session) m_nam->setConfiguration(m_session->configuration());
        connect(m_nam, SIGNAL(sslErrors(QNetworkReply*,QList<QSslError>)),
                this, SLOT(onSslErrors(QNetworkReply*,QList<QSslError>)));
    }
    detectIp();
    if (!m_http) {
        m_http = new HttpServer(this);
        connect(m_http, SIGNAL(headersReady(HttpConnection*)), this, SLOT(onHeaders(HttpConnection*)));
        connect(m_http, SIGNAL(requestReady(HttpConnection*)), this, SLOT(onRequest(HttpConnection*)));
        connect(m_http, SIGNAL(aborted(HttpConnection*)), this, SLOT(onAborted(HttpConnection*)));
    }
    if (!m_http->isListening() && !m_http->listen(kPort)) {
        m_netError = tr("Port %1 is busy: %2").arg(kPort).arg(m_http->errorString());
        m_online = false;
        emit networkChanged();
        return;
    }
    if (!m_udp) {
        m_udp = new QUdpSocket(this);
        // Shared, so a second LocalSend on the same machine (simulator) still works.
        if (!m_udp->bind(QHostAddress::Any, kPort, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint))
            qWarning("[localsend] udp bind: %s", qPrintable(m_udp->errorString()));
        connect(m_udp, SIGNAL(readyRead()), this, SLOT(onDatagram()));
    }
    m_online = true;
    m_netError.clear();
    emit networkChanged();
    refresh();
}

QVariantMap LocalSend::info(bool full) const
{
    QVariantMap m;
    m["alias"] = m_alias;
    m["version"] = "2.1";
    m["deviceModel"] = deviceModel();
    m["deviceType"] = "mobile";
    m["fingerprint"] = m_fingerprint;
    m["download"] = false;
    if (full) {
        m["port"] = int(kPort);
        m["protocol"] = "http";
    }
    return m;
}

// ---------------------------------------------------------------------------
// discovery

void LocalSend::refresh()
{
    if (!m_online) { start(); return; }
    detectIp();
    emit networkChanged();
    if (!m_devices.isEmpty()) {
        m_devices.clear();
        emit devicesChanged();
    }
    m_announceBurst = 0;
    announce();
}

void LocalSend::announce()
{
    if (!m_udp || !m_online) return;
    QVariantMap m = info(true);
    m["announce"] = true;
    m["announcement"] = true;   // protocol v1 name, harmless for v2
    m_udp->writeDatagram(Json::stringify(m), QHostAddress(QString(kMulticast)), kPort);
    // A short burst (UDP gets lost on busy WLANs), then a slow heartbeat so
    // peers that open LocalSend later still see us.
    static const int burst[] = {800, 2000, 4000};
    m_announceTimer->start(m_announceBurst < 3 ? burst[m_announceBurst++] : 20000);
}

void LocalSend::onDatagram()
{
    while (m_udp->hasPendingDatagrams()) {
        QByteArray d;
        d.resize(int(m_udp->pendingDatagramSize()));
        QHostAddress from;
        m_udp->readDatagram(d.data(), d.size(), &from);
        QVariantMap m = Json::parse(d).toMap();
        if (m.isEmpty() || m.value("fingerprint").toString() == m_fingerprint) continue;
        addDevice(m, from, "https");
        if (m.value("announce").toBool() || m.value("announcement").toBool()) {
            // Answer the way LocalSend does: /register over HTTP(S), so the
            // peer learns about us without another multicast.
            QString proto = m.value("protocol", "https").toString();
            if (m_httpOnly && proto != "http") continue;
            QHostAddress ip = from;
            int port = m.value("port", kPort).toInt();
            QNetworkRequest req = request(peerBase(proto, ip, port), "register");
            QNetworkReply *r = m_nam->post(req, Json::stringify(info(true)));
            connect(r, SIGNAL(finished()), r, SLOT(deleteLater()));
        }
    }
}

void LocalSend::addDevice(const QVariantMap &m, const QHostAddress &ip, const QString &fallbackProtocol)
{
    QString fp = m.value("fingerprint").toString();
    if (fp == m_fingerprint || ip.isNull()) return;
    if (fp.isEmpty()) fp = ip.toString();
    Device d;
    d.fingerprint = fp;
    d.alias = m.value("alias").toString();
    d.model = m.value("deviceModel").toString();
    d.type = m.value("deviceType", "desktop").toString();
    d.protocol = m.value("protocol", fallbackProtocol).toString();
    d.port = m.value("port", kPort).toInt();
    d.ip = ip;
    if (d.port <= 0) d.port = kPort;
    if (d.protocol != "http" && d.protocol != "https") d.protocol = fallbackProtocol;
    if (d.alias.isEmpty()) d.alias = ip.toString();
    for (int i = 0; i < m_devices.size(); ++i) {
        if (m_devices[i].fingerprint == fp || m_devices[i].ip == ip) {
            m_devices[i] = d;
            emit devicesChanged();
            return;
        }
    }
    m_devices << d;
    emit devicesChanged();
}

QVariantList LocalSend::devices() const
{
    QVariantList l;
    foreach (const Device &d, m_devices) {
        QVariantMap m;
        m["fingerprint"] = d.fingerprint;
        m["alias"] = d.alias;
        m["deviceModel"] = d.model;
        m["deviceType"] = d.type;
        m["ip"] = d.ip.toString();
        m["port"] = d.port;
        m["protocol"] = d.protocol;
        l << m;
    }
    return l;
}

QNetworkRequest LocalSend::request(const QString &base, const QString &path) const
{
    QNetworkRequest req(QUrl::fromEncoded((base + kApi + path).toUtf8()));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    if (base.startsWith("https")) {
        QSslConfiguration ssl = req.sslConfiguration();
        // Negotiate the best TLS version supported by Qt's SSL backend.
        // LocalSend certificates are self-signed by design.
        ssl.setProtocol(QSsl::AnyProtocol);
        ssl.setPeerVerifyMode(QSslSocket::VerifyNone);
        req.setSslConfiguration(ssl);
    }
    return req;
}

void LocalSend::onSslErrors(QNetworkReply *r, const QList<QSslError> &)
{
    r->ignoreSslErrors();
}

int LocalSend::scanProgress() const
{
    return m_scanTotal ? m_scanDone * 100 / m_scanTotal : 0;
}

void LocalSend::scan()
{
    if (!m_online) { start(); return; }
    if (m_scanTotal) return;
    detectIp();
    if (m_ip.isNull()) { emit toast(tr("No IP address")); return; }
    quint32 base = m_ip.toIPv4Address() & 0xFFFFFF00u;
    m_scanQueue.clear();
    for (quint32 i = 1; i < 255; ++i) {
        QHostAddress a(base | i);
        if (a != m_ip) m_scanQueue << a;
    }
    m_scanTotal = m_scanQueue.size();
    m_scanDone = 0;
    emit scanningChanged();
    pumpScan();
}

void LocalSend::pumpScan()
{
    while (m_inFlight < kScanParallel && !m_scanQueue.isEmpty())
        probe(m_scanQueue.takeFirst(), m_httpOnly ? "http" : "https", 3000, false);
    if (m_scanTotal && m_scanQueue.isEmpty() && m_inFlight == 0) {
        m_scanTotal = 0;
        emit scanningChanged();
    }
}

void LocalSend::addByAddress(const QString &text)
{
    if (!m_online) { start(); return; }
    QString t = text.trimmed();
    QHostAddress a;
    if (!a.setAddress(t)) {
        // "42" means 42 on our own /24.
        bool ok = false;
        int last = t.toInt(&ok);
        if (ok && last > 0 && last < 255 && !m_ip.isNull()) a = QHostAddress((m_ip.toIPv4Address() & 0xFFFFFF00u) | quint32(last));
        else { emit toast(tr("Not an IP address")); return; }
    }
    probe(a, m_httpOnly ? "http" : "https", 6000, true);
}

void LocalSend::probe(const QHostAddress &ip, const QString &protocol, int timeoutMs, bool manual)
{
    QNetworkRequest req = request(peerBase(protocol, ip, kPort), "register");
    QNetworkReply *r = m_nam->post(req, Json::stringify(info(true)));
    r->setProperty("ip", ip.toString());
    r->setProperty("proto", protocol);
    r->setProperty("manual", manual);
    r->setProperty("timeout", timeoutMs);
    ++m_inFlight;
    connect(r, SIGNAL(finished()), this, SLOT(onProbeFinished()));
    QTimer *t = new QTimer(r);
    t->setSingleShot(true);
    connect(t, SIGNAL(timeout()), this, SLOT(probeTimeout()));
    t->start(timeoutMs);
}

void LocalSend::probeTimeout()
{
    if (QNetworkReply *r = qobject_cast<QNetworkReply *>(sender()->parent())) {
        r->setProperty("timedOut", true);
        r->abort();
    }
}

void LocalSend::onProbeFinished()
{
    QNetworkReply *r = qobject_cast<QNetworkReply *>(sender());
    if (!r) return;
    r->deleteLater();
    --m_inFlight;
    QHostAddress ip(r->property("ip").toString());
    QString proto = r->property("proto").toString();
    bool manual = r->property("manual").toBool();
    int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    bool retried = false;
    if (r->error() == QNetworkReply::NoError && status == 200) {
        QVariantMap m = Json::parse(r->readAll()).toMap();
        if (!m.isEmpty()) {
            m["protocol"] = proto;   // what actually worked
            if (!m.contains("port")) m["port"] = int(kPort);
            addDevice(m, ip, proto);
            if (manual) emit toast(tr("Found %1").arg(m.value("alias").toString()));
        }
    } else if (proto == "https" && !r->property("timedOut").toBool()
               && r->error() != QNetworkReply::ConnectionRefusedError
               && r->error() != QNetworkReply::HostNotFoundError) {
        // Something answered on 53317 but not with TLS: a peer with
        // encryption switched off. Ask again over plain HTTP.
        probe(ip, "http", r->property("timeout").toInt(), manual);
        retried = true;
    } else if (manual) {
        emit toast(tr("No LocalSend at %1").arg(ip.toString()));
    }
    if (!manual && !retried) {
        ++m_scanDone;
        emit scanningChanged();
    }
    pumpScan();
}

// ---------------------------------------------------------------------------
// HTTP server: routes

void LocalSend::onHeaders(HttpConnection *c)
{
    QString p = c->path();
    if (p == "/api/localsend/v2/upload" || p == "/api/localsend/v1/send")
        handleUploadHeaders(c);
}

void LocalSend::onRequest(HttpConnection *c)
{
    QString p = c->path();
    QByteArray m = c->method();
    if (p == "/api/localsend/v2/upload" || p == "/api/localsend/v1/send") { finishUpload(c); return; }
    if ((p == "/api/localsend/v2/info" || p == "/api/localsend/v1/info") && m == "GET") {
        c->respond(200, Json::stringify(info(false)));
        return;
    }
    if ((p == "/api/localsend/v2/register" || p == "/api/localsend/v1/register") && m == "POST") {
        addDevice(Json::parse(c->body()).toMap(), c->peer(), "https");
        c->respond(200, Json::stringify(info(false)));
        return;
    }
    if (p == "/api/localsend/v2/prepare-upload" && m == "POST") { handlePrepare(c); return; }
    if (p == "/api/localsend/v1/send-request" && m == "POST") { handlePrepare(c); return; }
    if ((p == "/api/localsend/v2/cancel" || p == "/api/localsend/v1/cancel") && m == "POST") { handleCancel(c); return; }
    c->respond(404, "{\"message\":\"not found\"}");
}

void LocalSend::onAborted(HttpConnection *c)
{
    if (c == m_pending) {
        // The sender gave up (or cancelled) while we were asking the user.
        m_pending = 0;
        m_incoming.clear();
        emit incomingChanged();
        emit toast(tr("%1 cancelled").arg(m_pendingFrom));
        return;
    }
    if (m_dir != Receive) return;
    for (int i = 0; i < m_files.size(); ++i) {
        XFile &f = m_files[i];
        if (f.conn == c || (f.status == "running" && !f.conn)) {
            if (f.file) { f.file->close(); f.file->remove(); delete f.file; f.file = 0; }
            f.status = "failed";
            f.conn = 0;
        }
    }
    markDirty();
    checkReceiveDone();
}

// ---------------------------------------------------------------------------
// receiving

void LocalSend::handlePrepare(HttpConnection *c)
{
    bool ok = false;
    QVariantMap req = Json::parse(c->body(), &ok).toMap();
    QVariantMap files = req.value("files").toMap();
    if (!ok || files.isEmpty()) { c->respond(400, "{\"message\":\"bad request\"}"); return; }
    if (m_pending || (m_dir != None && (m_state == Waiting || m_state == Running))) {
        c->respond(409, "{\"message\":\"Blocked by another session\"}");
        return;
    }
    QVariantMap from = req.value("info").toMap();
    if (!from.isEmpty()) addDevice(from, c->peer(), "https");
    QString alias = from.value("alias", c->peer().toString()).toString();

    // A text message: one text/plain file with the text as its preview.
    if (files.size() == 1) {
        QVariantMap f = files.begin().value().toMap();
        if (f.value("fileType").toString().startsWith("text/plain") && f.contains("preview")) {
            QString text = f.value("preview").toString();
            c->respond(204);   // nothing to upload: the preview is the message
            QVariantMap h;
            h["kind"] = "text";
            h["name"] = text.left(80);
            h["text"] = text;
            h["from"] = alias;
            h["time"] = QDateTime::currentDateTime().toTime_t();
            addHistory(h);
            QVariantMap in;
            in["kind"] = "text";
            in["from"] = alias;
            in["text"] = text;
            m_incoming = in;
            emit incomingChanged();
            emit message(alias, text);
            return;
        }
    }

    m_pending = c;
    m_pendingFiles = files;
    m_pendingFrom = alias;
    QVariantList list;
    qint64 total = 0;
    for (QVariantMap::const_iterator it = files.constBegin(); it != files.constEnd(); ++it) {
        QVariantMap f = it.value().toMap();
        QVariantMap e;
        e["name"] = f.value("fileName").toString();
        e["size"] = f.value("size").toDouble();
        e["mime"] = f.value("fileType").toString();
        total += f.value("size").toLongLong();
        list << e;
    }
    QVariantMap in;
    in["kind"] = "files";
    in["from"] = alias;
    in["model"] = from.value("deviceModel").toString();
    in["deviceType"] = from.value("deviceType").toString();
    in["files"] = list;
    in["count"] = list.size();
    in["total"] = double(total);
    m_incoming = in;
    if (m_quickSave) { acceptPending(); return; }
    emit incomingChanged();
}

void LocalSend::accept()
{
    if (m_incoming.value("kind") == "text") { dismissMessage(); return; }
    acceptPending();
}

void LocalSend::dismissMessage()
{
    m_incoming.clear();
    emit incomingChanged();
}

void LocalSend::decline()
{
    if (m_pending) m_pending->respond(403, "{\"message\":\"Declined\"}");
    m_pending = 0;
    m_incoming.clear();
    emit incomingChanged();
}

void LocalSend::acceptPending()
{
    if (!m_pending) { m_incoming.clear(); emit incomingChanged(); return; }
    if (!QDir().mkpath(m_saveDir)) {
        m_pending->respond(500, "{\"message\":\"cannot write\"}");
        m_pending = 0;
        m_incoming.clear();
        emit incomingChanged();
        emit toast(tr("Cannot create %1").arg(m_saveDir));
        return;
    }
    resetTransfer();
    m_dir = Receive;
    m_session_id = uid();
    m_peer = m_pendingFrom;
    QVariantMap tokens;
    for (QVariantMap::const_iterator it = m_pendingFiles.constBegin(); it != m_pendingFiles.constEnd(); ++it) {
        QVariantMap f = it.value().toMap();
        XFile x;
        x.id = f.value("id", it.key()).toString();
        x.name = safeName(f.value("fileName").toString());
        x.mime = f.value("fileType").toString();
        x.size = f.value("size").toLongLong();
        x.done = 0;
        x.token = uid();
        x.status = "pending";
        x.file = 0;
        tokens[x.id] = x.token;
        m_files << x;
    }
    QVariantMap resp;
    resp["sessionId"] = m_session_id;
    resp["files"] = tokens;
    m_pending->respond(200, Json::stringify(resp));
    m_pending = 0;
    m_incoming.clear();
    emit incomingChanged();
    setTransferState(Running);
}

QString LocalSend::uniquePath(const QString &name) const
{
    QString path = m_saveDir + "/" + name;
    QFileInfo fi(path);
    QDir().mkpath(fi.absolutePath());
    if (!fi.exists()) return path;
    QString base = fi.completeBaseName(), ext = fi.suffix();
    for (int n = 1; n < 1000; ++n) {
        QString p = fi.absolutePath() + "/" + base + QString(" (%1)").arg(n) + (ext.isEmpty() ? QString() : "." + ext);
        if (!QFileInfo(p).exists()) return p;
    }
    return path + "." + uid().left(8);
}

void LocalSend::handleUploadHeaders(HttpConnection *c)
{
    if (c->method() != "POST") { c->respond(405); return; }
    if (m_dir != Receive || m_state != Running || c->query("sessionId") != m_session_id) {
        c->respond(403, "{\"message\":\"Invalid session\"}");
        return;
    }
    QString id = c->query("fileId"), token = c->query("token");
    for (int i = 0; i < m_files.size(); ++i) {
        XFile &f = m_files[i];
        if (f.id != id) continue;
        if (f.token != token) { c->respond(403, "{\"message\":\"Invalid token\"}"); return; }
        if (f.status == "running" || f.status == "done") { c->respond(409, "{\"message\":\"Already received\"}"); return; }
        f.path = uniquePath(f.name);
        f.file = new QFile(f.path);
        if (!f.file->open(QIODevice::WriteOnly)) {
            delete f.file;
            f.file = 0;
            f.status = "failed";
            c->respond(500, "{\"message\":\"cannot write\"}");
            markDirty();
            checkReceiveDone();
            return;
        }
        f.status = "running";
        f.done = 0;
        f.conn = c;
        c->setSink(f.file);
        connect(c, SIGNAL(progress(qint64)), this, SLOT(onUploadProgress(qint64)), Qt::UniqueConnection);
        markDirty();
        return;
    }
    c->respond(403, "{\"message\":\"Unknown file\"}");
}

void LocalSend::onUploadProgress(qint64 received)
{
    HttpConnection *c = qobject_cast<HttpConnection *>(sender());
    for (int i = 0; i < m_files.size(); ++i)
        if (m_files[i].conn == c) { m_files[i].done = received; break; }
    markDirty();
}

void LocalSend::finishUpload(HttpConnection *c)
{
    for (int i = 0; i < m_files.size(); ++i) {
        XFile &f = m_files[i];
        if (f.conn != c || m_dir != Receive) continue;
        disconnect(c, SIGNAL(progress(qint64)), this, SLOT(onUploadProgress(qint64)));
        f.conn = 0;
        bool good = f.file && f.file->flush();
        if (f.file) { f.file->close(); delete f.file; f.file = 0; }
        f.done = c->received();
        if (good) {
            f.status = "done";
            c->respond(200);
            QVariantMap h;
            h["kind"] = "file";
            h["name"] = QFileInfo(f.path).fileName();
            h["path"] = f.path;
            h["size"] = double(f.done);
            h["mime"] = f.mime;
            h["from"] = m_peer;
            h["time"] = QDateTime::currentDateTime().toTime_t();
            addHistory(h);
        } else {
            f.status = "failed";
            QFile::remove(f.path);
            c->respond(500, "{\"message\":\"write failed\"}");
        }
        markDirty();
        checkReceiveDone();
        return;
    }
    if (!c->responded()) c->respond(403, "{\"message\":\"Invalid session\"}");
}

void LocalSend::handleCancel(HttpConnection *c)
{
    c->respond(200);
    if (m_dir == Receive && (m_state == Running || m_state == Waiting)
        && (c->query("sessionId").isEmpty() || c->query("sessionId") == m_session_id)) {
        for (int i = 0; i < m_files.size(); ++i) {
            XFile &f = m_files[i];
            if (f.file) { f.file->close(); f.file->remove(); delete f.file; f.file = 0; }
            if (f.status != "done") f.status = "skipped";
        }
        setTransferState(Cancelled, tr("%1 cancelled the transfer").arg(m_peer));
    } else if (m_pending) {
        HttpConnection *p = m_pending;
        p->respond(403, "{\"message\":\"Cancelled\"}");
        onAborted(p);
    }
}

void LocalSend::checkReceiveDone()
{
    if (m_dir != Receive || m_state != Running) return;
    int ok = 0, failed = 0;
    foreach (const XFile &f, m_files) {
        if (f.status == "pending" || f.status == "running") return;
        if (f.status == "done") ++ok; else ++failed;
    }
    if (failed) setTransferState(Failed, tr("%1 of %2 files failed").arg(failed).arg(m_files.size()));
    else setTransferState(Finished, tr("Saved to %1").arg(QDir::toNativeSeparators(m_saveDir)));
}

// ---------------------------------------------------------------------------
// sending

void LocalSend::sendTo(const QString &fingerprint, const QStringList &paths, const QString &text)
{
    if (m_dir != None && (m_state == Waiting || m_state == Running)) { emit toast(tr("A transfer is already running")); return; }
    const Device *dev = 0;
    for (int i = 0; i < m_devices.size(); ++i) if (m_devices[i].fingerprint == fingerprint) dev = &m_devices[i];
    if (!dev) { emit toast(tr("Device is gone, refresh")); return; }
    if (m_httpOnly && dev->protocol != "http") {
        emit toast(tr("Turn off Encryption on %1, then refresh Send.").arg(dev->alias));
        return;
    }

    resetTransfer();
    m_dir = Send;
    m_peer = dev->alias;
    m_base = peerBase(dev->protocol, dev->ip, dev->port);

    QVariantMap files;
    foreach (const QString &p, paths) {
        QFileInfo fi(p);
        if (!fi.isFile()) continue;
        XFile x;
        x.id = uid();
        x.name = fi.fileName();
        x.path = fi.absoluteFilePath();
        x.size = fi.size();
        x.mime = mimeFor(x.name);
        x.done = 0;
        x.status = "pending";
        x.file = 0;
        m_files << x;
    }
    if (!text.isEmpty()) {
        XFile x;
        x.id = uid();
        x.name = x.id + ".txt";
        x.text = text.toUtf8();
        x.size = x.text.size();
        x.mime = "text/plain";
        x.done = 0;
        x.status = "pending";
        x.file = 0;
        m_files << x;
    }
    if (m_files.isEmpty()) { m_dir = None; emit toast(tr("Nothing to send")); return; }
    foreach (const XFile &x, m_files) {
        QVariantMap f;
        f["id"] = x.id;
        f["fileName"] = x.name;
        f["size"] = double(x.size);
        f["fileType"] = x.mime;
        if (!x.text.isEmpty()) f["preview"] = QString::fromUtf8(x.text);
        files[x.id] = f;
    }
    QVariantMap body;
    body["info"] = info(true);
    body["files"] = files;
    QNetworkReply *r = m_nam->post(request(m_base, "prepare-upload"), Json::stringify(body));
    m_reply = r;
    connect(r, SIGNAL(finished()), this, SLOT(onPrepareFinished()));
    setTransferState(Waiting, tr("Waiting for %1 to accept...").arg(m_peer));
}

void LocalSend::onPrepareFinished()
{
    QNetworkReply *r = qobject_cast<QNetworkReply *>(sender());
    if (!r) return;
    r->deleteLater();
    if (r != m_reply || m_dir != Send || m_state != Waiting) return;
    m_reply = 0;
    int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (r->error() != QNetworkReply::NoError && status == 0) {
        const bool https = r->url().scheme() == "https";
        if (https && (r->error() == QNetworkReply::SslHandshakeFailedError
                      || r->error() == QNetworkReply::RemoteHostClosedError
                      || !QSslSocket::supportsSsl())) {
            finishSend(Failed, tr("HTTPS connection failed. Turn off Encryption in LocalSend on the receiving device, then refresh Send and retry."));
        } else {
            finishSend(Failed, tr("Could not reach %1 (%2): %3")
                       .arg(m_peer, m_base, r->errorString()));
        }
        return;
    }
    if (status == 204) {   // e.g. a text message: shown from the preview
        for (int i = 0; i < m_files.size(); ++i) { m_files[i].status = "done"; m_files[i].done = m_files[i].size; }
        finishSend(Finished, tr("Delivered"));
        return;
    }
    if (status == 403) { finishSend(Declined, tr("%1 declined").arg(m_peer)); return; }
    if (status == 409) { finishSend(Failed, tr("%1 is busy with another transfer").arg(m_peer)); return; }
    if (status == 401) { finishSend(Failed, tr("%1 asks for a PIN (not supported)").arg(m_peer)); return; }
    if (status == 429) { finishSend(Failed, tr("Too many requests, try later")); return; }
    if (status != 200) { finishSend(Failed, tr("Transfer request failed (HTTP %1)").arg(status)); return; }
    QVariantMap resp = Json::parse(r->readAll()).toMap();
    m_session_id = resp.value("sessionId").toString();
    QVariantMap tokens = resp.value("files").toMap();
    if (m_session_id.isEmpty() || resp.value("files").type() != QVariant::Map) {
        finishSend(Failed, tr("Invalid upload response from %1").arg(m_peer));
        return;
    }
    for (int i = 0; i < m_files.size(); ++i) {
        XFile &f = m_files[i];
        f.token = tokens.value(f.id).toString();
        if (f.token.isEmpty()) f.status = "skipped";   // the receiver picked a subset
    }
    setTransferState(Running);
    uploadNext();
}

void LocalSend::uploadNext()
{
    for (int i = 0; i < m_files.size(); ++i) {
        XFile &f = m_files[i];
        if (f.status != "pending") continue;
        QIODevice *dev;
        if (f.text.isEmpty() && !f.path.isEmpty()) {
            f.file = new QFile(f.path);
            if (!f.file->open(QIODevice::ReadOnly)) {
                delete f.file;
                f.file = 0;
                f.status = "failed";
                continue;
            }
            dev = f.file;
        } else {
            QBuffer *b = new QBuffer(this);
            b->setData(f.text);
            b->open(QIODevice::ReadOnly);
            dev = b;
        }
        QString q = QString("upload?sessionId=%1&fileId=%2&token=%3")
                        .arg(QString(QUrl::toPercentEncoding(m_session_id)),
                             QString(QUrl::toPercentEncoding(f.id)),
                             QString(QUrl::toPercentEncoding(f.token)));
        QNetworkRequest req = request(m_base, q);
        req.setHeader(QNetworkRequest::ContentTypeHeader, f.mime.isEmpty() ? QString("application/octet-stream") : f.mime);
        req.setHeader(QNetworkRequest::ContentLengthHeader, f.size);
        req.setAttribute(QNetworkRequest::DoNotBufferUploadDataAttribute, true);
        QNetworkReply *r = m_nam->post(req, dev);
        dev->setParent(r);   // QBuffer or QFile goes with the reply
        if (dev == f.file) f.file = 0;
        r->setProperty("index", i);
        f.status = "running";
        m_reply = r;
        connect(r, SIGNAL(uploadProgress(qint64,qint64)), this, SLOT(onSendProgress(qint64,qint64)));
        connect(r, SIGNAL(finished()), this, SLOT(onUploadFinished()));
        markDirty();
        return;
    }
    int failed = 0, done = 0;
    foreach (const XFile &f, m_files) { if (f.status == "failed") ++failed; if (f.status == "done") ++done; }
    if (failed) finishSend(Failed, tr("%1 of %2 files failed").arg(failed).arg(m_files.size()));
    else finishSend(Finished, done ? tr("Sent to %1").arg(m_peer) : tr("Nothing was accepted"));
}

void LocalSend::onSendProgress(qint64 sent, qint64)
{
    QNetworkReply *r = qobject_cast<QNetworkReply *>(sender());
    int i = r ? r->property("index").toInt() : -1;
    if (r != m_reply || m_dir != Send || m_state != Running) return;
    if (i >= 0 && i < m_files.size()) m_files[i].done = sent;
    markDirty();
}

void LocalSend::onUploadFinished()
{
    QNetworkReply *r = qobject_cast<QNetworkReply *>(sender());
    if (!r) return;
    r->deleteLater();
    if (r != m_reply || m_dir != Send || m_state != Running) return;
    m_reply = 0;
    int i = r->property("index").toInt();
    int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (i >= 0 && i < m_files.size()) {
        XFile &f = m_files[i];
        if (r->error() == QNetworkReply::NoError && status / 100 == 2) {
            f.status = "done";
            f.done = f.size;
        } else {
            f.status = "failed";
            qWarning("[localsend] upload %s: %d %s", qPrintable(f.name), status, qPrintable(r->errorString()));
            if (status == 403 || status == 0) {
                // Session gone on the other side (they cancelled) or the link dropped.
                for (int j = 0; j < m_files.size(); ++j) if (m_files[j].status == "pending") m_files[j].status = "skipped";
                finishSend(Failed, status == 403 ? tr("%1 cancelled").arg(m_peer) : r->errorString());
                return;
            }
        }
    }
    uploadNext();
}

void LocalSend::finishSend(State s, const QString &msg)
{
    setTransferState(s, msg);
}

void LocalSend::cancelTransfer()
{
    if (m_dir == Send && (m_state == Waiting || m_state == Running)) {
        if (m_reply) { QNetworkReply *r = m_reply; m_reply = 0; r->abort(); }
        if (!m_session_id.isEmpty()) {
            QNetworkReply *c = m_nam->post(request(m_base, "cancel?sessionId=" + QUrl::toPercentEncoding(m_session_id)), QByteArray());
            connect(c, SIGNAL(finished()), c, SLOT(deleteLater()));
        }
        for (int i = 0; i < m_files.size(); ++i) if (m_files[i].status != "done") m_files[i].status = "skipped";
        setTransferState(Cancelled, tr("Cancelled"));
    } else if (m_dir == Receive && m_state == Running) {
        for (int i = 0; i < m_files.size(); ++i) {
            XFile &f = m_files[i];
            if (f.conn) { HttpConnection *c = f.conn; f.conn = 0; c->setSink(0); c->respond(403); }
            if (f.file) { f.file->close(); f.file->remove(); delete f.file; f.file = 0; }
            if (f.status != "done") f.status = "skipped";
        }
        m_session_id.clear();   // later uploads in this session get 403
        setTransferState(Cancelled, tr("Cancelled"));
    }
}

// ---------------------------------------------------------------------------
// transfer state for QML

void LocalSend::resetTransfer()
{
    for (int i = 0; i < m_files.size(); ++i) delete m_files[i].file;
    m_files.clear();
    m_dir = None;
    m_state = Finished;
    m_peer.clear();
    m_msg.clear();
    m_session_id.clear();
    m_reply = 0;
}

void LocalSend::dismissTransfer()
{
    if (m_state == Waiting || m_state == Running) return;
    resetTransfer();
    emit transferChanged();
}

void LocalSend::setTransferState(State s, const QString &msg)
{
    m_state = s;
    m_msg = msg;
    m_flush->stop();
    flushTransfer();
}

void LocalSend::markDirty()
{
    m_dirty = true;
    if (!m_flush->isActive()) m_flush->start();
}

void LocalSend::flushTransfer()
{
    m_dirty = false;
    emit transferChanged();
}

QVariantMap LocalSend::transfer() const
{
    QVariantMap t;
    if (m_dir == None) return t;
    static const char *names[] = {"waiting", "running", "finished", "declined", "failed", "cancelled"};
    t["direction"] = m_dir == Send ? "send" : "receive";
    t["state"] = names[m_state];
    t["active"] = m_state == Waiting || m_state == Running;
    t["peer"] = m_peer;
    t["message"] = m_msg;
    QVariantList files;
    qint64 total = 0, done = 0;
    foreach (const XFile &f, m_files) {
        QVariantMap m;
        m["name"] = f.text.isEmpty() ? f.name : QString::fromUtf8(f.text.left(60));
        m["size"] = double(f.size);
        m["done"] = double(f.done);
        m["status"] = f.status;
        m["path"] = f.path;
        m["isText"] = !f.text.isEmpty();
        files << m;
        if (f.status != "skipped") { total += f.size; done += qMin(f.done, f.size); }
    }
    t["files"] = files;
    t["total"] = double(total);
    t["done"] = double(done);
    t["progress"] = total > 0 ? double(done) / double(total) : (m_state == Finished ? 1.0 : 0.0);
    return t;
}

// ---------------------------------------------------------------------------
// history and helpers

void LocalSend::addHistory(const QVariantMap &e)
{
    m_history.prepend(e);
    while (m_history.size() > kHistoryMax) m_history.removeLast();
    saveHistory();
}

void LocalSend::saveHistory()
{
    QSettings().setValue("history", Json::stringify(m_history));
    emit historyChanged();
}

void LocalSend::clearHistory()
{
    m_history.clear();
    saveHistory();
}

void LocalSend::removeHistory(int index)
{
    if (index < 0 || index >= m_history.size()) return;
    m_history.removeAt(index);
    saveHistory();
}

void LocalSend::openFile(const QString &path)
{
    if (!QFileInfo(path).exists()) { emit toast(tr("File was moved or deleted")); return; }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) emit toast(tr("No app can open this file"));
}

void LocalSend::copyText(const QString &text)
{
    QApplication::clipboard()->setText(text);
    emit toast(tr("Copied"));
}
