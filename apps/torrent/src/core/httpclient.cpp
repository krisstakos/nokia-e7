#include "httpclient.h"
#include <QTcpSocket>
#include <QTimer>
#include <QStringList>

#include <string.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

static const int kMaxResponse = 16 * 1024 * 1024;

// ---- process-wide TLS configuration ------------------------------------------------------
namespace {
struct TlsGlobal {
    bool tried;
    bool ok;
    int caCount;
    QString err;
    mbedtls_entropy_context ent;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_x509_crt ca;
    mbedtls_ssl_config conf;
};
TlsGlobal *g_tls = 0;
QByteArray g_caPem;
bool g_verify = true;

QString mbedErr(int rc)
{
    char buf[160];
    mbedtls_strerror(rc, buf, sizeof buf);
    return QString("%1 (-0x%2)").arg(QString::fromLatin1(buf)).arg(-rc, 0, 16);
}

TlsGlobal *tlsGlobal()
{
    if (g_tls) return g_tls->ok ? g_tls : 0;
    g_tls = new TlsGlobal;
    g_tls->tried = true;
    g_tls->ok = false;
    g_tls->caCount = 0;
    psa_crypto_init();   // required by mbedTLS 3.x for TLS 1.3
    mbedtls_entropy_init(&g_tls->ent);
    mbedtls_ctr_drbg_init(&g_tls->drbg);
    mbedtls_x509_crt_init(&g_tls->ca);
    mbedtls_ssl_config_init(&g_tls->conf);
    int rc = mbedtls_ctr_drbg_seed(&g_tls->drbg, mbedtls_entropy_func, &g_tls->ent,
                                   reinterpret_cast<const unsigned char *>("e7torrent"), 9);
    if (rc) { g_tls->err = "RNG: " + mbedErr(rc); return 0; }
    if (!g_caPem.isEmpty()) {
        QByteArray pem = g_caPem;
        pem.append('\0');   // PEM parsing needs the terminating NUL in the length
        mbedtls_x509_crt_parse(&g_tls->ca, reinterpret_cast<const unsigned char *>(pem.constData()), size_t(pem.size()));
        for (mbedtls_x509_crt *c = &g_tls->ca; c && c->raw.len; c = c->next) g_tls->caCount++;
    }
    rc = mbedtls_ssl_config_defaults(&g_tls->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                     MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc) { g_tls->err = "TLS config: " + mbedErr(rc); return 0; }
    mbedtls_ssl_conf_rng(&g_tls->conf, mbedtls_ctr_drbg_random, &g_tls->drbg);
    mbedtls_ssl_conf_ca_chain(&g_tls->conf, &g_tls->ca, 0);
    mbedtls_ssl_conf_authmode(&g_tls->conf, g_verify ? MBEDTLS_SSL_VERIFY_REQUIRED : MBEDTLS_SSL_VERIFY_OPTIONAL);
    mbedtls_ssl_conf_min_tls_version(&g_tls->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&g_tls->conf, MBEDTLS_SSL_VERSION_TLS1_3);
    static const char *alpn[] = { "http/1.1", 0 };
    mbedtls_ssl_conf_alpn_protocols(&g_tls->conf, alpn);
    g_tls->ok = true;
    return g_tls;
}
} // namespace

struct TlsState {
    mbedtls_ssl_context ssl;
    bool handshakeDone;
};

