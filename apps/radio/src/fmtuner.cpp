#include "fmtuner.h"
#include <QSettings>
#include "radiolog.h"

FmTuner::FmTuner(QObject *parent)
    : QObject(parent), m_backend(0), m_on(false), m_starting(false), m_seeking(false), m_antenna(true),
      m_freq(87500), m_volume(70), m_signal(0), m_stereo(false), m_speaker(false), m_speakerAvailable(false)
{
    m_speaker = QSettings().value("fm/speaker", false).toBool();
    m_backend = FmBackend::create(this);
    if (m_backend) m_backend->setSpeaker(m_speaker);
    m_poll.setInterval(1000);
    connect(&m_poll, SIGNAL(timeout()), this, SLOT(poll()));
    m_startTimeout.setSingleShot(true);
    m_startTimeout.setInterval(10000);
    connect(&m_startTimeout, SIGNAL(timeout()), this, SLOT(startTimedOut()));
}

void FmTuner::poll() { if (m_backend && m_on) m_backend->poll(); }

FmTuner::~FmTuner() { delete m_backend; }

bool FmTuner::available() const { return m_backend && m_backend->available(); }

void FmTuner::setVolume(int v)
{
    v = qBound(0, v, 100);
    if (v == m_volume) return;
    m_volume = v;
    if (m_backend) m_backend->setVolume(v);
    emit volumeChanged();
}

void FmTuner::setSpeaker(bool on)
{
    if (on == m_speaker) return;
    m_speaker = on;
    QSettings().setValue("fm/speaker", on);
    if (m_backend) m_backend->setSpeaker(on);
    emit changed();
}

void FmTuner::reportSpeakerAvailable()
{
    if (m_speakerAvailable) return;
    m_speakerAvailable = true;
    emit changed();
}

void FmTuner::start(int frequency)
{
    if (!available()) { m_error = "This phone has no FM radio"; emit changed(); return; }
    m_freq = qBound(minFrequency(), frequency, maxFrequency());
    m_starting = true;
    m_error.clear();
    emit changed();
    m_startTimeout.start();
    m_backend->start(m_freq);
}

// The phone's radio service sometimes never answers (no antenna, busy): don't
// spin forever.
void FmTuner::startTimedOut()
{
    if (!m_starting) return;
    radioLog("fm: no answer from the radio service in 10 s");
    if (m_backend) m_backend->stop();
    m_starting = m_on = false;
    m_error = m_antenna ? "The radio didn't start. Try again"
                        : "No sound without headphones. Plug them in: they are the radio's antenna";
    emit changed();
}

void FmTuner::stop()
{
    if (m_backend) m_backend->stop();
    m_poll.stop();
    m_startTimeout.stop();
    m_on = m_starting = m_seeking = false;
    m_ps.clear(); m_rt.clear(); m_signal = 0;
    emit changed(); emit rdsChanged(); emit signalChanged();
}

void FmTuner::tune(int frequency)
{
    frequency = qBound(minFrequency(), frequency, maxFrequency());
    m_freq = frequency;
    m_ps.clear(); m_rt.clear();
    emit changed(); emit rdsChanged();
    if (m_on && m_backend) m_backend->tune(frequency);
}

void FmTuner::seek(bool up)
{
    if (!m_on || !m_backend) return;
    m_seeking = true;
    m_ps.clear(); m_rt.clear();
    emit changed(); emit rdsChanged();
    m_backend->seek(up);
}

void FmTuner::reportStarted(int error)
{
    radioLog(QString("fm: started -> %1").arg(error));
    m_startTimeout.stop();
    m_starting = false;
    m_on = error == 0;
    if (m_on) m_poll.start(); else m_poll.stop();
    if (error == -12056) { m_antenna = false; m_error = "No sound without headphones. Plug them in: they are the radio's antenna"; }
    else if (error == -12057) m_error = "Turn off the FM transmitter first";
    else if (error == -12058) m_error = "FM radio is off in offline mode";
    else if (error) m_error = QString("Couldn't start the radio (%1)").arg(error);
    else m_error.clear();
    emit changed();
}

void FmTuner::reportFrequency(int khz) { if (khz != m_freq) { m_freq = khz; emit changed(); } }

void FmTuner::reportSeekDone(int error, int khz)
{
    m_seeking = false;
    if (!error && khz) m_freq = khz;
    emit changed();
}

void FmTuner::reportAntenna(bool attached)
{
    m_antenna = attached;
    if (attached && m_error.startsWith("No sound without")) m_error.clear();
    emit changed();
}

void FmTuner::reportRds(const QString &ps, const QString &rt)
{
    if (ps == m_ps && rt == m_rt) return;
    m_ps = ps; m_rt = rt;
    emit rdsChanged();
}

void FmTuner::reportSignal(qreal level, bool stereo)
{
    m_signal = level; m_stereo = stereo;
    emit signalChanged();
}

void FmTuner::reportStopped(const QString &error)
{
    m_on = m_starting = m_seeking = false;
    m_error = error;
    emit changed();
}

#ifndef Q_OS_SYMBIAN
// ---- Simulator: a made-up band so the UI can be tried --------------------------------
namespace {
struct FakeStation { int khz; const char *ps; const char *rt; };
const FakeStation kStations[] = {
    { 88100, "CITY 88", "City 88 - the best mix" },
    { 89500, "JAZZ FM", "Now: Blue in Green - Late Night Trio" },
    { 91600, "NEWS 24", "Traffic update every 15 minutes" },
    { 94900, "METRO", "Metro Hits - Summer Rain by The Outlines" },
    { 98800, "CLASSIC", "Nocturne No. 2 - Chamber Orchestra" },
    { 101700, "ROCKS", "Rocks FM: Thunder Road Live" },
    { 103400, "WAVE", "Wave: Feel the weekend" },
    { 106300, "RETRO", "Retro 80s & 90s" },
};
const int kCount = sizeof(kStations) / sizeof(kStations[0]);

class FakeFm : public FmBackend
{
public:
    FakeFm(FmTuner *t) : m_t(t), m_freq(0) {}
    bool available() const { return true; }
    void start(int khz) { m_freq = khz; m_t->reportStarted(0); m_t->reportSpeakerAvailable(); update(); }
    void stop() {}
    void tune(int khz) { m_freq = khz; update(); }
    void seek(bool up)
    {
        int best = up ? kStations[0].khz : kStations[kCount - 1].khz;
        for (int i = 0; i < kCount; i++) {
            const int k = up ? kStations[i].khz : kStations[kCount - 1 - i].khz;
            if (up ? k > m_freq : k < m_freq) { best = k; break; }
        }
        m_freq = best;
        m_t->reportSeekDone(0, best);
        update();
    }
    void setVolume(int) {}
private:
    void update()
    {
        for (int i = 0; i < kCount; i++) {
            const int d = qAbs(kStations[i].khz - m_freq);
            if (d <= 100) {
                m_t->reportRds(kStations[i].ps, kStations[i].rt);
                m_t->reportSignal(d == 0 ? 0.85 : 0.4, d == 0);
                return;
            }
        }
        m_t->reportRds(QString(), QString());
        m_t->reportSignal(0.08, false);
    }
    FmTuner *m_t;
    int m_freq;
};
}
FmBackend *FmBackend::create(FmTuner *owner) { return new FakeFm(owner); }
#endif
