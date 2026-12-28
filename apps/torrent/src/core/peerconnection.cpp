#include "peerconnection.h"
#include "bencode.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QTcpSocket>
#include <QTimer>
#include <string.h>

static const char kProto[] = "\x13" "BitTorrent protocol";
static const int kMaxMessage = 1024 * 1024 + 64;

static qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

PeerConnection::PeerConnection(const PeerAddr &addr, QTcpSocket *socket, QObject *parent)
    : QObject(parent), amChoking(true), amInterested(false), peerChoking(true), peerInterested(false),
      maxRequests(16), lastPieceTime(0), connectedAt(0), lastOptimistic(0), hashFailures(0), snubbed(false),
      m_handler(0), m_sock(socket), m_timer(new QTimer(this)),
      m_readContinuation(new QTimer(this)), m_remoteClosed(false), m_addr(addr),
      m_state(socket ? Handshaking : Connecting), m_incoming(socket != 0), m_sentHandshake(false),
      m_extProto(false), m_dht(false), m_metadataSize(0), m_listenPort(0), m_haveCount(0),
      m_down(0), m_up(0), m_downTick(0), m_upTick(0), m_downRate(0), m_upRate(0), m_lastRecv(0), m_lastSend(0),
      m_mse(MseNone), m_policy(EncPrefer), m_plain(false), m_mseTried(false), m_encrypted(false), m_tcpUp(socket != 0)
{
    if (!m_sock) m_sock = new QTcpSocket(this);
    else m_sock->setParent(this);
    connect(m_sock, SIGNAL(connected()), this, SLOT(onConnected()));
    connect(m_sock, SIGNAL(readyRead()), this, SLOT(onReadyRead()));
    connect(m_sock, SIGNAL(disconnected()), this, SLOT(onDisconnected()));
    connect(m_sock, SIGNAL(error(QAbstractSocket::SocketError)), this, SLOT(onError()));
    connect(m_timer, SIGNAL(timeout()), this, SLOT(onIdle()));
    m_readContinuation->setSingleShot(true);
    m_readContinuation->setInterval(1);
    connect(m_readContinuation, SIGNAL(timeout()), this, SLOT(onReadyRead()));
    m_lastRecv = m_lastSend = connectedAt = nowMs();
    if (m_incoming) {
        m_timer->start(10000);
        QTimer::singleShot(0, this, SLOT(onReadyRead()));   // data may already be buffered
    }
}

PeerConnection::~PeerConnection()
{
    m_handler = 0;
    if (m_sock) { m_sock->disconnect(this); m_sock->abort(); }
}

void PeerConnection::connectToPeer(int timeoutMs)
{
    m_state = Connecting;
    m_timer->start(timeoutMs);
    m_sock->connectToHost(m_addr.ip, m_addr.port);
}

void PeerConnection::onConnected()
{
    m_state = Handshaking;
    m_tcpUp = true;
    connectedAt = m_lastRecv = nowMs();
    m_timer->start(10000);
    if (!m_skey.isEmpty()) {
        // MSE step 1: our public key + random padding. The BitTorrent handshake
        // follows once the encrypted stream is set up (see mseStep).
        m_mseTried = true;
        QByteArray pub;
        Mse::keyPair(&m_dhPriv, &pub);
        if (pub.isEmpty()) { close(tr("encryption setup failed")); return; }
        writeRaw(pub + Mse::randomPad());
        m_mse = MseInitWaitY;
        return;
    }
    if (m_handler) m_handler->peerHandshake(this);   // outgoing: torrent sends its handshake now
}

void PeerConnection::close(const QString &why)
{
    if (m_state == Closed) return;
    m_state = Closed;
    m_timer->stop();
    m_readContinuation->stop();
    m_sock->disconnect(this);
    m_sock->abort();
    PeerHandler *h = m_handler;
    m_handler = 0;
    if (h) h->peerClosed(this, why);
}

void PeerConnection::onDisconnected()
{
    m_remoteClosed = true;
    if (!m_readContinuation->isActive()) close(tr("disconnected"));
}

void PeerConnection::onError()
{
    if (m_sock->error() == QAbstractSocket::RemoteHostClosedError) onDisconnected();
    else close(m_sock->errorString());
}

void PeerConnection::onIdle()
{
    qint64 now = nowMs();
    if (m_state == Connecting) { close(tr("connect timeout")); return; }
    if (m_state == Handshaking && now - connectedAt > 20000) { close(tr("handshake timeout")); return; }
    if (now - m_lastRecv > 150000) { close(tr("inactive")); return; }
    if (m_state == Active && now - m_lastSend > 90000) sendKeepAlive();
}

