#include "tlsreply.h"
#include "../src/radiolog.h"
#include <QMutex>
#include <QStringList>

#include <errno.h>
#include <netdb.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <netinet/in.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <psa/crypto.h>

namespace {

const int KPollMs = 500;            // read timeout: how often the worker checks for abort
const int KStallMs = 20000;         // no data at all for this long: give up

struct Conn { int fd; };

int bioSend(void *ctx, const unsigned char *buf, size_t len)
{
    const int n = send(static_cast<Conn *>(ctx)->fd, buf, len, 0);
    if (n < 0) return errno == EAGAIN ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return n;
}

int bioRecvTimeout(void *ctx, unsigned char *buf, size_t len, uint32_t timeoutMs)
{
    const int fd = static_cast<Conn *>(ctx)->fd;
    fd_set r;
    FD_ZERO(&r);
    FD_SET(fd, &r);
    struct timeval tv;
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    if (select(fd + 1, &r, 0, 0, &tv) <= 0) return MBEDTLS_ERR_SSL_TIMEOUT;
    const int n = recv(fd, buf, len, 0);
    if (n < 0) return errno == EAGAIN ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return n;   // 0 = EOF
}

QString mbedErr(const char *what, int rc)
{
    char buf[128];
    mbedtls_strerror(rc, buf, sizeof buf);
    return QString("%1: %2 (-0x%3)").arg(what).arg(buf).arg(-rc, 0, 16);
}

int connectTo(const QString &host, int port, QString *error)
{
    struct addrinfo hints, *res = 0;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    const QByteArray h = host.toUtf8(), p = QByteArray::number(port);
    if (getaddrinfo(h.constData(), p.constData(), &hints, &res) != 0 || !res) {
        *error = "Can't find " + host;
        return -1;
    }
    const int fd = socket(res->ai_family, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) { *error = "No connection"; freeaddrinfo(res); return -1; }
    if (::connect(fd, res->ai_addr, res->ai_addrlen) < 0) {
        *error = "No connection";
        ::close(fd);
        freeaddrinfo(res);
        return -1;
    }
    freeaddrinfo(res);
    return fd;
}

QMutex psaLock;
bool psaReady = false;

} // namespace

// ---- worker ------------------------------------------------------------------------

TlsWorker::TlsWorker(const QString &host, int port, const QByteArray &request)
    : m_host(host), m_port(port), m_request(request)
{
    setStackSize(128 * 1024);       // the handshake's bignum maths wants room
}

void TlsWorker::run()
{
    {
        QMutexLocker l(&psaLock);
        if (!psaReady) psaReady = psa_crypto_init() == PSA_SUCCESS;
    }
    QString error;
    Conn c;
    c.fd = connectTo(m_host, m_port, &error);
    if (c.fd < 0) { if (!aborted) emit failed(error); return; }

    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_context ent;
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_entropy_init(&ent);
    unsigned char buf[16 * 1024];
    QByteArray head;
    bool gotHead = false;
    int idleMs = 0;
    int rc;
    const QByteArray hostName = m_host.toUtf8();

    if ((rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, 0, 0))
        || (rc = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                             MBEDTLS_SSL_PRESET_DEFAULT))) {
        error = mbedErr("TLS setup", rc);
        goto done;
    }
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
    mbedtls_ssl_conf_min_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_read_timeout(&conf, KPollMs);
    if ((rc = mbedtls_ssl_setup(&ssl, &conf)) || (rc = mbedtls_ssl_set_hostname(&ssl, hostName.constData()))) {
        error = mbedErr("TLS setup", rc);
        goto done;
    }
    mbedtls_ssl_set_bio(&ssl, &c, bioSend, 0, bioRecvTimeout);
    while ((rc = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (aborted) goto done;
        if (rc == MBEDTLS_ERR_SSL_TIMEOUT && (idleMs += KPollMs) < KStallMs) continue;
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
            error = mbedErr("TLS handshake", rc);
            goto done;
        }
    }
    radioLog(QString("tls: %1 %2 with %3").arg(mbedtls_ssl_get_version(&ssl))
             .arg(mbedtls_ssl_get_ciphersuite(&ssl)).arg(m_host));
    {
        const unsigned char *p = reinterpret_cast<const unsigned char *>(m_request.constData());
        size_t left = size_t(m_request.size());
        while (left > 0) {
            rc = mbedtls_ssl_write(&ssl, p, left);
            if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (rc < 0) { error = mbedErr("TLS write", rc); goto done; }
            p += rc;
            left -= size_t(rc);
        }
    }
    idleMs = 0;
    while (!aborted) {
        rc = mbedtls_ssl_read(&ssl, buf, sizeof buf);
        if (rc == MBEDTLS_ERR_SSL_TIMEOUT) {
            if ((idleMs += KPollMs) >= KStallMs) { error = "The station stopped sending"; break; }
            continue;
        }
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE
            || rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
            continue;
        if (rc == 0 || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) break;      // server closed
        if (rc < 0) {
            if (!gotHead) error = mbedErr("TLS read", rc);
            break;              // mid-stream: a dropped connection, reported as the end
        }
        idleMs = 0;
        QByteArray chunk(reinterpret_cast<const char *>(buf), rc);
        if (!gotHead) {
            head += chunk;
            const int end = head.indexOf("\r\n\r\n");
            if (end < 0) {
                if (head.size() > 32 * 1024) { error = "Bad answer from the station"; break; }
                continue;
            }
            gotHead = true;
            chunk = head.mid(end + 4);
            emit headers(head.left(end));
            head.clear();
            if (chunk.isEmpty()) continue;
        }
        emit data(chunk);
    }
    if (!aborted && !gotHead && error.isEmpty()) error = "The station closed the connection";
    if (!aborted) mbedtls_ssl_close_notify(&ssl);
