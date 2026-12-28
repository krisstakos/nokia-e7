#ifndef STREAMPLAYER_H
#define STREAMPLAYER_H

#include <QObject>
#include <QUrl>
#include <QTimer>
#include <QElapsedTimer>
#include "audiosink.h"

class QNetworkAccessManager;
class QNetworkReply;

// Internet radio: plain-HTTP Icecast/SHOUTcast MP3 streams. Follows redirects
// and .pls/.m3u playlists, strips the ICY metadata (the song title) out of the
// audio and feeds the MP3 frames to an AudioSink.
class StreamPlayer : public QObject, public AudioSink::Listener
{
    Q_OBJECT
    Q_PROPERTY(int state READ state NOTIFY stateChanged)             // 0 stopped 1 connecting 2 buffering 3 playing 4 error
    Q_PROPERTY(QString nowPlaying READ nowPlaying NOTIFY nowPlayingChanged)
    Q_PROPERTY(QString serverName READ serverName NOTIFY infoChanged)
    Q_PROPERTY(int bitrate READ bitrate NOTIFY infoChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(int volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(int buffer READ buffer NOTIFY bufferChanged)          // percent of the start-up buffer
    Q_PROPERTY(bool reconnecting READ reconnecting NOTIFY stateChanged)  // still playing from the buffer
    Q_PROPERTY(bool waitingNetwork READ waitingNetwork NOTIFY stateChanged)  // the phone is still connecting
    Q_PROPERTY(bool speaker READ speaker WRITE setSpeaker NOTIFY volumeChanged)
public:
    enum State { Stopped, Connecting, Buffering, Playing, Error };
    explicit StreamPlayer(QObject *parent = 0);
    ~StreamPlayer();

    int state() const { return m_state; }
    QString nowPlaying() const { return m_title; }
    QString serverName() const { return m_name; }
    int bitrate() const { return m_bitrate; }
    QString error() const { return m_error; }
    int volume() const { return m_volume; }
    void setVolume(int v);
    int buffer() const { return m_buffer; }
    bool reconnecting() const { return m_reconnecting; }
    bool waitingNetwork() const { return m_waitingNet; }
    // The QML engine's network manager (station directory), so it can be cut off too.
    void setPageNetwork(QNetworkAccessManager *net) { m_pageNet = net; }
    // false (FM section): stop the stream and give the connection back, so the
    // phone can drop Wi-Fi/data. play() still works: it's the user's choice.
    Q_INVOKABLE void setNetworkAllowed(bool allowed);
    bool speaker() const { return m_speaker; }
    void setSpeaker(bool on) { if (on == m_speaker) return; m_speaker = on; m_sink->setSpeaker(on); emit volumeChanged(); }

    Q_INVOKABLE void play(const QString &url);
    Q_INVOKABLE void stop();

    // AudioSink::Listener
    void sinkStarved();
    void sinkError(int code);

signals:
    void stateChanged();
    void nowPlayingChanged();
    void infoChanged();
    void volumeChanged();
    void bufferChanged();

private slots:
    void onMetaData();
    void onData();
    void onFinished();
    void retry();
    void watchdog();
    void networkUp();
    void networkFailed();

private:
    void open(const QUrl &url);
    void setState(State s, const QString &error = QString());
    void feed(const char *data, int len);
    void handleMeta(const QByteArray &meta);
    void startSink();
    void rebuffer();
    void setReconnecting(bool on);
    void closeReply();
    bool networkReady();
    static bool frameInfo(const QByteArray &data, int *rate, int *channels, int *offset);

    QNetworkAccessManager *m_net;
    QNetworkReply *m_reply;
    AudioSink *m_sink;
    QUrl m_url;
    QString m_original;
    int m_state;
    QString m_title, m_name, m_error;
    int m_bitrate, m_volume, m_buffer;
    int m_redirects, m_retries;
    bool m_playlist;
    // ICY metadata framing.
    int m_metaInt, m_untilMeta, m_metaLeft;
    QByteArray m_meta;
    // Audio not yet given to the sink.
    QByteArray m_audio;
    bool m_sinkOpen;
    int m_prebuffer;                    // bytes to collect before (re)starting the decoder
    bool m_reconnecting, m_resync, m_everPlayed;
    QByteArray m_resyncBuf;             // new connection's first bytes, until a frame header
    int m_sinkErrors;
    bool m_speaker;
    QElapsedTimer m_playingFor;
    qint64 m_received, m_lastReceived, m_connectedAt;
    QTimer m_retryTimer, m_watchdog;
    // The phone's internet connection: opened before the first request and waited for.
    QNetworkAccessManager *m_pageNet;
    QObject *m_session;                 // QNetworkSession (Symbian)
    bool m_waitingNet;
    QUrl m_pendingUrl;
    QTimer m_netTimer;
    QElapsedTimer m_openedAt;
};

#endif
