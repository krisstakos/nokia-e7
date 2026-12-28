#include "dht.h"
#include "bencode.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QTimer>
#include <QUdpSocket>

static const int K = 8;
static const int kAlpha = 4;
static qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

static QByteArray randomBytes(int n)
{
    QByteArray b(n, 0);
    for (int i = 0; i < n; ++i) b[i] = char(qrand() & 0xff);
    return b;
}

static QByteArray xorKey(const QByteArray &a, const QByteArray &b)
{
    if (a.size() != 20 || b.size() != 20) return QByteArray(40, 'f');
    QByteArray d(20, 0);
    for (int i = 0; i < 20; ++i) d[i] = char(a.at(i) ^ b.at(i));
    return d.toHex();
}

Dht::Dht(QObject *parent)
    : QObject(parent), m_sock(0), m_timer(new QTimer(this)), m_buckets(160), m_nextLookup(1), m_tid(quint16(qrand())),
      m_secretTime(0), m_lastBootstrap(0)
{
    m_id = randomBytes(20);
    m_secret = randomBytes(8);
    m_prevSecret = m_secret;
    m_secretTime = nowMs();
    connect(m_timer, SIGNAL(timeout()), this, SLOT(tick()));
}

Dht::~Dht() { stop(); }

bool Dht::start(quint16 port)
{
    stop();
    m_sock = new QUdpSocket(this);
    if (!m_sock->bind(port)) {
        delete m_sock;
        m_sock = 0;
        return false;
    }
    connect(m_sock, SIGNAL(readyRead()), this, SLOT(readPending()));
    m_timer->start(1000);
    bootstrap();
    return true;
}

void Dht::stop()
{
    m_timer->stop();
    if (m_sock) { m_sock->close(); m_sock->deleteLater(); m_sock = 0; }
    m_pending.clear();
    m_lookups.clear();
}

void Dht::bootstrap()
{
    m_lastBootstrap = nowMs();
    static const char *routers[] = { "router.bittorrent.com", "dht.transmissionbt.com", "router.utorrent.com",
                                     "dht.libtorrent.org", "dht.aelitis.com", 0 };
    for (int i = 0; routers[i]; ++i) QHostInfo::lookupHost(QString::fromLatin1(routers[i]), this, SLOT(routerResolved(QHostInfo)));
}

void Dht::routerResolved(const QHostInfo &info)
{
    quint16 port = info.hostName().startsWith("dht.libtorrent") ? 25401 : 6881;
    foreach (const QHostAddress &a, info.addresses()) {
        if (a.protocol() != QAbstractSocket::IPv4Protocol) continue;
        PeerAddr r(a, port);
        if (!m_routers.contains(r)) m_routers << r;
        // find our own neighbourhood: fills the routing table
        if (m_sock) {
            QVariantMap args;
            args["target"] = m_id;
            query(a, port, "find_node", args, -1, QByteArray());
        }
        break;
    }
    for (QMap<int, Lookup>::iterator it = m_lookups.begin(); it != m_lookups.end(); ++it)
        if (!it->done && it->inFlight == 0) { seedLookup(*it); step(it.key()); }
}

int Dht::bucketIndex(const QByteArray &id) const
{
    for (int i = 0; i < 20; ++i) {
        uchar x = uchar(id.at(i) ^ m_id.at(i));
        if (!x) continue;
        int bit = 0;
        while (!(x & 0x80)) { x <<= 1; ++bit; }
        return qMin(159, i * 8 + bit);
    }
    return 159;
}

int Dht::nodeCount() const
{
    int n = 0;
    foreach (const QList<Node> &b, m_buckets) n += b.size();
    return n;
}

