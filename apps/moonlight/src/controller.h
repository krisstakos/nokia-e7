// App logic exposed to QML: host, pairing, app list, streaming, log.
#ifndef CONTROLLER_H
#define CONTROLLER_H

#include <QList>
#include <QObject>
#include <QStringList>
#include <QThread>
#include "gamestream.h"
#include "discovery.h"
#include <QVariantList>

class Identity;
class Session;
class StreamView;
class VideoDecoder;
class AudioOutput;
class Rumble;
class QFile;
class QTimer;

class Job;

class Controller : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString host READ host WRITE setHost NOTIFY hostChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool paired READ paired NOTIFY pairedChanged)
    Q_PROPERTY(QString pin READ pin NOTIFY pinChanged)
    Q_PROPERTY(QStringList apps READ apps NOTIFY appsChanged)
    // [{title, id, art (file URL or ""), running}] for the tile grid
    Q_PROPERTY(QVariantList appModel READ appModel NOTIFY appsChanged)
    Q_PROPERTY(QString serverName READ serverName NOTIFY pairedChanged)
    Q_PROPERTY(bool online READ online NOTIFY onlineChanged)
    Q_PROPERTY(bool canWake READ canWake NOTIFY onlineChanged)
    Q_PROPERTY(QStringList discovered READ discovered NOTIFY discoveredChanged)
    Q_PROPERTY(bool searching READ searching NOTIFY discoveredChanged)
    Q_PROPERTY(QString logText READ logText NOTIFY logChanged)
    Q_PROPERTY(QString resolution READ resolution WRITE setResolution NOTIFY settingsChanged)
    Q_PROPERTY(int fps READ fps WRITE setFps NOTIFY settingsChanged)
    Q_PROPERTY(bool padEnabled READ padEnabled WRITE setPadEnabled NOTIFY settingsChanged)
    Q_PROPERTY(int padOpacity READ padOpacity WRITE setPadOpacity NOTIFY settingsChanged)
    Q_PROPERTY(int bitrate READ bitrate WRITE setBitrate NOTIFY settingsChanged)
    Q_PROPERTY(int volume READ volume WRITE setVolume NOTIFY settingsChanged)
    Q_PROPERTY(bool rumbleEnabled READ rumbleEnabled WRITE setRumbleEnabled NOTIFY settingsChanged)

public:
    explicit Controller(QObject *parent = 0);
    ~Controller();

    QString host() const { return m_host; }
    void setHost(const QString &h);
    QString status() const { return m_status; }
    bool busy() const;   // a user-visible job (not the background poll)
    bool paired() const { return m_server.paired; }
    QString pin() const { return m_pin; }
    QStringList apps() const;
    QVariantList appModel() const;
    QString serverName() const { return m_server.hostname.isEmpty() ? m_savedName : m_server.hostname; }
    bool online() const { return m_online; }
    bool canWake() const { return !m_mac.isEmpty(); }
    QStringList discovered() const;
    bool searching() const { return m_searching; }
    QString logText() const { return m_log.join("\n"); }
    QString resolution() const { return m_resolution; }
    void setResolution(const QString &r);
    int fps() const { return m_fps; }
    void setFps(int f);
    bool padEnabled() const;
    void setPadEnabled(bool on);
    int padOpacity() const;          // percent
    void setPadOpacity(int percent);
    int bitrate() const { return m_bitrate; }
    void setBitrate(int b);
    int volume() const;
    void setVolume(int percent);
    bool rumbleEnabled() const;
    void setRumbleEnabled(bool on);

    Q_INVOKABLE void start();          // load/generate identity, then connect if a host is known
    Q_INVOKABLE void connectHost();
    Q_INVOKABLE void discover();
    Q_INVOKABLE void useDiscovered(int index);
    Q_INVOKABLE void pair();
    Q_INVOKABLE void launch(int index);        // resume if running; ask before replacing another game
    Q_INVOKABLE void quitAndLaunch(int index); // quit the running game, then start this one
    Q_INVOKABLE QString runningTitle() const;
    Q_INVOKABLE void quitApp();
    Q_INVOKABLE void stopStream();
    Q_INVOKABLE void editControls();
    Q_INVOKABLE void wake();
    void attachStreamView(QWidget *mainWindow);

public slots:
    void addLog(const QString &line);

signals:
    void hostChanged();
    void statusChanged();
    void busyChanged();
    void pairedChanged();
    void pinChanged();
    void appsChanged();
    void logChanged();
    void settingsChanged();
    void discoveredChanged();
    void onlineChanged();
    // QML shows these as dialogs
    void confirmQuitAndLaunch(int index, const QString &runningTitle, const QString &newTitle);
    void errorDialog(const QString &title, const QString &text);

private slots:
    void jobDone();
    void streamStarted();
    void streamTerminated(int code);
    void setStage(const QString &s) { setStatus(s); }
    void decoderFatal(const QString &reason);
    void showStats();
    void editFinished();
    void poll();
    void flushLog() { m_logPending = false; emit logChanged(); }
    void volumeChanged(int percent);
    void backgrounded();
    void audioTestTick();

protected:
    bool eventFilter(QObject *o, QEvent *e);

private:
    friend class Job;
    void setStatus(const QString &s);
    void runJob(int op, int arg = 0);
    QString dataDir() const;

    QString m_host, m_status, m_pin, m_resolution;
    int m_fps, m_bitrate;
    Identity *m_identity;
    bool m_identityReady;
    QByteArray m_serverCert;
    ServerInfo m_server;
    QList<AppEntry> m_apps;
    QList<DiscoveredHost> m_discovered;
    bool m_searching;
    bool m_logPending;
    bool m_online;
    int m_pendingOp, m_pendingArg;   // user job queued behind a poll
    QString m_mac, m_savedName;
    void setOnline(bool on);
    QString artPath(int appId) const;
    void startLaunch(int index, bool quitFirst);
    QStringList m_log;
    QFile *m_logFile;
    Job *m_job;

    StreamView *m_view;
    VideoDecoder *m_decoder;
    AudioOutput *m_audio;
    Rumble *m_rumble;
    Session *m_session;
    QTimer *m_background;     // grace period before a backgrounded stream closes
    QString m_toast, m_stats;
    qint64 m_toastUntil;
    int m_audioTest;          // debug/audioTest: 20 ms tone chunks left
    void refreshOverlay();
};

// One blocking operation on a worker thread.
class Job : public QThread
{
    Q_OBJECT
public:
    enum Op { LoadIdentity, Connect, Pair, Launch, Quit, StopStream, Discover, Poll, Wake };
    Job(Controller *c, int op, int arg) : conflict(false), m_c(c), m_op(op), m_arg(arg), m_ok(false) {}
    void run();
    int op() const { return m_op; }
    int arg() const { return m_arg; }
    bool ok() const { return m_ok; }
    QString error() const { return m_error; }
    // results
    ServerInfo server;
    QList<AppEntry> apps;
    QByteArray serverCert;
    QString tls;
    QList<DiscoveredHost> hosts;
    bool conflict;   // Launch: another game is running
signals:
    void log(const QString &line);
private:
    void fetchArt(GameStream &gs);
    Controller *m_c;
    int m_op, m_arg;
    bool m_ok;
    QString m_error;
};

#endif