int tlsBioSend(void *ctx, const unsigned char *buf, size_t len)
{
    HttpRequest *r = static_cast<HttpRequest *>(ctx);
    qint64 n = r->m_sock->write(reinterpret_cast<const char *>(buf), qint64(len));
    if (n < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return int(n);
}

int tlsBioRecv(void *ctx, unsigned char *buf, size_t len)
{
    HttpRequest *r = static_cast<HttpRequest *>(ctx);
    if (r->m_cipherIn.isEmpty()) return MBEDTLS_ERR_SSL_WANT_READ;
    int n = qMin(int(len), r->m_cipherIn.size());
    memcpy(buf, r->m_cipherIn.constData(), size_t(n));
    r->m_cipherIn.remove(0, n);
    return n;
}

void HttpRequest::setCaBundle(const QByteArray &pem) { g_caPem = pem; }

void HttpRequest::setVerifyPeer(bool on)
{
    g_verify = on;
    if (g_tls && g_tls->ok)
        mbedtls_ssl_conf_authmode(&g_tls->conf, on ? MBEDTLS_SSL_VERIFY_REQUIRED : MBEDTLS_SSL_VERIFY_OPTIONAL);
}

QString HttpRequest::tlsInfo()
{
    TlsGlobal *g = tlsGlobal();
    QString s = QString("mbedTLS %1, TLS 1.3/1.2").arg(MBEDTLS_VERSION_STRING);
    if (!g) return s + ", unavailable: " + (g_tls ? g_tls->err : QString());
    return s + QString(", %1 trusted CAs").arg(g->caCount);
}

QByteArray HttpRequest::randomBytes(int n)
{
    QByteArray b(n, 0);
    TlsGlobal *g = tlsGlobal();
    if (!g || mbedtls_ctr_drbg_random(&g->drbg, reinterpret_cast<unsigned char *>(b.data()), size_t(n)) != 0)
        for (int i = 0; i < n; ++i) b[i] = char(qrand() & 0xff);   // not reached in practice
    return b;
}

// ---- request -----------------------------------------------------------------------------
HttpRequest::HttpRequest(QObject *parent)
    : QObject(parent), m_sock(0), m_timer(new QTimer(this)), m_tls(0), m_port(80), m_https(false),
      m_requestSent(false), m_done(false), m_redirects(0), m_timeoutMs(30000), m_status(0), m_method("GET")
{
    m_timer->setSingleShot(true);
    connect(m_timer, SIGNAL(timeout()), this, SLOT(onTimeout()));
}

HttpRequest::~HttpRequest()
{
    cleanup();
}

void HttpRequest::cleanup()
{
    if (m_tls) {
        mbedtls_ssl_free(&m_tls->ssl);
        delete m_tls;
        m_tls = 0;
    }
    if (m_sock) {
        m_sock->disconnect(this);
        m_sock->abort();
        m_sock->deleteLater();
        m_sock = 0;
    }
}

void HttpRequest::abort()
{
    m_done = true;
    m_timer->stop();
    cleanup();
}

void HttpRequest::get(const QByteArray &url, int timeoutMs, const QByteArray &headers)
{
    m_url = url;
    m_timeoutMs = timeoutMs;
    m_redirects = 0;
    m_method = "GET";
    m_extraHeaders = headers;
    start();
}

void HttpRequest::post(const QByteArray &url, const QByteArray &body, const QByteArray &headers, int timeoutMs)
{
    m_url = url;
    m_timeoutMs = timeoutMs;
    m_redirects = 5;   // no redirects for POST
    m_method = "POST";
    m_postBody = body;
    m_extraHeaders = headers;
    start();
}

void HttpRequest::start()
{
    cleanup();
    m_done = false;
    m_requestSent = false;
    m_raw.clear();
    m_cipherIn.clear();
    m_status = 0;
    m_body.clear();
    m_error.clear();

    int schemeEnd = m_url.indexOf("://");
    QByteArray scheme = schemeEnd > 0 ? m_url.left(schemeEnd).toLower() : QByteArray();
    if (scheme != "http" && scheme != "https") {
        QTimer::singleShot(0, this, SLOT(onError()));
        m_error = "unsupported URL: " + QString::fromLatin1(m_url.left(60));
        m_done = true;
        return;
    }
    m_https = scheme == "https";
    int authStart = schemeEnd + 3;
    int pathStart = m_url.indexOf('/', authStart);
    int qStart = m_url.indexOf('?', authStart);
    if (pathStart < 0 || (qStart >= 0 && qStart < pathStart)) pathStart = qStart;
    QByteArray auth = pathStart < 0 ? m_url.mid(authStart) : m_url.mid(authStart, pathStart - authStart);
    m_target = pathStart < 0 ? QByteArray("/") : m_url.mid(pathStart);
    if (m_target.startsWith('?')) m_target.prepend('/');
    int hash = m_target.indexOf('#');
    if (hash >= 0) m_target.truncate(hash);
    int at = auth.lastIndexOf('@');
    if (at >= 0) auth = auth.mid(at + 1);
    m_port = m_https ? 443 : 80;
    int colon = auth.lastIndexOf(':');
    if (colon >= 0 && !auth.endsWith(']')) {
        m_port = auth.mid(colon + 1).toInt();
        auth.truncate(colon);
    }
    if (auth.startsWith('[') && auth.endsWith(']')) auth = auth.mid(1, auth.size() - 2);
    m_host = auth;

    m_sock = new QTcpSocket(this);
    connect(m_sock, SIGNAL(connected()), this, SLOT(onConnected()));
    connect(m_sock, SIGNAL(readyRead()), this, SLOT(onReadyRead()));
    connect(m_sock, SIGNAL(disconnected()), this, SLOT(onDisconnected()));
    connect(m_sock, SIGNAL(error(QAbstractSocket::SocketError)), this, SLOT(onError()));
    m_timer->start(m_timeoutMs);
    m_sock->connectToHost(QString::fromLatin1(m_host), quint16(m_port));
}

void HttpRequest::onConnected()
{
    QByteArray hostHdr = m_host;
    if (m_port != (m_https ? 443 : 80)) hostHdr += ":" + QByteArray::number(m_port);
    m_localAddr = m_sock->localAddress();
    const QByteArray userAgent = m_userAgent.isEmpty() ? QByteArray("E7Torrent/0.1") : m_userAgent;
    QByteArray req = m_method + " " + m_target + " HTTP/1.1\r\nHost: " + hostHdr
                     + "\r\nUser-Agent: " + userAgent + "\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n"
                     + m_extraHeaders;
    if (m_method == "POST") req += "Content-Length: " + QByteArray::number(m_postBody.size()) + "\r\n\r\n" + m_postBody;
    else req += "\r\n";
    if (!m_https) {
        sendPlain(req);
        return;
    }
    TlsGlobal *g = tlsGlobal();
    if (!g) { finish("TLS unavailable: " + (g_tls ? g_tls->err : QString())); return; }
    m_tls = new TlsState;
    m_tls->handshakeDone = false;
    mbedtls_ssl_init(&m_tls->ssl);
    int rc = mbedtls_ssl_setup(&m_tls->ssl, &g->conf);
    if (!rc) rc = mbedtls_ssl_set_hostname(&m_tls->ssl, m_host.constData());
    if (rc) { finish("TLS setup: " + mbedErr(rc)); return; }
    mbedtls_ssl_set_bio(&m_tls->ssl, this, tlsBioSend, tlsBioRecv, 0);
    m_raw = req;   // parked until the handshake is done
    tlsPump();
}

void HttpRequest::sendPlain(const QByteArray &d)
{
    m_sock->write(d);
    m_requestSent = true;
}

void HttpRequest::tlsPump()
{
    if (!m_tls || m_done) return;
    if (!m_tls->handshakeDone) {
        int rc = mbedtls_ssl_handshake(&m_tls->ssl);
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) return;
        if (rc) {
            QString e = "TLS handshake with " + QString::fromLatin1(m_host) + ": " + mbedErr(rc);
            uint32_t flags = mbedtls_ssl_get_verify_result(&m_tls->ssl);
            if (flags && flags != uint32_t(-1)) {
                char vbuf[256];
                mbedtls_x509_crt_verify_info(vbuf, sizeof vbuf, "", flags);
                e += " - " + QString::fromLatin1(vbuf).trimmed().replace('\n', "; ");
            }
            finish(e);
            return;
        }
        m_tls->handshakeDone = true;
        m_tlsVersion = QString::fromLatin1(mbedtls_ssl_get_version(&m_tls->ssl));
        QByteArray req = m_raw;
        m_raw.clear();
        const unsigned char *p = reinterpret_cast<const unsigned char *>(req.constData());
        size_t left = size_t(req.size());
        while (left) {
            rc = mbedtls_ssl_write(&m_tls->ssl, p, left);
            if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (rc < 0) { finish("TLS write: " + mbedErr(rc)); return; }
            p += rc;
            left -= size_t(rc);
        }
        m_requestSent = true;
    }
    unsigned char buf[4096];
    for (;;) {
        int rc = mbedtls_ssl_read(&m_tls->ssl, buf, sizeof buf);
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) break;
        if (rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
        if (rc == 0 || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) { finish(); return; }
        if (rc < 0) {
            if (m_raw.contains("\r\n\r\n")) { finish(); return; }   // no close_notify: tolerate
            finish("TLS read: " + mbedErr(rc));
            return;
        }
        m_raw.append(reinterpret_cast<const char *>(buf), rc);
        if (m_raw.size() > kMaxResponse) { finish("response too large"); return; }
    }
    if (responseComplete()) finish();
}