void Dht::insertNode(const QByteArray &id, const QHostAddress &ip, quint16 port)
{
    if (id.size() != 20 || id == m_id || !port) return;
    QList<Node> &b = m_buckets[bucketIndex(id)];
    qint64 now = nowMs();
    for (int i = 0; i < b.size(); ++i) {
        if (b[i].id == id || (b[i].ip == ip && b[i].port == port)) {
            b[i].id = id; b[i].ip = ip; b[i].port = port;
            b[i].lastSeen = now;
            b[i].fails = 0;
            return;
        }
    }
    Node n = { id, ip, port, now, 0 };
    if (b.size() < K) { b << n; return; }
    // Full: replace a failing or long-silent node.
    for (int i = 0; i < b.size(); ++i)
        if (b[i].fails >= 2 || now - b[i].lastSeen > 15 * 60000) { b[i] = n; return; }
}

void Dht::nodeFailed(const QHostAddress &ip, quint16 port)
{
    for (int bi = 0; bi < m_buckets.size(); ++bi) {
        QList<Node> &b = m_buckets[bi];
        for (int i = 0; i < b.size(); ++i)
            if (b[i].ip == ip && b[i].port == port) {
                if (++b[i].fails >= 4) b.removeAt(i);
                return;
            }
    }
}

QList<Dht::Node> Dht::closest(const QByteArray &target, int n) const
{
    QMap<QByteArray, Node> sorted;
    foreach (const QList<Node> &b, m_buckets)
        foreach (const Node &node, b)
            if (node.fails < 2) sorted.insert(xorKey(node.id, target), node);
    QList<Node> out;
    for (QMap<QByteArray, Node>::const_iterator it = sorted.constBegin(); it != sorted.constEnd() && out.size() < n; ++it)
        out << it.value();
    return out;
}

QByteArray Dht::compactNodes(const QList<Node> &nodes) const
{
    QByteArray o;
    foreach (const Node &n, nodes) {
        if (n.ip.protocol() != QAbstractSocket::IPv4Protocol) continue;
        o += n.id;
        o += compactPeer(n.ip, n.port);
    }
    return o;
}

QByteArray Dht::tokenFor(const QHostAddress &ip, const QByteArray &secret) const
{
    return QCryptographicHash::hash(secret + ip.toString().toLatin1(), QCryptographicHash::Sha1).left(8);
}

// ---- wire --------------------------------------------------------------------------------
void Dht::send(const QHostAddress &ip, quint16 port, const QVariantMap &msg)
{
    if (!m_sock) return;
    m_sock->writeDatagram(Bencode::encode(msg), ip, port);
}

void Dht::query(const QHostAddress &ip, quint16 port, const QByteArray &method, const QVariantMap &args,
                int lookup, const QByteArray &candKey)
{
    QByteArray tid(2, 0);
    ++m_tid;
    tid[0] = char(m_tid >> 8);
    tid[1] = char(m_tid);
    QVariantMap a = args;
    a["id"] = m_id;
    QVariantMap m;
    m["t"] = tid;
    m["y"] = QByteArray("q");
    m["q"] = method;
    m["a"] = a;
    m["v"] = QByteArray("E7\x00\x01", 4);
    Pending p = { lookup, candKey, ip, port, nowMs() };
    m_pending.insert(tid, p);
    send(ip, port, m);
}

void Dht::readPending()
{
    while (m_sock && m_sock->hasPendingDatagrams()) {
        QByteArray d(int(m_sock->pendingDatagramSize()), 0);
        QHostAddress ip;
        quint16 port = 0;
        m_sock->readDatagram(d.data(), d.size(), &ip, &port);
        QVariant v;
        if (!Bencode::decode(d, &v) || v.type() != QVariant::Map) continue;
        QVariantMap m = v.toMap();
        QByteArray y = Bencode::bytes(m, "y");
        if (y == "q") handleQuery(m, ip, port);
        else if (y == "r" || y == "e") handleResponse(m, ip, port);
    }
}

