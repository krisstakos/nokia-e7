// FM transmitter through the HWRM FM Tx client (HWRMFmTxClient.dll, in ROM on
// the N8/E7/C7). The public SDK leaves it out; the interface comes from the
// open-sourced hwrm package (hwrmfmtxclient.h, EPL 1.0). Only the factory is
// exported (ordinal 1); everything else is a virtual call, so the class below
// must list the virtuals in exactly the original order.
//
// Needs MultimediaDD (and WriteUserData for RDS), so the .sis installs only on
// firmware with the install-server patch (Delight), or when signed accordingly.
#include "../fmtx.h"
#include <e32std.h>
#include <e32base.h>

namespace {

enum TFmTxState {
    EFmTxStateUnknown = 0, EFmTxStateOff = 1, EFmTxStateActive = 2, EFmTxStateInactive = 4,
    EFmTxStatePowerSaveInactivity = 8, EFmTxStatePowerSaveAccessory = 0x10, EFmTxStateScanning = 0x20
};
struct TFmTxFrequencyRange { TInt iMinFrequency; TInt iMaxFrequency; TInt iStepSize; };
struct TFmTxRdsData { TInt iPty; TBuf<8> iPtyn; TBool iMs; TInt iLanguageId; };
enum TRtPlusContentType { ERtPlusItemTitle = 1, ERtPlusItemArtist = 4 };
struct TRtPlusTag { TRtPlusContentType iContentType; TInt iStartMarker; TInt iEndMarker; };
typedef TFixedArray<TUint32, 10> TClearFrequencyArray;

class MHWRMFmTxObserver
{
public:
    virtual void FmTxStatusChanged(TFmTxState aState) = 0;
    virtual void FmTxFrequencyChanged(TInt aFrequency) = 0;
};

class CHWRMFmTx : public CBase
{
public:
    virtual void ReserveL(TBool aForceNoCCoeEnv) = 0;
    virtual void Release() = 0;
    virtual TFmTxState Status() const = 0;
    virtual void EnableL(TInt aFrequency = 0) = 0;
    virtual void DisableL() = 0;
    virtual TInt Frequency() const = 0;
    virtual void GetFrequencyRangeL(TFmTxFrequencyRange &aRange) const = 0;
    virtual void SetFrequencyL(TInt aFrequency) = 0;
    virtual void GetNextClearFrequencyL(TInt &aClearFrequency) = 0;
    virtual void GetNextClearFrequencyL(TClearFrequencyArray &aArray, TUint &aCount) = 0;
    virtual void GetNextClearFrequency(TRequestStatus &aStatus, TInt &aClearFrequency) = 0;
    virtual void GetNextClearFrequencyL(TRequestStatus &aStatus, TClearFrequencyArray &aArray, TUint &aCount) = 0;
    virtual void CancelGetNextClearFrequency() = 0;
    virtual void SetNextClearFrequencyL(TInt &aClearFrequency) = 0;
    virtual void SetNextClearFrequency(TRequestStatus &aStatus, TInt &aClearFrequency) = 0;
    virtual void CancelSetNextClearFrequency() = 0;
    virtual TBool IsAutoFrequencyEnabled() = 0;
    virtual void EnableAutoFrequencyL() = 0;
    virtual void DisableAutoFrequencyL() = 0;
    virtual void GetRdsData(TFmTxRdsData &aData) = 0;
    virtual void SetRdsPtyL(TInt aPty) = 0;
    virtual void SetRdsPtynL(TBuf<8> &aPtyn) = 0;
    virtual void SetRdsMsL(TBool aMusic) = 0;
    virtual void SetRdsLanguageIdL(TInt aLanguageId) = 0;
    virtual void ClearRdsData() = 0;
    virtual void SetRadiotextL(TDes &aText) = 0;
    virtual void SetRadiotextPlusL(TDes &aText, TRtPlusContentType aContentType) = 0;
    virtual void SetRadiotextPlusL(TDes &aText, TRtPlusTag aTag) = 0;
    virtual void SetRadiotextPlusL(TDes &aText, TRtPlusTag aTag1, TRtPlusTag aTag2) = 0;
    virtual void ClearRadiotextData() = 0;
};

typedef CHWRMFmTx *(*NewLFn)(MHWRMFmTxObserver *observer);

class SymbianTx : public FmTxBackend, public MHWRMFmTxObserver
{
public:
    SymbianTx(FmTx *t) : m_t(t), m_tx(0), m_scale(1)
    {
        if (m_lib.Load(_L("hwrmfmtxclient.dll")) != KErrNone) return;
        NewLFn newL = (NewLFn)m_lib.Lookup(1);
        if (!newL) return;
        TRAPD(err, m_tx = newL(this));
        if (err != KErrNone) { m_tx = 0; return; }
        TFmTxFrequencyRange r;
        TRAP(err, m_tx->GetFrequencyRangeL(r));
        if (err == KErrNone && r.iMaxFrequency > 0) {
            m_scale = r.iMaxFrequency > 10000000 ? 1000 : 1;      // Hz or kHz
            m_t->reportRange(r.iMinFrequency / m_scale, r.iMaxFrequency / m_scale,
                             r.iStepSize > 0 ? r.iStepSize / m_scale : 100);
        }
        m_t->reportState(m_tx->Status());
        if (m_tx->Frequency() > 0) m_t->reportFrequency(m_tx->Frequency() / m_scale);
    }
    ~SymbianTx() { delete m_tx; m_lib.Close(); }

    bool available() const { return m_tx != 0; }
    void enable(int khz)
    {
        TRAPD(err, m_tx->EnableL(khz * m_scale));
        if (err != KErrNone) m_t->reportError(message(err));
        else m_t->reportState(m_tx->Status());
    }
    void disable()
    {
        TRAPD(err, m_tx->DisableL());
        if (err != KErrNone) m_t->reportError(message(err));
    }
    void setFrequency(int khz)
    {
        TRAPD(err, m_tx->SetFrequencyL(khz * m_scale));
        if (err != KErrNone) m_t->reportError(message(err));
    }
    void findClear()
    {
        TInt f = 0;
        m_t->reportBusy(true);
        TRAPD(err, m_tx->SetNextClearFrequencyL(f));       // scans and switches to it
        m_t->reportBusy(false);
        if (err != KErrNone) m_t->reportError(message(err));
        else if (f > 0) m_t->reportFrequency(f / m_scale);
    }
    void setRadioText(const QString &text)
    {
        TBuf<64> buf;
        buf.Copy(reinterpret_cast<const TUint16 *>(text.left(64).utf16()), qMin(text.length(), 64));
        TRAPD(err, if (buf.Length()) m_tx->SetRadiotextL(buf); else m_tx->ClearRadiotextData());
        Q_UNUSED(err);       // RDS is a nice-to-have
    }

    void FmTxStatusChanged(TFmTxState aState) { m_t->reportState(aState); }
    void FmTxFrequencyChanged(TInt aFrequency) { m_t->reportFrequency(aFrequency / m_scale); }

private:
    static QString message(TInt err)
    {
        if (err == KErrPermissionDenied) return "No permission (needs MultimediaDD: install with Delight's patch)";
        if (err == KErrInUse) return "The FM radio is on: close it first";
        if (err == KErrNotReady) return "Unplug the headset or TV-out cable first";
        if (err == KErrArgument) return "That frequency isn't allowed";
        return QString("Transmitter error %1").arg(err);
    }
    FmTx *m_t;
    RLibrary m_lib;
    CHWRMFmTx *m_tx;
    int m_scale;
};

} // namespace

FmTxBackend *FmTxBackend::create(FmTx *owner) { return new SymbianTx(owner); }