void HttpRequest::onReadyRead()
{
    if (!m_sock || m_done) return;
    QByteArray d = m_sock->readAll();
    m_timer->start(m_timeoutMs);
    if (m_https) {
        m_cipherIn += d;
        tlsPump();
        return;
    }
    m_raw += d;
    if (m_raw.size() > kMaxResponse) { finish("response too large"); return; }
    if (responseComplete()) finish();
}

void HttpRequest::onDisconnected()
{
    if (m_done) return;
    if (m_https && m_sock && m_sock->bytesAvailable()) onReadyRead();
    if (m_done) return;
    if (m_raw.contains("\r\n\r\n") && m_requestSent) finish();
    else finish("connection closed by " + QString::fromLatin1(m_host));
}

void HttpRequest::onError()
{
    if (m_done && !m_error.isEmpty() && !m_sock) { emit finished(this); return; }   // bad URL path
    if (m_done) return;
    if (m_sock && m_sock->error() == QAbstractSocket::RemoteHostClosedError) { onDisconnected(); return; }
    finish(m_sock ? QString::fromLatin1(m_host) + ": " + m_sock->errorString() : QString("socket error"));
}

void HttpRequest::onTimeout()
{
    if (m_done) return;
    finish("timed out (" + QString::fromLatin1(m_host) + ")");
}

