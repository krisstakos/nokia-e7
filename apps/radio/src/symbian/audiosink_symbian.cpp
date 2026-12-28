// MP3 stream playback through DevSound: CMdaAudioOutputStream with the MP3
// FourCC decodes compressed frames in the audio DSP, so a 128 kbps stream costs
// almost no CPU. Buffers must stay alive until MaoscBufferCopied().
#include "../audiosink.h"
#include "../radiolog.h"
#include <QList>
#include <QtAlgorithms>
#include <mdaaudiooutputstream.h>
#include <mda/common/audio.h>
#include <mmf/common/mmffourcc.h>
#include "audiorouting.h"

namespace {

TInt rateEnum(int hz)
{
    switch (hz) {
    case 8000: return TMdaAudioDataSettings::ESampleRate8000Hz;
    case 11025: return TMdaAudioDataSettings::ESampleRate11025Hz;
    case 12000: return TMdaAudioDataSettings::ESampleRate12000Hz;
    case 16000: return TMdaAudioDataSettings::ESampleRate16000Hz;
    case 22050: return TMdaAudioDataSettings::ESampleRate22050Hz;
    case 24000: return TMdaAudioDataSettings::ESampleRate24000Hz;
    case 32000: return TMdaAudioDataSettings::ESampleRate32000Hz;
    case 48000: return TMdaAudioDataSettings::ESampleRate48000Hz;
    default: return TMdaAudioDataSettings::ESampleRate44100Hz;
    }
}

class SymbianSink : public AudioSink, public MMdaAudioOutputStreamCallback
{
public:
    SymbianSink(Listener *l) : m_listener(l), m_stream(0), m_open(false), m_inFlight(0),
                               m_pending(0), m_volume(70), m_rate(44100), m_channels(2), m_copied(0),
                               m_out(0), m_speaker(false) {}
    ~SymbianSink() { close(); }

    bool open(int sampleRate, int channels)
    {
        close();
        m_rate = sampleRate; m_channels = channels;
        TRAPD(err, m_stream = CMdaAudioOutputStream::NewL(*this, EMdaPriorityNormal,
                                                          EMdaPriorityPreferenceTimeAndQuality));
        radioLog(QString("sink: open %1 Hz %2 ch -> NewL %3").arg(sampleRate).arg(channels).arg(err));
        if (err != KErrNone || !m_stream)
            return false;
        // Query() leaves rate/channels "unknown", which Open() refuses (-5): fill
        // them in, as apps/moonlight does.
        m_settings.Query();
        m_settings.iSampleRate = rateEnum(sampleRate);
        m_settings.iChannels = channels == 1 ? TMdaAudioDataSettings::EChannelsMono : TMdaAudioDataSettings::EChannelsStereo;
        m_settings.iFlags = TMdaAudioDataSettings::ENoNetworkRouting;
        m_settings.iVolume = 0;
        m_stream->Open(&m_settings);     // -> MaoscOpenComplete
        return true;
    }

    void write(const QByteArray &mp3)
    {
        m_queue.append(mp3);
        m_pending += mp3.size();
        pump();
    }
    int pending() const { return m_pending; }

    void setSpeaker(bool on) { m_speaker = on; route(); }

    void close()
    {
        delete m_out;
        m_out = 0;
        if (m_stream) {
            m_stream->Stop();
            delete m_stream;
            m_stream = 0;
        }
        m_open = false;
        m_inFlight = 0;
        m_queue.clear();
        qDeleteAll(m_flight);
        m_flight.clear();
        m_pending = 0;
    }

    void setVolume(int percent)
    {
        m_volume = percent;
        if (m_stream && m_open)
            m_stream->SetVolume(m_stream->MaxVolume() * percent / 100);
    }

    // MMdaAudioOutputStreamCallback
    void MaoscOpenComplete(TInt aError)
    {
        radioLog(QString("sink: OpenComplete %1").arg(aError));
        if (aError != KErrNone) { m_listener->sinkError(aError); return; }
        TRAPD(err, m_stream->SetDataTypeL(KMMFFourCCCodeMP3));
        radioLog(QString("sink: SetDataTypeL(MP3) %1").arg(err));
        if (err != KErrNone) { m_listener->sinkError(err); return; }
        // The MP3 decoder reads rate and channels from the frames; some phones
        // refuse these properties for compressed data. Not fatal.
        TRAP(err, m_stream->SetAudioPropertiesL(rateEnum(m_rate),
                 m_channels == 1 ? TMdaAudioDataSettings::EChannelsMono
                                 : TMdaAudioDataSettings::EChannelsStereo));
        radioLog(QString("sink: SetAudioPropertiesL %1").arg(err));
        m_open = true;
        setVolume(m_volume);
        if (!m_out) {
            TRAPD(e, m_out = CAudioOutput::NewL(*m_stream));
            radioLog(QString("sink: CAudioOutput %1").arg(e));
            if (e != KErrNone) m_out = 0;
        }
        route();
        pump();
    }
    void MaoscBufferCopied(TInt aError, const TDesC8 &)
    {
        if (aError != KErrNone || ++m_copied <= 3 || m_copied % 200 == 0)
            radioLog(QString("sink: BufferCopied #%1 err %2 queued %3").arg(m_copied).arg(aError).arg(m_pending));
        if (!m_flight.isEmpty()) {
            Flight *f = m_flight.takeFirst();
            m_pending -= f->data.size();
            delete f;
        }
        m_inFlight--;
        if (aError == KErrNone)
            pump();
    }
    void MaoscPlayComplete(TInt aError)
    {
        radioLog(QString("sink: PlayComplete %1").arg(aError));
        m_open = false;
        if (aError == KErrUnderflow) m_listener->sinkStarved();
        else if (aError != KErrNone && aError != KErrCancel) m_listener->sinkError(aError);
    }

private:
    void route()
    {
        if (!m_out) return;
        TRAPD(e, m_out->SetAudioOutputL(m_speaker ? CAudioOutput::EPublic : CAudioOutput::ENoPreference));
        radioLog(QString("sink: route %1 -> %2").arg(m_speaker ? "speaker" : "default").arg(e));
    }
    void pump()
    {
        // Keep a few buffers queued in the server. The stream keeps a pointer to
        // the descriptor itself, so data and descriptor live together on the
        // heap until MaoscBufferCopied().
        while (m_open && m_inFlight < 4 && !m_queue.isEmpty()) {
            Flight *f = new Flight(m_queue.takeFirst());
            m_flight.append(f);
            TRAPD(err, m_stream->WriteL(f->ptr));
            if (err != KErrNone) {
                m_pending -= f->data.size();
                m_flight.removeLast();
                delete f;
                radioLog(QString("sink: WriteL %1").arg(err));
                m_listener->sinkError(err);
                return;
            }
            m_inFlight++;
        }
    }

    Listener *m_listener;
    CMdaAudioOutputStream *m_stream;
    TMdaAudioDataSettings m_settings;
    bool m_open;
    int m_inFlight;
    int m_pending;
    int m_volume, m_rate, m_channels;
    int m_copied;
    CAudioOutput *m_out;
    bool m_speaker;
    struct Flight {
        Flight(const QByteArray &d) : data(d), ptr(reinterpret_cast<const TUint8 *>(data.constData()), data.size()) {}
        QByteArray data;
        TPtrC8 ptr;
    };
    QList<QByteArray> m_queue;
    QList<Flight *> m_flight;
};

} // namespace

AudioSink *AudioSink::create(Listener *l) { return new SymbianSink(l); }
