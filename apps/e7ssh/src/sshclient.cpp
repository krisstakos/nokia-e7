#include "sshclient.h"
#include "sshwire.h"
#include "crypto/sshcrypto.h"
extern "C" {
#include "crypto/tweetnacl.h"
}

#include <QTcpSocket>
#include <QTimer>
#include <QNetworkSession>
#include <QNetworkConfigurationManager>
#include <QCoreApplication>
#include <QSettings>
#include <QFile>
#include <QDir>
#include <QDateTime>
#include <QNetworkConfiguration>
#include <string.h>
#include <stdio.h>

extern "C" void randombytes(unsigned char *out, unsigned long long n);

enum {
    MSG_DISCONNECT = 1, MSG_IGNORE = 2, MSG_UNIMPLEMENTED = 3, MSG_DEBUG = 4,
    MSG_SERVICE_REQUEST = 5, MSG_SERVICE_ACCEPT = 6, MSG_EXT_INFO = 7,
    MSG_KEXINIT = 20, MSG_NEWKEYS = 21, MSG_KEX_ECDH_INIT = 30, MSG_KEX_ECDH_REPLY = 31,
    MSG_USERAUTH_REQUEST = 50, MSG_USERAUTH_FAILURE = 51, MSG_USERAUTH_SUCCESS = 52,
    MSG_USERAUTH_BANNER = 53, MSG_USERAUTH_INFO_REQUEST = 60, MSG_USERAUTH_INFO_RESPONSE = 61,
    MSG_GLOBAL_REQUEST = 80, MSG_REQUEST_SUCCESS = 81, MSG_REQUEST_FAILURE = 82,
    MSG_CHANNEL_OPEN = 90, MSG_CHANNEL_OPEN_CONFIRMATION = 91, MSG_CHANNEL_OPEN_FAILURE = 92,
    MSG_CHANNEL_WINDOW_ADJUST = 93, MSG_CHANNEL_DATA = 94, MSG_CHANNEL_EXTENDED_DATA = 95,
    MSG_CHANNEL_EOF = 96, MSG_CHANNEL_CLOSE = 97, MSG_CHANNEL_REQUEST = 98,
    MSG_CHANNEL_SUCCESS = 99, MSG_CHANNEL_FAILURE = 100
};

static const char *kKex = "curve25519-sha256,curve25519-sha256@libssh.org,ext-info-c,kex-strict-c-v00@openssh.com";
static const char *kHostKeys = "ssh-ed25519,rsa-sha2-512,rsa-sha2-256";
static const char *kCipher = "chacha20-poly1305@openssh.com";
static const char *kMac = "hmac-sha2-256";        // unused with an AEAD cipher, but must be listed
static const quint32 kWindow = 512 * 1024;
static const quint32 kMaxPacket = 32768;
static const int kConnectTimeoutMs = 20000;
static const int kKeepaliveIntervalMs = 8000;
static const int kStalledProbes = 2;
static const int kLostProbes = 6;
static const int kPendingInputLimit = 65536;

static QByteArray sha256(const QByteArray &d)
{
    unsigned char h[32];
    ::sha256(d.constData(), size_t(d.size()), h);
    return QByteArray(reinterpret_cast<char *>(h), 32);
}

static QByteArray bytes(const unsigned char *p, int n) { return QByteArray(reinterpret_cast<const char *>(p), n); }
static const unsigned char *U(const QByteArray &b) { return reinterpret_cast<const unsigned char *>(b.constData()); }

static void nonceFor(quint32 seq, unsigned char nonce[8])
{
    memset(nonce, 0, 8);
    nonce[4] = uchar(seq >> 24); nonce[5] = uchar(seq >> 16); nonce[6] = uchar(seq >> 8); nonce[7] = uchar(seq);
}

// One network session for the whole app. Symbian takes the access point
// (WLAN) down when its last session closes, so a per-connection session
// dropped the WLAN whenever a pane was closed or reconnected, and every
// connect had to bring it up again.
static QNetworkConfigurationManager *sharedNetworkManager()
{
    static QPointer<QNetworkConfigurationManager> mgr;
    if (!mgr) mgr = new QNetworkConfigurationManager(QCoreApplication::instance());
    return mgr;
}

// Connection log, for when something fails on the phone: Mass memory
// (E:)\data\e7ssh\e7ssh.log, readable over USB. Desktop: stderr.
static void netLog(const QString &line)
{
    const QString text = QDateTime::currentDateTime().toString("MM-dd hh:mm:ss.zzz ") + line;
#ifdef Q_OS_SYMBIAN
    static QString path;
    if (path.isEmpty()) {
        const QString dir = QDir("E:/").exists() ? "E:/data/e7ssh" : "C:/data/e7ssh";
        QDir().mkpath(dir);
        path = dir + "/e7ssh.log";
        if (QFile(path).size() > 256 * 1024) QFile::remove(path);
    }
    QFile f(path);
    if (f.open(QIODevice::Append | QIODevice::Text)) f.write(text.toUtf8() + "\n");
#else
    if (!qgetenv("E7SSH_LOG").isEmpty()) fprintf(stderr, "%s\n", qPrintable(text));
#endif
}

void SshClient::log(const QString &line) { netLog(line); }

static QString describe(const QNetworkConfiguration &c)
{
    if (!c.isValid()) return "(none)";
    static const char *types[] = { "access point", "destination", "user choice", "invalid" };
    QString t = int(c.type()) >= 0 && int(c.type()) <= 3 ? types[int(c.type())] : "?";
#if QT_VERSION >= 0x040800
    const QString bearer = c.bearerTypeName();
#else
    const QString bearer = c.bearerName();
#endif
    return QString("\"%1\" [%2, %3, state 0x%4, id %5]").arg(c.name(), t, bearer)
        .arg(int(c.state()), 0, 16).arg(c.identifier());
}