static int headerEnd(const QByteArray &raw) { return raw.indexOf("\r\n\r\n"); }

static QByteArray headerValue(const QByteArray &head, const QByteArray &name)
{
    QList<QByteArray> lines = head.split('\n');
    for (int i = 1; i < lines.size(); ++i) {
        QByteArray l = lines.at(i).trimmed();
        int c = l.indexOf(':');
        if (c > 0 && l.left(c).trimmed().toLower() == name) return l.mid(c + 1).trimmed();
    }
    return QByteArray();
}

static bool dechunk(const QByteArray &in, QByteArray *out)
{
    out->clear();
    int pos = 0;
    for (;;) {
        int eol = in.indexOf("\r\n", pos);
        if (eol < 0) return false;
        bool ok = false;
        int n = in.mid(pos, eol - pos).split(';').first().trimmed().toInt(&ok, 16);
        if (!ok || n < 0) return false;
        if (n == 0) return true;
        if (eol + 2 + n > in.size()) return false;
        out->append(in.mid(eol + 2, n));
        pos = eol + 2 + n + 2;
    }
}

bool HttpRequest::responseComplete()
{
    int he = headerEnd(m_raw);
    if (he < 0) return false;
    QByteArray head = m_raw.left(he);
    int code = head.mid(head.indexOf(' ') + 1, 3).toInt();
    if (code == 204 || code == 304 || (code >= 100 && code < 200)) return true;
    QByteArray body = m_raw.mid(he + 4);
    QByteArray cl = headerValue(head, "content-length");
    if (!cl.isEmpty()) return body.size() >= cl.toInt();
    if (headerValue(head, "transfer-encoding").toLower().contains("chunked")) {
        QByteArray tmp;
        return dechunk(body, &tmp);
    }
    return false;   // until close
}

void HttpRequest::finish(const QString &error)
{
    if (m_done) return;
    m_done = true;
    m_timer->stop();
    if (error.isEmpty()) {
        int he = headerEnd(m_raw);
        if (he < 0 || !m_raw.startsWith("HTTP/")) {
            m_error = "malformed HTTP response from " + QString::fromLatin1(m_host);
        } else {
            QByteArray head = m_raw.left(he);
            m_status = head.mid(head.indexOf(' ') + 1, 3).toInt();
            QByteArray body = m_raw.mid(he + 4);
            if (headerValue(head, "transfer-encoding").toLower().contains("chunked")) {
                QByteArray d;
                dechunk(body, &d);
                body = d;
            } else {
                QByteArray cl = headerValue(head, "content-length");
                if (!cl.isEmpty()) body.truncate(cl.toInt());
            }
            m_body = body;
            QByteArray loc = headerValue(head, "location");
            if ((m_status == 301 || m_status == 302 || m_status == 303 || m_status == 307 || m_status == 308)
                && !loc.isEmpty() && m_redirects < 5) {
                ++m_redirects;
                if (loc.startsWith("//")) loc = (m_https ? "https:" : "http:") + loc;
                else if (loc.startsWith('/')) loc = (m_https ? "https://" : "http://") + m_host
                                                    + (m_port != (m_https ? 443 : 80) ? ":" + QByteArray::number(m_port) : QByteArray()) + loc;
                else if (!loc.contains("://")) loc = m_url.left(m_url.lastIndexOf('/') + 1) + loc;
                m_url = loc;
                start();
                return;
            }
        }
    } else {
        m_error = error;
    }
    if (m_tls && m_tls->handshakeDone) mbedtls_ssl_close_notify(&m_tls->ssl);
    cleanup();
    emit finished(this);
}
