#include "httpclient.h"
#include <QList>
#include "identity.h"

#include <errno.h>
#include <netdb.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <psa/crypto.h>

namespace {

struct Conn {
    int fd;
    int timeoutMs;
};

// Wait until fd is readable. 0 = ready, -1 = timeout/error.
int waitReadable(int fd, int timeoutMs)
{
    fd_set r;
    FD_ZERO(&r);
    FD_SET(fd, &r);
    struct timeval tv;
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    return select(fd + 1, &r, 0, 0, &tv) > 0 ? 0 : -1;
}

int bioSend(void *ctx, const unsigned char *buf, size_t len)
{
    Conn *c = static_cast<Conn *>(ctx);
    int n = send(c->fd, buf, len, 0);
    if (n < 0)
        return errno == EAGAIN ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return n;
}

int bioRecvTimeout(void *ctx, unsigned char *buf, size_t len, uint32_t timeoutMs)
{
    Conn *c = static_cast<Conn *>(ctx);
    if (waitReadable(c->fd, timeoutMs ? int(timeoutMs) : c->timeoutMs) < 0)
        return MBEDTLS_ERR_SSL_TIMEOUT;
    int n = recv(c->fd, buf, len, 0);
    if (n < 0)
        return errno == EAGAIN ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return n; // 0 = EOF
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
    QByteArray h = host.toUtf8(), p = QByteArray::number(port);
    int rc = getaddrinfo(h.constData(), p.constData(), &hints, &res);
    if (rc != 0 || !res) {
        *error = QString("cannot resolve %1 (%2)").arg(host).arg(rc);
        return -1;
    }
    int fd = socket(res->ai_family, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        *error = QString("socket() failed (%1)").arg(errno);
        freeaddrinfo(res);
        return -1;
    }
    if (::connect(fd, res->ai_addr, res->ai_addrlen) < 0) {
        *error = QString("connect %1:%2 failed (errno %3)").arg(host).arg(port).arg(errno);
        ::close(fd);
        freeaddrinfo(res);
        return -1;
    }
    freeaddrinfo(res);
    return fd;
}

// Split headers/body, decode chunked transfer encoding.
bool parseResponse(const QByteArray &raw, HttpResult *r)
{
    int hdrEnd = raw.indexOf("\r\n\r\n");
    if (hdrEnd < 0 || !raw.startsWith("HTTP/")) {
        r->error = "malformed HTTP response";
        return false;
    }
    QByteArray head = raw.left(hdrEnd);
    QByteArray body = raw.mid(hdrEnd + 4);
    int sp = head.indexOf(' ');
    r->status = head.mid(sp + 1, 3).toInt();
    if (head.toLower().contains("transfer-encoding: chunked")) {
        QByteArray out;
        int pos = 0;
        for (;;) {
            int eol = body.indexOf("\r\n", pos);
            if (eol < 0)
                break;
            bool ok = false;
            int n = body.mid(pos, eol - pos).split(';').first().trimmed().toInt(&ok, 16);
            if (!ok || n == 0)
                break;
            out += body.mid(eol + 2, n);
            pos = eol + 2 + n + 2;
        }
        body = out;
    }
    r->body = body;
    return true;
}

} // namespace

HttpResult HttpClient::get(const QString &host, int port, const QByteArray &pathAndQuery,
                           bool tls, const Identity *id, int timeoutSec)
{
    HttpResult r;
    QByteArray req = "GET " + pathAndQuery + " HTTP/1.1\r\nHost: " + host.toUtf8() + ":"
                     + QByteArray::number(port) + "\r\nUser-Agent: Moonlight-E7\r\nConnection: close\r\n\r\n";
    Conn c;
    c.timeoutMs = timeoutSec * 1000;
    c.fd = connectTo(host, port, &r.error);
    if (c.fd < 0)
        return r;

    QByteArray raw;
    unsigned char buf[4096];

    if (!tls) {
        const char *p = req.constData();
        int left = req.size();
        while (left > 0) {
            int n = send(c.fd, p, left, 0);
            if (n <= 0) {
                r.error = QString("send failed (errno %1)").arg(errno);
                ::close(c.fd);
                return r;
            }
            p += n;
            left -= n;
        }
        for (;;) {
            if (waitReadable(c.fd, c.timeoutMs) < 0) {
                r.error = "timed out waiting for the server";
                ::close(c.fd);
                return r;
            }
            int n = recv(c.fd, buf, sizeof buf, 0);
            if (n <= 0)
                break;
            raw.append(reinterpret_cast<const char *>(buf), n);
        }
        ::close(c.fd);
        parseResponse(raw, &r);
        return r;
    }

    psa_crypto_init(); // required by mbedTLS 3.x for TLS 1.3
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_context ent;
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_entropy_init(&ent);
    int rc;
    const mbedtls_x509_crt *peer;
    if ((rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, 0, 0))
        || (rc = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                             MBEDTLS_SSL_PRESET_DEFAULT))) {
        r.error = mbedErr("TLS setup", rc);
        goto done;
    }
    // GameStream servers use self-signed certificates; the caller pins the
    // server certificate exchanged during pairing instead of using a CA.
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
    mbedtls_ssl_conf_min_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_read_timeout(&conf, uint32_t(c.timeoutMs));
    if (id && (rc = mbedtls_ssl_conf_own_cert(&conf, id->crt(), id->key()))) {
        r.error = mbedErr("TLS client cert", rc);
        goto done;
    }
    if ((rc = mbedtls_ssl_setup(&ssl, &conf))) {
        r.error = mbedErr("TLS setup", rc);
        goto done;
    }
    mbedtls_ssl_set_bio(&ssl, &c, bioSend, 0, bioRecvTimeout);
    while ((rc = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
            r.error = mbedErr("TLS handshake", rc);
            goto done;
        }
    }
    r.tlsVersion = QString::fromLatin1(mbedtls_ssl_get_version(&ssl));
    peer = mbedtls_ssl_get_peer_cert(&ssl);
    if (peer)
        r.peerCert = QByteArray(reinterpret_cast<const char *>(peer->raw.p), int(peer->raw.len));
    {
        const unsigned char *p = reinterpret_cast<const unsigned char *>(req.constData());
        size_t left = size_t(req.size());
        while (left > 0) {
            rc = mbedtls_ssl_write(&ssl, p, left);
            if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE)
                continue;
            if (rc < 0) {
                r.error = mbedErr("TLS write", rc);
                goto done;
            }
            p += rc;
            left -= size_t(rc);
        }
    }
    for (;;) {
        rc = mbedtls_ssl_read(&ssl, buf, sizeof buf);
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE
            || rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
            continue;
        if (rc == 0 || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
            break;
        if (rc < 0) {
            // Some servers drop TCP without close_notify after the body.
            if (raw.contains("\r\n\r\n"))
                break;
            r.error = mbedErr("TLS read", rc);
            goto done;
        }
        raw.append(reinterpret_cast<const char *>(buf), rc);
    }
    mbedtls_ssl_close_notify(&ssl);
    parseResponse(raw, &r);
done:
    ::close(c.fd);
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&ent);
    return r;
}
