// FM receiver through the phone's Radio Utility (Radio_Utility.dll, in ROM on
// every Symbian^3/Anna/Belle phone with FM). The SDK has no headers or import
// library for it; the API comes from the open-sourced mmmw package
// (mmmw_plat/radio_utilities_api, EPL 1.0) and the export ordinals from
// mmserv/radioutility/radio_utility/EABI/Radio_UtilityU.DEF. The DLL is loaded
// at run time, so the app still starts on a phone without it.
#include "../fmtuner.h"
#include "../radiolog.h"
#include <e32std.h>
#include <e32base.h>

namespace {

// ---- API copied from the open-sourced headers (order of virtuals matters) ------------
enum TPlayerState { ERadioPlayerIdle, ERadioPlayerPlaying };
enum TFmRadioFrequencyRange { EFmRangeEuroAmerica = 0x01, EFmRangeJapan = 0x02 };
typedef TInt TRdsProgrammeType;
enum TRdsRTplusClass { ERTplusItemDummy = 0 };
typedef TBuf16<8> TRdsPSName;
typedef TBuf16<64> TRdsRadioText;
struct TRdsData { TUint32 iRdsFunctions, iAdditionalFunctions1, iAdditionalFunctions2; };
const TUint32 KRdsAll = 0x001 | 0x002 | 0x004 | 0x008 | 0x020 | 0x080;   // TRdsData::KAllRdsData

const TInt KFmRadioErrAntennaNotConnected = -12056;

class MRadioFmTunerObserver
{
public:
    virtual void MrftoRequestTunerControlComplete(TInt aError) = 0;
    virtual void MrftoSetFrequencyRangeComplete(TInt aError) = 0;
    virtual void MrftoSetFrequencyComplete(TInt aError) = 0;
    virtual void MrftoStationSeekComplete(TInt aError, TInt aFrequency) = 0;
    virtual void MrftoFmTransmitterStatusChange(TBool aActive) = 0;
    virtual void MrftoAntennaStatusChange(TBool aAttached) = 0;
    virtual void MrftoOfflineModeStatusChange(TBool aOfflineMode) = 0;
    virtual void MrftoFrequencyRangeChange(TFmRadioFrequencyRange aNewRange) = 0;
    virtual void MrftoFrequencyChange(TInt aNewFrequency) = 0;
    virtual void MrftoForcedMonoChange(TBool aForcedMono) = 0;
    virtual void MrftoSquelchChange(TBool aSquelch) = 0;
};
class MRadioPlayerObserver
{
public:
    virtual void MrpoStateChange(TPlayerState aState, TInt aError) = 0;
    virtual void MrpoVolumeChange(TInt aVolume) = 0;
    virtual void MrpoMuteChange(TBool aMute) = 0;
    virtual void MrpoBalanceChange(TInt aLeftPercentage, TInt aRightPercentage) = 0;
};
class MRadioRdsObserver
{
public:
    virtual void MrroStationSeekByPTYComplete(TInt aError, TInt aFrequency) = 0;
    virtual void MrroStationSeekByTAComplete(TInt aError, TInt aFrequency) = 0;
    virtual void MrroStationSeekByTPComplete(TInt aError, TInt aFrequency) = 0;
    virtual void MrroGetFreqByPTYComplete(TInt aError, RArray<TInt> &aFreqList) = 0;
    virtual void MrroGetFreqByTAComplete(TInt aError, RArray<TInt> &aFreqList) = 0;
    virtual void MrroGetPSByPTYComplete(TInt aError, RArray<TRdsPSName> &aPsList) = 0;
    virtual void MrroGetPSByTAComplete(TInt aError, RArray<TRdsPSName> &aPsList) = 0;
    virtual void MrroRdsDataPI(TInt aPi) = 0;
    virtual void MrroRdsDataPTY(TRdsProgrammeType aPty) = 0;
    virtual void MrroRdsDataPS(TRdsPSName &aPs) = 0;
    virtual void MrroRdsDataRT(TRdsRadioText &aRt) = 0;
    virtual void MrroRdsDataCT(TDateTime &aCt) = 0;
    virtual void MrroRdsDataTA(TBool aTaOn) = 0;
    virtual void MrroRdsDataRTplus(TRdsRTplusClass aRtPlusClass, TRdsRadioText &aRtPlusData) = 0;
    virtual void MrroRdsSearchBeginAF() = 0;
    virtual void MrroRdsSearchEndAF(TInt aError, TInt aFrequency) = 0;
    virtual void MrroRdsStationChangeTA(TInt aFrequency) = 0;
    virtual void MrroRdsEventAutomaticSwitchingChange(TBool aAuto) = 0;
    virtual void MrroRdsEventAutomaticTrafficAnnouncement(TBool aAuto) = 0;
    virtual void MrroRdsEventSignalChange(TBool aSignal) = 0;
};

}   // namespace
#include "audiorouting.h"
namespace {

// CRadioPlayerUtility::CustomInterface(TUid), reached through its export: an adapter
// that CAudioOutput can talk to.
typedef TAny *(*CustomIfFn)(void *self, TUid uid);
class PlayerCustomInterface : public MCustomInterface
{
public:
    PlayerCustomInterface() : m_player(0), m_fn(0) {}
    TAny *CustomInterface(TUid aInterfaceId) { return m_player && m_fn ? m_fn(m_player, aInterfaceId) : 0; }
    void *m_player;
    CustomIfFn m_fn;
};

// ---- exports by ordinal ----------------------------------------------------------------
// Member functions are called as free functions with `this` first (ARM EABI);
// references are pointers.
enum {
    OrdRdsUtilityL = 5, OrdPlayerUtilityL = 6, OrdTunerUtilityL = 7, OrdUtilNewL = 8, OrdUtilD0 = 9,
    OrdRdsClose = 38, OrdRdsNotify = 28,
    OrdPlayerMute = 43, OrdPlayerPlay = 44, OrdPlayerStop = 45, OrdPlayerClose = 46, OrdPlayerSetVolume = 48,
    OrdPlayerGetMaxVolume = 72,
    OrdTunerSeek = 53, OrdTunerSetFreq = 54, OrdTunerCancelSeek = 56, OrdTunerSetRange = 57,
    OrdTunerRequest = 60, OrdTunerOffline = 62, OrdTunerClose = 63,
    OrdTunerGetFreq = 75, OrdTunerStereo = 76, OrdTunerSignal = 78, OrdTunerMaxSignal = 79
};
typedef void *(*NewLFn)(TInt primary);
typedef void (*VoidFn)(void *self);
typedef void *(*GetUtilFn)(void *self, void *observer);
typedef void (*IntArgFn)(void *self, TInt v);
typedef TInt (*IntArgRetFn)(void *self, TInt v);
typedef TInt (*GetIntFn)(void *self, TInt &v);
typedef TInt (*NotifyFn)(void *self, TRdsData data);

QString toQ(const TDesC16 &d) { return QString::fromUtf16(d.Ptr(), d.Length()).trimmed(); }

class SymbianFm : public FmBackend, public MRadioFmTunerObserver, public MRadioPlayerObserver, public MRadioRdsObserver
{
public:
    SymbianFm(FmTuner *t) : m_t(t), m_loaded(false), m_util(0), m_tuner(0), m_player(0), m_rds(0),
                            m_khz(87500), m_volume(70), m_hasControl(false), m_wantOn(false),
                            m_noAntenna(false), m_speaker(false), m_speakerChecked(false), m_playing(false), m_audioOut(0)
    {
        const TInt le = m_lib.Load(_L("radio_utility.dll"));
        radioLog(QString("fm: load radio_utility.dll %1").arg(le));
        if (le != KErrNone) return;
        m_loaded = true;
        for (int i = 0; i < 100; i++) m_fn[i] = 0;
        const int ords[] = { 5, 6, 7, 8, 9, 28, 38, 43, 44, 45, 46, 48, 53, 54, 56, 57, 60, 62, 63, 72, 75, 76, 78, 79 };
        for (unsigned i = 0; i < sizeof(ords) / sizeof(ords[0]); i++) {
            m_fn[ords[i]] = m_lib.Lookup(ords[i]);
            if (!m_fn[ords[i]]) { m_loaded = false; radioLog(QString("fm: ordinal %1 missing").arg(ords[i])); }
        }
        // CustomInterface has no known ordinal; it sits just before Mute (43) in the
        // name-sorted .def. Candidates are checked against the player's vtable later.
        for (int o = 39; o <= 42; o++) m_fn[o] = m_lib.Lookup(o);
    }
    ~SymbianFm() { shutdown(); m_lib.Close(); }