qint64 PeerConnection::pendingWrite() const { return m_sock->bytesToWrite(); }

void PeerConnection::writeRaw(const QByteArray &b)
{
    if (m_state == Closed) return;
    m_sock->write(b);
    m_lastSend = nowMs();
}

void PeerConnection::write(const QByteArray &b)
{
    if (m_state == Closed) return;
    if (m_out.isOn()) {
        QByteArray e(b);
        m_out.crypt(e);
        m_sock->write(e);
    } else {
        m_sock->write(b);
    }
    m_lastSend = nowMs();
}

void PeerConnection::sendHandshake(const QByteArray &infoHash, const QByteArray &peerId)
{
    if (m_sentHandshake) return;
    m_sentHandshake = true;
    QByteArray h(kProto, 20);
    QByteArray reserved(8, 0);
    reserved[5] = 0x10;   // BEP 10 extension protocol
    reserved[7] = 0x01;   // BEP 5 DHT
    h += reserved;
    h += infoHash;
    h += peerId;
    write(h);
    if (m_state == Active) m_timer->start(30000);
}

void PeerConnection::sendMessage(char id, const QByteArray &payload)
{
    QByteArray m;
    m.reserve(5 + payload.size());
    wr32(m, quint32(payload.size() + 1));
    m += id;
    m += payload;
    write(m);
}

void PeerConnection::sendKeepAlive() { write(QByteArray(4, 0)); }

void PeerConnection::sendChoke(bool choke)
{
    if (amChoking == choke) return;
    amChoking = choke;
    sendMessage(choke ? 0 : 1);
    if (choke) peerRequests.clear();
}

void PeerConnection::sendInterested(bool interested)
{
    if (amInterested == interested) return;
    amInterested = interested;
    sendMessage(interested ? 2 : 3);
}

void PeerConnection::sendHave(int piece)
{
    QByteArray p;
    wr32(p, quint32(piece));
    sendMessage(4, p);
}

void PeerConnection::sendBitfield(const QBitArray &have)
{
    QByteArray b((have.size() + 7) / 8, 0);
    for (int i = 0; i < have.size(); ++i)
        if (have.testBit(i)) b[i / 8] = char(b.at(i / 8) | (0x80 >> (i % 8)));
    sendMessage(5, b);
}

void PeerConnection::sendRequest(const BlockRequest &r)
{
    QByteArray p;
    wr32(p, quint32(r.piece));
    wr32(p, quint32(r.offset));
    wr32(p, quint32(r.length));
    sendMessage(6, p);
}

void PeerConnection::sendCancel(const BlockRequest &r)
{
    QByteArray p;
    wr32(p, quint32(r.piece));
    wr32(p, quint32(r.offset));
    wr32(p, quint32(r.length));
    sendMessage(8, p);
}

void PeerConnection::sendPiece(int piece, int offset, const QByteArray &data)
{
    QByteArray m;
    m.reserve(13 + data.size());
    wr32(m, quint32(9 + data.size()));
    m += char(7);
    wr32(m, quint32(piece));
    wr32(m, quint32(offset));
    m += data;
    write(m);
    m_up += data.size();
}

void PeerConnection::sendExtHandshake(const QVariantMap &m)
{
    sendExtended(0, Bencode::encode(m));
}

void PeerConnection::sendExtended(int remoteId, const QByteArray &payload)
{
    QByteArray p;
    p += char(remoteId);
    p += payload;
    sendMessage(20, p);
}

void PeerConnection::sendPort(quint16 port)
{
    QByteArray p;
    p += char(port >> 8);
    p += char(port);
    sendMessage(9, p);
}

