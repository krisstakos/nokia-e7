#include "https.h"
#include "jobs.h"

#include <QDateTime>
#include <QFile>
#include <QLocale>
#include <QTcpSocket>
#include <string.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

static const int kMaxBody = 4 * 1024 * 1024;

struct TlsSetup {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_x509_crt ca;
    mbedtls_ssl_config conf;
};

struct Connection {
    QByteArray host;
    QTcpSocket *sock;
    mbedtls_ssl_context ssl;
    QElapsedTimer clock;
    qint64 deadline;
    const volatile bool *quit;
    bool used;
    int left() const
    {
        return *quit ? 0 : int(qMax<qint64>(0, deadline - clock.elapsed()));
    }
};

static int bioSend(void *ctx, const unsigned char *buf, size_t len)
{
    Connection *c = static_cast<Connection *>(ctx);
    if (c->sock->state() != QAbstractSocket::ConnectedState)
        return MBEDTLS_ERR_SSL_CONN_EOF;
    const qint64 n = c->sock->write(reinterpret_cast<const char *>(buf), qint64(len));
    if (n <= 0)
        return MBEDTLS_ERR_SSL_CONN_EOF;
    while (c->sock->bytesToWrite() > 0)
        if (c->left() <= 0 || !c->sock->waitForBytesWritten(qMin(c->left(), 1000))) {
            if (c->left() <= 0 || c->sock->state() != QAbstractSocket::ConnectedState)
                return MBEDTLS_ERR_SSL_CONN_EOF;
        }
    return int(n);
}

static int bioRecv(void *ctx, unsigned char *buf, size_t len)
{
    Connection *c = static_cast<Connection *>(ctx);
    while (c->sock->bytesAvailable() <= 0) {
        const int left = c->left();
        if (left <= 0)
            return MBEDTLS_ERR_SSL_TIMEOUT;
        if (!c->sock->waitForReadyRead(qMin(left, 1000))
            && c->sock->state() != QAbstractSocket::ConnectedState && c->sock->bytesAvailable() <= 0)
            return MBEDTLS_ERR_SSL_CONN_EOF;
    }
    const qint64 n = c->sock->read(reinterpret_cast<char *>(buf), qint64(len));
    return n > 0 ? int(n) : MBEDTLS_ERR_SSL_CONN_EOF;
}

static QString tlsError(int rc)
{
    char b[160];
    mbedtls_strerror(rc, b, sizeof b);
    return QString::fromLatin1(b);
}

HttpsClient::HttpsClient(const volatile bool *quit) : m_quit(quit), m_link(quit), m_linkError(1), m_tls(0) {}

HttpsClient::~HttpsClient()
{
    closeAll();
    if (m_tls) {
        mbedtls_ssl_config_free(&m_tls->conf);
        mbedtls_x509_crt_free(&m_tls->ca);
        mbedtls_ctr_drbg_free(&m_tls->drbg);
        mbedtls_entropy_free(&m_tls->entropy);
        delete m_tls;
    }
}

bool HttpsClient::setup(QString *error)
{
    if (m_tls)
        return true;
    TlsSetup *t = new TlsSetup;
    psa_crypto_init();
    mbedtls_entropy_init(&t->entropy);
    mbedtls_ctr_drbg_init(&t->drbg);
    mbedtls_x509_crt_init(&t->ca);
    mbedtls_ssl_config_init(&t->conf);
    int rc = mbedtls_ctr_drbg_seed(&t->drbg, mbedtls_entropy_func, &t->entropy,
                                   reinterpret_cast<const unsigned char *>("e7stops"), 7);
    QFile f(":/cacert.pem");
    f.open(QIODevice::ReadOnly);
    QByteArray pem = f.readAll();
    pem.append('\0');
    if (!rc)
        mbedtls_x509_crt_parse(&t->ca, reinterpret_cast<const unsigned char *>(pem.constData()), size_t(pem.size()));
    if (!rc)
        rc = mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT);
    m_tls = t;
    if (rc) {
        *error = "TLS: " + tlsError(rc);
        return false;
    }
    mbedtls_ssl_conf_rng(&t->conf, mbedtls_ctr_drbg_random, &t->drbg);
    mbedtls_ssl_conf_ca_chain(&t->conf, &t->ca, 0);
    mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    static const char *alpn[] = { "http/1.1", 0 };
    mbedtls_ssl_conf_alpn_protocols(&t->conf, alpn);
    return true;
}