// The WLAN access point that last carried a connection is opened directly
// next time, so the phone neither asks ("always ask") nor picks another
// network. Out of range or gone: forgotten, and the default is used.
static const char *kLastWlanKey = "network/lastWlan";
static QPointer<QNetworkSession> g_networkSession;

static bool isWlan(const QNetworkConfiguration &c)
{
#if QT_VERSION >= 0x040800
    return c.bearerType() == QNetworkConfiguration::BearerWLAN;
#else
    return c.bearerName() == "WLAN";
#endif
}

static QNetworkConfiguration rememberedWlan(QNetworkConfigurationManager *mgr)
{
    const QString id = QSettings().value(kLastWlanKey).toString();
    return id.isEmpty() ? QNetworkConfiguration() : mgr->configurationFromIdentifier(id);
}

static QNetworkSession *sharedNetworkSession(QNetworkConfigurationManager *mgr)
{
    if (!g_networkSession) {
        QNetworkConfiguration c = rememberedWlan(mgr);
        if (!c.isValid()) c = mgr->defaultConfiguration();
        if (!c.isValid()) return 0;            // "always ask": the socket asks
        g_networkSession = new QNetworkSession(c, QCoreApplication::instance());
    }
    return g_networkSession;
}

static bool usesRememberedWlan(QNetworkSession *s)
{
    const QString id = QSettings().value(kLastWlanKey).toString();
    return s && !id.isEmpty() && s->configuration().identifier() == id;
}

static QString firstCommon(const QStringList &ours, const QStringList &theirs)
{
    foreach (const QString &a, ours) if (theirs.contains(a)) return a;
    return QString();
}

SshClient::SshClient(QObject *parent)
    : QObject(parent), m_port(22), m_cols(80), m_rows(24), m_state(Idle), m_mgr(0), m_session(0), m_retriedNetwork(false), m_sock(0),
      m_unanswered(0), m_gotVersion(false), m_paused(false), m_phaseStart(0), m_phaseUser(0), m_userMs(0),
      m_cryptoMs(0), m_pingMs(-1), m_echoMs(-1), m_echoWaiting(false), m_paddingRemaining(0), m_kexing(false), m_sentKexInit(false),
      m_strict(false), m_firstKex(true), m_triedKey(false), m_triedSavedPw(false), m_triedKbd(false),
      m_pwAttempts(0), m_remoteId(0), m_remoteWindow(0), m_remoteMaxPkt(0), m_localWindow(kWindow),
      m_pendingReqs(0), m_exitStatus(-1), m_eofSent(false)
{
    memset(m_phaseMs, 0, sizeof m_phaseMs);
    memset(&m_out, 0, sizeof m_out);
    memset(&m_inDir, 0, sizeof m_inDir);
    memset(&m_nextOut, 0, sizeof m_nextOut);
    memset(&m_nextIn, 0, sizeof m_nextIn);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, SIGNAL(timeout()), this, SLOT(onTimeout()));
    m_keepalive = new QTimer(this);
    m_keepalive->setInterval(kKeepaliveIntervalMs);
    connect(m_keepalive, SIGNAL(timeout()), this, SLOT(onKeepalive()));
}

SshClient::~SshClient()
{
    memset(m_ephSecret, 0, sizeof m_ephSecret);
    memset(&m_out, 0, sizeof m_out);
    memset(&m_inDir, 0, sizeof m_inDir);
}

void SshClient::setState(State s)
{
    if (m_state == s) return;
    if (m_clock.isValid()) {
        const qint64 now = m_clock.elapsed();
        m_phaseMs[m_state] += int((now - m_phaseStart) - (m_userMs - m_phaseUser));
        m_phaseStart = now;
        m_phaseUser = m_userMs;
        if (s == Ready) {
            const int total = int(now - m_userMs - m_phaseMs[HostKeyWait]);
            m_timing = QString("Connected in %1 ms: network %2 · tcp %3 · keys %4 (crypto %5) · login %6 · shell %7")
                .arg(total).arg(m_phaseMs[Idle] + m_phaseMs[Network]).arg(m_phaseMs[Connecting]).arg(m_phaseMs[KeyExchange])
                .arg(m_cryptoMs).arg(m_phaseMs[Authenticating]).arg(m_phaseMs[Opening]);
        }
    }
    static const char *names[] = { "idle", "network", "connecting", "key exchange", "host key wait",
                                   "authenticating", "opening shell", "ready", "closed" };
    netLog(QString("state: %1").arg(names[s]));
    if (s == Ready) netLog(m_timing);
    m_state = s;
    emit stateChanged(int(s));
}

// Time spent waiting for the user (password, prompts) isn't connect time.
void SshClient::userWait(bool waiting)
{
    if (waiting) { if (!m_userClock.isValid()) m_userClock.start(); }
    else if (m_userClock.isValid()) { m_userMs += m_userClock.elapsed(); m_userClock.invalidate(); }
}

void SshClient::fail(const QString &reason)
{
    if (m_state == Closed) return;
    netLog("failed: " + reason);
    m_timer->stop();
    m_keepalive->stop();
    if (m_sock) {
        m_sock->disconnect(this);
        m_sock->abort();
        m_sock->deleteLater();
        m_sock = 0;
    }
    setState(Closed);
    emit closed(reason, m_exitStatus);
}

// ---------------------------------------------------------------- connecting

