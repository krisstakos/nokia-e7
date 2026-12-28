// Blocking HTTPS for the network thread: mbedTLS (TLS 1.3/1.2, apps/torrent's
// build) over QTcpSocket, HTTP/1.1 with the connections kept open, so a
// screenful of map tiles costs one handshake.
#ifndef HTTPS_H
#define HTTPS_H

#include <QByteArray>
#include <QList>
#include <QElapsedTimer>

#include "netlink.h"

class HttpJob;
class QTcpSocket;
struct TlsSetup;
struct Connection;

class HttpsClient
{
public:
    explicit HttpsClient(const volatile bool *quit);
    ~HttpsClient();
    void request(HttpJob *job);
    void closeAll();
private:
    bool setup(QString *error);
    Connection *open(const QByteArray &host, QString *error);
    void drop(Connection *c);
    // 1: done, 0: a kept-open connection turned out closed, -1: failed
    int exchange(Connection *c, HttpJob *job, const QByteArray &request);
    const volatile bool *m_quit;
    NetLink m_link;
    int m_linkError;
    QElapsedTimer m_linkTried;
    TlsSetup *m_tls;
    QList<Connection *> m_open;
};

#endif
