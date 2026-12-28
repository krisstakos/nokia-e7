#ifndef TSDEMUX_H
#define TSDEMUX_H

#include <QByteArray>
#include <QtGlobal>

// Receives elementary-stream data from the demuxer. Timestamps are raw
// 33-bit 90 kHz values straight from the PES headers.
class TsSink
{
public:
    virtual ~TsSink() {}
    virtual void tsProgram(int videoType, int audioType) = 0;
    virtual void tsVideo(qint64 pts, qint64 dts, const QByteArray &annexB) = 0;
    virtual void tsAudio(qint64 pts, const QByteArray &payload, int streamType) = 0;
};

// Minimal MPEG-TS demuxer: PAT -> first PMT -> one video and one audio PID.
// Stream types: 0x1B H.264, 0x24 HEVC, 0x02 MPEG-2 video;
//               0x0F AAC/ADTS, 0x11 AAC/LATM, 0x03/0x04 MPEG audio, 0x81 AC-3.
class TsDemuxer
{
public:
    explicit TsDemuxer(TsSink *sink) : m_sink(sink) { reset(); }
    void reset();
    void feed(const QByteArray &data);
    void flush();                      // emit the PES packets still being assembled
    int videoType() const { return m_videoType; }
    int audioType() const { return m_audioType; }
    qint64 packets() const { return m_packets; }
    qint64 syncErrors() const { return m_syncErrors; }

private:
    struct Pes { QByteArray data; bool active; };
    void packet(const unsigned char *p);
    void parsePat(const unsigned char *d, int n);
    void parsePmt(const unsigned char *d, int n);
    void emitPes(Pes &pes, bool video);

    TsSink *m_sink;
    QByteArray m_rest;
    int m_pmtPid, m_videoPid, m_audioPid;
    int m_videoType, m_audioType;
    Pes m_video, m_audio;
    qint64 m_lastVideoPts, m_lastAudioPts;
    qint64 m_packets, m_syncErrors;
};

#endif