void PeerConnection::onReadyRead()
{
    if (m_state == Closed || m_state == Connecting || m_readContinuation->isActive()) return;
    QByteArray in = m_sock->readAll();
    if (!in.isEmpty()) {
        if (m_in.isOn()) m_in.crypt(in);
        m_buf += in;
        m_lastRecv = nowMs();
    }

    if (m_state == Handshaking && m_incoming && m_mse == MseNone && !m_plain) {
        // Plaintext handshake or the start of an MSE key exchange?
        int n = qMin(m_buf.size(), 20);
        if (n == 0) return;
        if (memcmp(m_buf.constData(), kProto, size_t(n)) == 0) {
            if (n < 20) return;
            if (m_policy == EncRequire) { close(tr("plaintext refused")); return; }
            m_plain = true;
        } else {
            if (m_policy == EncOff) { close(tr("not a BitTorrent peer")); return; }
            m_mse = MseRespWaitY;
        }
    }
    if (m_mse != MseNone && m_mse != MseDone) {
        if (!mseStep() || m_mse != MseDone) return;
        if (m_state != Handshaking) return;
    }

    if (m_state == Handshaking) {
        if (m_buf.size() < 68) {
            if (m_buf.size() >= 20 && !m_buf.startsWith(QByteArray(kProto, 20))) close(tr("not a BitTorrent peer"));
            return;
        }
        if (!m_buf.startsWith(QByteArray(kProto, 20))) { close(tr("not a BitTorrent peer")); return; }
        m_extProto = (uchar(m_buf.at(25)) & 0x10) != 0;
        m_dht = (uchar(m_buf.at(27)) & 0x01) != 0;
        m_infoHash = m_buf.mid(28, 20);
        m_remoteId = m_buf.mid(48, 20);
        m_buf.remove(0, 68);
        m_state = Active;
        m_timer->start(30000);
        if (m_handler) m_handler->peerHandshake(this);
        if (m_state == Closed) return;
    }

    QElapsedTimer slice;
    slice.start();
    int pos = 0;
    while (m_state == Active && m_buf.size() - pos >= 4) {
        quint32 len = rd32(m_buf.constData() + pos);
        if (len > quint32(kMaxMessage)) { close(tr("oversized message")); return; }
        if (m_buf.size() - pos - 4 < int(len)) break;
        if (pos && slice.elapsed() >= 8) {
            m_readContinuation->start();
            break;
        }
        if (len > 0 && !processMessage(m_buf.constData() + pos + 4, int(len))) return;
        pos += 4 + int(len);
    }
    if (pos) m_buf.remove(0, pos);
    if (m_remoteClosed && !m_readContinuation->isActive()) close(tr("disconnected"));
}

// MSE/PE handshake (http://wiki.vuze.com/w/Message_Stream_Encryption):
//  1 A->B: Ya, PadA
//  2 B->A: Yb, PadB
//  3 A->B: HASH('req1', S), HASH('req2', SKEY) xor HASH('req3', S),
//          ENCRYPT(VC, crypto_provide, len(PadC), PadC, len(IA)), ENCRYPT(IA)
//  4 B->A: ENCRYPT(VC, crypto_select, len(padD), padD), ENCRYPT2(payload)
// We only negotiate RC4 (every client offers it); plaintext peers are
// reached with a separate plaintext connection.
bool PeerConnection::mseStep()
{
    static const QByteArray vc(8, 0);
    for (;;) {
        switch (m_mse) {
        case MseInitWaitY: {
            if (m_buf.size() < Mse::KeyBytes) return true;
            m_secret = Mse::secret(m_dhPriv, m_buf.left(Mse::KeyBytes));
            if (m_secret.isEmpty()) { close(tr("bad encryption key")); return false; }
            m_buf.remove(0, Mse::KeyBytes);
            writeRaw(Mse::sha1("req1", m_secret)
                     + Mse::xor20(Mse::sha1("req2", m_skey), Mse::sha1("req3", m_secret)));
            m_out.init(Mse::sha1("keyA", m_secret, m_skey));
            QByteArray p = vc;
            p += QByteArray("\0\0\0\x02", 4);   // crypto_provide: RC4
            p += QByteArray(2, 0);                 // len(PadC)
            p += QByteArray(2, 0);                 // len(IA): the handshake follows encrypted
            write(p);
            Rc4 probe;                             // what B's encrypted VC looks like
            probe.init(Mse::sha1("keyB", m_secret, m_skey));
            m_sync = vc;
            probe.crypt(m_sync);
            m_mse = MseInitWaitVC;
            break;
        }
        case MseInitWaitVC: {
            int i = m_buf.indexOf(m_sync);
            if (i < 0) {
                if (m_buf.size() > Mse::MaxPad + 8) { close(tr("encryption handshake failed")); return false; }
                return true;
            }
            m_buf.remove(0, i);
            m_in.init(Mse::sha1("keyB", m_secret, m_skey));
            m_in.crypt(m_buf);                     // from here on everything is RC4
            m_buf.remove(0, 8);
            m_mse = MseInitWaitPadD;
            break;
        }
        case MseInitWaitPadD: {
            if (m_buf.size() < 6) return true;
            quint32 select = rd32(m_buf.constData());
            int padD = (uchar(m_buf.at(4)) << 8) | uchar(m_buf.at(5));
            if (select != Mse::CryptoRc4) { close(tr("peer refused RC4")); return false; }
            if (padD > Mse::MaxPad) { close(tr("bad encryption padding")); return false; }
            if (m_buf.size() < 6 + padD) return true;
            m_buf.remove(0, 6 + padD);
            m_mse = MseDone;
            m_encrypted = true;
            if (m_handler) m_handler->peerHandshake(this);   // now send the BitTorrent handshake
            return m_state != Closed;
        }
        case MseRespWaitY: {
            if (m_buf.size() < Mse::KeyBytes) return true;
            QByteArray pub;
            Mse::keyPair(&m_dhPriv, &pub);
            m_secret = Mse::secret(m_dhPriv, m_buf.left(Mse::KeyBytes));
            if (pub.isEmpty() || m_secret.isEmpty()) { close(tr("bad encryption key")); return false; }
            m_buf.remove(0, Mse::KeyBytes);
            writeRaw(pub + Mse::randomPad());
            m_sync = Mse::sha1("req1", m_secret);
            m_mse = MseRespWaitReq1;
            break;
        }
        case MseRespWaitReq1: {
            int i = m_buf.indexOf(m_sync);
            if (i < 0) {
                if (m_buf.size() > Mse::MaxPad + 20) { close(tr("encryption handshake failed")); return false; }
                return true;
            }
            if (m_buf.size() < i + 40) return true;
            QByteArray req2 = Mse::xor20(m_buf.mid(i + 20, 20), Mse::sha1("req3", m_secret));
            m_skey = m_handler ? m_handler->mseInfoHash(req2) : QByteArray();
            if (m_skey.isEmpty()) { close(tr("encrypted connection for an unknown torrent")); return false; }
            m_buf.remove(0, i + 40);
            m_in.init(Mse::sha1("keyA", m_secret, m_skey));
            m_in.crypt(m_buf);
            m_mse = MseRespWaitProvide;
            break;
        }
        case MseRespWaitProvide: {
            if (m_buf.size() < 14) return true;
            if (!m_buf.startsWith(vc)) { close(tr("encryption handshake failed")); return false; }
            quint32 provide = rd32(m_buf.constData() + 8);
            int padC = (uchar(m_buf.at(12)) << 8) | uchar(m_buf.at(13));
            if (padC > Mse::MaxPad) { close(tr("bad encryption padding")); return false; }
            if (m_buf.size() < 14 + padC + 2) return true;
            if (!(provide & Mse::CryptoRc4)) { close(tr("peer offers no RC4")); return false; }
            m_buf.remove(0, 14 + padC + 2);        // IA (if any) is the start of the stream
            m_out.init(Mse::sha1("keyB", m_secret, m_skey));
            QByteArray p = vc;
            p += QByteArray("\0\0\0\x02", 4);   // crypto_select: RC4
            p += QByteArray(2, 0);                 // len(padD)
            write(p);
            m_mse = MseDone;
            m_encrypted = true;
            return true;
        }
        default:
            return true;
        }
    }
}

