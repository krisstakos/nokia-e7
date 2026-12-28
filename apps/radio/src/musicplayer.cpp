#include "musicplayer.h"
#include <QUrl>

#ifdef Q_OS_SYMBIAN
#include <QMediaPlayer>
#include <QMediaService>
#include <QAudioEndpointSelector>
#include "radiolog.h"
// Mobility 1.2: multimedia classes are in the global namespace.
#define MP static_cast<QMediaPlayer *>(m_player)
#endif

MusicPlayer::MusicPlayer(QObject *parent)
    : QObject(parent), m_player(0), m_playing(false), m_paused(false), m_pos(0), m_duration(0), m_volume(80), m_speaker(false)
{
    m_timer.setInterval(500);
    connect(&m_timer, SIGNAL(timeout()), this, SLOT(tick()));
#ifdef Q_OS_SYMBIAN
    QMediaPlayer *p = new QMediaPlayer(this);
    m_player = p;
    p->setNotifyInterval(500);
    connect(p, SIGNAL(durationChanged(qint64)), this, SLOT(onDuration(qint64)));
#endif
}

MusicPlayer::~MusicPlayer() {}

int MusicPlayer::position() const
{
#ifdef Q_OS_SYMBIAN
    return int(MP->position());
#else
    return m_pos;
#endif
}

void MusicPlayer::setVolume(int v)
{
    m_volume = qBound(0, v, 100);
#ifdef Q_OS_SYMBIAN
    MP->setVolume(m_volume);
#endif
    emit volumeChanged();
}

void MusicPlayer::setSpeaker(bool on)
{
    if (on == m_speaker) return;
    m_speaker = on;
    route();
    emit volumeChanged();
}

// Qt Mobility's endpoint selector: "Speaker" or back to "Default".
void MusicPlayer::route()
{
#ifdef Q_OS_SYMBIAN
    // With no song loaded the Symbian player has no audio session, and its endpoint
    // selector crashes the app on first use. play() routes again once a song is set.
    if (m_source.isEmpty() || MP->media().isNull()) return;
    radioLog(QString("music: route %1").arg(m_speaker ? "speaker" : "default"));
    QMediaService *s = MP->service();
    QAudioEndpointSelector *sel = s ? qobject_cast<QAudioEndpointSelector *>(s->requestControl(QAudioEndpointSelector_iid)) : 0;
    if (!sel) { radioLog("music: no endpoint selector"); return; }
    const QList<QString> eps = sel->availableEndpoints();
    QString want = m_speaker ? "Speaker" : sel->defaultEndpoint();
    if (!eps.contains(want) && m_speaker) want.clear();
    radioLog(QString("music: endpoints %1 -> %2").arg(QStringList(eps).join(",")).arg(want));
    if (!want.isEmpty()) sel->setActiveEndpoint(want);
    s->releaseControl(sel);
#endif
}

void MusicPlayer::play(const QString &path, int durationHint)
{
    m_source = path;
    m_error.clear();
    m_pos = 0;
    m_duration = durationHint * 1000;
    m_playing = true; m_paused = false;
#ifdef Q_OS_SYMBIAN
    MP->setMedia(QUrl::fromLocalFile(path));
    MP->setVolume(m_volume);
    MP->play();
    route();
#endif
    m_timer.start();
    emit sourceChanged(); emit durationChanged(); emit positionChanged(); emit stateChanged();
}

void MusicPlayer::pause()
{
    if (!m_playing) return;
#ifdef Q_OS_SYMBIAN
    MP->pause();
#endif
    m_paused = true;
    m_timer.stop();
    emit stateChanged();
}

void MusicPlayer::resume()
{
    if (!m_playing || !m_paused) return;
#ifdef Q_OS_SYMBIAN
    MP->play();
#endif
    m_paused = false;
    m_timer.start();
    emit stateChanged();
}

void MusicPlayer::stop()
{
#ifdef Q_OS_SYMBIAN
    MP->stop();
#endif
    m_timer.stop();
    m_playing = m_paused = false;
    m_pos = 0;
    emit stateChanged(); emit positionChanged();
}

void MusicPlayer::seek(int ms)
{
    m_pos = qBound(0, ms, m_duration);
#ifdef Q_OS_SYMBIAN
    MP->setPosition(m_pos);
#endif
    emit positionChanged();
}

void MusicPlayer::tick()
{
#ifndef Q_OS_SYMBIAN
    m_pos += 500;
    if (m_duration > 0 && m_pos >= m_duration) {
        m_pos = m_duration;
        emit positionChanged();
        m_timer.stop();
        m_playing = false;
        emit stateChanged();
        emit finished();
        return;
    }
#else
    // End of track / errors, polled (their signal types don't connect to plain slots).
    const bool ended = MP->mediaStatus() == QMediaPlayer::EndOfMedia;
    const bool failed = MP->error() != QMediaPlayer::NoError;
    if (ended || failed) {
        if (failed) { m_error = MP->errorString(); if (m_error.isEmpty()) m_error = "Can't play this file"; }
        m_timer.stop();
        m_playing = false;
        emit stateChanged();
        emit finished();          // on to the next track
        return;
    }
#endif
    emit positionChanged();
}

void MusicPlayer::onDuration(qint64 ms)
{
    if (ms > 0) { m_duration = int(ms); emit durationChanged(); }
}