    bool available() const { return m_loaded; }

    void start(int khz)
    {
        m_khz = khz;
        m_wantOn = true;
        if (!m_util && !create()) { radioLog("fm: create failed"); m_t->reportStarted(KErrNotSupported); return; }
        radioLog(QString("fm: start %1 kHz, util %2 tuner %3 player %4 rds %5 control %6").arg(khz)
                 .arg(m_util != 0).arg(m_tuner != 0).arg(m_player != 0).arg(m_rds != 0).arg(m_hasControl));
        if (m_hasControl) { tuneNow(); return; }
        requestControl();
    }
    void stop()
    {
        m_wantOn = false;
        if (m_player) ((VoidFn)m_fn[OrdPlayerStop])(m_player);
        shutdown();
    }
    void tune(int khz) { m_khz = khz; if (m_hasControl) ((IntArgFn)m_fn[OrdTunerSetFreq])(m_tuner, khz * 1000); }
    void seek(bool up) { if (m_hasControl) ((IntArgFn)m_fn[OrdTunerSeek])(m_tuner, up ? ETrue : EFalse); }
    void setVolume(int percent)
    {
        m_volume = percent;
        if (!m_player) return;
        TInt max = 0;
        ((GetIntFn)m_fn[OrdPlayerGetMaxVolume])(m_player, max);
        ((IntArgRetFn)m_fn[OrdPlayerSetVolume])(m_player, max * percent / 100);
    }
    bool speakerAvailable() const { return m_audioOut != 0; }
    void setSpeaker(bool on) { m_speaker = on; route(); }
    void poll()
    {
        if (!m_tuner || !m_hasControl) return;
        TInt s = 0, max = 0, stereo = 0;
        ((GetIntFn)m_fn[OrdTunerSignal])(m_tuner, s);
        ((GetIntFn)m_fn[OrdTunerMaxSignal])(m_tuner, max);
        ((GetIntFn)m_fn[OrdTunerStereo])(m_tuner, stereo);
        m_t->reportSignal(max > 0 ? qreal(s) / max : 0, stereo);
    }