void Dht::handleQuery(const QVariantMap &m, const QHostAddress &ip, quint16 port)
{
    QByteArray q = Bencode::bytes(m, "q");
    QVariantMap a = Bencode::dict(m, "a");
    QByteArray id = Bencode::bytes(a, "id");
    if (id.size() != 20) return;
    QVariantMap r;
    r["id"] = m_id;
    if (q == "ping") {
    } else if (q == "find_node") {
        r["nodes"] = compactNodes(closest(Bencode::bytes(a, "target"), K));
    } else if (q == "get_peers") {
        QByteArray ih = Bencode::bytes(a, "info_hash");
        r["token"] = tokenFor(ip, m_secret);
        QList<PeerAddr> stored = m_store.value(ih);
        if (!stored.isEmpty()) {
            QVariantList values;
            foreach (const PeerAddr &p, stored.mid(0, 50)) values << compactPeer(p.ip, p.port);
            r["values"] = values;
        } else {
            r["nodes"] = compactNodes(closest(ih, K));
        }
    } else if (q == "announce_peer") {
        QByteArray token = Bencode::bytes(a, "token");
        if (token != tokenFor(ip, m_secret) && token != tokenFor(ip, m_prevSecret)) {
            QVariantMap e;
            e["t"] = Bencode::bytes(m, "t");
            e["y"] = QByteArray("e");
            QVariantList err;
            err << qlonglong(203) << QByteArray("bad token");
            e["e"] = err;
            send(ip, port, e);
            return;
        }
        quint16 pport = Bencode::integer(a, "implied_port") ? port : quint16(Bencode::integer(a, "port"));
        QByteArray ih = Bencode::bytes(a, "info_hash");
        if (m_store.size() < 500 || m_store.contains(ih)) {
            QList<PeerAddr> &l = m_store[ih];
            PeerAddr pa(ip, pport);
            if (!l.contains(pa)) { l.prepend(pa); if (l.size() > 100) l.removeLast(); }
        }
    } else {
        QVariantMap e;
        e["t"] = Bencode::bytes(m, "t");
        e["y"] = QByteArray("e");
        QVariantList err;
        err << qlonglong(204) << QByteArray("method unknown");
        e["e"] = err;
        send(ip, port, e);
        return;
    }
    QVariantMap resp;
    resp["t"] = Bencode::bytes(m, "t");
    resp["y"] = QByteArray("r");
    resp["r"] = r;
    send(ip, port, resp);
    if (Bencode::integer(m, "ro") != 1) insertNode(id, ip, port);
}

void Dht::handleResponse(const QVariantMap &m, const QHostAddress &ip, quint16 port)
{
    QByteArray tid = Bencode::bytes(m, "t");
    QHash<QByteArray, Pending>::iterator pit = m_pending.find(tid);
    if (pit == m_pending.end() || pit->port != port || pit->ip != ip) return;
    Pending p = pit.value();
    m_pending.erase(pit);
    bool isError = Bencode::bytes(m, "y") == "e";
    QVariantMap r = Bencode::dict(m, "r");
    QByteArray id = Bencode::bytes(r, "id");
    if (!isError && id.size() == 20) insertNode(id, ip, port);

    QByteArray nodes = Bencode::bytes(r, "nodes");
    QMap<int, Lookup>::iterator lit = m_lookups.find(p.lookup);
    if (lit == m_lookups.end()) {
        // bootstrap/ping replies: learn the nodes they gave us
        for (int i = 0; i + 26 <= nodes.size() && nodeCount() < 50; i += 26) {
            QList<PeerAddr> a = parseCompactPeers(nodes.mid(i + 20, 6));
            if (!a.isEmpty()) {
                QVariantMap args;
                args["target"] = m_id;
                if (m_pending.size() < 64) query(a.first().ip, a.first().port, "find_node", args, -1, QByteArray());
            }
        }
        return;
    }
    Lookup &l = lit.value();
    l.inFlight = qMax(0, l.inFlight - 1);
    QMap<QByteArray, Cand>::iterator cit = l.cands.find(p.candKey);
    if (cit != l.cands.end()) {
        if (isError) cit->state = 3;
        else {
            if (id.size() == 20 && cit->id != id) {
                // routers answer with their real id: re-key under the right distance
                Cand c = cit.value();
                l.cands.erase(cit);
                c.id = id;
                cit = l.cands.insert(xorKey(id, l.target), c);
            }
            cit->state = 2;
            cit->token = Bencode::bytes(r, "token");
        }
    }
    if (!isError) {
        for (int i = 0; i + 26 <= nodes.size(); i += 26) {
            QList<PeerAddr> a = parseCompactPeers(nodes.mid(i + 20, 6));
            if (!a.isEmpty()) addCand(l, nodes.mid(i, 20), a.first().ip, a.first().port);
        }
        if (l.getPeers) {
            QList<PeerAddr> peers;
            foreach (const QVariant &v, Bencode::list(r, "values")) peers += parseCompactPeers(v.toByteArray());
            if (!peers.isEmpty()) emit peersFound(l.target, peers);
        }
    }
    step(l.id);
}

