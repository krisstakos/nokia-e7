#include "tracker.h"
#include "bencode.h"
#include "httpclient.h"
#include <QDateTime>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>
#include <QVariant>

static qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

// Percent-encodes raw bytes (QUrl::toPercentEncoding would UTF-8 them first).
static QByteArray pctEncode(const QByteArray &in)
{
    static const char hex[] = "0123456789ABCDEF";
    QByteArray o;
    for (int i = 0; i < in.size(); ++i) {
        uchar c = uchar(in.at(i));
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            o += char(c);
        } else {
            o += '%'; o += hex[c >> 4]; o += hex[c & 15];
        }
    }
    return o;
}

Tracker::Tracker(const QString &url, int tier, QObject *parent)
    : QObject(parent), m_url(url), m_tier(tier), m_status(Idle), m_interval(1800),
      m_seeders(-1), m_leechers(-1), m_lastPeers(0), m_failures(0), m_next(0),
      m_http(0), m_udp(0), m_udpTimer(0), m_udpPort(0), m_lookupId(-1),
      m_connId(0), m_connIdTime(0), m_txn(0), m_udpAttempt(0), m_udpConnecting(false)
{
}

Tracker::~Tracker()
{
    cancel();
}

void Tracker::cancel()
{
    if (m_http) { m_http->abort(); m_http->deleteLater(); m_http = 0; }
    if (m_lookupId >= 0) { QHostInfo::abortHostLookup(m_lookupId); m_lookupId = -1; }
    if (m_udpTimer) m_udpTimer->stop();
    if (m_udp) { m_udp->close(); }
    if (m_status == Working) m_status = Idle;
}

void Tracker::announce(const AnnounceParams &p)
{
    cancel();
    m_params = p;
    m_status = Working;
    m_message = tr("Announcing…");

    if (isUdp()) {
        QUrl u(m_url);
        m_udpPort = quint16(u.port(80));
        if (u.host().isEmpty()) { done(false, tr("bad tracker URL")); return; }
        m_udpAttempt = 0;
        QHostAddress literal;
        if (literal.setAddress(u.host())) {
            QHostInfo hi;
            hi.setAddresses(QList<QHostAddress>() << literal);
            udpLookup(hi);
        } else {
            m_lookupId = QHostInfo::lookupHost(u.host(), this, SLOT(udpLookup(QHostInfo)));
        }
        return;
    }

    QByteArray url = m_url.toUtf8();
    int hash = url.indexOf('#');
    if (hash >= 0) url.truncate(hash);
    url += url.contains('?') ? '&' : '?';
    url += "info_hash=" + pctEncode(p.infoHash);
    url += "&peer_id=" + pctEncode(p.peerId);
    url += "&port=" + QByteArray::number(p.port);
    url += "&uploaded=" + QByteArray::number(p.uploaded);
    url += "&downloaded=" + QByteArray::number(p.downloaded);
    url += "&left=" + QByteArray::number(p.left);
    url += "&compact=1&no_peer_id=1";
    url += "&numwant=" + QByteArray::number(p.numWant);
    url += "&key=" + QByteArray::number(p.key, 16);
    if (!p.event.isEmpty()) url += "&event=" + p.event.toLatin1();

    m_http = new HttpRequest(this);
    connect(m_http, SIGNAL(finished(HttpRequest*)), this, SLOT(httpDone(HttpRequest*)));
    m_http->get(url, 30000);
}

void Tracker::httpDone(HttpRequest *r)
{
    if (r != m_http) return;
    m_http = 0;
    r->deleteLater();
    if (r->status() == 0) { done(false, r->error()); return; }
    QVariant v;
    QString err;
    if (!Bencode::decode(r->body(), &v, &err) || v.type() != QVariant::Map) {
        done(false, r->status() != 200 ? tr("HTTP %1").arg(r->status()) : tr("bad tracker reply: %1").arg(err));
        return;
    }
    QVariantMap m = v.toMap();
    if (m.contains("failure reason")) {
        done(false, QString::fromUtf8(Bencode::bytes(m, "failure reason")));
        return;
    }
    m_interval = int(qBound(qlonglong(60), Bencode::integer(m, "interval", 1800), qlonglong(4 * 3600)));
    qlonglong minI = Bencode::integer(m, "min interval", 0);
    if (minI > m_interval) m_interval = int(qMin(minI, qlonglong(4 * 3600)));
    m_seeders = int(Bencode::integer(m, "complete", -1));
    m_leechers = int(Bencode::integer(m, "incomplete", -1));
    QList<PeerAddr> peers;
    QVariant pv = m.value("peers");
    if (pv.type() == QVariant::ByteArray) {
        peers = parseCompactPeers(pv.toByteArray());
    } else {
        foreach (const QVariant &e, pv.toList()) {
            QVariantMap pm = e.toMap();
            QHostAddress a;
            if (a.setAddress(QString::fromLatin1(Bencode::bytes(pm, "ip"))) && a.protocol() == QAbstractSocket::IPv4Protocol)
                peers << PeerAddr(a, quint16(Bencode::integer(pm, "port")));
        }
    }
    m_lastPeers = peers.size();
    QString tls = r->tlsVersion().isEmpty() ? QString() : " · " + r->tlsVersion();
    done(true, tr("%n peers", "", peers.size()) + tls);
    if (!peers.isEmpty()) emit peersReceived(peers);
}

