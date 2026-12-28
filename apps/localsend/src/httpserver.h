#ifndef LS_HTTPSERVER_H
#define LS_HTTPSERVER_H

#include <QObject>
#include <QMap>
#include <QUrl>
#include <QHostAddress>

class QTcpServer;
class QTcpSocket;
class QIODevice;

// One client connection; also the request currently being served on it
// (HTTP/1.1 keep-alive reuses the object for the next request). Answer with
// respond(), now or later: a request whose answer is pending (the user still
// has to accept a transfer) just waits. Hold it in a QPointer: the object
// goes away when the client disconnects (aborted() first, if unanswered).
class HttpConnection : public QObject
{
    Q_OBJECT
public:
    explicit HttpConnection(QTcpSocket *sock, QObject *parent = 0);

    QByteArray method() const { return m_method; }
    QString path() const { return m_url.path(); }
    QString query(const QString &name) const;
    QByteArray header(const QByteArray &lowerName) const { return m_headers.value(lowerName); }
    QByteArray body() const { return m_body; }
    QHostAddress peer() const { return m_peer; }
    qint64 contentLength() const { return m_length; }    // -1: chunked
    qint64 received() const { return m_received; }
    bool responded() const { return m_responded; }

    // From headersReady() only: stream the body into dev instead of memory.
    void setSink(QIODevice *dev) { m_sink = dev; }
    void respond(int status, const QByteArray &body = QByteArray(),
                 const QByteArray &type = "application/json");

signals:
    void headersReady(HttpConnection *c);   // body not read yet: setSink() or respond() to refuse
    void requestReady(HttpConnection *c);   // body complete (in body() or the sink)
    void progress(qint64 received);
    void aborted(HttpConnection *c);        // client went away before the answer

private slots:
    void onReadyRead();
    void onDisconnected();
    void onBytesWritten();
    void process();

private:
    enum State { Headers, Body, Waiting, Closing };
    enum Chunk { ChunkSize, ChunkData, ChunkEnd, ChunkTrailer };
    bool parseHead(const QByteArray &head);
    void deliver(const char *data, qint64 n);
    void finishBody();
    void reset();

    QTcpSocket *m_sock;
    QHostAddress m_peer;
    State m_state;
    QByteArray m_buf;
    QByteArray m_method;
    QUrl m_url;
    QMap<QByteArray, QByteArray> m_headers;
    QByteArray m_body;
    QIODevice *m_sink;
    qint64 m_length, m_remaining, m_received;
    bool m_chunked, m_keepAlive, m_responded;
    Chunk m_chunk;
};

class HttpServer : public QObject
{
    Q_OBJECT
public:
    explicit HttpServer(QObject *parent = 0);
    bool listen(quint16 port);
    void close();
    bool isListening() const;
    QString errorString() const;

signals:
    void headersReady(HttpConnection *c);
    void requestReady(HttpConnection *c);
    void aborted(HttpConnection *c);

private slots:
    void onNewConnection();

private:
    QTcpServer *m_server;
};

#endif