void SshClient::connectToHost(const QString &host, int port, const QString &user, int cols, int rows)
{
    m_host = host; m_port = port; m_user = user;
    m_cols = qMax(cols, 2); m_rows = qMax(rows, 2);
    m_clock.start();
    m_mgr = sharedNetworkManager();
    m_timer->start(kConnectTimeoutMs * 2);
    m_retriedNetwork = false;
    netLog(QString("connect %1@%2:%3").arg(user, host).arg(port));
    openNetwork();
}

// Bring the access point up first (the remembered WLAN, else the phone's
// default), so the phone doesn't ask every time.
void SshClient::openNetwork()
{
    netLog(QString("network: capabilities 0x%1, default %2, remembered WLAN %3")
           .arg(int(m_mgr->capabilities()), 0, 16).arg(describe(m_mgr->defaultConfiguration()))
           .arg(describe(rememberedWlan(m_mgr))));
    if (m_mgr->capabilities() & QNetworkConfigurationManager::NetworkSessionRequired) {
        QNetworkSession *s = sharedNetworkSession(m_mgr);
        if (s) netLog(QString("network: session %1, %2").arg(describe(s->configuration()))
                      .arg(s->isOpen() ? "already open" : "opening"));
        else netLog("network: no configuration, the socket will ask");
        if (s && s != m_session) {
            if (m_session) m_session->disconnect(this);
            m_session = s;
            connect(s, SIGNAL(opened()), this, SLOT(onSessionOpened()));
            connect(s, SIGNAL(error(QNetworkSession::SessionError)), this, SLOT(onSessionError()));
            connect(s, SIGNAL(closed()), this, SLOT(onNetworkClosed()));
        }
        if (s && !s->isOpen()) {
            setState(Network);
            s->open();
            return;
        }
    }
    startSocket();
}

void SshClient::onSessionOpened()
{
    if (!m_session) return;
    // A destination ("Internet") resolves to one access point: remember it if it's a WLAN.
    const QString active = m_session->sessionProperty("ActiveConfiguration").toString();
    const QNetworkConfiguration c = active.isEmpty() ? m_session->configuration()
                                                     : m_mgr->configurationFromIdentifier(active);
    netLog("network: opened, active " + describe(c));
    if (c.isValid() && isWlan(c)) QSettings().setValue(kLastWlanKey, c.identifier());
    if (m_state == Network) startSocket();
}

void SshClient::onSessionError()
{
    if (!m_session) return;
    netLog(QString("network: error %1: %2").arg(int(m_session->error())).arg(m_session->errorString()));
    if (m_state != Network) return;
    // The remembered WLAN didn't come up (out of range, removed): forget it
    // and try the phone's default once. Another client may have done so already.
    if (!m_retriedNetwork && (usesRememberedWlan(m_session) || m_session.data() != g_networkSession.data())) {
        m_retriedNetwork = true;
        if (m_session.data() == g_networkSession.data()) {
            QSettings().remove(kLastWlanKey);
            g_networkSession->deleteLater();
            g_networkSession = 0;
        }
        openNetwork();
        return;
    }
    fail("No network: " + m_session->errorString());
}
void SshClient::onNetworkClosed()
{
    netLog("network: session closed");
    if (m_state != Network) fail("Network connection lost");
}

void SshClient::startSocket()
{
    setState(Connecting);
    m_timer->start(kConnectTimeoutMs);
    m_sock = new QTcpSocket(this);
    connect(m_sock, SIGNAL(connected()), this, SLOT(onConnected()));
    connect(m_sock, SIGNAL(readyRead()), this, SLOT(onReadyRead()));
    connect(m_sock, SIGNAL(error(QAbstractSocket::SocketError)), this, SLOT(onSocketError()));
    connect(m_sock, SIGNAL(disconnected()), this, SLOT(onSocketError()));
    m_sock->connectToHost(m_host, quint16(m_port));
}

void SshClient::onConnected()
{
    m_sock->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    m_sock->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
    setState(KeyExchange);
    // The handshake gets its own time limit: a slow TCP connect on a weak
    // WLAN used to eat it up and fail a key exchange that was progressing.
    m_timer->start(kConnectTimeoutMs);
    m_vc = "SSH-2.0-E7SSH_1.0";
    m_sock->write(m_vc + "\r\n");
    sendKexInit();
}

void SshClient::onSocketError()
{
    if (m_state == Closed) return;
    QString why = m_sock ? m_sock->errorString() : QString("socket error");
    if (m_sock) netLog(QString("socket: error %1 (%2)").arg(int(m_sock->error())).arg(why));
    if (m_state == Ready && m_sock && m_sock->error() == QAbstractSocket::RemoteHostClosedError)
        why = "Connection closed";
    fail(why);
}

void SshClient::onTimeout()
{
    if (m_state == Network || m_state == Connecting) fail("Connection timed out");
    else if (m_state == KeyExchange) fail("Key exchange timed out");
    else if (m_state == Opening) fail("Shell opening timed out");
}

void SshClient::onKeepalive()
{
    if (m_state != Ready) return;
    if (++m_unanswered >= kLostProbes) { fail("Connection lost (no SSH response)"); return; }
    if (m_unanswered == kStalledProbes) emit linkStalled(true);
    if (m_unanswered == 1) m_pingClock.start();
    sendPacket(SshWriter(MSG_GLOBAL_REQUEST).str("keepalive@openssh.com").boolean(true).b);
    if (m_sock) m_sock->flush();
}

void SshClient::disconnectFromHost()
{
    if (m_state == Closed || m_state == Idle) { setState(Closed); return; }
    if (m_sock && m_out.on)
        sendPacket(SshWriter(MSG_DISCONNECT).u32(11).str("bye").str("").b, true);
    if (m_sock) m_sock->flush();
    fail("Disconnected");
}