// ---- UDP (BEP 15) ------------------------------------------------------------------------
void Tracker::udpLookup(const QHostInfo &info)
{
    m_lookupId = -1;
    m_udpAddr = QHostAddress();
    foreach (const QHostAddress &a, info.addresses())
        if (a.protocol() == QAbstractSocket::IPv4Protocol) { m_udpAddr = a; break; }
    if (m_udpAddr.isNull()) { done(false, tr("cannot resolve %1").arg(QUrl(m_url).host())); return; }
    if (!m_udp) {
        m_udp = new QUdpSocket(this);
        connect(m_udp, SIGNAL(readyRead()), this, SLOT(udpRead()));
        m_udpTimer = new QTimer(this);
        m_udpTimer->setSingleShot(true);
        connect(m_udpTimer, SIGNAL(timeout()), this, SLOT(udpTimeout()));
    }
    if (m_udp->state() != QAbstractSocket::BoundState) m_udp->bind();
    udpSend();
}

void Tracker::udpSend()
{
    m_txn = quint32(qrand()) ^ (quint32(qrand()) << 16);
    QByteArray pkt;
    // A connection id is valid for one minute.
    m_udpConnecting = !m_connId || nowMs() - m_connIdTime > 55000;
    if (m_udpConnecting) {
        wr64(pkt, Q_UINT64_C(0x41727101980));
        wr32(pkt, 0);           // connect
        wr32(pkt, m_txn);
    } else {
        int ev = m_params.event == "completed" ? 1 : m_params.event == "started" ? 2 : m_params.event == "stopped" ? 3 : 0;
        wr64(pkt, m_connId);
        wr32(pkt, 1);           // announce
        wr32(pkt, m_txn);
        pkt += m_params.infoHash;
        pkt += m_params.peerId;
        wr64(pkt, quint64(m_params.downloaded));
        wr64(pkt, quint64(m_params.left));
        wr64(pkt, quint64(m_params.uploaded));
        wr32(pkt, quint32(ev));
        wr32(pkt, 0);           // our IP: let the tracker see it
        wr32(pkt, m_params.key);
        wr32(pkt, quint32(m_params.numWant));
        pkt += char(m_params.port >> 8);
        pkt += char(m_params.port);
    }
    m_udp->writeDatagram(pkt, m_udpAddr, m_udpPort);
    m_udpTimer->start(8000 << qMin(m_udpAttempt, 3));
}

void Tracker::udpTimeout()
{
    if (++m_udpAttempt > 2) { m_connId = 0; done(false, tr("no reply (UDP)")); return; }
    udpSend();
}

void Tracker::udpRead()
{
    while (m_udp && m_udp->hasPendingDatagrams()) {
        QByteArray d(int(m_udp->pendingDatagramSize()), 0);
        QHostAddress from;
        quint16 port;
        m_udp->readDatagram(d.data(), d.size(), &from, &port);
        if (m_status != Working || d.size() < 8 || rd32(d.constData() + 4) != m_txn) continue;
        quint32 action = rd32(d.constData());
        if (action == 3) { done(false, QString::fromUtf8(d.mid(8))); return; }
        if (action == 0 && m_udpConnecting && d.size() >= 16) {
            m_connId = (quint64(rd32(d.constData() + 8)) << 32) | rd32(d.constData() + 12);
            m_connIdTime = nowMs();
            m_udpAttempt = 0;
            udpSend();
            return;
        }
        if (action == 1 && !m_udpConnecting && d.size() >= 20) {
            m_udpTimer->stop();
            m_interval = int(qBound(quint32(60), rd32(d.constData() + 8), quint32(4 * 3600)));
            m_leechers = int(rd32(d.constData() + 12));
            m_seeders = int(rd32(d.constData() + 16));
            QList<PeerAddr> peers = parseCompactPeers(d.mid(20));
            m_lastPeers = peers.size();
            done(true, tr("%n peers", "", peers.size()));
            if (!peers.isEmpty()) emit peersReceived(peers);
            return;
        }
    }
}

void Tracker::done(bool ok, const QString &msg)
{
    if (m_udpTimer) m_udpTimer->stop();
    m_status = ok ? Ok : Failed;
    m_message = msg;
    if (ok) {
        m_failures = 0;
        m_next = nowMs() + qint64(m_interval) * 1000;
    } else {
        ++m_failures;
        // 1, 2, 4, 8 … minutes, up to an hour.
        m_next = nowMs() + qint64(60000) * qMin(60, 1 << qMin(m_failures - 1, 6));
    }
    emit announced(this);
}