bool PeerConnection::processMessage(const char *p, int len)
{
    char id = p[0];
    const char *d = p + 1;
    int n = len - 1;
    switch (id) {
    case 0:
        peerChoking = true;
        if (m_handler) m_handler->peerChoke(this, true);
        break;
    case 1:
        peerChoking = false;
        if (m_handler) m_handler->peerChoke(this, false);
        break;
    case 2:
        peerInterested = true;
        if (m_handler) m_handler->peerInterested(this, true);
        break;
    case 3:
        peerInterested = false;
        if (m_handler) m_handler->peerInterested(this, false);
        break;
    case 4: {
        if (n < 4) { close(tr("bad have")); return false; }
        int piece = int(rd32(d));
        if (piece < 0 || (m_have.size() && piece >= m_have.size())) { close(tr("bad have index")); return false; }
        if (m_have.size() && m_have.testBit(piece)) break;   // duplicate: availability already counted
        if (m_have.size()) { m_have.setBit(piece); ++m_haveCount; }
        if (m_handler) m_handler->peerHave(this, piece);
        break;
    }
    case 5: {
        if (m_have.size() && n != (m_have.size() + 7) / 8) { close(tr("bad bitfield size")); return false; }
        int bits = m_have.size() ? m_have.size() : n * 8;
        QBitArray b(bits);
        int count = 0;
        for (int i = 0; i < bits; ++i)
            if (uchar(d[i / 8]) & (0x80 >> (i % 8))) { b.setBit(i); ++count; }
        m_have = b;
        m_haveCount = count;
        if (m_handler) m_handler->peerBitfield(this);
        break;
    }
    case 6:
    case 8: {
        if (n < 12) { close(tr("bad request")); return false; }
        BlockRequest r = { int(rd32(d)), int(rd32(d + 4)), int(rd32(d + 8)), nowMs() };
        if (r.length <= 0 || r.length > 128 * 1024) { close(tr("bad request size")); return false; }
        if (m_handler) {
            if (id == 6) m_handler->peerRequest(this, r);
            else m_handler->peerCancel(this, r);
        }
        break;
    }
    case 7: {
        if (n < 8) { close(tr("bad piece")); return false; }
        int piece = int(rd32(d)), offset = int(rd32(d + 4));
        QByteArray data(d + 8, n - 8);
        m_down += data.size();
        lastPieceTime = nowMs();
        snubbed = false;
        if (m_handler) m_handler->peerPiece(this, piece, offset, data);
        break;
    }
    case 9:
        if (n >= 2 && m_handler) m_handler->peerDhtPort(this, quint16((uchar(d[0]) << 8) | uchar(d[1])));
        break;
    case 20: {
        if (n < 1) break;
        int ext = uchar(d[0]);
        QByteArray payload(d + 1, n - 1);
        if (ext == 0) {
            QVariant v;
            if (!Bencode::decode(payload, &v) || v.type() != QVariant::Map) break;
            QVariantMap m = v.toMap();
            QVariantMap ids = Bencode::dict(m, "m");
            for (QVariantMap::const_iterator it = ids.constBegin(); it != ids.constEnd(); ++it) {
                if (it.value().type() != QVariant::LongLong) continue;
                int eid = int(it.value().toLongLong());
                if (eid > 0 && eid < 256) m_extIds[it.key()] = eid;
                else m_extIds.remove(it.key());
            }
            qlonglong ms = Bencode::integer(m, "metadata_size", 0);
            if (ms > 0 && ms < 16 * 1024 * 1024) m_metadataSize = int(ms);
            qlonglong port = Bencode::integer(m, "p", 0);
            if (port > 0 && port < 65536) m_listenPort = quint16(port);
            qlonglong reqq = Bencode::integer(m, "reqq", 0);
            if (reqq > 0) maxRequests = int(qBound(qlonglong(4), reqq / 2, qlonglong(64)));
            QByteArray v8 = Bencode::bytes(m, "v");
            if (!v8.isEmpty()) m_clientName = QString::fromUtf8(v8.left(64));
            if (m_handler) m_handler->peerExtHandshake(this, m);
        } else if (m_handler) {
            m_handler->peerExtended(this, ext, payload);
        }
        break;
    }
    default:
        break;   // unknown / fast-extension messages we did not negotiate: ignore
    }
    return m_state != Closed;
}

