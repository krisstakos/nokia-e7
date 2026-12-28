#include "rtspserver.h"
#include "log.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QTimer>
#include <QDateTime>
#include <QStringList>

static const int kMtu = 1400;
static const int kTickMs = 15;
static const qint64 kMaxQueue90 = 30LL * 90000;   // safety cap on buffered media

static void put16(QByteArray &b, quint32 v) { b.append((char)(v >> 8)); b.append((char)v); }
static void put32(QByteArray &b, quint32 v) { put16(b, v >> 16); put16(b, v & 0xFFFF); }

namespace {
class BitWriter {
public:
    BitWriter() : m_bits(0) {}
    void put(unsigned v, int n) {
        for (int i = n - 1; i >= 0; --i) {
            if ((m_bits & 7) == 0) m_out.append('\0');
            if ((v >> i) & 1) m_out[m_out.size() - 1] = (char)(m_out.at(m_out.size() - 1) | (0x80 >> (m_bits & 7)));
            ++m_bits;
        }
    }
    QByteArray bytes() const { return m_out; }
private:
    QByteArray m_out;
    int m_bits;
};
}

RtspServer::RtspServer(QObject *parent)
    : QObject(parent), m_server(new QTcpServer(this)), m_client(0),
      m_timer(new QTimer(this)), m_describeTimer(new QTimer(this)),
      m_configured(false), m_playing(false), m_state("idle"),
      m_originTs(-1), m_anchorTs(0), m_lastRtcpMs(0), m_burstMs(3000), m_bytesSent(0)
{
    connect(m_server, SIGNAL(newConnection()), this, SLOT(onConnection()));
    connect(m_timer, SIGNAL(timeout()), this, SLOT(tick()));
    m_timer->setInterval(kTickMs);
    m_describeTimer->setSingleShot(true);
    connect(m_describeTimer, SIGNAL(timeout()), this, SLOT(describeTimeout()));
    qsrand((uint)QDateTime::currentDateTime().toTime_t() ^ (uint)(quintptr)this);
}

RtspServer::~RtspServer()
{
    closeTracks();
}

bool RtspServer::listen(quint16 port)
{
    if (m_server->listen(QHostAddress::LocalHost, port) || m_server->listen(QHostAddress::LocalHost, 0)) {
        Log::msg("RTSP: listening on " + url());
        return true;
    }
    Log::msg("RTSP: listen failed: " + m_server->errorString());
    return false;
}

QString RtspServer::url() const
{
    return QString("rtsp://127.0.0.1:%1/live").arg(m_server->serverPort());
}

void RtspServer::setState(const QString &s)
{
    if (s == m_state) return;
    m_state = s;
    Log::msg("RTSP: " + s);
    emit stateChanged();
}

void RtspServer::reset()
{
    dropClient();
    m_configured = false;
    m_pendingDescribe.clear();
    m_describeTimer->stop();
    m_queue[0].clear();
    m_queue[1].clear();
    m_originTs = -1;
    setState("idle");
}

void RtspServer::setConfig(const Config &c)
{
    m_cfg = c;
    m_configured = true;
    m_tracks[0].payloadType = 96;
    m_tracks[0].clock = 90000;
    m_tracks[1].payloadType = c.audio == Mpa ? 14 : 97;
    m_tracks[1].clock = c.audio == Aac ? c.sampleRate : 90000;
    if (!m_pendingDescribe.isEmpty()) {
        m_describeTimer->stop();
        sendDescribe(m_pendingDescribe);
        m_pendingDescribe.clear();
    }
}

int RtspServer::queuedMs() const
{
    qint64 best = 0;
    for (int t = 0; t < 2; ++t)
        if (m_queue[t].size() > 1)
            best = qMax(best, m_queue[t].last().sendTs - m_queue[t].first().sendTs);
    return (int)(best / 90);
}

void RtspServer::pushVideo(qint64 pts, qint64 dts, const QList<QByteArray> &nals)
{
    if (nals.isEmpty()) return;
    Frame f;
    f.sendTs = dts;
    f.pts = pts;
    f.parts = nals;
    m_queue[0].append(f);
    while (m_queue[0].size() > 2 && m_queue[0].last().sendTs - m_queue[0].first().sendTs > kMaxQueue90)
        m_queue[0].removeFirst();
}

