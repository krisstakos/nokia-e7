// Stream audio on Symbian: CMdaAudioOutputStream (DevSound underneath) fed
// from AudioOutput's ring buffer on the GUI thread, plus RemCon for the
// hardware volume keys.
#include "audiooutput.h"

#include <QMetaObject>
#include <QSettings>
#include <string.h>

#include <e32base.h>
#include <mda/common/audio.h>
#include <mdaaudiooutputstream.h>
#include <remconcoreapitarget.h>
#include <remconcoreapitargetobserver.h>
#include <remconinterfaceselector.h>

namespace {
const int KChunkMs = 20;      // one WriteL
const int KBuffers = 3;       // WriteL calls in flight
const int KPrebufferMs = 40;  // before (re)starting the stream
const int KMaxLatencyMs = 100;
const int KTrimToMs = 40;
}

class AudioOutputPrivate : public CBase, public MMdaAudioOutputStreamCallback, public MRemConCoreApiTargetObserver
{
public:
    enum State { Closed, Opening, Open };

    explicit AudioOutputPrivate(AudioOutput *q)
        : q(q), iStream(0), iState(Closed), iFailed(false), iChunkBytes(0),
          iRemSel(0), iRemTarget(0) {}
    ~AudioOutputPrivate() { Close(); CloseRemCon(); }

    void Start(int rate, int channels)
    {
        iFailed = false;
        iChunkBytes = rate * channels * 2 * KChunkMs / 1000;
        iFree.clear();
        iBufs.clear();
        for (int i = 0; i < KBuffers; ++i) {
            QByteArray b(iChunkBytes, 0);
            iBufs.append(b);
            iFree.append(i);
        }
        iPtrs.clear();
        for (int i = 0; i < KBuffers; ++i)
            iPtrs.append(TPtrC8());
        OpenRemCon();
    }

    void Close()
    {
        if (iStream) {
            iStream->Stop();
            delete iStream;
            iStream = 0;
        }
        iState = Closed;
        iFree.clear();
        for (int i = 0; i < iBufs.size(); ++i)
            iFree.append(i);
    }

    void Stop() { Close(); CloseRemCon(); }

    // GUI thread: open the stream once enough audio is waiting, then keep
    // KBuffers writes queued.
    void Pump()
    {
        if (iFailed || iChunkBytes == 0)
            return;
        const int chunkSamples = iChunkBytes / 2;
        if (iState == Closed) {
            if (q->buffered() >= q->m_rate * q->m_channels * KPrebufferMs / 1000)
                OpenStream();
            return;
        }
        if (iState != Open)
            return;
        while (!iFree.isEmpty() && q->buffered() >= chunkSamples) {
            int i = iFree.takeFirst();
            q->read(reinterpret_cast<qint16 *>(iBufs[i].data()), chunkSamples);
            iPtrs[i].Set(reinterpret_cast<const TUint8 *>(iBufs[i].constData()), iChunkBytes);
            TRAPD(err, iStream->WriteL(iPtrs[i]));
            if (err != KErrNone) {
                iFree.prepend(i);
                emit q->log(QString("audio: WriteL failed (%1)").arg(err));
                break;
            }
        }
    }

    void ApplyVolume()
    {
        if (iStream && iState == Open)
            iStream->SetVolume(iStream->MaxVolume() * q->m_volume / 100);
    }

    // MMdaAudioOutputStreamCallback
    void MaoscOpenComplete(TInt aError)
    {
        if (aError != KErrNone) {
            emit q->log(QString("audio: open failed (%1), playing without sound").arg(aError));
            iFailed = true;
            Close();
            return;
        }
        TInt rate = q->m_rate == 44100 ? TMdaAudioDataSettings::ESampleRate44100Hz
                                       : TMdaAudioDataSettings::ESampleRate48000Hz;
        TInt ch = q->m_channels == 1 ? TMdaAudioDataSettings::EChannelsMono
                                     : TMdaAudioDataSettings::EChannelsStereo;
        TRAPD(err, iStream->SetAudioPropertiesL(rate, ch));
        if (err != KErrNone) {
            emit q->log(QString("audio: %1 Hz / %2 ch not supported (%3)").arg(q->m_rate).arg(q->m_channels).arg(err));
            iFailed = true;
            Close();
            return;
        }
        iStream->SetPriority(EMdaPriorityMax, EMdaPriorityPreferenceTime);
        iState = Open;
        ApplyVolume();
        if (!iLoggedOpen) {
            emit q->log(QString("audio: playing %1 Hz, %2 ch, max volume %3")
                            .arg(q->m_rate).arg(q->m_channels).arg(iStream->MaxVolume()));
            iLoggedOpen = true;
        }
        Pump();
    }