// ---------------------------------------------------------------- packets

void SshClient::sendPacket(const QByteArray &payload, bool force)
{
    int t = payload.isEmpty() ? 0 : uchar(payload.at(0));
    bool transport = (t >= 1 && t <= 49);
    if (m_state != Ready && m_state != Closed)
        netLog(QString("send msg %1 (%2 bytes)%3").arg(t).arg(payload.size()).arg(m_kexing && !transport && !force ? ", queued" : ""));
    if (m_kexing && !transport && !force) { m_queued.append(payload); return; }
    sendRaw(payload);
}

void SshClient::sendRaw(const QByteArray &payload)
{
    if (!m_sock) return;
    int block = 8;
    int base = m_out.on ? 1 + payload.size() : 4 + 1 + payload.size();
    int pad = block - (base % block);
    if (pad < 4) pad += block;
    QByteArray pkt;
    quint32 len = quint32(1 + payload.size() + pad);
    pkt.reserve(int(len) + 4 + 16);
    pkt.append(SshWriter().u32(len).byte(pad).b);
    pkt.append(payload);
    // Amortize calls into the phone's random provider across interactive packets.
    if (m_paddingRemaining < pad) {
        randombytes(m_padding, sizeof m_padding);
        m_paddingRemaining = sizeof m_padding;
    }
    m_paddingRemaining -= pad;
    pkt.append(reinterpret_cast<const char *>(m_padding + m_paddingRemaining), pad);
    if (m_out.on) {
        unsigned char nonce[8], polyKey[64];
        nonceFor(m_out.seq, nonce);
        unsigned char *p = reinterpret_cast<unsigned char *>(pkt.data());
        chacha20_djb(p, p, 4, m_out.hdrKey, nonce, 0);
        memset(polyKey, 0, sizeof polyKey);
        chacha20_djb(polyKey, polyKey, 64, m_out.mainKey, nonce, 0);
        chacha20_djb(p + 4, p + 4, len, m_out.mainKey, nonce, 1);
        unsigned char tag[16];
        crypto_onetimeauth(tag, p, 4 + len, polyKey);
        pkt.append(bytes(tag, 16));
    }
    m_out.seq++;
    m_sock->write(pkt);
}

// Takes one whole packet off m_in; false if it isn't all here yet.
bool SshClient::readPacket(QByteArray &payload)
{
    if (m_in.size() < 4) return false;
    const unsigned char *p = U(m_in);
    quint32 len;
    if (m_inDir.on) {
        unsigned char nonce[8], lb[4];
        nonceFor(m_inDir.seq, nonce);
        chacha20_djb(lb, p, 4, m_inDir.hdrKey, nonce, 0);
        len = (quint32(lb[0]) << 24) | (quint32(lb[1]) << 16) | (quint32(lb[2]) << 8) | lb[3];
        if (len < 8 || len > 256 * 1024) { fail("Corrupt packet from server"); return false; }
        if (quint32(m_in.size()) < 4 + len + 16) return false;
        unsigned char polyKey[64];
        memset(polyKey, 0, sizeof polyKey);
        chacha20_djb(polyKey, polyKey, 64, m_inDir.mainKey, nonce, 0);
        if (crypto_onetimeauth_verify(p + 4 + len, p, 4 + len, polyKey) != 0) {
            fail("Message authentication failed");
            return false;
        }
        QByteArray body(int(len), 0);
        chacha20_djb(reinterpret_cast<unsigned char *>(body.data()), p + 4, len, m_inDir.mainKey, nonce, 1);
        int pad = uchar(body.at(0));
        if (pad + 1 > int(len)) { fail("Bad padding"); return false; }
        payload = body.mid(1, int(len) - 1 - pad);
        m_in.remove(0, int(4 + len + 16));
    } else {
        len = (quint32(p[0]) << 24) | (quint32(p[1]) << 16) | (quint32(p[2]) << 8) | p[3];
        if (len < 5 || len > 256 * 1024) { fail("Corrupt packet from server"); return false; }
        if (quint32(m_in.size()) < 4 + len) return false;
        int pad = p[4];
        if (pad + 1 > int(len)) { fail("Bad padding"); return false; }
        payload = m_in.mid(5, int(len) - 1 - pad);
        m_in.remove(0, int(4 + len));
    }
    m_inDir.seq++;
    return true;
}

void SshClient::onReadyRead()
{
    if (!m_sock) return;
    const QByteArray got = m_sock->readAll();
    // Setting up: any data from the server is progress, so the limit restarts.
    if (!got.isEmpty() && m_timer->isActive() && (m_state == KeyExchange || m_state == Opening))
        m_timer->start(kConnectTimeoutMs);
    m_in.append(got);
    processInput();
}

void SshClient::processInput()
{
    if (!m_gotVersion) {
        // Servers may send text lines before their version string.
        forever {
            int nl = m_in.indexOf('\n');
            if (nl < 0) {
                if (m_in.size() > 8192) fail("No SSH server on this port");
                return;
            }
            QByteArray line = m_in.left(nl);
            m_in.remove(0, nl + 1);
            if (line.endsWith('\r')) line.chop(1);
            if (line.startsWith("SSH-")) {
                if (!line.startsWith("SSH-2.0-") && !line.startsWith("SSH-1.99-")) {
                    fail("Server speaks an unsupported SSH version");
                    return;
                }
                m_vs = line;
                netLog("server: " + QString::fromLatin1(line));
                m_gotVersion = true;
                break;
            }
        }
    }
    QByteArray payload;
    while (!m_paused && m_state != Closed && readPacket(payload)) {
        if (payload.isEmpty()) continue;
        handle(payload);
    }
}