void RtspServer::pushAudio(qint64 pts, const QByteArray &frame)
{
    if (m_cfg.audio == NoAudio && m_configured) return;
    Frame f;
    f.sendTs = pts;
    f.pts = pts;
    f.parts.append(frame);
    m_queue[1].append(f);
    while (m_queue[1].size() > 2 && m_queue[1].last().sendTs - m_queue[1].first().sendTs > kMaxQueue90)
        m_queue[1].removeFirst();
}

// ---- RTSP control connection -------------------------------------------------

void RtspServer::onConnection()
{
    while (QTcpSocket *s = m_server->nextPendingConnection()) {
        if (m_client) {
            Log::msg("RTSP: new player connection replaces the old one");
            dropClient();
        }
        m_client = s;
        m_inbuf.clear();
        connect(s, SIGNAL(readyRead()), this, SLOT(onReadyRead()));
        connect(s, SIGNAL(disconnected()), this, SLOT(onDisconnected()));
        setState("player connected");
    }
}

void RtspServer::onDisconnected()
{
    if (sender() != m_client) { sender()->deleteLater(); return; }
    Log::msg("RTSP: player disconnected");
    dropClient();
    setState("player gone");
}

void RtspServer::dropClient()
{
    if (m_client) {
        m_client->disconnect(this);
        m_client->abort();
        m_client->deleteLater();
        m_client = 0;
    }
    m_playing = false;
    m_timer->stop();
    m_session.clear();
    closeTracks();
}

void RtspServer::closeTracks()
{
    for (int t = 0; t < 2; ++t) {
        Track &k = m_tracks[t];
        delete k.rtp; k.rtp = 0;
        delete k.rtcp; k.rtcp = 0;
        k.setup = false;
        k.tcp = false;
    }
}

void RtspServer::onReadyRead()
{
    if (!m_client) return;
    m_inbuf += m_client->readAll();
    for (;;) {
        if (m_inbuf.isEmpty()) return;
        if (m_inbuf.at(0) == '$') {                     // interleaved RTCP from the player
            if (m_inbuf.size() < 4) return;
            int len = ((unsigned char)m_inbuf.at(2) << 8) | (unsigned char)m_inbuf.at(3);
            if (m_inbuf.size() < 4 + len) return;
            m_inbuf.remove(0, 4 + len);
            continue;
        }
        int end = m_inbuf.indexOf("\r\n\r\n");
        if (end < 0) {
            if (m_inbuf.size() > 16384) m_inbuf.clear();
            return;
        }
        QByteArray head = m_inbuf.left(end);
        int bodyLen = 0;
        foreach (QByteArray line, head.split('\n'))
            if (line.toLower().startsWith("content-length:")) bodyLen = line.mid(15).trimmed().toInt();
        if (m_inbuf.size() < end + 4 + bodyLen) return;
        m_inbuf.remove(0, end + 4 + bodyLen);
        handleRequest(head);
        if (!m_client) return;
    }
}

void RtspServer::reply(int code, const QString &reason, const QByteArray &cseq,
                       const QList<QByteArray> &headers, const QByteArray &body)
{
    if (!m_client) return;
    QByteArray r = "RTSP/1.0 " + QByteArray::number(code) + " " + reason.toLatin1() + "\r\n";
    r += "CSeq: " + cseq + "\r\n";
    r += "Server: hlstest\r\n";
    foreach (const QByteArray &h, headers) r += h + "\r\n";
    if (!body.isEmpty()) r += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    r += "\r\n";
    r += body;
    m_client->write(r);
}

static QByteArray hex(const QByteArray &b) { return b.toHex().toUpper(); }

