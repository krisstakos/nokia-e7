#ifndef RTSPSERVER_H
#define RTSPSERVER_H

#include <QObject>
#include <QByteArray>
#include <QList>
#include <QTime>
#include <QHostAddress>

class QTcpServer;
class QTcpSocket;
class QUdpSocket;
class QTimer;

// A one-client RTSP server on 127.0.0.1 that hands the demuxed HLS stream to
// the phone's own media player (Helix/MMF), so decoding happens in hardware.
//   video: H.264, RFC 6184 (packetization-mode=1, FU-A)
//   audio: AAC as MP4A-LATM (RFC 3016, what 3GPP players expect) or
//          mpeg4-generic (RFC 3640); MPEG audio as MPA (RFC 2250)
// Transport: RTP over UDP or interleaved in the RTSP TCP connection.
// Frames are paced in real time from their timestamps, with RTCP sender
// reports so the player can sync audio to video.
class RtspServer : public QObject
{
    Q_OBJECT
public:
    enum AudioKind { NoAudio, Aac, Mpa };
    struct Config {
        bool hasVideo;
        QByteArray sps, pps;
        int width, height;
        AudioKind audio;
        int aacObjectType, sampleRateIndex, sampleRate, channels;
        bool latm;
        int bitrateKbps;
        Config() : hasVideo(false), width(0), height(0), audio(NoAudio), aacObjectType(2),
                   sampleRateIndex(4), sampleRate(44100), channels(2), latm(true), bitrateKbps(0) {}
    };

    explicit RtspServer(QObject *parent = 0);
    ~RtspServer();
    bool listen(quint16 port);
    QString url() const;
    void setBurstMs(int ms) { m_burstMs = ms; }

    void setConfig(const Config &c);        // answers DESCRIBEs that were waiting
    bool configured() const { return m_configured; }
    void reset();                           // new stream: drop config, queue and client

    // Timestamps: 90 kHz, already unwrapped and continuous.
    void pushVideo(qint64 pts, qint64 dts, const QList<QByteArray> &nals);
    void pushAudio(qint64 pts, const QByteArray &frame);

    int queuedMs() const;                   // media waiting to be sent
    QString state() const { return m_state; }
    bool playing() const { return m_playing; }
    qint64 bytesSent() const { return m_bytesSent; }

signals:
    void stateChanged();

private slots:
    void onConnection();
    void onReadyRead();
    void onDisconnected();
    void tick();
    void onUdpRead();
    void describeTimeout();

private:
    struct Frame { qint64 sendTs, pts; QList<QByteArray> parts; };
    struct Track {
        int payloadType, clock;
        quint16 seq; quint32 ssrc, rtpBase;
        bool setup, tcp;
        int rtpChannel, rtcpChannel;
        quint16 clientRtp, clientRtcp;
        QUdpSocket *rtp, *rtcp;
        quint32 packets, octets;
        Track() : payloadType(0), clock(90000), seq(0), ssrc(0), rtpBase(0), setup(false), tcp(false),
                  rtpChannel(0), rtcpChannel(1), clientRtp(0), clientRtcp(0), rtp(0), rtcp(0), packets(0), octets(0) {}
    };
    void handleRequest(const QByteArray &head);
    void reply(int code, const QString &reason, const QByteArray &cseq,
               const QList<QByteArray> &headers = QList<QByteArray>(), const QByteArray &body = QByteArray());
    QByteArray sdp() const;
    void sendDescribe(const QByteArray &cseq);
    void setState(const QString &s);
    void dropClient();
    void closeTracks();
    bool bindUdp(Track &t);
    void sendFrame(int track, const Frame &f);
    void sendRtp(int track, const QByteArray &payload, bool marker, quint32 ts);
    void sendRtcp(int track);
    quint32 rtpTime(int track, qint64 pts90) const;

    QTcpServer *m_server;
    QTcpSocket *m_client;
    QByteArray m_inbuf;
    QTimer *m_timer, *m_describeTimer;
    Config m_cfg;
    bool m_configured, m_playing;
    QByteArray m_pendingDescribe;
    QString m_session, m_state;
    Track m_tracks[2];                      // 0 video, 1 audio
    QList<Frame> m_queue[2];
    qint64 m_originTs, m_anchorTs;          // pts origin of RTP time; pacing anchor
    QTime m_wall;
    int m_lastRtcpMs, m_burstMs;
    qint64 m_bytesSent;
};

#endif
