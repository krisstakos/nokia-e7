#ifndef FMTUNER_H
#define FMTUNER_H

#include <QObject>
#include <QTimer>

class FmBackend;

// The phone's FM receiver. A wired headset is its antenna; without one it still
// tries (strong stations only) and plays through the loudspeaker.
// Frequencies are in kHz (98800 = 98.8 MHz).
class FmTuner : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool on READ on NOTIFY changed)
    Q_PROPERTY(bool starting READ starting NOTIFY changed)
    Q_PROPERTY(bool seeking READ seeking NOTIFY changed)
    Q_PROPERTY(bool antenna READ antenna NOTIFY changed)
    Q_PROPERTY(int frequency READ frequency NOTIFY changed)
    Q_PROPERTY(int minFrequency READ minFrequency CONSTANT)
    Q_PROPERTY(int maxFrequency READ maxFrequency CONSTANT)
    Q_PROPERTY(QString stationName READ stationName NOTIFY rdsChanged)
    Q_PROPERTY(QString radioText READ radioText NOTIFY rdsChanged)
    Q_PROPERTY(qreal signal READ signal NOTIFY signalChanged)
    Q_PROPERTY(bool stereo READ stereo NOTIFY signalChanged)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(int volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(bool speaker READ speaker WRITE setSpeaker NOTIFY changed)
    Q_PROPERTY(bool speakerAvailable READ speakerAvailable NOTIFY changed)
public:
    explicit FmTuner(QObject *parent = 0);
    ~FmTuner();

    bool available() const;
    bool on() const { return m_on; }
    bool starting() const { return m_starting; }
    bool seeking() const { return m_seeking; }
    bool antenna() const { return m_antenna; }
    int frequency() const { return m_freq; }
    int minFrequency() const { return 87500; }
    int maxFrequency() const { return 108000; }
    QString stationName() const { return m_ps; }
    QString radioText() const { return m_rt; }
    qreal signal() const { return m_signal; }
    bool stereo() const { return m_stereo; }
    QString error() const { return m_error; }
    int volume() const { return m_volume; }
    void setVolume(int v);
    bool speaker() const { return m_speaker; }
    void setSpeaker(bool on);
    bool speakerAvailable() const { return m_speakerAvailable; }

    Q_INVOKABLE void start(int frequency);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void tune(int frequency);
    Q_INVOKABLE void seek(bool up);

    // Called by the backend.
    void reportStarted(int error);
    void reportFrequency(int khz);
    void reportSeekDone(int error, int khz);
    void reportAntenna(bool attached);
    void reportRds(const QString &ps, const QString &rt);
    void reportSignal(qreal level, bool stereo);
    void reportStopped(const QString &error);
    void reportSpeakerAvailable();

signals:
    void changed();
    void rdsChanged();
    void signalChanged();
    void volumeChanged();

private slots:
    void poll();
    void startTimedOut();

private:
    FmBackend *m_backend;
    QTimer m_poll;
    QTimer m_startTimeout;
    bool m_on, m_starting, m_seeking, m_antenna;
    int m_freq, m_volume;
    QString m_ps, m_rt, m_error;
    qreal m_signal;
    bool m_stereo;
    bool m_speaker, m_speakerAvailable;
};

// Platform part.
class FmBackend
{
public:
    virtual ~FmBackend() {}
    virtual bool available() const = 0;
    virtual void start(int khz) = 0;
    virtual void stop() = 0;
    virtual void tune(int khz) = 0;
    virtual void seek(bool up) = 0;
    virtual void setVolume(int percent) = 0;
    virtual void setSpeaker(bool) {}     // loudspeaker instead of the headset
    virtual void poll() {}               // once a second while on: signal strength
    static FmBackend *create(FmTuner *owner);
};

#endif