QByteArray RtspServer::sdp() const
{
    QByteArray s;
    s += "v=0\r\n";
    s += "o=- " + QByteArray::number(qrand()) + " 1 IN IP4 127.0.0.1\r\n";
    s += "s=hlstest\r\n";
    s += "c=IN IP4 127.0.0.1\r\n";
    s += "t=0 0\r\n";
    s += "a=control:*\r\n";
    s += "a=range:npt=0-\r\n";
    if (m_cfg.hasVideo) {
        s += "m=video 0 RTP/AVP 96\r\n";
        if (m_cfg.bitrateKbps) s += "b=AS:" + QByteArray::number(m_cfg.bitrateKbps) + "\r\n";
        s += "a=rtpmap:96 H264/90000\r\n";
        s += "a=fmtp:96 packetization-mode=1;profile-level-id=" + hex(m_cfg.sps.mid(1, 3)) +
             ";sprop-parameter-sets=" + m_cfg.sps.toBase64() + "," + m_cfg.pps.toBase64() + "\r\n";
        if (m_cfg.width) s += "a=framesize:96 " + QByteArray::number(m_cfg.width) + "-" + QByteArray::number(m_cfg.height) + "\r\n";
        s += "a=control:trackID=1\r\n";
    }
    if (m_cfg.audio == Aac) {
        const QByteArray sr = QByteArray::number(m_cfg.sampleRate), ch = QByteArray::number(m_cfg.channels);
        s += "m=audio 0 RTP/AVP 97\r\n";
        s += "b=AS:128\r\n";
        if (m_cfg.latm) {
            // StreamMuxConfig (ISO 14496-3 1.7.3) carrying the AudioSpecificConfig
            BitWriter w;
            w.put(0, 1); w.put(1, 1); w.put(0, 6); w.put(0, 4); w.put(0, 3);   // version, sameTimeFraming, subframes, programs, layers
            w.put(m_cfg.aacObjectType, 5); w.put(m_cfg.sampleRateIndex, 4); w.put(m_cfg.channels, 4);
            w.put(0, 3);                                                     // GASpecificConfig
            w.put(0, 3); w.put(0xFF, 8);                                     // frameLengthType, buffer fullness
            w.put(0, 1); w.put(0, 1);                                        // otherData, crc
            s += "a=rtpmap:97 MP4A-LATM/" + sr + "/" + ch + "\r\n";
            s += "a=fmtp:97 profile-level-id=15;object=" + QByteArray::number(m_cfg.aacObjectType) +
                 ";cpresent=0;config=" + hex(w.bytes()) + "\r\n";
        } else {
            quint16 asc = (quint16)((m_cfg.aacObjectType << 11) | (m_cfg.sampleRateIndex << 7) | (m_cfg.channels << 3));
            QByteArray a; put16(a, asc);
            s += "a=rtpmap:97 mpeg4-generic/" + sr + "/" + ch + "\r\n";
            s += "a=fmtp:97 streamtype=5;profile-level-id=15;mode=AAC-hbr;config=" + hex(a) +
                 ";sizelength=13;indexlength=3;indexdeltalength=3\r\n";
        }
        s += "a=control:trackID=2\r\n";
    } else if (m_cfg.audio == Mpa) {
        s += "m=audio 0 RTP/AVP 14\r\n";
        s += "a=rtpmap:14 MPA/90000\r\n";
        s += "a=control:trackID=2\r\n";
    }
    return s;
}

void RtspServer::sendDescribe(const QByteArray &cseq)
{
    QByteArray body = sdp();
    Log::msg("RTSP: SDP\n" + QString::fromLatin1(body).trimmed());
    QList<QByteArray> h;
    h << "Content-Type: application/sdp"
      << "Content-Base: " + url().toLatin1() + "/";
    reply(200, "OK", cseq, h, body);
    setState("described");
}

void RtspServer::describeTimeout()
{
    if (m_pendingDescribe.isEmpty()) return;
    reply(503, "Service Unavailable", m_pendingDescribe);
    m_pendingDescribe.clear();
    setState("stream not ready (DESCRIBE timed out)");
}

bool RtspServer::bindUdp(Track &t)
{
    t.rtp = new QUdpSocket(this);
    t.rtcp = new QUdpSocket(this);
    for (quint16 p = 52000 + (qrand() % 200) * 2; p < 60000; p += 2) {
        if (t.rtp->bind(QHostAddress::LocalHost, p)) {
            if (t.rtcp->bind(QHostAddress::LocalHost, p + 1)) {
                connect(t.rtp, SIGNAL(readyRead()), this, SLOT(onUdpRead()));
                connect(t.rtcp, SIGNAL(readyRead()), this, SLOT(onUdpRead()));
                return true;
            }
            t.rtp->close();
        }
    }
    return false;
}

