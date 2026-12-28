#ifndef TLSREPLY_H
#define TLSREPLY_H

// HTTPS for the stream player on the phone, whose own TLS is too old for most
// servers: mbedTLS (TLS 1.2/1.3) over Open C sockets on a worker thread,
// dressed as a QNetworkReply so StreamPlayer treats it like any other reply
// (status, headers, redirects, readyRead, finished).
// The server certificate is not verified: it is a public radio stream.

#include <QNetworkReply>
#include <QThread>
#include <QPointer>
#include <QAtomicInt>
#include <QList>
#include <QPair>

class TlsWorker : public QThread
{
    Q_OBJECT
public:
    TlsWorker(const QString &host, int port, const QByteArray &request);
    QAtomicInt aborted;

signals:
    void headers(const QByteArray &head);
    void data(const QByteArray &bytes);
    void failed(const QString &why);
    void done();

protected:
    void run();

private:
    QString m_host;
    int m_port;
    QByteArray m_request;
};

class TlsReply : public QNetworkReply
{
    Q_OBJECT
public:
    // extraHeaders: name/value pairs sent with the GET.
    TlsReply(const QUrl &url, const QList<QPair<QByteArray, QByteArray> > &extraHeaders, QObject *parent = 0);
    ~TlsReply();

    void abort();
    qint64 bytesAvailable() const;
    bool isSequential() const { return true; }

protected:
    qint64 readData(char *data, qint64 maxSize);

private slots:
    void onHeaders(const QByteArray &head);
    void onData(const QByteArray &bytes);
    void onFailed(const QString &why);
    void onDone();

private:
    void stopWorker();
    void finish();
    QPointer<TlsWorker> m_worker;
    QByteArray m_buf;
    bool m_finished;
};

#endif