// ---- lookups -----------------------------------------------------------------------------
void Dht::addCand(Lookup &l, const QByteArray &id, const QHostAddress &ip, quint16 port)
{
    QString k = ip.toString() + ":" + QString::number(port);
    if (l.seen.contains(k) || !port || id == m_id) return;
    l.seen.insert(k);
    Cand c;
    c.id = id;
    c.ip = ip;
    c.port = port;
    c.state = 0;
    QByteArray key = xorKey(id, l.target);
    if (id.size() != 20) key = QByteArray(40, 'f') + k.toLatin1();   // routers: unknown id, last
    l.cands.insert(key, c);
}

void Dht::seedLookup(Lookup &l)
{
    foreach (const Node &n, closest(l.target, K * 2)) addCand(l, n.id, n.ip, n.port);
    if (l.cands.size() < K) foreach (const PeerAddr &r, m_routers) addCand(l, QByteArray(), r.ip, r.port);
}

void Dht::getPeers(const QByteArray &infoHash, quint16 announcePort)
{
    if (!m_sock || infoHash.size() != 20) return;
    for (QMap<int, Lookup>::iterator it = m_lookups.begin(); it != m_lookups.end(); ++it)
        if (it->target == infoHash && !it->done) return;   // already running
    Lookup l;
    l.id = m_nextLookup++;
    l.target = infoHash;
    l.getPeers = true;
    l.announcePort = announcePort;
    l.inFlight = 0;
    l.queries = 0;
    l.started = nowMs();
    l.done = false;
    m_lookups.insert(l.id, l);
    seedLookup(m_lookups[l.id]);
    step(l.id);
}

void Dht::addNode(const QHostAddress &ip, quint16 port)
{
    if (!m_sock || !port || ip.protocol() != QAbstractSocket::IPv4Protocol || m_pending.size() > 100) return;
    query(ip, port, "ping", QVariantMap(), -1, QByteArray());
}

void Dht::step(int lookupId)
{
    QMap<int, Lookup>::iterator it = m_lookups.find(lookupId);
    if (it == m_lookups.end() || it->done) return;
    Lookup &l = it.value();
    // Among the K closest live candidates, query the ones not asked yet.
    int considered = 0;
    bool unqueried = false;
    for (QMap<QByteArray, Cand>::iterator c = l.cands.begin(); c != l.cands.end() && considered < K; ++c) {
        if (c->state == 3) continue;
        ++considered;
        if (c->state != 0) continue;
        unqueried = true;
        if (l.inFlight >= kAlpha || l.queries >= 150) continue;
        QVariantMap args;
        if (l.getPeers) args["info_hash"] = l.target;
        else args["target"] = l.target;
        query(c->ip, c->port, l.getPeers ? "get_peers" : "find_node", args, l.id, c.key());
        c->state = 1;
        ++l.inFlight;
        ++l.queries;
    }
    if (!unqueried && l.inFlight == 0 && considered > 0) finishLookup(l);
    else if (l.queries >= 150 && l.inFlight == 0) finishLookup(l);
}