void PeerConnection::tickRates(double seconds)
{
    if (seconds <= 0) return;
    double d = double(m_down - m_downTick) / seconds, u = double(m_up - m_upTick) / seconds;
    m_downTick = m_down;
    m_upTick = m_up;
    // exponential smoothing over a few seconds
    m_downRate = m_downRate * 0.6 + d * 0.4;
    m_upRate = m_upRate * 0.6 + u * 0.4;
}

QString PeerConnection::client() const
{
    if (!m_clientName.isEmpty()) return m_clientName;
    const QByteArray &id = m_remoteId;
    if (id.size() == 20 && id.at(0) == '-' && id.at(7) == '-') {
        QByteArray code = id.mid(1, 2);
        static const char *names[][2] = {
            {"qB", "qBittorrent"}, {"TR", "Transmission"}, {"UT", "µTorrent"}, {"UM", "µTorrent Mac"},
            {"LT", "libtorrent"}, {"lt", "rTorrent"}, {"DE", "Deluge"}, {"BI", "BiglyBT"}, {"AZ", "Vuze"},
            {"BT", "BitTorrent"}, {"KT", "KTorrent"}, {"FD", "Free Download Manager"}, {"E7", "E7 Torrent"},
            {"TX", "Tixati"}, {"PI", "PicoTorrent"}, {"WW", "WebTorrent"}, {"LW", "LimeWire"}, {0, 0}};
        for (int i = 0; names[i][0]; ++i)
            if (code == names[i][0]) {
                QByteArray ver = id.mid(3, 4);
                return QString("%1 %2").arg(QString::fromUtf8(names[i][1])).arg(QString::fromLatin1(ver));
            }
        return QString::fromLatin1(id.mid(1, 6));
    }
    return tr("unknown");
}

QString PeerConnection::flags() const
{
    QString f;
    if (amInterested && !peerChoking) f += 'D';
    else if (amInterested) f += 'd';
    if (peerInterested && !amChoking) f += 'U';
    else if (peerInterested) f += 'u';
    if (snubbed) f += 'S';
    if (m_incoming) f += 'I';
    if (extId("ut_pex")) f += 'X';
    return f;
}
