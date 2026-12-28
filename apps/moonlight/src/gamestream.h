// GameStream/Sunshine control API: server info, PIN pairing, app list,
// launch/resume/quit. All calls block; run them off the GUI thread.
#ifndef GAMESTREAM_H
#define GAMESTREAM_H

#include <QByteArray>
#include <QList>
#include <QString>

class Identity;

struct ServerInfo {
    QString hostname, appVersion, gfeVersion, state, mac;
    int httpsPort, currentGame, codecModeSupport;
    bool paired;
    ServerInfo() : httpsPort(47984), currentGame(0), codecModeSupport(0), paired(false) {}
};

struct AppEntry {
    int id;
    QString title;
};

struct LaunchInfo {
    QString rtspUrl;
    QByteArray riKey;   // 16 bytes, AES key for input
    QByteArray riIv;    // 16 bytes, first 4 = key id (big endian)
};

class GameStream
{
public:
    // serverCertPem: pinned server certificate from pairing (empty if unpaired).
    GameStream(const QString &host, const Identity *id, const QByteArray &serverCertPem);

    bool serverInfo(ServerInfo *out, QString *error);
    // Plain-HTTP status only (no TLS handshake): cheap enough to poll.
    // Leaves out->paired untouched.
    bool quickStatus(ServerInfo *out, QString *error);
    // Blocks until the PIN is entered on the server (or it times out).
    bool pair(const QString &pin, QByteArray *serverCertPem, QString *error);
    bool appList(QList<AppEntry> *out, QString *error);
    bool launch(const ServerInfo &si, int appId, int width, int height, int fps,
                LaunchInfo *out, QString *error);
    bool quitApp(QString *error);
    // PNG box art for an app (Sunshine: the cover image set in its app list).
    bool boxArt(int appId, QByteArray *png, QString *error);

    QString lastTlsVersion() const { return m_tlsVersion; }

private:
    QByteArray query(const QByteArray &extra) const;
    bool httpGet(const QByteArray &path, const QByteArray &extra, QByteArray *xml, QString *error, int timeoutSec = 10);
    bool httpsGet(const QByteArray &path, const QByteArray &extra, QByteArray *xml, QString *error, int timeoutSec = 10);

    QString m_host;
    int m_httpsPort;
    const Identity *m_id;
    QByteArray m_serverCertDer;
    QString m_tlsVersion;
};

// Extract <tag>text</tag> (first match) from a GameStream XML reply.
QString xmlValue(const QByteArray &xml, const char *tag);

#endif
