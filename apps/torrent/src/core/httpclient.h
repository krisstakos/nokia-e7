// Asynchronous HTTP/1.1 GET for trackers and .torrent downloads.
// https:// runs mbedTLS 3.6 (TLS 1.3, falls back to 1.2) on top of a
// QTcpSocket, so it does not depend on the phone's own (TLS 1.0-era) SSL.
// Server certificates are checked against a bundled Mozilla CA store, with
// the host name (SNI + subjectAltName).
#ifndef HTTPCLIENT_H
#define HTTPCLIENT_H

#include <QObject>
#include <QByteArray>
#include <QString>
#include <QHostAddress>
#include <stddef.h>

class QTcpSocket;
class QTimer;
struct TlsState;

class HttpRequest : public QObject
{
    Q_OBJECT
public:
    explicit HttpRequest(QObject *parent = 0);
    ~HttpRequest();

    // `url` is sent as given (percent-encoding already done by the caller).
    void get(const QByteArray &url, int timeoutMs = 30000, const QByteArray &headers = QByteArray());
    void setUserAgent(const QByteArray &userAgent) { m_userAgent = userAgent; }
    // POST `body`; `headers` are extra header lines, each ending in "\r\n" (UPnP SOAP).
    void post(const QByteArray &url, const QByteArray &body, const QByteArray &headers, int timeoutMs = 10000);
    void abort();

    int status() const { return m_status; }          // 0 = transport error
    QByteArray body() const { return m_body; }
    QString error() const { return m_error; }
    QString tlsVersion() const { return m_tlsVersion; }
    QByteArray url() const { return m_url; }
    QHostAddress localAddress() const { return m_localAddr; }   // our side of the connection

    // Global TLS settings. The CA bundle is PEM (concatenated certificates).
    static void setCaBundle(const QByteArray &pem);
    static void setVerifyPeer(bool on);
    static QString tlsInfo();   // e.g. "mbedTLS 3.6.2, 140 CAs"
    // n bytes from mbedTLS's CTR-DRBG (seeded from the platform entropy source).
    static QByteArray randomBytes(int n);

signals:
    void finished(HttpRequest *req);

private slots:
    void onConnected();
    void onReadyRead();
    void onDisconnected();
    void onError();
    void onTimeout();

private:
    void start();
    void tlsPump();
    void sendPlain(const QByteArray &d);
    bool responseComplete();
    void finish(const QString &error = QString());
    void cleanup();

    friend int tlsBioSend(void *, const unsigned char *, size_t);
    friend int tlsBioRecv(void *, unsigned char *, size_t);

    QTcpSocket *m_sock;
    QTimer *m_timer;
    TlsState *m_tls;
    QByteArray m_url;
    QByteArray m_host;
    QByteArray m_target;
    QByteArray m_userAgent;
    int m_port;
    bool m_https;
    bool m_requestSent;
    bool m_done;
    int m_redirects;
    int m_timeoutMs;
    QByteArray m_cipherIn;   // TLS records waiting for mbedTLS
    QByteArray m_raw;        // response bytes (headers + body)
    int m_status;
    QByteArray m_body;
    QString m_error;
    QString m_tlsVersion;
    QByteArray m_method;
    QByteArray m_postBody;
    QByteArray m_extraHeaders;
    QHostAddress m_localAddr;
};

#endif