void HttpsClient::drop(Connection *c)
{
    m_open.removeAll(c);
    mbedtls_ssl_free(&c->ssl);
    c->sock->abort();
    delete c->sock;
    delete c;
}

void HttpsClient::closeAll()
{
    while (!m_open.isEmpty())
        drop(m_open.first());
}

Connection *HttpsClient::open(const QByteArray &host, QString *error)
{
    // (a failed connection is tried again after a while, not for every tile)
    if (m_linkError && m_linkTried.isValid() && m_linkTried.elapsed() < 10000) {
        *error = QString("No connection (%1)").arg(m_linkError);
        return 0;
    }
    m_linkError = m_link.ensure();
    m_linkTried.start();
    if (m_linkError) {
        *error = QString("No connection (%1)").arg(m_linkError);
        return 0;
    }
    while (m_open.size() >= 3)
        drop(m_open.first());
    Connection *c = new Connection;
    c->host = host;
    c->sock = new QTcpSocket;
    c->quit = m_quit;
    c->used = false;
    c->clock.start();
    c->deadline = 20000;
    mbedtls_ssl_init(&c->ssl);
    m_open.append(c);
    c->sock->connectToHost(QString::fromLatin1(host), 443);
    if (!c->sock->waitForConnected(15000)) {
        *error = c->sock->errorString();
        drop(c);
        if (m_open.isEmpty())
            m_link.close();         // out of the Wi-Fi's reach? connect anew
        return 0;
    }
    int rc = mbedtls_ssl_setup(&c->ssl, &m_tls->conf);
    if (!rc)
        rc = mbedtls_ssl_set_hostname(&c->ssl, host.constData());
    mbedtls_ssl_set_bio(&c->ssl, c, bioSend, bioRecv, 0);
    while (!rc && (rc = mbedtls_ssl_handshake(&c->ssl)) != 0)
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE)
            rc = 0;
        else
            break;
    if (rc) {
        *error = "TLS: " + tlsError(rc);
        const uint32_t bad = mbedtls_ssl_get_verify_result(&c->ssl);
        if (bad && bad != uint32_t(-1) && (bad & (MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE)))
            *error = "Check the phone's date";
        drop(c);
        return 0;
    }
    return c;
}

static QByteArray header(const QByteArray &head, const char *name)
{
    const QByteArray low = head.toLower();
    const int at = low.indexOf(QByteArray("\r\n") + name + ":");
    if (at < 0)
        return QByteArray();
    const int from = at + 3 + int(strlen(name));
    const int end = head.indexOf("\r\n", from);
    return head.mid(from, (end < 0 ? head.size() : end) - from).trimmed();
}

// "Sat, 12 Dec 2026 09:42:01 GMT"
static qint64 httpDate(const QByteArray &s)
{
    const QDateTime d = QLocale::c().toDateTime(QString::fromLatin1(s.mid(5, 20)), "dd MMM yyyy hh:mm:ss");
    if (!d.isValid())
        return 0;
    return qint64(QDate(1970, 1, 1).daysTo(d.date())) * 86400 + QTime(0, 0).secsTo(d.time());
}