void SshClient::handle(const QByteArray &payload)
{
    int msg = uchar(payload.at(0));
    if (m_state != Ready) netLog(QString("recv msg %1 (%2 bytes)").arg(msg).arg(payload.size()));
    SshReader r(payload, 1);
    switch (msg) {
    case MSG_DISCONNECT: {
        r.u32();
        QString why = r.text();
        fail(why.isEmpty() ? QString("Server disconnected") : why);
        return;
    }
    case MSG_IGNORE: case MSG_DEBUG: case MSG_UNIMPLEMENTED: case MSG_EXT_INFO:
        return;
    case MSG_KEXINIT: onKexInit(payload); return;
    case MSG_KEX_ECDH_REPLY: onKexReply(payload); return;
    case MSG_NEWKEYS: onNewKeys(); return;
    case MSG_SERVICE_ACCEPT: firstAuth(); return;
    case MSG_USERAUTH_BANNER: emit bannerReceived(r.text()); return;
    case MSG_USERAUTH_FAILURE: onAuthFailure(payload); return;
    case MSG_USERAUTH_SUCCESS:
        m_timer->stop();
        openChannel();
        return;
    case MSG_USERAUTH_INFO_REQUEST:
        if (m_authMethod == "keyboard-interactive") onInfoRequest(payload);
        return;
    case MSG_GLOBAL_REQUEST: {
        r.str();
        if (r.boolean()) sendPacket(SshWriter(MSG_REQUEST_FAILURE).b);
        return;
    }
    case MSG_REQUEST_SUCCESS: case MSG_REQUEST_FAILURE: {
        const bool stalled = m_unanswered >= kStalledProbes;
        if (m_unanswered == 1 && m_pingClock.isValid()) {
            m_pingMs = int(m_pingClock.elapsed());
            m_pingClock.invalidate();
            emit statsChanged();
        }
        m_unanswered = 0;
        if (stalled) emit linkStalled(false);
        return;
    }
    default:
        if (msg >= 90 && msg <= 100) { onChannelMessage(msg, payload); return; }
        sendPacket(SshWriter(MSG_UNIMPLEMENTED).u32(m_inDir.seq - 1).b, true);
    }
}

// ---------------------------------------------------------------- key exchange

void SshClient::sendKexInit()
{
    SshWriter w(MSG_KEXINIT);
    QByteArray cookie(16, 0);
    randombytes(reinterpret_cast<unsigned char *>(cookie.data()), 16);
    w.raw(cookie);
    w.str(m_firstKex ? kKex : "curve25519-sha256,curve25519-sha256@libssh.org").str(kHostKeys)
     .str(kCipher).str(kCipher).str(kMac).str(kMac).str("none").str("none").str("").str("")
     .boolean(false).u32(0);
    m_ic = w.b;
    m_sentKexInit = true;
    m_kexing = true;
    sendRaw(m_ic);
}

void SshClient::onKexInit(const QByteArray &payload)
{
    m_is = payload;
    if (!m_sentKexInit) sendKexInit();       // server-initiated rekey
    m_kexing = true;
    SshReader r(payload, 17);
    QStringList kex = r.list(), hk = r.list(), cs = r.list(), sc = r.list();
    if (!r.ok()) { fail("Bad KEXINIT"); return; }
    if (m_firstKex) m_strict = kex.contains("kex-strict-s-v00@openssh.com");
    QString k = firstCommon(QString(kKex).split(','), kex);
    QString h = firstCommon(QString(kHostKeys).split(','), hk);
    if (k.isEmpty() || k.startsWith("ext-") || k.startsWith("kex-strict")) {
        fail("Server key exchange not supported: " + kex.join(", "));
        return;
    }
    if (h.isEmpty()) { fail("Server host key type not supported: " + hk.join(", ")); return; }
    if (!cs.contains(kCipher) || !sc.contains(kCipher)) {
        fail("Server lacks chacha20-poly1305 (offers " + cs.join(", ") + ")");
        return;
    }
    m_cipherInfo = "curve25519 · " + h + " · chacha20-poly1305";
    QElapsedTimer t;
    t.start();
    randombytes(m_ephSecret, 32);
    crypto_scalarmult_base(m_ephPublic, m_ephSecret);
    m_cryptoMs += int(t.elapsed());
    sendRaw(SshWriter(MSG_KEX_ECDH_INIT).str(bytes(m_ephPublic, 32)).b);
}

bool SshClient::verifyHostSignature(const QByteArray &blob, const QByteArray &sigBlob, const QByteArray &h)
{
    SshReader kr(blob), sr(sigBlob);
    QByteArray ktype = kr.str(), stype = sr.str(), sig = sr.str();
    if (!kr.ok() || !sr.ok()) return false;
    if (ktype == "ssh-ed25519") {
        QByteArray pk = kr.str();
        if (stype != "ssh-ed25519" || pk.size() != 32 || sig.size() != 64) return false;
        QByteArray sm = sig + h, m(sm.size(), 0);
        unsigned long long mlen = 0;
        return crypto_sign_open(reinterpret_cast<unsigned char *>(m.data()), &mlen, U(sm), quint64(sm.size()), U(pk)) == 0;
    }
    if (ktype == "ssh-rsa") {
        QByteArray e = kr.str(), n = kr.str();
        if (!kr.ok()) return false;
        if (stype == "rsa-sha2-256")
            return rsa_verify_pkcs1(U(n), size_t(n.size()), U(e), size_t(e.size()), U(sig), size_t(sig.size()), 256, U(sha256(h)));
        if (stype == "rsa-sha2-512") {
            unsigned char d[64];
            crypto_hash(d, U(h), quint64(h.size()));
            return rsa_verify_pkcs1(U(n), size_t(n.size()), U(e), size_t(e.size()), U(sig), size_t(sig.size()), 512, d);
        }
    }
    return false;
}