    void MaoscBufferCopied(TInt aError, const TDesC8 &aBuffer)
    {
        for (int i = 0; i < iBufs.size(); ++i) {
            if (aBuffer.Ptr() == reinterpret_cast<const TUint8 *>(iBufs[i].constData())) {
                if (!iFree.contains(i))
                    iFree.append(i);
                break;
            }
        }
        if (aError == KErrNone && iState == Open)
            Pump();
    }

    void MaoscPlayComplete(TInt aError)
    {
        // KErrUnderflow: we ran dry (network hiccup). KErrInUse/KErrDied:
        // another client (a call, an alarm) took the audio. Either way the
        // stream is gone; it reopens when audio is buffered again.
        bool wasOpen = iState == Open;
        if (iStream) {
            delete iStream;
            iStream = 0;
        }
        iState = Closed;
        iFree.clear();
        for (int i = 0; i < iBufs.size(); ++i)
            iFree.append(i);
        if (!wasOpen)
            return;
        if (aError == KErrUnderflow)
            q->m_underruns++;
        else if (aError != KErrNone && aError != KErrCancel)
            emit q->log(QString("audio: stream stopped (%1)").arg(aError));
    }

    // MRemConCoreApiTargetObserver: side volume keys
    void MrccatoCommand(TRemConCoreApiOperationId aOperationId, TRemConCoreApiButtonAction aButtonAct)
    {
        if (aButtonAct == ERemConCoreApiButtonRelease)
            return;
        if (aOperationId == ERemConCoreApiVolumeUp)
            q->setVolume(q->m_volume + 10);
        else if (aOperationId == ERemConCoreApiVolumeDown)
            q->setVolume(q->m_volume - 10);
    }

private:
    void OpenStream()
    {
        if (!iStream) {
            TRAPD(err, iStream = CMdaAudioOutputStream::NewL(*this, EMdaPriorityMax, EMdaPriorityPreferenceTime));
            if (err != KErrNone) {
                emit q->log(QString("audio: no output stream (%1), playing without sound").arg(err));
                iFailed = true;
                return;
            }
        }
        iSettings.Query();
        iSettings.iSampleRate = q->m_rate == 44100 ? TMdaAudioDataSettings::ESampleRate44100Hz
                                                   : TMdaAudioDataSettings::ESampleRate48000Hz;
        iSettings.iChannels = q->m_channels == 1 ? TMdaAudioDataSettings::EChannelsMono
                                                 : TMdaAudioDataSettings::EChannelsStereo;
        iSettings.iFlags = TMdaAudioDataSettings::ENoNetworkRouting;
        iSettings.iVolume = 0;
        iState = Opening;
        iStream->Open(&iSettings);
    }

    void OpenRemCon()
    {
        if (iRemSel)
            return;
        TRAPD(err, {
            iRemSel = CRemConInterfaceSelector::NewL();
            iRemTarget = CRemConCoreApiTarget::NewL(*iRemSel, *this);
            iRemSel->OpenTargetL();
        });
        if (err != KErrNone) {
            emit q->log(QString("audio: volume keys unavailable (%1)").arg(err));
            CloseRemCon();
        }
    }

    void CloseRemCon()
    {
        delete iRemSel;     // owns iRemTarget
        iRemSel = 0;
        iRemTarget = 0;
    }

    AudioOutput *q;
    CMdaAudioOutputStream *iStream;
    TMdaAudioDataSettings iSettings;
    State iState;
    bool iFailed;
    bool iLoggedOpen;
    int iChunkBytes;
    QList<QByteArray> iBufs;
    QList<TPtrC8> iPtrs;        // WriteL keeps a reference to the descriptor
    QList<int> iFree;
    CRemConInterfaceSelector *iRemSel;
    CRemConCoreApiTarget *iRemTarget;