int HttpsClient::exchange(Connection *c, HttpJob *job, const QByteArray &req)
{
    const int again = c->used ? 0 : -1;
    c->used = true;
    c->deadline = c->clock.elapsed() + job->timeoutMs;
    for (int sent = 0; sent < req.size();) {
        const int rc = mbedtls_ssl_write(&c->ssl, reinterpret_cast<const unsigned char *>(req.constData()) + sent,
                                         size_t(req.size() - sent));
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (rc <= 0) {
            job->error = "Connection lost";
            return again;
        }
        sent += rc;
    }
    QByteArray buf;         // what is not consumed yet
    unsigned char chunk[4096];
    bool head = false, chunked = false, close = false, eof = false;
    int left = -1;          // body (or chunk) bytes to come; -1: until close / next chunk size
    for (;;) {
        bool more = true;   // false: complete
        if (!head) {
            const int end = buf.indexOf("\r\n\r\n");
            if (end >= 0) {
                const QByteArray h = buf.left(end);
                buf.remove(0, end + 4);
                if (!h.startsWith("HTTP/1.")) {
                    job->error = "Not an HTTP answer";
                    return -1;
                }
                job->status = h.mid(9, 3).toInt();
                job->serverTime = httpDate(header(h, "date"));
                chunked = header(h, "transfer-encoding").toLower().contains("chunked");
                close = header(h, "connection").toLower().contains("close");
                const QByteArray len = header(h, "content-length");
                if (!chunked && !len.isEmpty())
                    left = len.toInt();
                if (job->status == 204 || job->status == 304)
                    left = 0;
                head = true;
            }
        }
        if (head && !chunked) {
            if (left < 0) {
                job->body += buf;
                buf.clear();
                more = !eof;
            } else {
                const int n = qMin(left, buf.size());
                job->body += buf.left(n);
                buf.remove(0, n);
                left -= n;
                more = left > 0;
            }
        }
        while (head && chunked && more) {
            if (left < 0) {
                const int nl = buf.indexOf("\r\n");
                if (nl < 0)
                    break;
                const int semi = buf.indexOf(';');
                bool ok;
                left = buf.left(semi >= 0 && semi < nl ? semi : nl).trimmed().toInt(&ok, 16);
                if (!ok || left < 0) {
                    job->error = "Broken answer";
                    job->status = 0;
                    return -1;
                }
                if (left == 0) {        // the last one; (no trailers: just the blank line)
                    if (buf.size() < nl + 4) {
                        left = -1;
                        if (!eof)
                            break;
                    }
                    buf.clear();
                    more = false;
                    break;
                }
                buf.remove(0, nl + 2);
            }
            if (buf.size() < left + 2)
                break;
            job->body += buf.left(left);
            buf.remove(0, left + 2);
            left = -1;
        }
        if (!more) {
            if (close || eof)
                drop(c);
            return 1;
        }
        if (eof || job->body.size() + buf.size() > kMaxBody) {
            job->error = eof ? "Connection lost" : "Answer too big";
            const bool nothing = !head && buf.isEmpty();
            job->status = 0;
            return nothing ? again : -1;
        }
        const int rc = mbedtls_ssl_read(&c->ssl, chunk, sizeof chunk);
        if (rc > 0)
            buf.append(reinterpret_cast<const char *>(chunk), rc);
        else if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE
                 || rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
            continue;
        else if (rc == MBEDTLS_ERR_SSL_TIMEOUT) {
            job->error = "No answer in time";
            job->status = 0;
            return -1;
        } else
            eof = true;
    }
}

void HttpsClient::request(HttpJob *job)
{
    QString error;
    if (!setup(&job->error))
        return;
    QByteArray host = job->url.mid(8);          // https://
    const int slash = host.indexOf('/');
    const QByteArray path = slash < 0 ? QByteArray("/") : host.mid(slash);
    if (slash >= 0)
        host.truncate(slash);
    QByteArray req = (job->postBody.isEmpty() ? "GET " : "POST ") + path + " HTTP/1.1\r\nHost: " + host
        + "\r\nUser-Agent: E7Stops/1.0 (Nokia E7; Symbian)\r\nAccept: */*\r\nConnection: keep-alive\r\n";
    if (!job->postBody.isEmpty())
        req += "Content-Type: application/json\r\nContent-Length: " + QByteArray::number(job->postBody.size()) + "\r\n";
    req += "\r\n" + job->postBody;

    for (int attempt = 0; attempt < 2 && !*m_quit; ++attempt) {
        Connection *c = 0;
        for (int i = 0; i < m_open.size(); ++i)
            if (m_open.at(i)->host == host)
                c = m_open.at(i);
        if (c && c->sock->state() != QAbstractSocket::ConnectedState) {
            drop(c);
            c = 0;
        }
        if (!c)
            c = open(host, &job->error);
        if (!c)
            return;
        job->body.clear();
        const int r = exchange(c, job, req);
        if (r > 0) {
            job->error.clear();
            return;
        }
        drop(c);
        if (r < 0)
            return;                             // a fresh connection failed: that's it
    }
}