void SshClient::onKexReply(const QByteArray &payload)
{
    SshReader r(payload, 1);
    QByteArray ks = r.str(), qs = r.str(), sig = r.str();
    if (!r.ok() || qs.size() != 32) { fail("Bad key exchange reply"); return; }
    QElapsedTimer t;
    t.start();
    unsigned char shared[32];
    crypto_scalarmult(shared, m_ephSecret, U(qs));
    memset(m_ephSecret, 0, 32);
    unsigned char acc = 0;
    for (int i = 0; i < 32; i++) acc |= shared[i];
    if (!acc) { fail("Bad server key"); return; }
    QByteArray k = SshWriter().mpint(bytes(shared, 32)).b;
    memset(shared, 0, 32);

    SshWriter hw;
    hw.str(m_vc).str(m_vs).str(m_ic).str(m_is).str(ks).str(bytes(m_ephPublic, 32)).str(qs).raw(k);
    QByteArray h = sha256(hw.b);
    const bool valid = verifyHostSignature(ks, sig, h);
    m_cryptoMs += int(t.elapsed());
    netLog(QString("kex: shared secret and host key check %1 ms, %2").arg(t.elapsed()).arg(valid ? "valid" : "INVALID"));
    if (!valid) { fail("Host key signature is invalid"); return; }
    m_kexK = k; m_kexH = h;
    if (m_sessionId.isEmpty()) m_sessionId = h;

    if (!m_hostKey.isEmpty()) {             // rekey: the key must not change
        if (ks != m_hostKey) { fail("Host key changed during rekey"); return; }
        finishKex();
        return;
    }
    m_hostKey = ks;
    m_timer->stop();
    SshReader kr(ks);
    m_paused = true;
    setState(HostKeyWait);
    emit hostKeyReceived(QString::fromLatin1(kr.str()), fingerprint(ks), ks);
}

void SshClient::acceptHostKey(bool accept)
{
    if (m_state != HostKeyWait) return;
    if (!accept) { fail("Host key rejected"); return; }
    setState(KeyExchange);
    m_timer->start(kConnectTimeoutMs);
    finishKex();
    m_paused = false;
    QMetaObject::invokeMethod(this, "onReadyRead", Qt::QueuedConnection);
}

QByteArray SshClient::deriveKey(char letter, int len)
{
    QByteArray out = sha256(m_kexK + m_kexH + QByteArray(1, letter) + m_sessionId);
    while (out.size() < len) out += sha256(m_kexK + m_kexH + out);
    return out.left(len);
}

void SshClient::finishKex()
{
    QByteArray c = deriveKey('C', 64), s = deriveKey('D', 64);
    // chacha20-poly1305@openssh.com: first 32 bytes encrypt the payload,
    // the last 32 the length field.
    memcpy(m_nextOut.mainKey, c.constData(), 32); memcpy(m_nextOut.hdrKey, c.constData() + 32, 32);
    memcpy(m_nextIn.mainKey, s.constData(), 32);  memcpy(m_nextIn.hdrKey, s.constData() + 32, 32);
    m_kexK.fill(0); m_kexK.clear();
    sendRaw(SshWriter(MSG_NEWKEYS).b);
    quint32 seq = m_strict ? 0 : m_out.seq;
    memcpy(m_out.mainKey, m_nextOut.mainKey, 32);
    memcpy(m_out.hdrKey, m_nextOut.hdrKey, 32);
    m_out.on = true;
    m_out.seq = seq;
    m_kexing = false;
    m_sentKexInit = false;
    QList<QByteArray> q = m_queued;
    m_queued.clear();
    foreach (const QByteArray &p, q) sendRaw(p);
    if (m_state == Ready) flushChannel();
}

void SshClient::onNewKeys()
{
    quint32 seq = m_strict ? 0 : m_inDir.seq;
    memcpy(m_inDir.mainKey, m_nextIn.mainKey, 32);
    memcpy(m_inDir.hdrKey, m_nextIn.hdrKey, 32);
    m_inDir.on = true;
    m_inDir.seq = seq;
    if (m_firstKex) {
        m_firstKex = false;
        setState(Authenticating);
        sendPacket(SshWriter(MSG_SERVICE_REQUEST).str("ssh-userauth").b);
    }
}

QString SshClient::fingerprint(const QByteArray &blob)
{
    QByteArray b64 = sha256(blob).toBase64();
    while (b64.endsWith('=')) b64.chop(1);
    return "SHA256:" + QString::fromLatin1(b64);
}

QByteArray SshClient::publicKeyBlob(const QByteArray &sk64)
{
    if (sk64.size() != 64) return QByteArray();
    return SshWriter().str("ssh-ed25519").str(sk64.mid(32)).b;
}

// ---------------------------------------------------------------- user auth

// Skip the "none" probe when there is something to try: on a phone link
// every round trip counts. A failure still lists the server's methods.
void SshClient::firstAuth()
{
    netLog(QString("auth: key %1, saved password %2").arg(m_identity.size() == 64 ? "yes" : "no")
           .arg(m_savedPassword.isEmpty() ? "no" : "yes"));
    if (m_identity.size() == 64) { authPublicKey(); return; }
    if (!m_savedPassword.isEmpty()) { m_triedSavedPw = true; authPassword(m_savedPassword); return; }
    authNone();
}