void RtspServer::onUdpRead()
{
    QUdpSocket *s = qobject_cast<QUdpSocket *>(sender());
    while (s && s->hasPendingDatagrams()) {
        char buf[1500];
        s->readDatagram(buf, sizeof buf);
    }
}

void RtspServer::handleRequest(const QByteArray &head)
{
    QList<QByteArray> lines = head.split('\n');
    QList<QByteArray> first = lines.value(0).trimmed().split(' ');
    const QByteArray method = first.value(0), reqUrl = first.value(1);
    QByteArray cseq, transport;
    for (int i = 1; i < lines.size(); ++i) {
        QByteArray l = lines[i].trimmed();
        int c = l.indexOf(':');
        if (c < 0) continue;
        QByteArray k = l.left(c).trimmed().toLower(), v = l.mid(c + 1).trimmed();
        if (k == "cseq") cseq = v;
        else if (k == "transport") transport = v;
    }
    Log::msg("RTSP: <- " + QString::fromLatin1(method + " " + reqUrl));
    const QByteArray session = "Session: " + m_session.toLatin1() + ";timeout=60";

    if (method == "OPTIONS") {
        reply(200, "OK", cseq, QList<QByteArray>() << "Public: OPTIONS, DESCRIBE, SETUP, PLAY, PAUSE, TEARDOWN, GET_PARAMETER, SET_PARAMETER");
    } else if (method == "DESCRIBE") {
        if (m_configured) {
            sendDescribe(cseq);
        } else {
            m_pendingDescribe = cseq;
            m_describeTimer->start(30000);
            setState("player waiting for the stream");
        }
    } else if (method == "SETUP") {
        int t = reqUrl.contains("trackID=2") ? 1 : reqUrl.contains("trackID=1") ? 0 : (m_tracks[0].setup ? 1 : 0);
        if ((t == 0 && !m_cfg.hasVideo) || (t == 1 && m_cfg.audio == NoAudio)) {
            reply(404, "Not Found", cseq);
            return;
        }
        if (m_session.isEmpty()) m_session = QString::number(10000000 + qrand() % 89999999);
        Track &k = m_tracks[t];
        delete k.rtp; k.rtp = 0;
        delete k.rtcp; k.rtcp = 0;
        k.seq = (quint16)qrand();
        k.ssrc = ((quint32)qrand() << 16) ^ (quint32)qrand();
        k.rtpBase = ((quint32)qrand() << 16) ^ (quint32)qrand();
        k.packets = k.octets = 0;
        QByteArray spec = transport.split(',').value(0);
        QByteArray ssrc = QByteArray::number(k.ssrc, 16).rightJustified(8, '0').toUpper();
        QByteArray out;
        if (spec.contains("TCP") || spec.contains("interleaved=")) {
            k.tcp = true;
            k.rtpChannel = 2 * t; k.rtcpChannel = 2 * t + 1;
            int i = spec.indexOf("interleaved=");
            if (i >= 0) {
                QList<QByteArray> ch = spec.mid(i + 12).split(';').value(0).split('-');
                k.rtpChannel = ch.value(0).toInt();
                k.rtcpChannel = ch.size() > 1 ? ch.value(1).toInt() : k.rtpChannel + 1;
            }
            out = "RTP/AVP/TCP;unicast;interleaved=" + QByteArray::number(k.rtpChannel) + "-" +
                  QByteArray::number(k.rtcpChannel) + ";ssrc=" + ssrc;
        } else {
            k.tcp = false;
            int i = spec.indexOf("client_port=");
            QList<QByteArray> ports = i >= 0 ? spec.mid(i + 12).split(';').value(0).split('-') : QList<QByteArray>();
            k.clientRtp = (quint16)ports.value(0).toUInt();
            k.clientRtcp = ports.size() > 1 ? (quint16)ports.value(1).toUInt() : (quint16)(k.clientRtp + 1);
            if (!k.clientRtp || !bindUdp(k)) {
                reply(461, "Unsupported Transport", cseq);
                return;
            }
            out = "RTP/AVP;unicast;client_port=" + QByteArray::number(k.clientRtp) + "-" +
                  QByteArray::number(k.clientRtcp) + ";server_port=" + QByteArray::number(k.rtp->localPort()) + "-" +
                  QByteArray::number(k.rtcp->localPort()) + ";ssrc=" + ssrc;
        }
        k.setup = true;
        Log::msg(QString("RTSP: track %1 over %2").arg(t + 1).arg(k.tcp ? "TCP (interleaved)" : "UDP"));
        reply(200, "OK", cseq, QList<QByteArray>() << "Session: " + m_session.toLatin1() + ";timeout=60" << "Transport: " + out);
    } else if (method == "PLAY") {
        m_playing = true;
        m_originTs = -1;
        QByteArray info;
        for (int t = 0; t < 2; ++t) {
            if (!m_tracks[t].setup) continue;
            if (!info.isEmpty()) info += ",";
            info += url().toLatin1() + "/trackID=" + QByteArray::number(t + 1) +
                    ";seq=" + QByteArray::number(m_tracks[t].seq) + ";rtptime=" + QByteArray::number(m_tracks[t].rtpBase);
        }
        QList<QByteArray> h;
        h << session << "Range: npt=0.000-";
        if (!info.isEmpty()) h << "RTP-Info: " + info;
        reply(200, "OK", cseq, h);                   // the reply must go out before any interleaved RTP
        m_timer->start();
        setState("playing");
        tick();
    } else if (method == "PAUSE") {
        m_playing = false;
        m_timer->stop();
        reply(200, "OK", cseq, QList<QByteArray>() << session);
        setState("paused by player");
    } else if (method == "TEARDOWN") {
        reply(200, "OK", cseq, QList<QByteArray>() << session);
        m_playing = false;
        m_timer->stop();
        closeTracks();
        m_session.clear();
        setState("player stopped");
    } else if (method == "GET_PARAMETER" || method == "SET_PARAMETER") {
        reply(200, "OK", cseq, QList<QByteArray>() << session);
    } else {
        reply(501, "Not Implemented", cseq);
    }
}

