#include "httpserver.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QStringList>

static const int kMaxHead = 32 * 1024;
static const int kMaxBody = 4 * 1024 * 1024;   // in-memory bodies (JSON); uploads go to a sink

static QByteArray reason(int s)
{
    switch (s) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 429: return "Too Many Requests";
    case 500: return "Internal Server Error";
    default: return "Status";
    }
}

HttpConnection::HttpConnection(QTcpSocket *sock, QObject *parent)
    : QObject(parent), m_sock(sock), m_state(Headers), m_sink(0)
{
    m_sock->setParent(this);
    m_peer = sock->peerAddress();
    // Bounded buffer: a fast sender is slowed by TCP instead of filling the heap.
    m_sock->setReadBufferSize(256 * 1024);
    connect(m_sock, SIGNAL(readyRead()), this, SLOT(onReadyRead()));
    connect(m_sock, SIGNAL(disconnected()), this, SLOT(onDisconnected()));
    connect(m_sock, SIGNAL(bytesWritten(qint64)), this, SLOT(onBytesWritten()));
    reset();
}

void HttpConnection::reset()
{
    m_state = Headers;
    m_method.clear();
    m_url = QUrl();
    m_headers.clear();
    m_body.clear();
    m_sink = 0;
    m_length = m_remaining = m_received = 0;
    m_chunked = false;
    m_keepAlive = true;
    m_responded = false;
    m_chunk = ChunkSize;
}

QString HttpConnection::query(const QString &name) const
{
    return m_url.queryItemValue(name);
}

void HttpConnection::onReadyRead()
{
    if (m_state == Closing) { m_sock->readAll(); return; }
    m_buf.append(m_sock->readAll());
    process();
}

bool HttpConnection::parseHead(const QByteArray &head)
{
    QList<QByteArray> lines = head.split('\n');
    if (lines.isEmpty()) return false;
    QList<QByteArray> rl = lines.takeFirst().trimmed().split(' ');
    if (rl.size() < 2) return false;
    m_method = rl.at(0).toUpper();
    m_url = QUrl::fromEncoded("http://x" + rl.at(1));
    if (rl.size() > 2 && rl.at(2) == "HTTP/1.0") m_keepAlive = false;
    foreach (const QByteArray &l, lines) {
        int c = l.indexOf(':');
        if (c <= 0) continue;
        m_headers.insert(l.left(c).trimmed().toLower(), l.mid(c + 1).trimmed());
    }
    QByteArray conn = m_headers.value("connection").toLower();
    if (conn == "close") m_keepAlive = false;
    if (conn == "keep-alive") m_keepAlive = true;
    m_chunked = m_headers.value("transfer-encoding").toLower().contains("chunked");
    m_length = m_chunked ? -1 : m_headers.value("content-length").toLongLong();
    m_remaining = m_chunked ? 0 : m_length;
    return true;
}

void HttpConnection::process()
{
    for (;;) {
        if (m_state == Headers) {
            int idx = m_buf.indexOf("\r\n\r\n");
            if (idx < 0) {
                if (m_buf.size() > kMaxHead) { m_keepAlive = false; respond(400); }
                return;
            }
            QByteArray head = m_buf.left(idx);
            m_buf.remove(0, idx + 4);
            if (!parseHead(head)) { m_keepAlive = false; respond(400); return; }
            m_state = Body;
            emit headersReady(this);
            if (m_responded) {        // refused before the body: don't read it
                m_state = Closing;
                m_keepAlive = false;
                return;
            }
            if (m_headers.value("expect").toLower() == "100-continue")
                m_sock->write("HTTP/1.1 100 Continue\r\n\r\n");
        }
        if (m_state == Body) {
            if (!m_chunked) {
                qint64 n = qMin<qint64>(m_remaining, m_buf.size());
                if (n > 0) { deliver(m_buf.constData(), n); m_buf.remove(0, int(n)); m_remaining -= n; }
                if (m_state != Body) return;   // delivery failed
                if (m_remaining > 0) return;
                finishBody();
                return;
            }
            // chunked transfer coding
            for (;;) {
                if (m_chunk == ChunkSize) {
                    int e = m_buf.indexOf("\r\n");
                    if (e < 0) return;
                    QByteArray sz = m_buf.left(e);
                    int semi = sz.indexOf(';');
                    if (semi >= 0) sz.truncate(semi);
                    bool ok = false;
                    m_remaining = sz.trimmed().toLongLong(&ok, 16);
                    m_buf.remove(0, e + 2);
                    if (!ok) { m_keepAlive = false; respond(400); return; }
                    m_chunk = m_remaining == 0 ? ChunkTrailer : ChunkData;
                } else if (m_chunk == ChunkData) {
                    qint64 n = qMin<qint64>(m_remaining, m_buf.size());
                    if (n > 0) { deliver(m_buf.constData(), n); m_buf.remove(0, int(n)); m_remaining -= n; }
                    if (m_state != Body) return;
                    if (m_remaining > 0) return;
                    m_chunk = ChunkEnd;
                } else if (m_chunk == ChunkEnd) {
                    if (m_buf.size() < 2) return;
                    m_buf.remove(0, 2);
                    m_chunk = ChunkSize;
                } else {   // trailer: lines until an empty one
                    int e = m_buf.indexOf("\r\n");
                    if (e < 0) return;
                    m_buf.remove(0, e + 2);
                    if (e == 0) { finishBody(); return; }
                }
            }
        }
        return;   // Waiting / Closing: next request only after the answer
    }
}