void SshClient::authNone()
{
    m_authMethod = "none";
    sendPacket(SshWriter(MSG_USERAUTH_REQUEST).str(m_user).str("ssh-connection").str("none").b);
}

void SshClient::authPublicKey()
{
    m_triedKey = true;
    m_authMethod = "publickey";
    QByteArray blob = publicKeyBlob(m_identity);
    SshWriter signedData;
    signedData.str(m_sessionId).byte(MSG_USERAUTH_REQUEST).str(m_user).str("ssh-connection")
              .str("publickey").boolean(true).str("ssh-ed25519").str(blob);
    QByteArray sm(signedData.b.size() + 64, 0);
    unsigned long long smlen = 0;
    QElapsedTimer t;
    t.start();
    netLog("auth: signing with the key");
    crypto_sign(reinterpret_cast<unsigned char *>(sm.data()), &smlen, U(signedData.b), quint64(signedData.b.size()), U(m_identity));
    m_cryptoMs += int(t.elapsed());
    netLog(QString("auth: signed in %1 ms").arg(t.elapsed()));
    QByteArray sig = SshWriter().str("ssh-ed25519").str(sm.left(64)).b;
    sendPacket(SshWriter(MSG_USERAUTH_REQUEST).str(m_user).str("ssh-connection").str("publickey")
               .boolean(true).str("ssh-ed25519").str(blob).str(sig).b);
}

void SshClient::authPassword(const QString &pw)
{
    m_authMethod = "password";
    m_pwAttempts++;
    sendPacket(SshWriter(MSG_USERAUTH_REQUEST).str(m_user).str("ssh-connection").str("password")
               .boolean(false).str(pw).b);
}

void SshClient::authKbd()
{
    m_triedKbd = true;
    m_authMethod = "keyboard-interactive";
    sendPacket(SshWriter(MSG_USERAUTH_REQUEST).str(m_user).str("ssh-connection").str("keyboard-interactive")
               .str("").str("").b);
}

void SshClient::nextAuth()
{
    if (m_identity.size() == 64 && !m_triedKey && m_methods.contains("publickey")) { authPublicKey(); return; }
    if (m_methods.contains("password")) {
        if (!m_savedPassword.isEmpty() && !m_triedSavedPw) { m_triedSavedPw = true; authPassword(m_savedPassword); return; }
        if (m_pwAttempts < 3 || !m_methods.contains("keyboard-interactive")) {
            if (m_pwAttempts >= 5) { fail("Authentication failed"); return; }
            m_authMethod = "password";
            userWait(true);
            netLog("auth: asking for a password");
            emit passwordNeeded(m_user + "@" + m_host + "'s password", m_pwAttempts > 0);
            return;
        }
    }
    if (m_methods.contains("keyboard-interactive") && !m_triedKbd) { authKbd(); return; }
    QString which = m_methods.join(", ");
    fail(m_methods.contains("publickey") && m_identity.size() != 64
             ? "Server wants a key: add this phone's public key to ~/.ssh/authorized_keys"
             : "Authentication failed (server accepts: " + which + ")");
}

void SshClient::onAuthFailure(const QByteArray &payload)
{
    SshReader r(payload, 1);
    m_methods = r.list();
    netLog(QString("auth: %1 refused, server accepts %2").arg(m_authMethod, m_methods.join(",")));
    // An optimistic password try on a server without "password" doesn't
    // count: the saved password may still answer a keyboard-interactive prompt.
    if (m_authMethod == "password" && !m_methods.contains("password")) { m_triedSavedPw = false; m_pwAttempts = 0; }
    // A failed keyboard-interactive round may be retried.
    if (m_authMethod == "keyboard-interactive" && m_pwAttempts < 3) { m_pwAttempts++; m_triedKbd = false; }
    nextAuth();
}

void SshClient::sendPassword(const QString &pw)
{
    if (m_state != Authenticating) return;
    userWait(false);
    if (pw.isNull()) { disconnectFromHost(); return; }
    authPassword(pw);
}

void SshClient::onInfoRequest(const QByteArray &payload)
{
    SshReader r(payload, 1);
    QString name = r.text(), instr = r.text();
    r.str();
    quint32 n = r.u32();
    if (!r.ok() || n > 16) { fail("Bad prompt request"); return; }
    QStringList prompts;
    QList<bool> echo;
    for (quint32 i = 0; i < n; i++) { prompts << r.text(); echo << r.boolean(); }
    if (n == 0) { sendResponses(QStringList()); return; }
    // One hidden "Password:" prompt and a saved password: answer it.
    if (n == 1 && !echo.at(0) && !m_savedPassword.isEmpty() && !m_triedSavedPw
        && prompts.at(0).contains("assword")) {
        m_triedSavedPw = true;
        sendResponses(QStringList() << m_savedPassword);
        return;
    }
    userWait(true);
    netLog(QString("auth: showing %1 prompt(s)").arg(prompts.size()));
    emit promptsNeeded(name, instr, prompts, echo);
}

void SshClient::sendResponses(const QStringList &answers)
{
    if (m_state != Authenticating) return;
    userWait(false);
    SshWriter w(MSG_USERAUTH_INFO_RESPONSE);
    w.u32(quint32(answers.size()));
    foreach (const QString &a, answers) w.str(a);
    sendPacket(w.b);
}

// ---------------------------------------------------------------- channel

void SshClient::openChannel()
{
    setState(Opening);
    m_timer->start(kConnectTimeoutMs);
    sendPacket(SshWriter(MSG_CHANNEL_OPEN).str("session").u32(0).u32(kWindow).u32(kMaxPacket).b);
}