// ---- RTP ---------------------------------------------------------------------

quint32 RtspServer::rtpTime(int track, qint64 pts90) const
{
    const Track &k = m_tracks[track];
    return (quint32)((qint64)k.rtpBase + (pts90 - m_originTs) * k.clock / 90000);
}

void RtspServer::tick()
{
    if (!m_playing) return;
    if (m_originTs < 0) {
        qint64 front = -1;
        for (int t = 0; t < 2; ++t)
            if (m_tracks[t].setup && !m_queue[t].isEmpty())
                front = front < 0 ? m_queue[t].first().sendTs : qMin(front, m_queue[t].first().sendTs);
        if (front < 0) return;
        m_originTs = front;
        m_anchorTs = front + (qint64)m_burstMs * 90;      // the first burstMs go out at once
        m_wall.start();
        m_lastRtcpMs = 0;
        Log::msg(QString("RTSP: streaming, %1 ms queued").arg(queuedMs()));
        for (int t = 0; t < 2; ++t)                       // sync info before the first media packet
            if (m_tracks[t].setup) sendRtcp(t);
    }
    const int elapsed = m_wall.elapsed();
    qint64 now = m_anchorTs + (qint64)elapsed * 90;
    for (int sent = 0; sent < 300; ++sent) {
        int pick = -1;
        for (int t = 0; t < 2; ++t) {
            if (!m_tracks[t].setup) { m_queue[t].clear(); continue; }
            if (!m_queue[t].isEmpty() && (pick < 0 || m_queue[t].first().sendTs < m_queue[pick].first().sendTs))
                pick = t;
        }
        if (pick < 0) break;
        const Frame &f = m_queue[pick].first();
        if (f.sendTs > now) break;
        if (f.sendTs < now - (qint64)(m_burstMs + 3000) * 90) {
            // We ran dry (network stall) and fell behind the clock: restart pacing here.
            m_anchorTs = f.sendTs + (qint64)m_burstMs * 90 - (qint64)elapsed * 90;
            now = m_anchorTs + (qint64)elapsed * 90;
            Log::msg("RTSP: buffer ran dry, re-anchored");
        }
        sendFrame(pick, f);
        m_queue[pick].removeFirst();
    }
    if (elapsed - m_lastRtcpMs >= 1000) {
        m_lastRtcpMs = elapsed;
        for (int t = 0; t < 2; ++t)
            if (m_tracks[t].setup) sendRtcp(t);
    }
}