done:
    ::close(c.fd);
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&ent);
    if (aborted) return;
    if (!error.isEmpty()) { radioLog("tls: " + error); emit failed(error); }
    else emit done();
}

// ---- reply -------------------------------------------------------------------------

TlsReply::TlsReply(const QUrl &url, const QList<QPair<QByteArray, QByteArray> > &extraHeaders, QObject *parent)
    : QNetworkReply(parent), m_finished(false)
{
    setUrl(url);
    setOperation(QNetworkAccessManager::GetOperation);
    QIODevice::open(QIODevice::ReadOnly | QIODevice::Unbuffered);

    const int port = url.port(443);
    QByteArray path = url.encodedPath();
    if (path.isEmpty()) path = "/";
    if (url.hasQuery()) path += "?" + url.encodedQuery();
    QByteArray host = url.host().toUtf8();
    if (port != 443) host += ":" + QByteArray::number(port);
    // HTTP/1.0: no chunked transfer encoding to undo, and the server closes at the end.
    QByteArray req = "GET " + path + " HTTP/1.0\r\nHost: " + host + "\r\nAccept: */*\r\nConnection: close\r\n";
    for (int i = 0; i < extraHeaders.size(); i++)
        req += extraHeaders[i].first + ": " + extraHeaders[i].second + "\r\n";
    req += "\r\n";

    TlsWorker *w = new TlsWorker(url.host(), port, req);
    m_worker = w;
    connect(w, SIGNAL(headers(QByteArray)), this, SLOT(onHeaders(QByteArray)));
    connect(w, SIGNAL(data(QByteArray)), this, SLOT(onData(QByteArray)));
    connect(w, SIGNAL(failed(QString)), this, SLOT(onFailed(QString)));
    connect(w, SIGNAL(done()), this, SLOT(onDone()));
    // The worker outlives an aborted reply until its socket is closed, then goes.
    connect(w, SIGNAL(finished()), w, SLOT(deleteLater()));
    w->start();
}

TlsReply::~TlsReply() { stopWorker(); }

void TlsReply::stopWorker()
{
    if (!m_worker) return;
    m_worker->aborted = 1;
    m_worker->disconnect(this);
    m_worker = 0;
}

void TlsReply::abort()
{
    stopWorker();
    if (m_finished) return;
    setError(OperationCanceledError, "Aborted");
    emit error(OperationCanceledError);
    finish();
}

qint64 TlsReply::bytesAvailable() const { return m_buf.size() + QIODevice::bytesAvailable(); }

qint64 TlsReply::readData(char *data, qint64 maxSize)
{
    if (m_buf.isEmpty()) return m_finished ? -1 : 0;
    const int n = int(qMin<qint64>(maxSize, m_buf.size()));
    memcpy(data, m_buf.constData(), n);
    m_buf.remove(0, n);
    return n;
}

void TlsReply::onHeaders(const QByteArray &head)
{
    // "HTTP/1.1 200 OK" or SHOUTcast's "ICY 200 OK", then "Name: value" lines.
    const QList<QByteArray> lines = head.split('\n');
    const QList<QByteArray> status = lines.value(0).trimmed().split(' ');
    const int code = status.value(1).toInt();
    setAttribute(QNetworkRequest::HttpStatusCodeAttribute, code);
    for (int i = 1; i < lines.size(); i++) {
        const QByteArray line = lines[i].trimmed();
        const int colon = line.indexOf(':');
        if (colon > 0) setRawHeader(line.left(colon).trimmed(), line.mid(colon + 1).trimmed());
    }
    if (code >= 300 && code < 400) {
        setAttribute(QNetworkRequest::RedirectionTargetAttribute, QUrl::fromEncoded(rawHeader("Location")));
        emit metaDataChanged();
        stopWorker();                   // the body of a redirect is of no interest
        finish();
        return;
    }
    if (code >= 400) setError(ContentNotFoundError, QString("HTTP %1").arg(code));
    emit metaDataChanged();
}

void TlsReply::onData(const QByteArray &bytes)
{
    m_buf += bytes;
    emit readyRead();
}

void TlsReply::onFailed(const QString &why)
{
    m_worker = 0;
    if (m_finished) return;
    setError(UnknownNetworkError, why);
    emit error(UnknownNetworkError);
    finish();
}

void TlsReply::onDone()
{
    m_worker = 0;
    finish();
}

void TlsReply::finish()
{
    if (m_finished) return;
    m_finished = true;
    emit finished();
}