void SshClient::onChannelMessage(int msg, const QByteArray &payload)
{
    SshReader r(payload, 1);
    r.u32();   // our channel id: there is only one
    switch (msg) {
    case MSG_CHANNEL_OPEN_CONFIRMATION: {
        m_remoteId = r.u32(); m_remoteWindow = r.u32(); m_remoteMaxPkt = r.u32();
        // Terminal modes: VERASE = DEL, IUTF8 on.
        SshWriter modes;
        modes.byte(3).u32(127).byte(42).u32(1).byte(0);
        sendPacket(SshWriter(MSG_CHANNEL_REQUEST).u32(m_remoteId).str("pty-req").boolean(true)
                   .str("xterm-256color").u32(quint32(m_cols)).u32(quint32(m_rows)).u32(0).u32(0).str(modes.b).b);
        sendPacket(SshWriter(MSG_CHANNEL_REQUEST).u32(m_remoteId).str("env").boolean(false)
                   .str("LANG").str("en_US.UTF-8").b);
        sendPacket(SshWriter(MSG_CHANNEL_REQUEST).u32(m_remoteId).str("shell").boolean(true).b);
        m_pendingReqs = 2;
        return;
    }
    case MSG_CHANNEL_OPEN_FAILURE: {
        r.u32();
        fail("Server refused the session: " + r.text());
        return;
    }
    case MSG_CHANNEL_SUCCESS:
    case MSG_CHANNEL_FAILURE:
        if (m_pendingReqs > 0) {
            m_pendingReqs--;
            if (msg == MSG_CHANNEL_FAILURE && m_pendingReqs == 0) { fail("Server refused to start a shell"); return; }
            if (m_pendingReqs == 0) {
                m_timer->stop();
                setState(Ready);
                m_keepalive->start();
                QTimer::singleShot(1500, this, SLOT(onKeepalive()));   // a first ping reading
                flushChannel();
            }
        }
        return;
    case MSG_CHANNEL_WINDOW_ADJUST:
        m_remoteWindow += r.u32();
        flushChannel();
        return;
    case MSG_CHANNEL_DATA:
    case MSG_CHANNEL_EXTENDED_DATA: {
        if (msg == MSG_CHANNEL_EXTENDED_DATA) r.u32();
        QByteArray d = r.str();
        m_localWindow -= qMin(m_localWindow, quint32(d.size()));
        if (m_localWindow < kWindow / 2) {
            sendPacket(SshWriter(MSG_CHANNEL_WINDOW_ADJUST).u32(m_remoteId).u32(kWindow - m_localWindow).b);
            m_localWindow = kWindow;
        }
        if (m_echoWaiting && !d.isEmpty()) {
            m_echoWaiting = false;
            m_echoMs = int(m_echoClock.elapsed());
            emit statsChanged();
        }
        if (!d.isEmpty()) emit dataReceived(d);
        return;
    }
    case MSG_CHANNEL_EOF:
        return;
    case MSG_CHANNEL_CLOSE:
        sendPacket(SshWriter(MSG_CHANNEL_CLOSE).u32(m_remoteId).b);
        if (m_sock) m_sock->flush();
        fail(m_exitStatus >= 0 ? QString("Session ended (exit %1)").arg(m_exitStatus) : QString("Session ended"));
        return;
    case MSG_CHANNEL_REQUEST: {
        QByteArray type = r.str();
        bool want = r.boolean();
        if (type == "exit-status") m_exitStatus = int(r.u32());
        if (want) sendPacket(SshWriter(MSG_CHANNEL_FAILURE).u32(m_remoteId).b);
        return;
    }
    }
}

bool SshClient::write(const QByteArray &data, bool immediate)
{
    if (m_state != Ready || !m_sock) return false;
    // Typed keys are queued while the link is slow (TCP delivers them); a
    // whole command is only sent when it can go out at once.
    if (immediate && (m_unanswered >= kStalledProbes || m_kexing || !m_chanOut.isEmpty() || m_sock->bytesToWrite() != 0
                      || quint32(data.size()) > m_remoteWindow))
        return false;
    if (qint64(data.size()) + m_chanOut.size() + m_sock->bytesToWrite() > kPendingInputLimit)
        return false;
    if (!m_echoWaiting) { m_echoWaiting = true; m_echoClock.start(); }
    m_chanOut.append(data);
    flushChannel();
    return true;
}

void SshClient::flushChannel()
{
    if (m_state != Ready || m_kexing) return;
    while (m_sock && !m_chanOut.isEmpty() && m_remoteWindow > 0) {
        const int n = int(qMin(quint32(m_chanOut.size()),
                               qMin(m_remoteWindow, qMax(m_remoteMaxPkt, quint32(1024)) - 64)));
        const QByteArray packet = SshWriter(MSG_CHANNEL_DATA).u32(m_remoteId).str(m_chanOut.left(n)).b;
        m_chanOut.remove(0, n);
        m_remoteWindow -= quint32(n);
        sendPacket(packet);
    }
    if (m_sock) m_sock->flush();
}

void SshClient::resize(int cols, int rows)
{
    cols = qMax(cols, 2); rows = qMax(rows, 2);
    if (cols == m_cols && rows == m_rows) return;
    m_cols = cols; m_rows = rows;
    if (m_state != Ready) return;
    sendPacket(SshWriter(MSG_CHANNEL_REQUEST).u32(m_remoteId).str("window-change").boolean(false)
               .u32(quint32(cols)).u32(quint32(rows)).u32(0).u32(0).b);
}