    friend class AudioOutput;
};

// ---- AudioOutput ----------------------------------------------------------------

AudioOutput::AudioOutput(QObject *parent)
    : QObject(parent), m_head(0), m_count(0), m_rate(48000), m_channels(2), m_running(false),
      m_pumpQueued(0), m_volume(QSettings().value("audio/volume", 70).toInt()),
      m_underruns(0), m_dropped(0), d(new AudioOutputPrivate(this))
{
    d->iLoggedOpen = false;
}

AudioOutput::~AudioOutput()
{
    delete d;
}

bool AudioOutput::start(int sampleRate, int channels)
{
    stop();
    if (sampleRate != 48000 && sampleRate != 44100)
        return false;
    {
        QMutexLocker l(&m_lock);
        m_rate = sampleRate;
        m_channels = channels;
        m_ring.resize(sampleRate * channels / 2);   // 500 ms
        m_head = m_count = 0;
        m_running = true;
    }
    m_underruns = m_dropped = 0;
    d->iLoggedOpen = false;
    d->Start(sampleRate, channels);
    return true;
}

void AudioOutput::stop()
{
    {
        QMutexLocker l(&m_lock);
        m_running = false;
        m_head = m_count = 0;
    }
    d->Stop();
    if (m_underruns || m_dropped)
        emit log(QString("audio: %1 underruns, %2 ms dropped to catch up")
                     .arg(m_underruns).arg(m_dropped * 1000 / (m_rate * m_channels)));
    m_underruns = m_dropped = 0;
}

void AudioOutput::setVolume(int percent)
{
    percent = qBound(0, percent, 100);
    if (percent == m_volume)
        return;
    m_volume = percent;
    QSettings().setValue("audio/volume", percent);
    d->ApplyVolume();
    emit volumeChanged(percent);
}

void AudioOutput::push(const qint16 *pcm, int frames)
{
    int n = frames * m_channels;
    {
        QMutexLocker l(&m_lock);
        if (!m_running || m_ring.isEmpty())
            return;
        int cap = m_ring.size();
        // Too far behind: drop the oldest audio so sound stays in sync.
        int maxSamples = m_rate * m_channels * KMaxLatencyMs / 1000;
        if (m_count + n > maxSamples) {
            int keep = m_rate * m_channels * KTrimToMs / 1000;
            int drop = m_count - keep;
            if (drop > 0) {
                drop -= drop % m_channels;
                m_head = (m_head + drop) % cap;
                m_count -= drop;
                m_dropped += drop;
            }
        }
        if (n > cap - m_count)
            n = cap - m_count;
        int tail = (m_head + m_count) % cap;
        int first = qMin(n, cap - tail);
        memcpy(m_ring.data() + tail, pcm, first * sizeof(qint16));
        if (n > first)
            memcpy(m_ring.data(), pcm + first, (n - first) * sizeof(qint16));
        m_count += n;
    }
    if (m_pumpQueued.testAndSetOrdered(0, 1))
        QMetaObject::invokeMethod(this, "pump", Qt::QueuedConnection);
}

int AudioOutput::buffered() const
{
    QMutexLocker l(&m_lock);
    return m_count;
}

int AudioOutput::read(qint16 *dst, int samples)
{
    QMutexLocker l(&m_lock);
    int cap = m_ring.size();
    int n = qMin(samples, m_count);
    int first = qMin(n, cap - m_head);
    memcpy(dst, m_ring.constData() + m_head, first * sizeof(qint16));
    if (n > first)
        memcpy(dst + first, m_ring.constData(), (n - first) * sizeof(qint16));
    m_head = (m_head + n) % cap;
    m_count -= n;
    if (n < samples)
        memset(dst + n, 0, (samples - n) * sizeof(qint16));
    return n;
}

void AudioOutput::clearRing()
{
    QMutexLocker l(&m_lock);
    m_head = m_count = 0;
}

void AudioOutput::pump()
{
    m_pumpQueued = 0;
    if (m_running)
        d->Pump();
}
