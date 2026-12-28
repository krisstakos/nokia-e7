// PCM playback for the stream's audio. The audio thread of moonlight-common-c
// pushes decoded 16-bit PCM into a small ring buffer; the GUI thread feeds it
// to the platform's audio stream (CMdaAudioOutputStream on Symbian).
//
// Latency is kept low by dropping the oldest audio when more than ~100 ms
// piles up (e.g. after a stall), the same trade-off Moonlight makes.
// The hardware volume keys change the volume while the app is in front.
#ifndef AUDIOOUTPUT_H
#define AUDIOOUTPUT_H

#include <QAtomicInt>
#include <QMutex>
#include <QObject>
#include <QVector>

class AudioOutputPrivate;

class AudioOutput : public QObject
{
    Q_OBJECT
public:
    explicit AudioOutput(QObject *parent = 0);
    ~AudioOutput();

    // Any thread: interleaved samples, `frames` per channel.
    void push(const qint16 *pcm, int frames);

    int volume() const { return m_volume; }       // percent
    int underruns() const { return m_underruns; }

public slots:
    // GUI thread.
    bool start(int sampleRate, int channels);
    void stop();
    void setVolume(int percent);

signals:
    void log(const QString &line);
    void volumeChanged(int percent);              // also from the volume keys

private slots:
    void pump();

private:
    friend class AudioOutputPrivate;
    // ring buffer, guarded by m_lock
    int buffered() const;                          // samples (all channels)
    int read(qint16 *dst, int samples);
    void clearRing();

    mutable QMutex m_lock;
    QVector<qint16> m_ring;
    int m_head, m_count;
    int m_rate, m_channels;
    bool m_running;
    QAtomicInt m_pumpQueued;
    int m_volume;
    int m_underruns;
    int m_dropped;
    AudioOutputPrivate *d;
};

#endif