void Dht::finishLookup(Lookup &l)
{
    l.done = true;
    if (!l.getPeers || !l.announcePort) return;
    int sent = 0;
    for (QMap<QByteArray, Cand>::iterator c = l.cands.begin(); c != l.cands.end() && sent < K; ++c) {
        if (c->state != 2 || c->token.isEmpty()) continue;
        QVariantMap args;
        args["info_hash"] = l.target;
        args["port"] = qlonglong(l.announcePort);
        args["implied_port"] = qlonglong(0);
        args["token"] = c->token;
        query(c->ip, c->port, "announce_peer", args, -1, QByteArray());
        ++sent;
    }
}

void Dht::tick()
{
    qint64 now = nowMs();
    // timeouts
    QList<QByteArray> expired;
    for (QHash<QByteArray, Pending>::const_iterator it = m_pending.constBegin(); it != m_pending.constEnd(); ++it)
        if (now - it->sent > 4000) expired << it.key();
    QSet<int> touched;
    foreach (const QByteArray &tid, expired) {
        Pending p = m_pending.take(tid);
        nodeFailed(p.ip, p.port);
        QMap<int, Lookup>::iterator lit = m_lookups.find(p.lookup);
        if (lit == m_lookups.end()) continue;
        lit->inFlight = qMax(0, lit->inFlight - 1);
        QMap<QByteArray, Cand>::iterator c = lit->cands.find(p.candKey);
        if (c != lit->cands.end()) c->state = 3;
        touched.insert(p.lookup);
    }
    foreach (int id, touched) step(id);
    // lookups: give up after 60 s; retry seeding the ones that started with an empty table
    QList<int> drop;
    for (QMap<int, Lookup>::iterator it = m_lookups.begin(); it != m_lookups.end(); ++it) {
        if (it->done && now - it->started > 10000) { drop << it.key(); continue; }
        if (!it->done && now - it->started > 60000) { finishLookup(*it); continue; }
        if (!it->done && it->inFlight == 0) { seedLookup(*it); step(it.key()); }
    }
    foreach (int id, drop) m_lookups.remove(id);
    // token secret rotation
    if (now - m_secretTime > 5 * 60000) {
        m_prevSecret = m_secret;
        m_secret = randomBytes(8);
        m_secretTime = now;
    }
    // keep the table alive
    if (nodeCount() < 16 && now - m_lastBootstrap > 60000) bootstrap();
}

// ---- persistence -------------------------------------------------------------------------
QByteArray Dht::saveState() const
{
    QVariantMap m;
    m["id"] = m_id;
    QList<Node> all;
    foreach (const QList<Node> &b, m_buckets) foreach (const Node &n, b) if (n.fails == 0) all << n;
    m["nodes"] = compactNodes(all.mid(0, 300));
    return Bencode::encode(m);
}

void Dht::loadState(const QByteArray &state)
{
    QVariant v;
    if (!Bencode::decode(state, &v) || v.type() != QVariant::Map) return;
    QVariantMap m = v.toMap();
    QByteArray id = Bencode::bytes(m, "id");
    if (id.size() == 20) m_id = id;
    QByteArray nodes = Bencode::bytes(m, "nodes");
    qint64 old = nowMs() - 10 * 60000;   // unverified: first to be replaced
    for (int i = 0; i + 26 <= nodes.size(); i += 26) {
        QList<PeerAddr> a = parseCompactPeers(nodes.mid(i + 20, 6));
        if (a.isEmpty()) continue;
        QByteArray nid = nodes.mid(i, 20);
        QList<Node> &b = m_buckets[bucketIndex(nid)];
        if (b.size() >= K || nid == m_id) continue;
        Node n = { nid, a.first().ip, a.first().port, old, 0 };
        b << n;
    }
}