void HttpConnection::deliver(const char *data, qint64 n)
{
    m_received += n;
    if (m_sink) {
        if (m_sink->write(data, n) != n) {
            m_keepAlive = false;
            m_state = Closing;
            respond(500, "{\"message\":\"write failed\"}");
            return;
        }
    } else {
        if (m_body.size() + n > kMaxBody) {
            m_keepAlive = false;
            m_state = Closing;
            respond(413);
            return;
        }
        m_body.append(data, int(n));
    }
    emit progress(m_received);
}

void HttpConnection::finishBody()
{
    m_state = Waiting;
    emit requestReady(this);
}

void HttpConnection::respond(int status, const QByteArray &body, const QByteArray &type)
{
    if (m_responded) return;
    m_responded = true;
    if (m_state == Body) m_keepAlive = false;   // body left unread: the connection can't be reused
    QByteArray out = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason(status) + "\r\n";
    if (!body.isEmpty()) out += "Content-Type: " + type + "\r\n";
    out += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    out += m_keepAlive ? "Connection: keep-alive\r\n\r\n" : "Connection: close\r\n\r\n";
    out += body;
    m_sock->write(out);
    if (!m_keepAlive) {
        m_state = Closing;
        return;   // closed once written (onBytesWritten)
    }
    if (m_state == Waiting) {
        reset();
        QTimer::singleShot(0, this, SLOT(process()));   // pipelined data, if any
    }
}

void HttpConnection::onBytesWritten()
{
    if (m_state == Closing && m_responded && m_sock->bytesToWrite() == 0)
        m_sock->disconnectFromHost();
}

void HttpConnection::onDisconnected()
{
    if (!m_responded && (m_state == Body || m_state == Waiting)) emit aborted(this);
    deleteLater();
}

// ---------------------------------------------------------------------------

HttpServer::HttpServer(QObject *parent) : QObject(parent), m_server(new QTcpServer(this))
{
    connect(m_server, SIGNAL(newConnection()), this, SLOT(onNewConnection()));
}

bool HttpServer::listen(quint16 port) { return m_server->listen(QHostAddress::Any, port); }
void HttpServer::close() { m_server->close(); }
bool HttpServer::isListening() const { return m_server->isListening(); }
QString HttpServer::errorString() const { return m_server->errorString(); }

void HttpServer::onNewConnection()
{
    while (QTcpSocket *s = m_server->nextPendingConnection()) {
        HttpConnection *c = new HttpConnection(s, this);
        connect(c, SIGNAL(headersReady(HttpConnection*)), this, SIGNAL(headersReady(HttpConnection*)));
        connect(c, SIGNAL(requestReady(HttpConnection*)), this, SIGNAL(requestReady(HttpConnection*)));
        connect(c, SIGNAL(aborted(HttpConnection*)), this, SIGNAL(aborted(HttpConnection*)));
    }
}