    // MRadioFmTunerObserver
    void MrftoRequestTunerControlComplete(TInt aError)
    {
        radioLog(QString("fm: RequestTunerControlComplete %1").arg(aError));
        if (aError == KFmRadioErrAntennaNotConnected) {
            // No headset = no antenna. Try anyway: the receiver may still hear strong
            // stations, and the sound has to come out of the loudspeaker.
            m_noAntenna = true;
            m_t->reportAntenna(false);
        } else if (aError != KErrNone) {
            m_t->reportStarted(aError);
            shutdown();
            return;
        } else {
            m_noAntenna = false;
        }
        m_hasControl = true;
        radioLog("fm: setting range");
        ((IntArgFn)m_fn[OrdTunerSetRange])(m_tuner, EFmRangeEuroAmerica);   // -> SetFrequencyRangeComplete
    }
    void MrftoSetFrequencyRangeComplete(TInt aError) { radioLog(QString("fm: SetFrequencyRangeComplete %1").arg(aError)); tuneNow(); }
    void MrftoSetFrequencyComplete(TInt aError)
    {
        radioLog(QString("fm: SetFrequencyComplete %1 (want %2, playing %3)").arg(aError).arg(m_wantOn).arg(m_playing));
        if (aError == KErrNone && m_player && m_wantOn) {
            ((VoidFn)m_fn[OrdPlayerPlay])(m_player);
            setVolume(m_volume);
        } else if (aError != KErrNone && m_wantOn && !m_playing) {
            m_t->reportStarted(m_noAntenna ? KFmRadioErrAntennaNotConnected : aError);
        }
    }
    void MrftoStationSeekComplete(TInt aError, TInt aFrequency) { radioLog(QString("fm: SeekComplete %1 %2").arg(aError).arg(aFrequency)); m_t->reportSeekDone(aError, aFrequency / 1000); }
    void MrftoFmTransmitterStatusChange(TBool aActive) { if (aActive) m_t->reportStopped("The FM transmitter took over"); }
    void MrftoAntennaStatusChange(TBool aAttached)
    {
        radioLog(QString("fm: antenna %1").arg(aAttached));
        m_t->reportAntenna(aAttached);
        if (aAttached && m_wantOn && m_tuner && (!m_hasControl || m_noAntenna)) {
            m_noAntenna = false;           // now ask for the tuner properly, with an antenna
            requestControl();
        } else if (!aAttached) {
            m_noAntenna = true;
            route();                       // nothing to play into but the loudspeaker
        }
    }
    void MrftoOfflineModeStatusChange(TBool a) { radioLog(QString("fm: offline status %1").arg(a)); }
    void MrftoFrequencyRangeChange(TFmRadioFrequencyRange) {}
    void MrftoFrequencyChange(TInt aNewFrequency) { m_khz = aNewFrequency / 1000; m_t->reportFrequency(m_khz); m_ps.Zero(); m_rt.Zero(); m_t->reportRds(QString(), QString()); }
    void MrftoForcedMonoChange(TBool) {}
    void MrftoSquelchChange(TBool) {}

