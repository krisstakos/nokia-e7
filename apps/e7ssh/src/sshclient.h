#ifndef SSHCLIENT_H
#define SSHCLIENT_H

// A small SSH-2 client: one interactive shell channel over QTcpSocket.
//
//   key exchange  curve25519-sha256 (+ strict kex, so no Terrapin)
//   host keys     ssh-ed25519, rsa-sha2-512, rsa-sha2-256
//   cipher        chacha20-poly1305@openssh.com
//   user auth     publickey (ed25519), password, keyboard-interactive
//
// The caller decides about host keys (hostKeyReceived -> acceptHostKey) and
// answers password / keyboard-interactive prompts.
#include <QObject>
#include <QByteArray>
#include <QStringList>
#include <QPointer>
#include <QElapsedTimer>

class QTcpSocket;
class QTimer;
class QNetworkSession;
class QNetworkConfigurationManager;

class SshClient : public QObject
{
    Q_OBJECT
public:
    enum State { Idle, Network, Connecting, KeyExchange, HostKeyWait, Authenticating, Opening, Ready, Closed };

    explicit SshClient(QObject *parent = 0);
    ~SshClient();

    // Ed25519 secret key: 32-byte seed + 32-byte public key (empty: none).
    void setIdentity(const QByteArray &sk64) { m_identity = sk64; }
    void setPassword(const QString &pw) { m_savedPassword = pw; }
    void connectToHost(const QString &host, int port, const QString &user, int cols, int rows);

    State state() const { return m_state; }
    QString cipherInfo() const { return m_cipherInfo; }
    // Diagnostics: where connecting spent its time, the SSH round trip
    // (keepalive) and the delay from a typed key to the server's echo.
    QString timingInfo() const { return m_timing; }
    int pingMs() const { return m_pingMs; }
    int echoMs() const { return m_echoMs; }

    void acceptHostKey(bool accept);
    void sendPassword(const QString &pw);                 // empty: give up
    void sendResponses(const QStringList &answers);       // keyboard-interactive
    bool write(const QByteArray &data, bool immediate = false);
    void resize(int cols, int rows);
    void disconnectFromHost();

    static void log(const QString &line);                // the connection log (see sshclient.cpp)
    static QString fingerprint(const QByteArray &blob);   // "SHA256:base64"
    static QByteArray publicKeyBlob(const QByteArray &sk64);

signals:
    void stateChanged(int state);
    void linkStalled(bool stalled);
    void statsChanged();
    void hostKeyReceived(const QString &type, const QString &fingerprint, const QByteArray &blob);
    void passwordNeeded(const QString &prompt, bool retry);
    void promptsNeeded(const QString &title, const QString &instruction,
                       const QStringList &prompts, const QList<bool> &echo);
    void bannerReceived(const QString &text);
    void dataReceived(const QByteArray &data);
    void closed(const QString &reason, int exitStatus);

private slots:
    void onSessionOpened();
    void onSessionError();
    void startSocket();
    void onConnected();
    void onReadyRead();
    void onSocketError();
    void onTimeout();
    void onKeepalive();
    void onNetworkClosed();

private:
    struct Dir {
        bool on;
        quint32 seq;
        unsigned char mainKey[32];
        unsigned char hdrKey[32];
    };

    void setState(State s);
    void userWait(bool waiting);
    void fail(const QString &reason);
    void sendPacket(const QByteArray &payload, bool force = false);
    void sendRaw(const QByteArray &payload);
    bool readPacket(QByteArray &payload);
    void handle(const QByteArray &payload);
    void processInput();

    void sendKexInit();
    void onKexInit(const QByteArray &payload);
    void onKexReply(const QByteArray &payload);
    void finishKex();
    void onNewKeys();
    QByteArray deriveKey(char letter, int len);
    bool verifyHostSignature(const QByteArray &blob, const QByteArray &sig, const QByteArray &h);

    void nextAuth();
    void openNetwork();
    void firstAuth();
    void authNone();
    void authPublicKey();
    void authPassword(const QString &pw);
    void authKbd();
    void onAuthFailure(const QByteArray &payload);
    void onInfoRequest(const QByteArray &payload);

    void openChannel();
    void onChannelMessage(int msg, const QByteArray &payload);
    void flushChannel();

    // connection
    QString m_host, m_user, m_savedPassword;
    int m_port, m_cols, m_rows;
    State m_state;
    QNetworkConfigurationManager *m_mgr;
    QPointer<QNetworkSession> m_session;     // shared by all connections
    bool m_retriedNetwork;
    QTcpSocket *m_sock;
    QTimer *m_timer, *m_keepalive;
    int m_unanswered;
    QByteArray m_in;
    bool m_gotVersion;
    bool m_paused;
    QString m_cipherInfo;

    // diagnostics
    QElapsedTimer m_clock, m_pingClock, m_echoClock, m_userClock;
    qint64 m_phaseStart, m_phaseUser, m_userMs;
    int m_phaseMs[Closed + 1];
    int m_cryptoMs, m_pingMs, m_echoMs;
    bool m_echoWaiting;
    QString m_timing;

    // transport
    QByteArray m_vc, m_vs, m_ic, m_is, m_sessionId, m_hostKey, m_kexK, m_kexH;
    unsigned char m_padding[256];
    int m_paddingRemaining;
    unsigned char m_ephSecret[32], m_ephPublic[32];
    bool m_kexing, m_sentKexInit, m_strict, m_firstKex;
    Dir m_out, m_inDir, m_nextOut, m_nextIn;
    QList<QByteArray> m_queued;

    // auth
    QByteArray m_identity;
    QStringList m_methods;
    QString m_authMethod;
    bool m_triedKey, m_triedSavedPw, m_triedKbd;
    int m_pwAttempts;

    // channel
    quint32 m_remoteId, m_remoteWindow, m_remoteMaxPkt, m_localWindow;
    QByteArray m_chanOut;
    int m_pendingReqs;
    int m_exitStatus;
    bool m_eofSent;
};

#endif