void RtspServer::sendFrame(int track, const Frame &f)
{
    const quint32 ts = rtpTime(track, f.pts);
    if (track == 0) {
        for (int i = 0; i < f.parts.size(); ++i) {
            const QByteArray &nal = f.parts[i];
            const bool lastNal = i == f.parts.size() - 1;
            if (nal.size() <= kMtu) {
                sendRtp(0, nal, lastNal, ts);
                continue;
            }
            const unsigned char h = (unsigned char)nal.at(0);
            const char indicator = (char)((h & 0xE0) | 28);
            int pos = 1;
            while (pos < nal.size()) {
                int chunk = qMin(kMtu - 2, nal.size() - pos);
                const bool start = pos == 1, end = pos + chunk == nal.size();
                QByteArray p;
                p.reserve(chunk + 2);
                p.append(indicator);
                p.append((char)((h & 0x1F) | (start ? 0x80 : 0) | (end ? 0x40 : 0)));
                p.append(nal.constData() + pos, chunk);
                sendRtp(0, p, lastNal && end, ts);
                pos += chunk;
            }
        }
        return;
    }
    const QByteArray &frame = f.parts.first();
    if (m_cfg.audio == Aac) {
        QByteArray p;
        if (m_cfg.latm) {
            int n = frame.size();
            while (n >= 255) { p.append((char)0xFF); n -= 255; }
            p.append((char)n);
        } else {
            put16(p, 16);
            put16(p, (quint32)(frame.size() << 3));
        }
        p += frame;
        sendRtp(1, p, true, ts);
    } else if (m_cfg.audio == Mpa) {
        for (int pos = 0; pos < frame.size(); pos += kMtu - 4) {
            QByteArray p;
            put16(p, 0);
            put16(p, (quint32)pos);
            p += frame.mid(pos, kMtu - 4);
            sendRtp(1, p, false, ts);
        }
    }
}

void RtspServer::sendRtp(int track, const QByteArray &payload, bool marker, quint32 ts)
{
    Track &k = m_tracks[track];
    QByteArray pkt;
    pkt.reserve(payload.size() + 16);
    pkt.append((char)0x80);
    pkt.append((char)((marker ? 0x80 : 0) | k.payloadType));
    put16(pkt, k.seq++);
    put32(pkt, ts);
    put32(pkt, k.ssrc);
    pkt += payload;
    ++k.packets;
    k.octets += payload.size();
    m_bytesSent += pkt.size();
    if (k.tcp) {
        if (!m_client) return;
        QByteArray fr;
        fr.append('$');
        fr.append((char)k.rtpChannel);
        put16(fr, pkt.size());
        m_client->write(fr + pkt);
    } else if (k.rtp && m_client) {
        k.rtp->writeDatagram(pkt, m_client->peerAddress(), k.clientRtp);
    }
}

void RtspServer::sendRtcp(int track)
{
    Track &k = m_tracks[track];
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const quint32 ntpSec = (quint32)(nowMs / 1000 + 2208988800LL);
    const quint32 ntpFrac = (quint32)(((nowMs % 1000) << 32) / 1000);
    const qint64 mediaNow = m_anchorTs + (qint64)m_wall.elapsed() * 90 - (qint64)m_burstMs * 90;
    QByteArray p;
    p.append((char)0x80); p.append((char)200); put16(p, 6);          // SR
    put32(p, k.ssrc); put32(p, ntpSec); put32(p, ntpFrac);
    put32(p, rtpTime(track, mediaNow)); put32(p, k.packets); put32(p, k.octets);
    p.append((char)0x81); p.append((char)202); put16(p, 4);          // SDES CNAME
    put32(p, k.ssrc);
    p.append((char)1); p.append((char)7); p.append("hlstest");
    p.append((char)0); p.append((char)0); p.append((char)0);
    if (k.tcp) {
        if (!m_client) return;
        QByteArray fr;
        fr.append('$');
        fr.append((char)k.rtcpChannel);
        put16(fr, p.size());
        m_client->write(fr + p);
    } else if (k.rtcp && m_client) {
        k.rtcp->writeDatagram(p, m_client->peerAddress(), k.clientRtcp);
    }
}