    // MRadioPlayerObserver
    void MrpoStateChange(TPlayerState aState, TInt aError)
    {
        radioLog(QString("fm: player state %1 err %2").arg(int(aState)).arg(aError));
        m_playing = aState == ERadioPlayerPlaying;
        if (aState == ERadioPlayerPlaying) {
            if (!m_speakerChecked) { m_speakerChecked = true; makeAudioOutput(); }
            route();
            if (m_rds) {
                TRdsData d; d.iRdsFunctions = KRdsAll; d.iAdditionalFunctions1 = 0; d.iAdditionalFunctions2 = 0;
                ((NotifyFn)m_fn[OrdRdsNotify])(m_rds, d);
            }
            m_t->reportStarted(KErrNone);
        } else if (aError != KErrNone) {
            if (m_noAntenna) m_t->reportStarted(KFmRadioErrAntennaNotConnected);
            else m_t->reportStopped(QString("Radio stopped (%1)").arg(aError));
        }
    }
    void MrpoVolumeChange(TInt) {}
    void MrpoMuteChange(TBool) {}
    void MrpoBalanceChange(TInt, TInt) {}

    // MRadioRdsObserver: station name (PS) and radio text (RT) are all we show.
    void MrroStationSeekByPTYComplete(TInt, TInt) {}
    void MrroStationSeekByTAComplete(TInt, TInt) {}
    void MrroStationSeekByTPComplete(TInt, TInt) {}
    void MrroGetFreqByPTYComplete(TInt, RArray<TInt> &) {}
    void MrroGetFreqByTAComplete(TInt, RArray<TInt> &) {}
    void MrroGetPSByPTYComplete(TInt, RArray<TRdsPSName> &) {}
    void MrroGetPSByTAComplete(TInt, RArray<TRdsPSName> &) {}
    void MrroRdsDataPI(TInt) {}
    void MrroRdsDataPTY(TRdsProgrammeType) {}
    void MrroRdsDataPS(TRdsPSName &aPs) { m_ps = aPs; m_t->reportRds(toQ(m_ps), toQ(m_rt)); }
    void MrroRdsDataRT(TRdsRadioText &aRt) { m_rt = aRt; m_t->reportRds(toQ(m_ps), toQ(m_rt)); }
    void MrroRdsDataCT(TDateTime &) {}
    void MrroRdsDataTA(TBool) {}
    void MrroRdsDataRTplus(TRdsRTplusClass, TRdsRadioText &) {}
    void MrroRdsSearchBeginAF() {}
    void MrroRdsSearchEndAF(TInt, TInt aFrequency) { if (aFrequency) MrftoFrequencyChange(aFrequency); }
    void MrroRdsStationChangeTA(TInt) {}
    void MrroRdsEventAutomaticSwitchingChange(TBool) {}
    void MrroRdsEventAutomaticTrafficAnnouncement(TBool) {}
    void MrroRdsEventSignalChange(TBool) {}

private:
    bool create()
    {
        TRAPD(err,
            m_util = ((NewLFn)m_fn[OrdUtilNewL])(ETrue);
            m_tuner = ((GetUtilFn)m_fn[OrdTunerUtilityL])(m_util, static_cast<MRadioFmTunerObserver *>(this));
            m_player = ((GetUtilFn)m_fn[OrdPlayerUtilityL])(m_util, static_cast<MRadioPlayerObserver *>(this));
        );
        if (err != KErrNone || !m_tuner || !m_player) { shutdown(); return false; }
        // RDS is optional.
        TRAP(err, m_rds = ((GetUtilFn)m_fn[OrdRdsUtilityL])(m_util, static_cast<MRadioRdsObserver *>(this)));
        if (err != KErrNone) m_rds = 0;
        return true;
    }
    // The player's CustomInterface is a virtual function, so it is listed in the
    // player's vtable; of the candidate exports, the one found there is it.
    void makeAudioOutput()
    {
        if (m_audioOut || !m_player) return;
        const TUint32 *vt = *(const TUint32 *const *)m_player;
        CustomIfFn fn = 0;
        for (int o = 39; o <= 42 && !fn; o++) {
            const TUint32 a = TUint32(m_fn[o]) & ~1u;
            if (!a) continue;
            for (int i = 0; i < 16; i++)
                if ((vt[i] & ~1u) == a) { fn = (CustomIfFn)m_fn[o]; break; }
        }
        radioLog(QString("fm: CustomInterface %1").arg(fn ? "found" : "not found"));
        if (!fn) return;
        m_ci.m_player = m_player;
        m_ci.m_fn = fn;
        CAudioOutput *out = 0;
        TRAPD(err, out = CAudioOutput::NewL(m_ci));
        radioLog(QString("fm: CAudioOutput %1").arg(err));
        if (err == KErrNone && out) { m_audioOut = out; m_t->reportSpeakerAvailable(); }
    }
    void route()
    {
        if (!m_audioOut) return;
        const bool speaker = m_speaker || m_noAntenna;
        TRAPD(err, m_audioOut->SetAudioOutputL(speaker ? CAudioOutput::EPublic : CAudioOutput::EPrivate));
        radioLog(QString("fm: route %1 -> %2").arg(speaker ? "speaker" : "headset").arg(err));
    }
    // The radio service refuses the tuner in the Offline profile (-12058) unless the
    // client allowed offline use first; FM receiving sends nothing, so allow it.
    void requestControl()
    {
        const TInt off = ((IntArgRetFn)m_fn[OrdTunerOffline])(m_tuner, ETrue);
        radioLog(QString("fm: allow offline -> %1; RequestTunerControl").arg(off));
        ((VoidFn)m_fn[OrdTunerRequest])(m_tuner);          // -> MrftoRequestTunerControlComplete
    }
    void tuneNow() { radioLog(QString("fm: SetFrequency %1").arg(m_khz)); ((IntArgFn)m_fn[OrdTunerSetFreq])(m_tuner, m_khz * 1000); }   // -> SetFrequencyComplete
    void shutdown()
    {
        delete m_audioOut;
        m_audioOut = 0;
        m_speakerChecked = false;
        m_playing = false;
        if (m_rds) ((VoidFn)m_fn[OrdRdsClose])(m_rds);
        if (m_player) ((VoidFn)m_fn[OrdPlayerClose])(m_player);
        if (m_tuner) ((VoidFn)m_fn[OrdTunerClose])(m_tuner);
        if (m_util) ((VoidFn)m_fn[OrdUtilD0])(m_util);          // deleting destructor
        m_util = m_tuner = m_player = m_rds = 0;
        m_hasControl = false;
    }

    FmTuner *m_t;
    RLibrary m_lib;
    bool m_loaded;
    TLibraryFunction m_fn[100];
    void *m_util, *m_tuner, *m_player, *m_rds;
    int m_khz, m_volume;
    bool m_hasControl, m_wantOn;
    bool m_noAntenna, m_speaker, m_speakerChecked, m_playing;
    CAudioOutput *m_audioOut;
    PlayerCustomInterface m_ci;
    TRdsPSName m_ps;
    TRdsRadioText m_rt;
};

} // namespace

FmBackend *FmBackend::create(FmTuner *owner) { return new SymbianFm(owner); }
