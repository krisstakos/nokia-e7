#ifndef MUSICPLAYER_H
#define MUSICPLAYER_H

#include <QObject>
#include <QTimer>

// Plays one local file. Phone: Qt Mobility's QMediaPlayer (the phone's MMF
// player, all formats the phone knows). Simulator: no audio, the clock just runs.
class MusicPlayer : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool playing READ playing NOTIFY stateChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY stateChanged)
    Q_PROPERTY(int position READ position NOTIFY positionChanged)      // ms
    Q_PROPERTY(int duration READ duration NOTIFY durationChanged)      // ms
    Q_PROPERTY(QString source READ source NOTIFY sourceChanged)
    Q_PROPERTY(int volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(bool speaker READ speaker WRITE setSpeaker NOTIFY volumeChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
public:
    explicit MusicPlayer(QObject *parent = 0);
    ~MusicPlayer();
    bool playing() const { return m_playing; }
    bool paused() const { return m_paused; }
    int position() const;
    int duration() const { return m_duration; }
    QString source() const { return m_source; }
    int volume() const { return m_volume; }
    void setVolume(int v);
    bool speaker() const { return m_speaker; }
    void setSpeaker(bool on);
    QString error() const { return m_error; }

    // durationHint (s) from the library scan, for the Simulator.
    Q_INVOKABLE void play(const QString &path, int durationHint);
    Q_INVOKABLE void pause();
    Q_INVOKABLE void resume();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void seek(int ms);

signals:
    void stateChanged();
    void positionChanged();
    void durationChanged();
    void sourceChanged();
    void volumeChanged();
    void finished();          // reached the end of the track

private slots:
    void tick();
    void onDuration(qint64 ms);

private:
    QObject *m_player;        // QMediaPlayer on the phone
    QTimer m_timer;
    bool m_playing, m_paused;
    int m_pos, m_duration, m_volume;
    bool m_speaker;
    void route();
    QString m_source, m_error;
};

#endif
