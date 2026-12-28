// Blocking HTTP/1.1 GET over BSD sockets, plain or TLS (mbedTLS: TLS 1.2 and
// 1.3, client certificate). Enough for the GameStream/Sunshine control API.
// Call from a worker thread, never from the GUI thread.
#ifndef HTTPCLIENT_H
#define HTTPCLIENT_H

#include <QByteArray>
#include <QString>

class Identity;

struct HttpResult {
    int status;          // HTTP status, or 0 on a transport error
    QByteArray body;
    QString error;       // transport/TLS error text when status == 0
    QByteArray peerCert; // TLS only: the server certificate (DER)
    QString tlsVersion;  // TLS only: negotiated protocol, e.g. "TLSv1.3"
    HttpResult() : status(0) {}
    bool ok() const { return status == 200; }
};

class HttpClient
{
public:
    // GET http(s)://host:port/path. For TLS, `id` supplies the client
    // certificate; the server certificate is returned in peerCert and checked
    // by the caller against the pinned one.
    static HttpResult get(const QString &host, int port, const QByteArray &pathAndQuery,
                          bool tls, const Identity *id, int timeoutSec);
};

#endif
