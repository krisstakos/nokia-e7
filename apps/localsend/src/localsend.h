#ifndef LS_LOCALSEND_H
#define LS_LOCALSEND_H

#include <QObject>
#include <QVariant>
#include <QStringList>
#include <QPointer>
#include <QList>
#include <QHostAddress>
#include <QSslError>
#include <QNetworkReply>

class HttpServer;
class HttpConnection;
class QUdpSocket;
class QTimer;
class QFile;
class QIODevice;
class QNetworkAccessManager;
class QNetworkSession;
class QNetworkConfigurationManager;

// LocalSend protocol v2 (https://github.com/localsend/protocol), both ways.
//
// Receiving: an HTTP server on 53317 (plain HTTP: we announce protocol
// "http", so peers talk HTTP to us even when they run HTTPS themselves).
// Sending: QNetworkAccessManager over HTTPS (self-signed certificates are
// accepted, as in LocalSend itself) or HTTP, whatever the peer announced.
// Discovery: multicast announcements (224.0.0.167:53317); peers answer them
// with an HTTP /register, which is how they show up here. Qt 4.7 can't join a
// multicast group, so the subnet scan (HTTP /register to every address of
// the /24, like LocalSend's own fallback) finds peers that stay quiet.
class LocalSend : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString alias READ alias WRITE setAlias NOTIFY settingsChanged)
    Q_PROPERTY(QString saveDir READ saveDir WRITE setSaveDir NOTIFY settingsChanged)
    Q_PROPERTY(bool httpOnly READ httpOnly WRITE setHttpOnly NOTIFY settingsChanged)
    Q_PROPERTY(bool quickSave READ quickSave WRITE setQuickSave NOTIFY settingsChanged)
    Q_PROPERTY(QString deviceModel READ deviceModel CONSTANT)
    Q_PROPERTY(int port READ port CONSTANT)
    Q_PROPERTY(QString ip READ ip NOTIFY networkChanged)
    Q_PROPERTY(bool online READ online NOTIFY networkChanged)
    Q_PROPERTY(QString networkError READ networkError NOTIFY networkChanged)
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(int scanProgress READ scanProgress NOTIFY scanningChanged)
    Q_PROPERTY(QVariantMap incoming READ incoming NOTIFY incomingChanged)
    Q_PROPERTY(QVariantMap transfer READ transfer NOTIFY transferChanged)
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)

public:
    explicit LocalSend(QObject *parent = 0);
    ~LocalSend();

    QString alias() const { return m_alias; }
    void setAlias(const QString &a);
    QString saveDir() const { return m_saveDir; }
    void setSaveDir(const QString &d);
    bool httpOnly() const { return m_httpOnly; }
    void setHttpOnly(bool enabled);
    bool quickSave() const { return m_quickSave; }
    void setQuickSave(bool q);
    QString deviceModel() const;
    int port() const { return 53317; }
    QString ip() const { return m_ip.isNull() ? QString() : m_ip.toString(); }
    bool online() const { return m_online; }
    QString networkError() const { return m_netError; }
    QVariantList devices() const;
    bool scanning() const { return m_scanTotal > 0; }
    int scanProgress() const;
    QVariantMap incoming() const { return m_incoming; }
    QVariantMap transfer() const;
    QVariantList history() const { return m_history; }

    Q_INVOKABLE void start();
    Q_INVOKABLE void refresh();                 // forget peers, announce again
    Q_INVOKABLE void scan();                    // HTTP sweep of the /24
    Q_INVOKABLE void addByAddress(const QString &ip);
    Q_INVOKABLE void accept();
    Q_INVOKABLE void decline();
    Q_INVOKABLE void sendTo(const QString &fingerprint, const QStringList &paths, const QString &text);
    Q_INVOKABLE void cancelTransfer();
    Q_INVOKABLE void dismissTransfer();
    Q_INVOKABLE void dismissMessage();
    Q_INVOKABLE void clearHistory();
    Q_INVOKABLE void removeHistory(int index);
    Q_INVOKABLE void openFile(const QString &path);
    Q_INVOKABLE void copyText(const QString &text);
    Q_INVOKABLE QString formatSize(double bytes) const;
    Q_INVOKABLE QString randomAlias() const;

signals:
    void settingsChanged();
    void networkChanged();
    void devicesChanged();
    void scanningChanged();
    void incomingChanged();
    void transferChanged();
    void historyChanged();
    void message(const QString &from, const QString &text);   // incoming text message
    void toast(const QString &text);

private slots:
    void onSessionOpened();
    void onSessionError();
    void onHeaders(HttpConnection *c);
    void onRequest(HttpConnection *c);
    void onAborted(HttpConnection *c);
    void onUploadProgress(qint64 received);
    void onDatagram();
    void announce();
    void onProbeFinished();
    void probeTimeout();
    void onSslErrors(QNetworkReply *r, const QList<QSslError> &errors);
    void onPrepareFinished();
    void onUploadFinished();
    void onSendProgress(qint64 sent, qint64 total);
    void flushTransfer();

private:
    struct Device {
        QString fingerprint, alias, model, type, protocol;
        QHostAddress ip;
        int port;
    };
    struct XFile {
        QString id, name, mime, path, token, status;   // status: pending | running | done | failed | skipped
        qint64 size, done;
        QByteArray text;            // sending a text message
        QFile *file;
        QPointer<HttpConnection> conn;
    };
    enum Dir { None, Receive, Send };
    enum State { Waiting, Running, Finished, Declined, Failed, Cancelled };

    void startServices();
    void detectIp();
    QVariantMap info(bool full) const;
    void addDevice(const QVariantMap &m, const QHostAddress &ip, const QString &fallbackProtocol);
    void probe(const QHostAddress &ip, const QString &protocol, int timeoutMs, bool manual);
    void pumpScan();
    QNetworkRequest request(const QString &base, const QString &path) const;

    // receiving
    void handlePrepare(HttpConnection *c);
    void acceptPending();
    void handleUploadHeaders(HttpConnection *c);
    void finishUpload(HttpConnection *c);
    void handleCancel(HttpConnection *c);
    void checkReceiveDone();
    QString uniquePath(const QString &name) const;

    // sending
    void uploadNext();
    void finishSend(State s, const QString &msg);

    void setTransferState(State s, const QString &msg = QString());
    void resetTransfer();
    void markDirty();
    void addHistory(const QVariantMap &e);
    void saveHistory();

    QString m_alias, m_saveDir, m_fingerprint;
    bool m_quickSave;
    bool m_httpOnly;
    QHostAddress m_ip;
    bool m_online;
    QString m_netError;

    HttpServer *m_http;
    QUdpSocket *m_udp;
    QTimer *m_announceTimer;
    int m_announceBurst;
    QNetworkAccessManager *m_nam;
    QNetworkConfigurationManager *m_mgr;
    QNetworkSession *m_session;

    QList<Device> m_devices;
    QList<QHostAddress> m_scanQueue;
    int m_scanTotal, m_scanDone, m_inFlight;

    // incoming request waiting for the user
    QVariantMap m_incoming;
    QPointer<HttpConnection> m_pending;
    QVariantMap m_pendingFiles;
    QString m_pendingFrom;

    // the one transfer (either direction)
    Dir m_dir;
    State m_state;
    QString m_peer, m_msg, m_session_id, m_base;
    QList<XFile> m_files;
    QPointer<QNetworkReply> m_reply;
    QTimer *m_flush;
    bool m_dirty;

    QVariantList m_history;
};

#endif
