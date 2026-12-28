// secuistyle.dll: full-screen restyle of the lock code query (SecUi CCodeQueryDialog).
//
// SecUi.dll (patched, see patch_secui.py) calls ordinal 1 at the end of
// CCodeQueryDialog::PreLayoutDynInitL and ordinal 2 at the start of its destructor.
// SCPClient.dll (patched, see patch_scpclient.py) calls ordinal 3 at the end of
// CSCPQueryDialog::PreLayoutDynInitL and ordinal 2 at the start of its destructor.
// autolock.exe (patched, see patch_autolock.py) calls ordinal 4 once at startup: device lock
// when the keys get locked (see SecUiStyleAutolockHook at the end).
// We put a full-screen window above the stock dialog in the same window group, take
// its keys and taps, and on OK write the typed code into the dialog's own editor and
// call TryExitL(EAknSoftkeyOk). The phone checks the code exactly as before; only the
// look changes. Any failure leaves the stock dialog visible and working.
//
// Kill switch: E:\secuistyle.off or C:\data\secuistyle.off (any content) -> stock dialog.
// E:\secuistyle.nokeylock or C:\data\secuistyle.nokeylock -> locking the keys does not lock the phone.
// Settings: Z:\resource\secuistyle.ini (written by the ROFS editor), one line
//   clock=sans | title | digi | off   (font of the clock, or no clock and date at all)
//   wipe=off | dry | real   (duress PIN, wrong code limit, remote wipe, see "wipe" below; dry = only
//                            says what it would do, real = starts duresswipe.exe, which resets the phone)

#include <e32std.h>
#include <e32base.h>
#include <hal.h>
#include <f32file.h>
#include <w32std.h>
#include <coecntrl.h>
#include <coemain.h>
#include <coeaui.h>
#include <eikdialg.h>
#include <aknquerycontrol.h>
#include <eiklabel.h>
#include <aknquerydialog.h>
#include <aknmessagequerydialog.h>
#include <avkon.hrh>
#include <aknutils.h>
#include <AknsUtils.h>
#include <aknsconstants.h>
#include <fbs.h>
#include <bitdev.h>
#include <bitstd.h>
#include <gdi.h>
#include <centralrepository.h>
#include <imageconversion.h>
#include <touchfeedback.h>
#include <e32property.h>
#include <e32math.h>
#include <hash.h>
#include <aknglobalnote.h>
#include <avkon.rsg>
#include <aknradiobuttonsettingpage.h>
#include <badesca.h>
#include <secuistyle.rsg>

// Diagnostics are compiled out: LOG(...) expands to nothing (the arguments are not evaluated).
#define LOG(...) do { } while (0)


// Field offsets in CCodeQueryDialog, Belle Refresh 111.040.1511 SecUi.dll (from OkToExitL).
const TInt KOffMinLength = 0xdc;
const TInt KOffMaxLength = 0xe0;
const TInt KOffMode = 0xe4;          // 2 = ESecUiNone (cancelable query)
const TInt KModeCancelable = 2;
const TInt KLongestCode = 10;        // longest code SecUi asks; the message for remote locking is 5..20 letters

// Field offsets in CSCPQueryDialog, SCPClient.dll of the same firmware (from its constructor and
// PreLayoutDynInitL). It asks the lock code in Settings (change code, autolock settings).
const TInt KScpOffMinLength = 0xe4;
const TInt KScpOffMaxLength = 0xe8;
const TInt KScpOffButtons = 0x104;   // 0 = OK only, 1 = OK + Cancel, 2 = OK only + keys captured
const TInt KScpOffAlphaMode = 0x538; // 0 = numeric, 1 = alphanumeric, 2 = from the policy below
const TInt KScpOffPolicy = 0x540;    // policy value read in PreLayoutDynInitL: 0 = alphanumeric

// What the overlay needs to know about the query, read from whichever dialog called us.
struct TQuery
    {
    TInt iMin;
    TInt iMax;
    TBool iCancel;
    };
static TInt Field(const CEikDialog* aDlg, TInt aOff)
    { return *reinterpret_cast<const TInt*>(reinterpret_cast<const TUint8*>(aDlg) + aOff); }

// Personalisation settings, owned by the skin server (AknSkinServer 0x10207114). Which key holds the
// idle wallpaper path differs between releases: every string key that names an image file is tried.
const TUid KCRUidPersonalisation = { 0x101F876F };
const TUint32 KPslnLastKey = 0x20;

static TBool LooksLikeImage(const TDesC& aPath)
    {
    if (aPath.Length() < 6 || aPath[1] != ':') return EFalse;
    TBuf<5> ext; ext.Copy(aPath.Right(5)); ext.LowerCase();
    return ext.Right(4) == _L(".jpg") || ext == _L(".jpeg") || ext.Right(4) == _L(".png") ||
        ext.Right(4) == _L(".bmp") || ext.Right(4) == _L(".gif") || ext.Right(4) == _L(".mbm");
    }


// The idle wallpaper file (Belle Refresh: key 9), or KErrNotFound.
static TInt FindWallpaper(RFs& aFs, TDes& aPath)
    {
    aPath.Zero();
    CRepository* rep = NULL;
    TRAPD(err, rep = CRepository::NewL(KCRUidPersonalisation));
    if (err != KErrNone) return err;
    TFileName v;
    for (TUint32 k = 1; k <= KPslnLastKey && aPath.Length() == 0; ++k)
        {
        TEntry e;
        if (rep->Get(k, v) == KErrNone && LooksLikeImage(v) && aFs.Entry(v, e) == KErrNone)
            {
            aPath = v;
            LOG(aFs, _L8("wallpaper: cenrep key %x '%S'"), k, &v8);
            }
        }
    delete rep;
    return aPath.Length() ? KErrNone : KErrNotFound;
    }

// Cache of the processed (cropped, blurred, darkened) quarter-size background, so later queries
// skip the JPEG decode. C:\data is writable by every process that shows a code query.
_LIT(KCacheDir, "C:\\data\\secuistyle\\");
const TInt KCacheVersion = 2;     // bump when the processing changes

static void CacheNames(const TSize& aSmall, TFileName& aBmp, TFileName& aKey)
    {
    aBmp = KCacheDir; aBmp.AppendFormat(_L("bg_%dx%d.raw"), aSmall.iWidth, aSmall.iHeight);
    aKey = KCacheDir; aKey.AppendFormat(_L("bg_%dx%d.key"), aSmall.iWidth, aSmall.iHeight);
    }

static TInt CacheKey(RFs& aFs, const TDesC& aPath, TDes& aKey)
    {
    TEntry e;
    const TInt err = aFs.Entry(aPath, e);
    if (err != KErrNone) return err;
    aKey.Zero();
    aKey.AppendFormat(_L("%d|%d|%Ld|"), KCacheVersion, e.iSize, e.iModified.Int64());
    aKey.Append(aPath.Left(aKey.MaxLength() - aKey.Length()));
    return KErrNone;
    }

// The cached small background for this wallpaper, or NULL.
static CFbsBitmap* CacheLoad(RFs& aFs, const TDesC& aPath, const TSize& aSmall)
    {
    TFileName bmpName, keyName;
    CacheNames(aSmall, bmpName, keyName);
    TBuf<300> want, have;
    if (CacheKey(aFs, aPath, want) != KErrNone) return NULL;
    RFile f;
    TInt err = f.Open(aFs, keyName, EFileRead | EFileShareReadersOnly);
    if (err != KErrNone) { LOG(aFs, _L8("wallpaper: no cache (%d)"), err); return NULL; }
    TPtr8 raw(reinterpret_cast<TUint8*>(const_cast<TUint16*>(have.Ptr())), 0, have.MaxSize());
    const TInt rerr = f.Read(raw);
    f.Close();
    if (rerr != KErrNone) { LOG(aFs, _L8("wallpaper: cache key read %d"), rerr); return NULL; }
    have.SetLength(raw.Length() / 2);
    if (have != want)
        {
        LOG(aFs, _L8("wallpaper: cache is stale: '%S' != '%S'"), &h8, &w8);
        return NULL;
        }
    // Raw EColor16MU pixels, row by row (CFbsBitmap::Save/Load is not used: EKA2L1 cannot load it).
    CFbsBitmap* b = new CFbsBitmap;
    if (!b) return NULL;
    err = b->Create(aSmall, EColor16MU);
    if (err == KErrNone) err = f.Open(aFs, bmpName, EFileRead | EFileShareReadersOnly);
    if (err == KErrNone)
        {
        TInt size = 0;
        err = f.Size(size);
        const TInt row = aSmall.iWidth * 4;
        if (err == KErrNone && size != row * aSmall.iHeight) err = KErrCorrupt;
        b->BeginDataAccess();
        const TInt stride = CFbsBitmap::ScanLineLength(aSmall.iWidth, EColor16MU);
        TUint8* base = reinterpret_cast<TUint8*>(b->DataAddress());
        for (TInt y = 0; y < aSmall.iHeight && err == KErrNone; ++y)
            {
            TPtr8 line(base + y * stride, row);
            err = f.Read(line, row);
            if (err == KErrNone && line.Length() != row) err = KErrCorrupt;
            }
        b->EndDataAccess(EFalse);
        f.Close();
        }
    if (err != KErrNone) { LOG(aFs, _L8("wallpaper: cache pixels %d"), err); delete b; return NULL; }
    return b;
    }

static void CacheSave(RFs& aFs, const TDesC& aPath, CFbsBitmap& aSmall)
    {
    TFileName bmpName, keyName;
    CacheNames(aSmall.SizeInPixels(), bmpName, keyName);
    TBuf<300> key;
    if (CacheKey(aFs, aPath, key) != KErrNone) return;
    aFs.MkDirAll(KCacheDir);
    aFs.Delete(keyName);                       // no key while the bitmap is half written
    RFile f;
    TInt err = f.Replace(aFs, bmpName, EFileWrite);
    if (err == KErrNone)
        {
        const TSize sz = aSmall.SizeInPixels();
        const TInt stride = CFbsBitmap::ScanLineLength(sz.iWidth, EColor16MU);
        aSmall.BeginDataAccess();
        const TUint8* base = reinterpret_cast<const TUint8*>(aSmall.DataAddress());
        for (TInt y = 0; y < sz.iHeight && err == KErrNone; ++y)
            err = f.Write(TPtrC8(base + y * stride, sz.iWidth * 4));
        aSmall.EndDataAccess(ETrue);
        f.Close();
        }
    if (err == KErrNone) err = f.Replace(aFs, keyName, EFileWrite);
    if (err == KErrNone)
        {
        err = f.Write(TPtrC8(reinterpret_cast<const TUint8*>(key.Ptr()), key.Size()));
        f.Close();
        }
    LOG(aFs, _L8("wallpaper: cache saved, error %d"), err);
    }

const TInt KWrongWindowUs = 4000000; // a new query this soon after our submit = wrong code
const TInt KMaxCode = 32;

class COverlay;

// TryExitL is protected in the SDK header; this only re-exposes the exported function.
class CDialogAccess : public CEikDialog
    {
public:
    void DoTryExitL(TInt aButtonId) { TryExitL(aButtonId); }
    };
static void DialogTryExitL(CEikDialog* aDlg, TInt aButtonId)
    { static_cast<CDialogAccess*>(aDlg)->DoTryExitL(aButtonId); }

// The dialog is a CCodeQueryDialog (a CAknTextQueryDialog). Its OkToExitL
// refuses OK while the left softkey is hidden, and SetTextL does not send the
// editor event that would show it: send that event (virtual, so SecUi's own
// override runs) and make the softkey visible ourselves.
// The prompt ("Security code:", "PIN code:") is a CAknTextControl inside the query control;
// its component controls are the CEikLabel lines. Read it to show the same text.
class CQueryControlAccess : public CAknQueryControl
    {
public:
    CCoeControl* PromptControl() const { return reinterpret_cast<CCoeControl*>(iPrompt); }
    };
static void ReadPrompt(CEikDialog* aDlg, TDes& aOut)
    {
    aOut.Zero();
    CCoeControl* ctl = aDlg->ControlOrNull(EGeneralQuery);
    CCoeControl* p = ctl ? static_cast<CQueryControlAccess*>(static_cast<CAknQueryControl*>(ctl))->PromptControl() : NULL;
    if (!p) return;
    const TInt n = p->CountComponentControls();
    for (TInt i = 0; i < n && i < 4; ++i)
        {
        CEikLabel* l = static_cast<CEikLabel*>(p->ComponentControl(i));
        const TDesC* t = l ? l->Text() : NULL;
        if (!t || t->Length() == 0 || t->Length() > 200) continue;
        if (aOut.Length() && aOut.Length() < aOut.MaxLength()) aOut.Append(' ');
        aOut.Append(t->Left(aOut.MaxLength() - aOut.Length()));
        }
    aOut.TrimAll();
    while (aOut.Length() && aOut[aOut.Length() - 1] == ':') aOut.SetLength(aOut.Length() - 1);
    }

class CQueryAccess : public CAknQueryDialog
    {
public:
    CQueryAccess() : CAknQueryDialog(ENoTone) {}
    void ShowLeftSoftkey() { MakeLeftSoftkeyVisible(ETrue); }
    };
static void DialogTextChangedL(CEikDialog* aDlg, CAknQueryControl* aCtl)
    {
    CAknQueryDialog* q = static_cast<CAknQueryDialog*>(aDlg);
    static_cast<MAknQueryControlObserver*>(q)->HandleQueryEditorStateEventL(aCtl,
        MAknQueryControlObserver::EQueryControlEditorStateChanging,
        MAknQueryControlObserver::EEditorValueValid);
    static_cast<CQueryAccess*>(q)->ShowLeftSoftkey();
    }

// Per-thread state (no writable static data in a ROM DLL).
struct TState
    {
    CEikDialog* iDlg;
    COverlay* iOverlay;
    TUint32 iLastSubmit;   // User::NTickCount() at the last submit, 0 = none
    TInt iOptions;         // 1 + the page the right code opens (AskAndOpenL), 0 = none
    TBool iRight;          // the right code was typed, SecUiStyleGsSelect goes on
    TBuf<64> iLastPrompt;  // prompt of the query submitted then: only the same prompt again = wrong code
    };

static TState* State(TBool aCreate)
    {
    TState* s = static_cast<TState*>(Dll::Tls());
    if (!s && aCreate)
        {
        s = new TState;
        if (s)
            {
            s->iDlg = NULL; s->iOverlay = NULL; s->iLastSubmit = 0; s->iOptions = 0; s->iRight = EFalse; s->iLastPrompt.Zero();
            if (Dll::SetTls(s) != KErrNone) { delete s; s = NULL; }
            }
        }
    return s;
    }

// ---- wipe: settings --------------------------------------------------------------------
// Duress PIN, wrong code limit and the remote wipe message. Kept in our own repository (Z:\private\10202be9\E1A570C8.txt, put
// in ROFS1 by the editor): read needs ReadDeviceData, write needs WriteDeviceData. The duress PIN
// and the message are stored only as salted, iterated hashes.
const TUid KCRUidWipe = { 0xE1A570C8 };
const TUint32 KWipeHash = 1;       // hex, empty = no duress PIN
const TUint32 KWipeSalt = 2;       // hex
const TUint32 KWipeLimit = 3;      // wrong codes in a row that trigger, 0 = off
const TUint32 KWipeCount = 4;      // wrong codes so far
const TUint32 KWipeLast = 5;       // text: the last dry run
const TUint32 KWipeMsgHash = 6;    // hex, empty = remote wipe off
const TUint32 KWipeMsgSalt = 7;    // hex
const TInt KMsgMin = 8, KMsgMax = 20;   // rlock.exe looks at messages of up to 20 characters
const TInt KLimitMin = 3, KLimitMax = 20;
// Results of SCPServer's check that mean "wrong code" (SecUi treats the first two so).
const TInt KWrongPassword = -5040, KNegativePasswordCheck = -4166;
const TInt KFakeMin = 4, KFakeMax = 10;
const TInt KHashRounds = 3000;

enum TWipeMode { EWipeOff, EWipeDry, EWipeReal };
static TWipeMode WipeMode(RFs& aFs)
    {
    RFile f;
    if (f.Open(aFs, _L("Z:\\resource\\secuistyle.ini"), EFileRead | EFileShareReadersOnly) != KErrNone)
        return EWipeOff;
    TBuf8<128> b;
    f.Read(b);
    f.Close();
    return b.Find(_L8("wipe=real")) >= 0 ? EWipeReal : b.Find(_L8("wipe=dry")) >= 0 ? EWipeDry : EWipeOff;
    }

static void WipeHashL(const TDesC& aPin, const TDesC8& aSalt, TDes8& aHex)
    {
    TBuf8<KMaxCode> pin; pin.Copy(aPin.Left(KMaxCode));
    CSHA1* sha = CSHA1::NewL();
    TBuf8<20> h;
    for (TInt i = 0; i < KHashRounds; ++i)
        {
        sha->Reset();
        sha->Update(aSalt);
        sha->Update(h);
        h = sha->Final(pin).Left(20);
        }
    delete sha;
    aHex.Zero();
    for (TInt i = 0; i < h.Length(); ++i) aHex.AppendNumFixedWidth(h[i], EHex, 2);
    pin.FillZ();
    }

static TBool IsSecretL(CRepository& aRep, TUint32 aHashKey, TUint32 aSaltKey, const TDesC& aText)
    {
    TBuf8<40> want, salt, have;
    if (aRep.Get(aHashKey, want) != KErrNone || want.Length() != 40) return EFalse;
    if (aRep.Get(aSaltKey, salt) != KErrNone || aText.Length() < KFakeMin) return EFalse;
    WipeHashL(aText, salt, have);
    return have == want;
    }

static TInt SetSecretL(CRepository& aRep, TUint32 aHashKey, TUint32 aSaltKey, const TDesC& aText)
    {
    TBuf8<40> salt, hash;
    for (TInt i = 0; i < 4; ++i) salt.AppendNumFixedWidth(Math::Random(), EHex, 8);
    WipeHashL(aText, salt, hash);
    TInt err = aRep.Set(aHashKey, KNullDesC8);         // never an old hash with a new salt
    if (err == KErrNone) err = aRep.Set(aSaltKey, salt);
    if (err == KErrNone) err = aRep.Set(aHashKey, hash);
    return err;
    }

static TBool HasSecret(CRepository& aRep, TUint32 aHashKey)
    {
    TBuf8<40> h;
    return aRep.Get(aHashKey, h) == KErrNone && h.Length() == 40;
    }

// Capitals and extra spaces in the remote wipe message do not matter.
static void NormalizeMessage(const TDesC& aIn, TDes& aOut)
    {
    aOut = aIn.Left(aOut.MaxLength());
    for (TInt i = 0; i < aOut.Length(); ++i) if (TChar(aOut[i]).IsSpace()) aOut[i] = ' ';
    aOut.TrimAll();
    aOut.Fold();
    }

static TInt TickPeriodUs()
    {
    TInt p = 1000;
    HAL::Get(HALData::ENanoTickPeriod, p);
    return p;
    }

// ---------------------------------------------------------------------------------------

class CWallpaperLoader;

enum { EClockSans, EClockTitle, EClockDigi, EClockOff };

// Z:\resource\secuistyle.ini: "clock=<style>"; anything missing or unknown -> sans
static TInt ReadClockStyle(RFs& aFs)
    {
    RFile f;
    if (f.Open(aFs, _L("Z:\\resource\\secuistyle.ini"), EFileRead | EFileShareReadersOnly) != KErrNone)
        return EClockSans;
    TBuf8<128> b;
    f.Read(b);
    f.Close();
    const TInt at = b.Find(_L8("clock="));
    if (at < 0) return EClockSans;
    TPtrC8 v = b.Mid(at + 6);
    if (v.Left(3) == _L8("off")) return EClockOff;
    if (v.Left(5) == _L8("title")) return EClockTitle;
    if (v.Left(4) == _L8("digi")) return EClockDigi;
    return EClockSans;
    }

class COverlay : public CCoeControl
    {
public:
    static COverlay* NewL(CEikDialog* aDlg, const TQuery& aQuery, TBool aWrong);
    ~COverlay();
    void WallpaperDecoded(CFbsBitmap* aBmp);   // takes ownership, may be NULL
    const TDesC& Prompt() const { return iPrompt; }

private:
    COverlay(CEikDialog* aDlg, const TQuery& aQuery) : iDlg(aDlg), iQuery(aQuery), iPressed(-1) {}
    void ConstructL(TBool aWrong);

    // CCoeControl
    TKeyResponse OfferKeyEventL(const TKeyEvent& aKeyEvent, TEventCode aType);
    void HandlePointerEventL(const TPointerEvent& aEvent);
    void Draw(const TRect& aRect) const;
    void HandleResourceChange(TInt aType);

    void LayoutL();
    void MakeFontsL();
    void ReleaseFonts();
    void BuildBackgroundL();
    void ProcessSmall(CFbsBitmap& aSmall);
    void AddDigit(TChar aDigit);
    void Backspace();
    void SubmitL();
    void CancelL();
    void StartShake();
    TInt KeyAt(const TPoint& aPos) const;
    TPoint KeyCenter(TInt aKey) const;
    TInt MinLength() const;
    TInt MaxLength() const;
    TBool Cancelable() const;
    const TDesC& PromptText() const;

    static TInt Tick(TAny* aSelf);
    static TInt AnimTick(TAny* aSelf);
    static TInt Raise(TAny* aSelf);

    void DrawCentered(CWindowGc& aGc, const CFont* aFont, const TDesC& aText, TInt aCx, TInt aMidY, TRgb aColor) const;
    void DrawBackspace(CWindowGc& aGc, TPoint aC) const;
    void DrawCheck(CWindowGc& aGc, TPoint aC) const;

private:
    CEikDialog* iDlg;
    TQuery iQuery;
    TBuf<KMaxCode> iCode;
    TInt iPressed;            // key index under the finger, -1 = none
    TBool iWrong;             // "Wrong code" state
    TInt iShake;              // remaining shake frames
    TBool iOnStack;

    CPeriodic* iTicker;       // clock + orientation check
    CPeriodic* iAnim;         // shake
    CAsyncCallBack* iRaise;   // after the dialog has activated: take window order + pointer
    CWallpaperLoader* iLoader;

    CFbsBitmap* iDecoded;     // wallpaper from file (fallback when the skin has none)
    TFileName iWallPath;
      // that file, for the cache; empty = the skin's bitmap
    CFbsBitmap* iBg;          // screen-sized blurred + dimmed background

    TSize iSize;
    TReal iScale;
    TBool iLandscape;
    TPoint iClockC, iDateC, iPromptC, iDotsC, iCancelC;
    TPoint iPad;              // centre of key 4 ("5")
    TInt iCellW, iCellH;
    TInt iMinute;
    TInt iClock;              // EClockSans.. EClockOff, from secuistyle.ini
    TBuf<64> iPrompt;         // the dialog's own prompt, without the colon; empty = "Enter lock code"

    CFont* iFontClock;
    CFont* iFontDate;
    CFont* iFontPrompt;
    CFont* iFontKey;
    };

// Decodes the wallpaper file named in the personalisation settings.
class CWallpaperLoader : public CActive
    {
public:
    static CWallpaperLoader* NewL(COverlay& aOwner, RFs& aFs, const TDesC& aPath, const TSize& aWant)
        {
        CWallpaperLoader* self = new (ELeave) CWallpaperLoader(aOwner);
        CleanupStack::PushL(self);
        self->ConstructL(aFs, aPath, aWant);
        CleanupStack::Pop(self);
        return self;
        }
    ~CWallpaperLoader() { Cancel(); delete iDecoder; delete iBmp; }
private:
    CWallpaperLoader(COverlay& aOwner) : CActive(EPriorityStandard), iOwner(aOwner)
        { CActiveScheduler::Add(this); }
    void ConstructL(RFs& aFs, const TDesC& aPath, const TSize& aWant)
        {
        TRAPD(err, iDecoder = CImageDecoder::FileNewL(aFs, aPath, CImageDecoder::EOptionNone));
        if (err != KErrNone) { LOG(aFs, _L8("wallpaper: cannot open the image: error %d"), err); User::Leave(err); }
        const TSize full = iDecoder->FrameInfo(0).iOverallSizeInPixels;
        TInt f = iDecoder->ReductionFactor(full, aWant);
        TSize sz;
        if (f < 0 || iDecoder->ReducedSize(full, f, sz) != KErrNone) sz = full;
        iBmp = new (ELeave) CFbsBitmap;
        User::LeaveIfError(iBmp->Create(sz, EColor16MU));
        iDecoder->Convert(&iStatus, *iBmp, 0);
        SetActive();
        }
    void RunL()
        {
        LOG(CCoeEnv::Static()->FsSession(), _L8("wallpaper: decoded, status %d"), iStatus.Int());
        CFbsBitmap* bmp = NULL;
        if (iStatus.Int() == KErrNone) { bmp = iBmp; iBmp = NULL; }
        iOwner.WallpaperDecoded(bmp);   // may delete this
        }
    TInt RunError(TInt) { return KErrNone; }
    void DoCancel() { if (iDecoder) iDecoder->Cancel(); }
private:
    COverlay& iOwner;
    CImageDecoder* iDecoder;
    CFbsBitmap* iBmp;
    };

// ---------------------------------------------------------------------------------------

COverlay* COverlay::NewL(CEikDialog* aDlg, const TQuery& aQuery, TBool aWrong)
    {
    COverlay* self = new (ELeave) COverlay(aDlg, aQuery);
    CleanupStack::PushL(self);
    self->ConstructL(aWrong);
    CleanupStack::Pop(self);
    return self;
    }

void COverlay::ConstructL(TBool aWrong)
    {
    CreateWindowL();
    // The dialog fades every window behind it (the grey popup dimming); ours is one of them unless
    // it is marked non-fading. EKA2L1 does not fade, so this only shows on the phone.
    Window().SetNonFading(ETrue);
    Window().SetOrdinalPosition(0, ECoeWinPriorityAlwaysAtFront + 10);
    Window().SetPointerGrab(ETrue);
    iSize = iCoeEnv->ScreenDevice()->SizeInPixels();
    SetRect(TRect(iSize));
    iClock = ReadClockStyle(iCoeEnv->FsSession());
    ReadPrompt(iDlg, iPrompt);
    LayoutL();

    iCoeEnv->AppUi()->AddToStackL(this, ECoeStackPriorityEnvironmentFilter + 110);
    iOnStack = ETrue;

    iTicker = CPeriodic::NewL(CActive::EPriorityStandard);
    iTicker->Start(1000000, 1000000, TCallBack(Tick, this));
    iAnim = CPeriodic::NewL(CActive::EPriorityHigh);
    iRaise = new (ELeave) CAsyncCallBack(TCallBack(Raise, this), CActive::EPriorityIdle);
    iRaise->CallBack();

    if (aWrong) { iWrong = ETrue; StartShake(); }
    ActivateL();
    // Draw now, before the stock dialog is first shown (we are created inside its
    // PreLayoutDynInitL and sit above it by window priority), so it never flashes.
    DrawNow();
    iCoeEnv->WsSession().Flush();
    }

COverlay::~COverlay()
    {
    if (iOnStack) iCoeEnv->AppUi()->RemoveFromStack(this);
    delete iLoader;
    if (iTicker) iTicker->Cancel();
    delete iTicker;
    if (iAnim) iAnim->Cancel();
    delete iAnim;
    delete iRaise;
    delete iDecoded;
    delete iBg;
    ReleaseFonts();
    }

TInt COverlay::MinLength() const
    { return (iQuery.iMin < 0 || iQuery.iMin > KMaxCode) ? 0 : iQuery.iMin; }
TInt COverlay::MaxLength() const
    { return (iQuery.iMax <= 0 || iQuery.iMax > KMaxCode) ? KMaxCode : iQuery.iMax; }
TBool COverlay::Cancelable() const
    { return iQuery.iCancel; }

// After the dialog is up (it sets its own window order and pointer capture when it
// activates), put ourselves on top and take the pointer.
TInt COverlay::Raise(TAny* aSelf)
    {
    COverlay* self = static_cast<COverlay*>(aSelf);
    if (self->iDlg->DrawableWindow())
        self->iDlg->DrawableWindow()->SetPointerCapture(RWindowBase::TCaptureDisabled);
    self->Window().SetOrdinalPosition(0, ECoeWinPriorityAlwaysAtFront + 10);
    self->Window().SetFaded(EFalse, RWindowTreeNode::EFadeWindowOnly);
    self->Window().SetPointerCapture(RWindowBase::TCaptureEnabled);
    self->DrawNow();
    return KErrNone;
    }

// ---- layout ---------------------------------------------------------------------------

void COverlay::LayoutL()
    {
    iLandscape = iSize.iWidth > iSize.iHeight;
    if (iLandscape)
        {
        iScale = iSize.iHeight / 360.0;
        const TInt lx = TInt(170 * iScale);
        iClockC = TPoint(lx, TInt(120 * iScale));
        iDateC = TPoint(lx, TInt(168 * iScale));
        iPromptC = TPoint(lx, TInt(232 * iScale));
        iDotsC = TPoint(lx, TInt(262 * iScale));
        if (iClock == EClockOff)             // no clock: prompt and dots in the middle of the left half
            { iPromptC = TPoint(lx, TInt(162 * iScale)); iDotsC = TPoint(lx, TInt(196 * iScale)); }
        iCellW = TInt(92 * iScale); iCellH = TInt(79 * iScale);
        iPad = TPoint(TInt(480 * iScale), TInt(22 * iScale) + iCellH + iCellH / 2);
        }
    else
        {
        iScale = iSize.iWidth / 360.0;
        const TInt cx = iSize.iWidth / 2;
        iClockC = TPoint(cx, TInt(92 * iScale));
        iDateC = TPoint(cx, TInt(140 * iScale));
        iPromptC = TPoint(cx, TInt(208 * iScale));
        iDotsC = TPoint(cx, TInt(240 * iScale));
        if (iClock == EClockOff)             // no clock: prompt and dots just above the keypad
            { iPromptC = TPoint(cx, TInt(176 * iScale)); iDotsC = TPoint(cx, TInt(210 * iScale)); }
        iCellW = TInt(96 * iScale); iCellH = TInt(82 * iScale);
        iPad = TPoint(cx, TInt(285 * iScale) + iCellH + iCellH / 2);
        }
    iCancelC = TPoint(iSize.iWidth - TInt(44 * iScale), TInt(22 * iScale));
    MakeFontsL();
    TRAP_IGNORE(BuildBackgroundL());
    }

void COverlay::ReleaseFonts()
    {
    CWsScreenDevice* sd = iCoeEnv->ScreenDevice();
    if (iFontClock) sd->ReleaseFont(iFontClock);
    if (iFontDate) sd->ReleaseFont(iFontDate);
    if (iFontPrompt) sd->ReleaseFont(iFontPrompt);
    if (iFontKey) sd->ReleaseFont(iFontKey);
    iFontClock = iFontDate = iFontPrompt = iFontKey = NULL;
    }

void COverlay::MakeFontsL()
    {
    ReleaseFonts();
    CWsScreenDevice* sd = iCoeEnv->ScreenDevice();
    TFontSpec spec = AknLayoutUtils::FontFromId(EAknLogicalFontPrimaryFont)->FontSpecInTwips();
    spec.iFontStyle.SetBitmapType(EAntiAliasedGlyphBitmap);
    spec.iFontStyle.SetStrokeWeight(EStrokeWeightNormal);
    TFontSpec clock = spec;                  // a typeface the phone lacks falls back to the system font
    if (iClock == EClockTitle) clock.iTypeface.iName = _L("Nokia Sans TitleSmBd S60");
    if (iClock == EClockDigi) clock.iTypeface.iName = _L("Series 60 ZDigi");
    clock.iHeight = TInt(60 * iScale); User::LeaveIfError(sd->GetNearestFontToDesignHeightInPixels(iFontClock, clock));
    spec.iHeight = TInt(16 * iScale); User::LeaveIfError(sd->GetNearestFontToDesignHeightInPixels(iFontDate, spec));
    spec.iHeight = TInt(15 * iScale); User::LeaveIfError(sd->GetNearestFontToDesignHeightInPixels(iFontPrompt, spec));
    spec.iHeight = TInt(32 * iScale); User::LeaveIfError(sd->GetNearestFontToDesignHeightInPixels(iFontKey, spec));
    }

// ---- background -----------------------------------------------------------------------

void COverlay::WallpaperDecoded(CFbsBitmap* aBmp)
    {
    delete iLoader; iLoader = NULL;
    if (!aBmp) return;
    delete iDecoded; iDecoded = aBmp;
    TRAP_IGNORE(BuildBackgroundL());
    DrawDeferred();
    }

// Box blur, three passes, on a 1/4-size XRGB buffer, then dim.
static void BoxBlur(TUint32* aPix, TInt aW, TInt aH, TInt aStride, TInt aR, TUint32* aTmp)
    {
    for (TInt pass = 0; pass < 3; ++pass)
        {
        for (TInt y = 0; y < aH; ++y)          // horizontal: row -> tmp
            {
            TUint32* row = aPix + y * aStride;
            for (TInt x = 0; x < aW; ++x)
                {
                TUint r = 0, g = 0, b = 0; TInt n = 0;
                for (TInt k = -aR; k <= aR; ++k)
                    {
                    TInt xx = x + k; if (xx < 0) xx = 0; if (xx >= aW) xx = aW - 1;
                    const TUint32 p = row[xx];
                    r += (p >> 16) & 0xff; g += (p >> 8) & 0xff; b += p & 0xff; ++n;
                    }
                aTmp[x] = ((r / n) << 16) | ((g / n) << 8) | (b / n);
                }
            Mem::Copy(row, aTmp, aW * 4);
            }
        for (TInt x = 0; x < aW; ++x)          // vertical: column -> tmp
            {
            for (TInt y = 0; y < aH; ++y)
                {
                TUint r = 0, g = 0, b = 0; TInt n = 0;
                for (TInt k = -aR; k <= aR; ++k)
                    {
                    TInt yy = y + k; if (yy < 0) yy = 0; if (yy >= aH) yy = aH - 1;
                    const TUint32 p = aPix[yy * aStride + x];
                    r += (p >> 16) & 0xff; g += (p >> 8) & 0xff; b += p & 0xff; ++n;
                    }
                aTmp[y] = ((r / n) << 16) | ((g / n) << 8) | (b / n);
                }
            for (TInt y = 0; y < aH; ++y) aPix[y * aStride + x] = aTmp[y];
            }
        }
    }

void COverlay::ProcessSmall(CFbsBitmap& aSmall)
    {
    const TSize s = aSmall.SizeInPixels();
    const TInt stride = CFbsBitmap::ScanLineLength(s.iWidth, EColor16MU) / 4;
    TUint32* tmp = new TUint32[Max(s.iWidth, s.iHeight)];
    if (!tmp) return;
    aSmall.BeginDataAccess();
    TUint32* pix = aSmall.DataAddress();
    BoxBlur(pix, s.iWidth, s.iHeight, stride, 2, tmp);
    // Darken only as much as white text needs: scale so the average brightness is at most ~105/255
    // (a dark wallpaper stays as it is), and never below 55 %.
    TUint64 sum = 0;
    for (TInt y = 0; y < s.iHeight; ++y)
        for (TInt x = 0; x < s.iWidth; ++x)
            {
            const TUint32 p = pix[y * stride + x];
            sum += (((p >> 16) & 0xff) * 77 + ((p >> 8) & 0xff) * 150 + (p & 0xff) * 29) >> 8;
            }
    const TInt avg = TInt(sum / TUint64(Max(1, s.iWidth * s.iHeight)));
    TInt k = avg > 105 ? 105 * 256 / avg : 256;
    if (k < 140) k = 140;
    if (k < 256)
        for (TInt y = 0; y < s.iHeight; ++y)
            for (TInt x = 0; x < s.iWidth; ++x)
                {
                const TUint32 p = pix[y * stride + x];
                const TUint r = (((p >> 16) & 0xff) * k) >> 8, g = (((p >> 8) & 0xff) * k) >> 8, b = ((p & 0xff) * k) >> 8;
                pix[y * stride + x] = 0xff000000 | (r << 16) | (g << 8) | b;
                }
    LOG(iCoeEnv->FsSession(), _L8("wallpaper: average brightness %d, kept %d/256"), avg, k);
    aSmall.EndDataAccess(EFalse);
    delete[] tmp;
    }

// Bilinear upscale of aSrc into aDst (both EColor16MU).
static void Upscale(CFbsBitmap& aSrc, CFbsBitmap& aDst)
    {
    const TSize s = aSrc.SizeInPixels(), d = aDst.SizeInPixels();
    const TInt ss = CFbsBitmap::ScanLineLength(s.iWidth, EColor16MU) / 4;
    const TInt ds = CFbsBitmap::ScanLineLength(d.iWidth, EColor16MU) / 4;
    aSrc.BeginDataAccess(); aDst.BeginDataAccess();
    const TUint32* sp = aSrc.DataAddress();
    TUint32* dp = aDst.DataAddress();
    for (TInt y = 0; y < d.iHeight; ++y)
        {
        const TInt fy = ((y * 2 + 1) * s.iHeight * 128) / (d.iHeight * 2) - 64;   // 8.8 fixed, centred
        TInt y0 = fy >> 8; TInt wy = fy & 0xff; if (fy < 0) { y0 = 0; wy = 0; }
        const TInt y1 = Min(y0 + 1, s.iHeight - 1);
        for (TInt x = 0; x < d.iWidth; ++x)
            {
            const TInt fx = ((x * 2 + 1) * s.iWidth * 128) / (d.iWidth * 2) - 64;
            TInt x0 = fx >> 8; TInt wx = fx & 0xff; if (fx < 0) { x0 = 0; wx = 0; }
            const TInt x1 = Min(x0 + 1, s.iWidth - 1);
            const TUint32 a = sp[y0 * ss + x0], b = sp[y0 * ss + x1], c = sp[y1 * ss + x0], e = sp[y1 * ss + x1];
            TUint32 out = 0xff000000;
            for (TInt sh = 0; sh <= 16; sh += 8)
                {
                const TInt top = (((a >> sh) & 0xff) * (256 - wx) + ((b >> sh) & 0xff) * wx) >> 8;
                const TInt bot = (((c >> sh) & 0xff) * (256 - wx) + ((e >> sh) & 0xff) * wx) >> 8;
                out |= TUint32((top * (256 - wy) + bot * wy) >> 8) << sh;
                }
            dp[y * ds + x] = out;
            }
        }
    aDst.EndDataAccess(EFalse); aSrc.EndDataAccess(ETrue);
    }

void COverlay::BuildBackgroundL()
    {
    const TSize small(Max(1, iSize.iWidth / 4), Max(1, iSize.iHeight / 4));
    CFbsBitmap* src = AknsUtils::GetCachedBitmap(AknsUtils::SkinInstance(), KAknsIIDWallpaper);
    if (!src && !iDecoded && !iLoader)
        {
        // Not cached in this process (Settings, the notifier server): ask the skin server for it.
        CFbsBitmap* b = NULL;
        TRAPD(err, b = AknsUtils::CreateBitmapL(AknsUtils::SkinInstance(), KAknsIIDWallpaper));
        if (err == KErrNone && b && b->SizeInPixels().iWidth > 0) iDecoded = b;
        else delete b;
        LOG(iCoeEnv->FsSession(), _L8("wallpaper: skin server bitmap err %d, %dx%d"), err,
            iDecoded ? iDecoded->SizeInPixels().iWidth : 0, iDecoded ? iDecoded->SizeInPixels().iHeight : 0);
        }
    else if (src && !iDecoded)
        LOG(iCoeEnv->FsSession(), _L8("wallpaper: skin bitmap cached, %dx%d"), src->SizeInPixels().iWidth, src->SizeInPixels().iHeight);
    if (!src || src->SizeInPixels().iWidth <= 0) src = iDecoded;
    if (!src)
        {
        if (iLoader) return;
        RFs& fs = iCoeEnv->FsSession();
        TInt err = FindWallpaper(fs, iWallPath);
        if (err == KErrNone)
            {
            CFbsBitmap* cached = CacheLoad(fs, iWallPath, small);
            if (cached)
                {
                CleanupStack::PushL(cached);
                CFbsBitmap* bg = new (ELeave) CFbsBitmap;
                CleanupStack::PushL(bg);
                User::LeaveIfError(bg->Create(iSize, EColor16MU));
                Upscale(*cached, *bg);
                CleanupStack::Pop(bg);
                CleanupStack::PopAndDestroy(cached);
                delete iBg; iBg = bg;
                LOG(fs, _L8("wallpaper: from cache"));
                return;
                }
            TRAP(err, iLoader = CWallpaperLoader::NewL(*this, fs, iWallPath, small));
            }
        if (err != KErrNone) { iWallPath.Zero(); LOG(fs, _L8("wallpaper: none (%d): gradient"), err); }
        return;   // Draw() uses the gradient meanwhile
        }

    CFbsBitmap* sm = new (ELeave) CFbsBitmap;
    CleanupStack::PushL(sm);
    User::LeaveIfError(sm->Create(small, EColor16MU));
    CFbsBitmapDevice* dev = CFbsBitmapDevice::NewL(sm);
    CleanupStack::PushL(dev);
    CFbsBitGc* gc = NULL;
    User::LeaveIfError(dev->CreateContext(gc));
    // Crop the wallpaper to the screen's aspect ratio (centred), like the home screen.
    const TSize ws = src->SizeInPixels();
    TRect sr(ws);
    if (ws.iWidth * small.iHeight > ws.iHeight * small.iWidth)
        {
        const TInt w = ws.iHeight * small.iWidth / small.iHeight;
        sr = TRect(TPoint((ws.iWidth - w) / 2, 0), TSize(w, ws.iHeight));
        }
    else
        {
        const TInt h = ws.iWidth * small.iHeight / small.iWidth;
        sr = TRect(TPoint(0, (ws.iHeight - h) / 2), TSize(ws.iWidth, h));
        }
    gc->DrawBitmap(TRect(small), src, sr);
    delete gc;
    CleanupStack::PopAndDestroy(dev);
    ProcessSmall(*sm);
    if (src == iDecoded && iWallPath.Length()) CacheSave(iCoeEnv->FsSession(), iWallPath, *sm);

    CFbsBitmap* bg = new (ELeave) CFbsBitmap;
    CleanupStack::PushL(bg);
    User::LeaveIfError(bg->Create(iSize, EColor16MU));
    Upscale(*sm, *bg);
    CleanupStack::Pop(bg);
    CleanupStack::PopAndDestroy(sm);
    delete iBg; iBg = bg;
    }

// ---- drawing --------------------------------------------------------------------------

void COverlay::DrawCentered(CWindowGc& aGc, const CFont* aFont, const TDesC& aText, TInt aCx, TInt aMidY, TRgb aColor) const
    {
    if (!aFont) return;
    aGc.UseFont(aFont);
    const TInt w = aFont->TextWidthInPixels(aText);
    const TInt base = aMidY + (aFont->AscentInPixels() - aFont->DescentInPixels()) / 2;
    aGc.SetPenColor(TRgb(0, 0, 0, 90));
    aGc.DrawText(aText, TPoint(aCx - w / 2 + 1, base + 1));
    aGc.SetPenColor(aColor);
    aGc.DrawText(aText, TPoint(aCx - w / 2, base));
    aGc.DiscardFont();
    }

void COverlay::DrawBackspace(CWindowGc& aGc, TPoint c) const
    {
    const TInt u = Max(1, TInt(iScale + 0.5));
    aGc.SetPenColor(KRgbWhite);
    aGc.SetPenSize(TSize(2 * u, 2 * u));
    const TPoint p0(c.iX - 15 * u, c.iY), p1(c.iX - 7 * u, c.iY - 9 * u), p2(c.iX + 13 * u, c.iY - 9 * u),
                 p3(c.iX + 13 * u, c.iY + 9 * u), p4(c.iX - 7 * u, c.iY + 9 * u);
    aGc.DrawLine(p0, p1); aGc.DrawLine(p1, p2); aGc.DrawLine(p2, p3); aGc.DrawLine(p3, p4); aGc.DrawLine(p4, p0);
    aGc.DrawLine(TPoint(c.iX - 1 * u, c.iY - 4 * u), TPoint(c.iX + 7 * u, c.iY + 4 * u));
    aGc.DrawLine(TPoint(c.iX - 1 * u, c.iY + 4 * u), TPoint(c.iX + 7 * u, c.iY - 4 * u));
    aGc.SetPenSize(TSize(1, 1));
    }

void COverlay::DrawCheck(CWindowGc& aGc, TPoint c) const
    {
    const TInt u = Max(1, TInt(iScale + 0.5));
    aGc.SetPenColor(KRgbWhite);
    aGc.SetPenSize(TSize(3 * u, 3 * u));
    aGc.DrawLine(TPoint(c.iX - 11 * u, c.iY + 1 * u), TPoint(c.iX - 3 * u, c.iY + 9 * u));
    aGc.DrawLine(TPoint(c.iX - 3 * u, c.iY + 9 * u), TPoint(c.iX + 12 * u, c.iY - 8 * u));
    aGc.SetPenSize(TSize(1, 1));
    }

const TDesC& COverlay::PromptText() const
    {
    _LIT(KDefault, "Enter lock code");
    return iPrompt.Length() ? static_cast<const TDesC&>(iPrompt) : static_cast<const TDesC&>(KDefault);
    }

TPoint COverlay::KeyCenter(TInt aKey) const
    {
    const TInt col = aKey % 3, row = aKey / 3;
    return TPoint(iPad.iX + (col - 1) * iCellW, iPad.iY + (row - 1) * iCellH);
    }

// Keys: 0..8 = "1".."9", 9 = backspace, 10 = "0", 11 = OK. -2 = Cancel.
TInt COverlay::KeyAt(const TPoint& aPos) const
    {
    if (Cancelable())
        {
        const TInt r = TInt(30 * iScale);
        if (Abs(aPos.iX - iCancelC.iX) < 2 * r && Abs(aPos.iY - iCancelC.iY) < r) return -2;
        }
    for (TInt k = 0; k < 12; ++k)
        {
        const TPoint c = KeyCenter(k);
        if (Abs(aPos.iX - c.iX) <= iCellW / 2 && Abs(aPos.iY - c.iY) <= iCellH / 2) return k;
        }
    return -1;
    }

void COverlay::Draw(const TRect& /*aRect*/) const
    {
    CWindowGc& gc = SystemGc();
    gc.SetDrawMode(CGraphicsContext::EDrawModePEN);
    if (iBg)
        gc.BitBlt(TPoint(0, 0), iBg);
    else
        {
        // vertical blue-grey gradient (no wallpaper, or while it loads)
        gc.SetPenStyle(CGraphicsContext::ENullPen);
        gc.SetBrushStyle(CGraphicsContext::ESolidBrush);
        const TInt bands = 32;
        for (TInt i = 0; i < bands; ++i)
            {
            const TInt y0 = iSize.iHeight * i / bands, y1 = iSize.iHeight * (i + 1) / bands;
            gc.SetBrushColor(TRgb(34 + 2 * i, 40 + 2 * i, 66 + 2 * i));
            gc.DrawRect(TRect(0, y0, iSize.iWidth, y1));
            }
        gc.SetPenStyle(CGraphicsContext::ESolidPen);
        }
    gc.SetBrushStyle(CGraphicsContext::ENullBrush);

    // clock + date
    if (iClock != EClockOff)
    {
    TTime now; now.HomeTime();
    const TDateTime dt = now.DateTime();
    TBuf<8> clock;
    if (TLocale().TimeFormat() == ETime24)
        clock.Format(_L("%02d:%02d"), dt.Hour(), dt.Minute());
    else
        clock.Format(_L("%d:%02d"), (dt.Hour() + 11) % 12 + 1, dt.Minute());
    DrawCentered(gc, iFontClock, clock, iClockC.iX, iClockC.iY, KRgbWhite);
    TDayName day(now.DayNoInWeek());
    TMonthName month(dt.Month());
    TBuf<48> date;
    date.Format(_L("%S %d %S"), &day, dt.Day() + 1, &month);
    DrawCentered(gc, iFontDate, date, iDateC.iX, iDateC.iY, TRgb(220, 220, 225));
    }

    // prompt
    if (iWrong)
        DrawCentered(gc, iFontPrompt, _L("Wrong code"), iPromptC.iX, iPromptC.iY, TRgb(255, 120, 120));
    else
        DrawCentered(gc, iFontPrompt, PromptText(), iPromptC.iX, iPromptC.iY, TRgb(210, 210, 215));

    // dots: one hollow per expected character (the minimum length), filled as typed
    const TInt n = Max(Max(iCode.Length(), MinLength()), 1);
    const TInt gap = TInt(22 * iScale), r = Max(3, TInt(6 * iScale));
    const TInt shakeDx = iShake ? ((iShake & 1) ? 1 : -1) * TInt((iShake * 2) * iScale) : 0;
    const TInt x0 = iDotsC.iX - gap * (n - 1) / 2 + shakeDx;
    const TRgb dotColor = iWrong ? TRgb(255, 110, 110) : KRgbWhite;
    for (TInt i = 0; i < n; ++i)
        {
        const TPoint c(x0 + i * gap, iDotsC.iY);
        const TRect er(c.iX - r, c.iY - r, c.iX + r + 1, c.iY + r + 1);
        gc.SetPenColor(dotColor);
        if (i < iCode.Length() || (iWrong && iShake))
            {
            gc.SetBrushStyle(CGraphicsContext::ESolidBrush);
            gc.SetBrushColor(dotColor);
            }
        else
            {
            gc.SetBrushStyle(CGraphicsContext::ENullBrush);
            gc.SetPenColor(TRgb(255, 255, 255, 200));
            }
        gc.DrawEllipse(er);
        }
    gc.SetBrushStyle(CGraphicsContext::ENullBrush);

    // keypad
    static const TText KLabels[] = { '1', '2', '3', '4', '5', '6', '7', '8', '9', 0, '0', 0 };
    for (TInt k = 0; k < 12; ++k)
        {
        const TPoint c = KeyCenter(k);
        if (k == iPressed)
            {
            const TInt rr = TInt(32 * iScale);
            gc.SetPenStyle(CGraphicsContext::ENullPen);
            gc.SetBrushStyle(CGraphicsContext::ESolidBrush);
            gc.SetBrushColor(TRgb(255, 255, 255, 60));
            gc.DrawEllipse(TRect(c.iX - rr, c.iY - rr, c.iX + rr, c.iY + rr));
            gc.SetBrushStyle(CGraphicsContext::ENullBrush);
            gc.SetPenStyle(CGraphicsContext::ESolidPen);
            }
        if (k == 9) DrawBackspace(gc, c);
        else if (k == 11) { if (iCode.Length() >= MinLength() && iCode.Length() > 0) DrawCheck(gc, c); }
        else
            {
            TBuf<1> l; l.Append(TChar(KLabels[k]));
            DrawCentered(gc, iFontKey, l, c.iX, c.iY, KRgbWhite);
            }
        }

    if (Cancelable())
        DrawCentered(gc, iFontPrompt, _L("Cancel"), iCancelC.iX, iCancelC.iY, TRgb(220, 220, 225));
    }

// ---- input ----------------------------------------------------------------------------

void COverlay::AddDigit(TChar aDigit)
    {
    if (iWrong) { iWrong = EFalse; iShake = 0; iAnim->Cancel(); }
    if (iCode.Length() < MaxLength()) iCode.Append(aDigit);
    DrawDeferred();
    }

void COverlay::Backspace()
    {
    if (iCode.Length()) iCode.SetLength(iCode.Length() - 1);
    DrawDeferred();
    }

void COverlay::StartShake()
    {
    iShake = 12;
    iAnim->Cancel();
    iAnim->Start(30000, 30000, TCallBack(AnimTick, this));
    }

void COverlay::SubmitL()
    {
    if (iCode.Length() == 0 || iCode.Length() < MinLength())
        {
        iWrong = ETrue; iCode.Zero(); StartShake(); DrawDeferred();
        return;
        }
    CAknQueryControl* ctl = static_cast<CAknQueryControl*>(iDlg->Control(EGeneralQuery));
    if (!ctl) User::Leave(KErrNotFound);
    ctl->SetTextL(iCode);
    DialogTextChangedL(iDlg, ctl);
    TState* s = State(EFalse);
    if (s) { s->iLastSubmit = User::NTickCount(); s->iLastPrompt = iPrompt; }
    iCode.Zero();
    CEikDialog* dlg = iDlg;
    DialogTryExitL(dlg, EAknSoftkeyOk);   // may destroy the dialog and, through Detach, this
    }

void COverlay::CancelL()
    {
    iCode.Zero();
    CEikDialog* dlg = iDlg;
    DialogTryExitL(dlg, EAknSoftkeyCancel);   // may destroy this
    }

TKeyResponse COverlay::OfferKeyEventL(const TKeyEvent& aKeyEvent, TEventCode aType)
    {
    if (aType != EEventKey) return EKeyWasConsumed;
    const TUint sc = aKeyEvent.iScanCode;
    const TUint code = aKeyEvent.iCode;
    // E7 QWERTY: the top letter row has the digit scan codes (Q='1' ... P='0').
    if (sc >= '0' && sc <= '9') { AddDigit(TChar(sc)); return EKeyWasConsumed; }
    if (code >= '0' && code <= '9') { AddDigit(TChar(code)); return EKeyWasConsumed; }
    if (code == EKeyBackspace || sc == EStdKeyBackspace) { Backspace(); return EKeyWasConsumed; }
    if (code == EKeyEnter || code == EKeyOK || sc == EStdKeyEnter || sc == EStdKeyDevice3)
        { SubmitL(); return EKeyWasConsumed; }
    if ((code == EKeyEscape || code == EKeyNo) && Cancelable()) { CancelL(); return EKeyWasConsumed; }
    return EKeyWasConsumed;
    }

void COverlay::HandlePointerEventL(const TPointerEvent& aEvent)
    {
    if (aEvent.iType == TPointerEvent::EButton1Down)
        {
        iPressed = KeyAt(aEvent.iPosition);
        // Same tactile feedback as the stock keypad. The feedback server applies the profile's
        // "Touch screen vibration" (and touch tones) settings: off there means nothing plays.
        if (iPressed != -1)
            {
            MTouchFeedback* fb = MTouchFeedback::Instance();
            if (fb) fb->InstantFeedback(ETouchFeedbackBasicButton);
            }
        DrawDeferred();
        }
    else if (aEvent.iType == TPointerEvent::EButton1Up)
        {
        const TInt k = KeyAt(aEvent.iPosition);
        const TInt was = iPressed;
        iPressed = -1;
        DrawDeferred();
        if (k != was || k == -1) return;
        if (k == -2) { CancelL(); return; }
        if (k == 9) Backspace();
        else if (k == 11) SubmitL();
        else if (k == 10) AddDigit('0');
        else AddDigit(TChar('1' + k));
        }
    }

void COverlay::HandleResourceChange(TInt aType)
    {
    CCoeControl::HandleResourceChange(aType);
    Tick(this);
    }

TInt COverlay::Tick(TAny* aSelf)
    {
    COverlay* self = static_cast<COverlay*>(aSelf);
    const TSize sz = self->iCoeEnv->ScreenDevice()->SizeInPixels();
    if (sz != self->iSize)
        {
        self->iSize = sz;
        self->SetRect(TRect(sz));
        TRAP_IGNORE(self->LayoutL());
        self->DrawDeferred();
        return 1;
        }
    TTime now; now.HomeTime();
    const TInt m = now.DateTime().Minute();
    if (m != self->iMinute) { self->iMinute = m; self->DrawDeferred(); }
    return 1;
    }

TInt COverlay::AnimTick(TAny* aSelf)
    {
    COverlay* self = static_cast<COverlay*>(aSelf);
    if (self->iShake > 0) --self->iShake;
    if (self->iShake == 0) self->iAnim->Cancel();
    self->DrawDeferred();
    return 1;
    }

// ---- entry points called from the patched SecUi.dll -----------------------------------

static TBool KillSwitch(RFs& aFs)
    {
    TEntry e;
    return aFs.Entry(_L("E:\\secuistyle.off"), e) == KErrNone || aFs.Entry(_L("C:\\data\\secuistyle.off"), e) == KErrNone;
    }

static void AttachL(CEikDialog* aDlg, const TQuery& aQuery)
    {
    CCoeEnv* env = CCoeEnv::Static();
    if (!env) return;
    RFs& fs = env->FsSession();
    if (!env->AppUi()) { LOG(fs, _L8("no AppUi: stock dialog")); return; }
    if (KillSwitch(fs)) { LOG(fs, _L8("kill switch file found: stock dialog")); return; }
    TState* s = State(ETrue);
    if (!s) { LOG(fs, _L8("no TLS state: stock dialog")); return; }
    if (s->iOverlay) { delete s->iOverlay; s->iOverlay = NULL; s->iDlg = NULL; }
    TBool wrong = EFalse;
    if (s->iLastSubmit)
        {
        // A new query soon after our submit is a retry only when it asks the same thing: changing the
        // code asks "New security code", then "Verify new security code", and neither is an error.
        const TInt64 us = TInt64(TUint32(User::NTickCount() - s->iLastSubmit)) * TickPeriodUs();
        TBuf<64> prompt;
        ReadPrompt(aDlg, prompt);
        wrong = us < KWrongWindowUs && prompt == s->iLastPrompt;
        s->iLastSubmit = 0;
        }
    TRAPD(err, s->iOverlay = COverlay::NewL(aDlg, aQuery, wrong));
    if (err != KErrNone)
        {
        s->iOverlay = NULL;
        return;
        }
    s->iDlg = aDlg;
    LOG(fs, _L8("overlay up (wrong=%d), prompt '%S'"), wrong, &pr);
    }

static void Attach(CEikDialog* aDlg, const TQuery& aQuery)
    {
    TRAPD(err, AttachL(aDlg, aQuery));
    if (err != KErrNone && CCoeEnv::Static()) LOG(CCoeEnv::Static()->FsSession(), _L8("attach left: %d"), err);
    }

// Ordinal 1: SecUi.dll CCodeQueryDialog (PIN, PUK, security code at boot and device lock).
extern "C" EXPORT_C void SecUiStyleAttach(CEikDialog* aDlg)
    {
    TQuery q;
    q.iMin = Field(aDlg, KOffMinLength);
    q.iMax = Field(aDlg, KOffMaxLength);
    if (q.iMax > KLongestCode) return;       // not a code: the remote locking message keeps its text field
    q.iCancel = Field(aDlg, KOffMode) == KModeCancelable;
    Attach(aDlg, q);
    }

// Ordinal 3: SCPClient.dll CSCPQueryDialog (lock code asked by Settings and the code change).
// Only the numeric code: an alphanumeric lock code (a policy setting) keeps the stock dialog.
extern "C" EXPORT_C void SecUiStyleAttachScp(CEikDialog* aDlg)
    {
    const TInt alpha = Field(aDlg, KScpOffAlphaMode);
    const TInt policy = Field(aDlg, KScpOffPolicy);
    const TInt buttons = Field(aDlg, KScpOffButtons);
    TQuery q;
    q.iMin = Field(aDlg, KScpOffMinLength);
    q.iMax = Field(aDlg, KScpOffMaxLength);
    q.iCancel = buttons != 0 && buttons != 2;
    const TBool numeric = alpha == 0 || (alpha == 2 && policy != 0);

    if (!numeric)
        {
        LOG(0, _L8("alphanumeric lock code: stock dialog"));
        return;
        }
    Attach(aDlg, q);
    }

extern "C" EXPORT_C void SecUiStyleDetach(CEikDialog* aDlg)
    {
    TState* s = State(EFalse);
    if (s && s->iDlg == aDlg)
        {
        COverlay* o = s->iOverlay;
        s->iOverlay = NULL; s->iDlg = NULL;
        delete o;
        if (CCoeEnv::Static()) LOG(CCoeEnv::Static()->FsSession(), _L8("detach: overlay closed"));
        }
    }

// ---- autolock.exe: lock the phone when the keys get locked ------------------------------------
// autolock.exe (patched, see patch_autolock.py) calls ordinal 4 once, when it creates its
// CAutoLockModel, with the model and the address of CAutoLockModel::LockSystemL. We watch the
// keyguard status; when the keys get locked (lock switch, or the keyguard timeout), the autolock
// period is set (not "Off") and the phone is not locked already, we call LockSystemL(EManualLocked),
// autolock's own manual lock: it makes its usual checks (call in progress, startup, ...) itself.
const TUid KPSUidAvkonDomain = { 0x10207218 };
const TUint32 KAknKeyguardStatus = 0x1;            // 0 not active, 1 locked, 2 autolock emulation
const TUid KPSUidCoreApplicationUIs = { 0x101F8767 };
const TUint32 KCoreAppUIsAutolockStatus = 0x501;   // 1 off, 2 manual locked, 3 timer locked
const TUid KCRUidSecuritySettings = { 0x101F877A };
const TUint32 KSettingsAutoLockTime = 0x1;         // minutes, 0 = autolock off
const TInt KAutolockOff = 1, KManualLocked = 2, KKeyguardLocked = 1;

typedef void (*TLockSystemL)(TAny* aModel, TInt aAutolockState);

class CKeyguardWatch : public CActive
    {
public:
    CKeyguardWatch(TAny* aModel, TLockSystemL aLock) : CActive(EPriorityStandard), iModel(aModel), iLock(aLock)
        { CActiveScheduler::Add(this); }
    void StartL()
        {
        User::LeaveIfError(iFs.Connect());
        User::LeaveIfError(iProp.Attach(KPSUidAvkonDomain, KAknKeyguardStatus));
        iProp.Get(iLast);
        LOG(iFs, _L8("autolock hook: keyguard status %d"), iLast);
        Subscribe();
        }
private:
    void Subscribe() { iProp.Subscribe(iStatus); SetActive(); }
    void RunL()
        {
        const TInt err = iStatus.Int();
        Subscribe();
        TInt kg = 0;
        if (err != KErrNone || iProp.Get(kg) != KErrNone) return;
        const TInt was = iLast;
        iLast = kg;
        // Only "not active -> locked": the changes the device lock itself makes (autolock emulation,
        // and back when the code is entered) never lock again.
        if (kg != KKeyguardLocked || was != 0) return;
        TEntry e;
        if (iFs.Entry(_L("E:\\secuistyle.nokeylock"), e) == KErrNone ||
            iFs.Entry(_L("C:\\data\\secuistyle.nokeylock"), e) == KErrNone)
            { LOG(iFs, _L8("autolock hook: keys locked, secuistyle.nokeylock present: no lock")); return; }
        TInt lock = 0, period = 0;
        RProperty::Get(KPSUidCoreApplicationUIs, KCoreAppUIsAutolockStatus, lock);
        CRepository* rep = NULL;
        TRAPD(rerr, rep = CRepository::NewL(KCRUidSecuritySettings));
        if (rerr == KErrNone) { rep->Get(KSettingsAutoLockTime, period); delete rep; }
        TInt lerr = KErrNotReady;
        if (lock == KAutolockOff && period > 0)
            TRAP(lerr, iLock(iModel, KManualLocked));
        LOG(iFs, _L8("autolock hook: keys locked (was %d), autolock status %d, period %d min -> lock error %d, status now %d"),
            was, lock, period, lerr, after);
        }
    void DoCancel() { iProp.Cancel(); }
    TInt RunError(TInt) { return KErrNone; }

    TAny* iModel;
    TLockSystemL iLock;
    RProperty iProp;
    RFs iFs;
    TInt iLast;
    };

extern "C" EXPORT_C void SecUiStyleAutolockHook(TAny* aModel, TAny* aLockSystemL)
    {
    CKeyguardWatch* w = new CKeyguardWatch(aModel, reinterpret_cast<TLockSystemL>(aLockSystemL));
    if (!w) return;
    TRAPD(err, w->StartL());
    if (err != KErrNone) delete w;    // lives as long as autolock.exe otherwise
    }

// ---- wipe: screens -----------------------------------------------------------------------------
// Full-screen, modal: the options (opened from the rows in Settings with the right lock code) and the notice of
// a dry run. Runs nested inside SCPClient's query function, after its dialog has closed.
class CWipeUi : public CCoeControl
    {
public:
    enum { EPagePin, EPageLimit, EPageRemote };     // the rows; this class asks a new duress PIN
    // aRep set: asks a new duress PIN twice, aCode = the phone's lock code. aRep NULL: a notice with aText.
    static void RunL(CRepository* aRep, const TDesC& aCode, const TDesC& aText)
        {
        CWipeUi* self = new (ELeave) CWipeUi(aRep);
        CleanupStack::PushL(self);
        self->ConstructL(aCode, aText);
        self->iWait.Start();
        CleanupStack::PopAndDestroy(self);
        }
    ~CWipeUi()
        {
        if (iOnStack) iCoeEnv->AppUi()->RemoveFromStack(this);
        if (iTicker) iTicker->Cancel();
        delete iTicker;
        ReleaseFonts();
        iReal.FillZ(); iPin.FillZ(); iFirst.FillZ();
        }
private:
    enum TMode { EPin, EPinAgain, ENotice };
    enum { EHitNone = -1, EHitCancel = -2 };

    CWipeUi(CRepository* aRep) : iRep(aRep), iMode(aRep ? EPin : ENotice), iPressed(EHitNone) {}
    void ConstructL(const TDesC& aCode, const TDesC& aText)
        {
        iReal = aCode.Left(iReal.MaxLength());
        iMsg = aText.Left(iMsg.MaxLength());
        CreateWindowL();
        Window().SetNonFading(ETrue);
        Window().SetOrdinalPosition(0, ECoeWinPriorityAlwaysAtFront + 10);
        Window().SetPointerGrab(ETrue);
        LayoutL();
        iCoeEnv->AppUi()->AddToStackL(this, ECoeStackPriorityEnvironmentFilter + 110);
        iOnStack = ETrue;
        iTicker = CPeriodic::NewL(CActive::EPriorityStandard);
        iTicker->Start(500000, 500000, TCallBack(Tick, this));
        ActivateL();
        Window().SetPointerCapture(RWindowBase::TCaptureEnabled);
        DrawNow();
        }
    void ReleaseFonts()
        {
        CWsScreenDevice* sd = iCoeEnv->ScreenDevice();
        if (iText) sd->ReleaseFont(iText);
        if (iSmall) sd->ReleaseFont(iSmall);
        if (iBig) sd->ReleaseFont(iBig);
        iText = iSmall = iBig = NULL;
        }
    void LayoutL()
        {
        iSize = iCoeEnv->ScreenDevice()->SizeInPixels();
        SetRect(TRect(iSize));
        iScale = Min(iSize.iWidth, iSize.iHeight) / 360.0;
        ReleaseFonts();
        CWsScreenDevice* sd = iCoeEnv->ScreenDevice();
        TFontSpec spec = AknLayoutUtils::FontFromId(EAknLogicalFontPrimaryFont)->FontSpecInTwips();
        spec.iFontStyle.SetBitmapType(EAntiAliasedGlyphBitmap);
        spec.iHeight = Px(18); User::LeaveIfError(sd->GetNearestFontToDesignHeightInPixels(iText, spec));
        spec.iHeight = Px(13); User::LeaveIfError(sd->GetNearestFontToDesignHeightInPixels(iSmall, spec));
        spec.iHeight = Px(32); User::LeaveIfError(sd->GetNearestFontToDesignHeightInPixels(iBig, spec));
        }
    TInt Px(TInt a) const { return TInt(a * iScale); }
    TBool Wide() const { return iSize.iWidth > iSize.iHeight; }
    TInt CellW() const { return Wide() ? Px(92) : Px(96); }
    TInt CellH() const { return Wide() ? Px(79) : Px(82); }
    TPoint Key(TInt k) const        // same places as on the lock screen
        {
        const TPoint pad = Wide() ? TPoint(Px(480), Px(22) + CellH() * 3 / 2) : TPoint(iSize.iWidth / 2, Px(285) + CellH() * 3 / 2);
        return TPoint(pad.iX + (k % 3 - 1) * CellW(), pad.iY + (k / 3 - 1) * CellH());
        }
    TInt Hit(const TPoint& p) const
        {
        if (iMode == ENotice) return EHitCancel;
        if (p.iX > iSize.iWidth - Px(100) && p.iY < Px(48)) return EHitCancel;
        for (TInt k = 0; k < 12; ++k)
            {
            const TPoint c = Key(k);
            if (Abs(p.iX - c.iX) <= CellW() / 2 && Abs(p.iY - c.iY) <= CellH() / 2) return k;
            }
        return EHitNone;
        }
    void HandlePointerEventL(const TPointerEvent& e)
        {
        if (e.iType == TPointerEvent::EButton1Down)
            {
            iPressed = Hit(e.iPosition);
            MTouchFeedback* fb = iPressed != EHitNone ? MTouchFeedback::Instance() : NULL;
            if (fb) fb->InstantFeedback(ETouchFeedbackBasicButton);
            DrawDeferred();
            }
        else if (e.iType == TPointerEvent::EButton1Up)
            {
            const TInt h = Hit(e.iPosition), was = iPressed;
            iPressed = EHitNone;
            DrawDeferred();
            if (h == was && h != EHitNone) DoL(h);
            }
        }
    TKeyResponse OfferKeyEventL(const TKeyEvent& k, TEventCode aType)
        {
        if (aType != EEventKey) return EKeyWasConsumed;
        const TUint sc = k.iScanCode, code = k.iCode;
        const TBool ok = code == EKeyEnter || code == EKeyOK || sc == EStdKeyEnter || sc == EStdKeyDevice3;
        if (iMode == EPin || iMode == EPinAgain)
            {
            if (sc >= '0' && sc <= '9') Digit(sc);
            else if (code >= '0' && code <= '9') Digit(code);
            else if (code == EKeyBackspace || sc == EStdKeyBackspace) DoL(9);
            else if (ok) DoL(11);
            else if (code == EKeyEscape || code == EKeyNo) DoL(EHitCancel);
            }
        else if (ok || code == EKeyEscape || code == EKeyNo) Close();
        DrawDeferred();
        return EKeyWasConsumed;
        }
    void Digit(TUint c) { if (iPin.Length() < KFakeMax) iPin.Append(TChar(c)); iMsg.Zero(); }
    void Close() { if (iWait.IsStarted()) iWait.AsyncStop(); }
    void DoL(TInt h)
        {
        if (iMode == ENotice) { Close(); return; }
        if (h == EHitCancel) { Close(); return; }
        if (h == 9) { if (iPin.Length()) iPin.SetLength(iPin.Length() - 1); return; }
        if (h == 10) { Digit('0'); return; }
        if (h >= 0 && h < 9) { Digit('1' + h); return; }
        if (h != 11) return;
        if (iMode == EPin)
            {
            if (iPin.Length() < KFakeMin) iMsg = _L("At least 4 digits");
            else if (iPin == iReal) { iMsg = _L("That is your real lock code"); iPin.Zero(); }
            else { iFirst = iPin; iPin.Zero(); iMsg.Zero(); iMode = EPinAgain; }
            return;
            }
        if (iPin != iFirst) { iMode = EPin; iPin.Zero(); iFirst.Zero(); iMsg = _L("Not the same, try again"); return; }
        TInt err = KErrNone;
        TRAPD(lerr, err = SetSecretL(*iRep, KWipeHash, KWipeSalt, iPin));
        if (lerr != KErrNone) err = lerr;
        if (err == KErrNone) { Close(); return; }
        iMode = EPin; iPin.Zero(); iFirst.Zero();
        iMsg.Format(_L("Not saved: error %d"), err);
        }
    static TInt Tick(TAny* a)
        {
        CWipeUi* self = static_cast<CWipeUi*>(a);
        if (self->iCoeEnv->ScreenDevice()->SizeInPixels() != self->iSize)
            { TRAP_IGNORE(self->LayoutL()); self->DrawDeferred(); }
        if (self->iMode == ENotice && ++self->iTicks >= 16) self->Close();    // 8 s: never stuck
        return 1;
        }

    void Text(CWindowGc& gc, const CFont* f, const TDesC& t, TInt x, TInt midY, TRgb c, TBool aCentre = EFalse) const
        {
        gc.UseFont(f);
        if (aCentre) x -= f->TextWidthInPixels(t) / 2;
        gc.SetPenColor(c);
        gc.DrawText(t, TPoint(x, midY + (f->AscentInPixels() - f->DescentInPixels()) / 2));
        gc.DiscardFont();
        }
    void Fill(CWindowGc& gc, const TRect& r, TRgb c) const
        {
        gc.SetPenStyle(CGraphicsContext::ENullPen);
        gc.SetBrushStyle(CGraphicsContext::ESolidBrush);
        gc.SetBrushColor(c);
        gc.DrawRect(r);
        gc.SetBrushStyle(CGraphicsContext::ENullBrush);
        gc.SetPenStyle(CGraphicsContext::ESolidPen);
        }
    void Draw(const TRect&) const
        {
        CWindowGc& gc = SystemGc();
        const TRgb grey(190, 192, 205), amber(255, 200, 110);
        gc.SetBrushStyle(CGraphicsContext::ESolidBrush);
        gc.SetBrushColor(TRgb(30, 34, 54));
        gc.Clear();
        gc.SetBrushStyle(CGraphicsContext::ENullBrush);
        const TInt cx = iSize.iWidth / 2, cy = iSize.iHeight / 2;
        if (iMode == ENotice)
            {
            Text(gc, iBig, _L("DRY RUN"), cx, cy - Px(70), amber, ETrue);
            Text(gc, iText, iMsg, cx, cy - Px(10), KRgbWhite, ETrue);
            Text(gc, iText, _L("The phone would be wiped now."), cx, cy + Px(22), KRgbWhite, ETrue);
            Text(gc, iSmall, _L("Nothing was erased. Tap to close."), cx, cy + Px(64), grey, ETrue);
            return;
            }
        // duress PIN entry
        const TInt tx = Wide() ? Px(170) : cx, ty = Wide() ? Px(130) : Px(130);
        Text(gc, iText, iMode == EPin ? _L("New duress PIN") : _L("Duress PIN again"), tx, ty, KRgbWhite, ETrue);
        Text(gc, iSmall, iMsg.Length() ? static_cast<const TDesC&>(iMsg) : static_cast<const TDesC&>(_L("4 to 10 digits")), tx, ty + Px(30), iMsg.Length() ? amber : grey, ETrue);
        TBuf<KFakeMax> dots; dots.Fill('*', iPin.Length());
        Text(gc, iBig, dots, tx, ty + Px(76), KRgbWhite, ETrue);
        Text(gc, iText, _L("Cancel"), iSize.iWidth - Px(44), Px(24), grey, ETrue);
        for (TInt k = 0; k < 12; ++k)
            {
            const TPoint c = Key(k);
            if (k == iPressed)
                Fill(gc, TRect(c.iX - Px(32), c.iY - Px(32), c.iX + Px(32), c.iY + Px(32)), TRgb(80, 90, 130));
            if (k == 9) Text(gc, iText, _L("Del"), c.iX, c.iY, KRgbWhite, ETrue);
            else if (k == 11) { if (iPin.Length() >= KFakeMin) Text(gc, iText, _L("OK"), c.iX, c.iY, KRgbWhite, ETrue); }
            else
                {
                TBuf<1> l; l.Append(TChar(k == 10 ? '0' : '1' + k));
                Text(gc, iBig, l, c.iX, c.iY, KRgbWhite, ETrue);
                }
            }
        }

    CRepository* iRep;             // not owned, NULL for a notice
    CActiveSchedulerWait iWait;
    CPeriodic* iTicker;
    TInt iMode, iPressed, iTicks;
    TBool iOnStack;
    TSize iSize;
    TReal iScale;
    CFont* iText;
    CFont* iSmall;
    CFont* iBig;
    TBuf<KMaxCode> iReal;
    TBuf<KFakeMax> iPin, iFirst;
    TBuf<80> iMsg;
    };

// What a trigger does: a dry run remembers it and says so; real mode starts the phone's own factory
// reset (duresswipe.exe) without a word. aNote: from rlock.exe, which has no window of its own.
static void TriggerL(CRepository& aRep, const TDesC& aWhy, TWipeMode aMode, TBool aNote)
    {
    TTime now; now.HomeTime();
    const TDateTime d = now.DateTime();
    TBuf<80> t;
    t.Format(_L("%S, %04d-%02d-%02d %02d:%02d"), &aWhy, d.Year(), d.Month() + 1, d.Day() + 1, d.Hour(), d.Minute());
    if (aMode == EWipeReal)
        {
        RProcess p;
        TInt err = p.Create(_L("Z:\\sys\\bin\\duresswipe.exe"), KNullDesC);
        if (err == KErrNone)
            {
            TRequestStatus st;
            p.Logon(st);
            p.Resume();
            User::WaitForRequest(st);        // it ends right after asking for the reset
            err = p.ExitType() == EExitKill ? st.Int() : KErrDied;
            p.Close();
            }
        if (err == KErrNone) return;         // the count stays: a phone that comes back up tries again
        t.Format(_L("Reset failed (%d), %04d-%02d-%02d %02d:%02d"), err, d.Year(), d.Month() + 1, d.Day() + 1, d.Hour(), d.Minute());
        aRep.Set(KWipeLast, t);
        return;
        }
    aRep.Set(KWipeLast, t);
    aRep.Set(KWipeCount, 0);
    if (!aNote) { CWipeUi::RunL(NULL, KNullDesC, aWhy); return; }
    CAknGlobalNote* n = CAknGlobalNote::NewLC();
    n->ShowNoteL(EAknGlobalInformationNote, _L("DRY RUN: remote wipe message received. Nothing was erased."));
    CleanupStack::PopAndDestroy(n);
    }

static TInt VerifiedL(TInt aResult, const TDesC& aCode)
    {
    TState* s = State(EFalse);
    TInt options = s ? s->iOptions : 0;
    if (s) s->iOptions = 0;
    CCoeEnv* env = CCoeEnv::Static();
    if (!env || !env->AppUi()) return aResult;
    const TWipeMode mode = WipeMode(env->FsSession());
    if (mode == EWipeOff) return aResult;
    CRepository* rep = CRepository::NewLC(KCRUidWipe);
    TInt count = 0, limit = 0;
    rep->Get(KWipeCount, count);
    rep->Get(KWipeLimit, limit);
    TInt res = aResult;
    if (aResult == KErrNone)             // the right code always wins, even if it equals the duress PIN
        {
        TInt err = KErrNone;
        if (options)                     // before the reset: it shows the count
            {
            res = KErrCancel;            // Settings just goes back to its list afterwards
            if (options - 1 != CWipeUi::EPagePin || HasSecret(*rep, KWipeHash)) s->iRight = ETrue;     // asked after the query is gone
            else TRAP(err, CWipeUi::RunL(rep, aCode, KNullDesC));
            }
        if (count) rep->Set(KWipeCount, 0);
        User::LeaveIfError(err);
        }
    else if (aResult != KErrCancel && IsSecretL(*rep, KWipeHash, KWipeSalt, aCode))
        TriggerL(*rep, _L("Duress PIN entered"), mode, EFalse);
    else if (limit > 0 && (aResult == KErrAccessDenied || aResult == KWrongPassword || aResult == KNegativePasswordCheck))
        {
        // Saved before anything is shown, so pulling the plug does not give the try back. While the
        // phone refuses to check codes (its own 5 minute lockout) nothing is counted.
        rep->Set(KWipeCount, ++count);
        if (count >= limit) { TBuf<40> why; why.Format(_L("%d wrong codes"), count); TriggerL(*rep, why, mode, EFalse); }
        }
    CleanupStack::PopAndDestroy(rep);
    return res;
    }

// Ordinal 5: SCPClient.dll (patched, see patch_scpclient.py), in RSCPClient's code query, right after
// SCPServer checked the typed code. Returns the result the query goes on with.
extern "C" EXPORT_C TInt SecUiStyleVerifyHook(TInt aResult, const TDesC* aCode)
    {
    TInt res = aResult;
    TRAPD(err, res = VerifiedL(aResult, *aCode));
    return err == KErrNone ? res : aResult;
    }

// ---- wipe: the rows in Settings (gssimsecplugin.dll, patched, see patch_wipe.py) ----------------
// Asks the lock code the same way Settings does; the right one asks a new
// duress PIN from SecUiStyleVerifyHook, or sets iRight for all the rest. A wrong one counts like any other and asks again.
static TInt AskAndOpenL(TInt aPage)
    {
    TState* s = State(ETrue);
    if (!s) return KErrNoMemory;
#ifdef SECUISTYLE_TEST
    s->iOptions = aPage + 1;               // the emulator has no SCPServer: as if 12345 was typed and right
    return VerifiedL(KErrNone, _L("12345"));
#else
    typedef TInt (*TConnect)(TAny*);
    typedef TInt (*TQueryCode)(TAny*, TDes16&, TInt, TInt, TInt);
    typedef void (*TCtor)(TAny*);
    RLibrary lib;
    User::LeaveIfError(lib.Load(_L("scpclient.dll")));
    CleanupClosePushL(lib);
    TConnect connect = reinterpret_cast<TConnect>(lib.Lookup(9));
    TQueryCode query = reinterpret_cast<TQueryCode>(lib.Lookup(3));
    TCtor ctor = reinterpret_cast<TCtor>(lib.Lookup(12));
    if (!connect || !query || !ctor) User::Leave(KErrNotSupported);
    // Same sequence as SecUi.dll: RSCPClient's constructor, Connect, the query, then Close of the
    // RSessionBase that follows its virtual table pointer.
    TUint32 client[16];
    Mem::FillZ(client, sizeof(client));
    ctor(client);
    User::LeaveIfError(connect(client));
    TInt res = KErrNone;
    for (;;)
        {
        TBuf<KMaxCode> code;
        s->iOptions = aPage + 1;
        TRAPD(err, res = query(client, code, 1, 0, 0));   // OK and Cancel, no emergency calls
        code.FillZ();
        if (err != KErrNone) res = err;
        if (res != KErrAccessDenied && res != KWrongPassword && res != KNegativePasswordCheck) break;
        }
    s->iOptions = 0;
    reinterpret_cast<RHandleBase*>(client + 1)->Close();
    CleanupStack::PopAndDestroy(&lib);
    return res;
#endif
    }

static void CloseResource(TAny* aOffset) { CCoeEnv::Static()->DeleteResourceFile(reinterpret_cast<TInt>(aOffset)); }
static void OpenResourceLC()
    {
    const TInt offset = CCoeEnv::Static()->AddResourceFileL(_L("Z:\\resource\\secuistyle.rsc"));
    CleanupStack::PushL(TCleanupItem(CloseResource, reinterpret_cast<TAny*>(offset)));
    }

// The wrong code limit row: the standard page with a choice list, Off or 3 to 20 tries.
static void LimitL()
    {
    CRepository* rep = CRepository::NewLC(KCRUidWipe);
    OpenResourceLC();
    CDesCArrayFlat* items = new (ELeave) CDesCArrayFlat(8);
    CleanupStack::PushL(items);
    items->AppendL(_L("Off"));
    for (TInt i = KLimitMin; i <= KLimitMax; ++i)
        {
        TBuf<16> t;
        t.Format(_L("%d tries"), i);
        items->AppendL(t);
        }
    TInt limit = 0;
    rep->Get(KWipeLimit, limit);
    TInt index = limit < KLimitMin ? 0 : Min(limit, KLimitMax) - KLimitMin + 1;
    CAknRadioButtonSettingPage* page = new (ELeave) CAknRadioButtonSettingPage(R_SUIS_LIMIT, index, items);
    if (page->ExecuteLD(CAknSettingPage::EUpdateWhenAccepted))
        {
        User::LeaveIfError(rep->Set(KWipeLimit, index ? index - 1 + KLimitMin : 0));
        rep->Set(KWipeCount, 0);
        }
    CleanupStack::PopAndDestroy(3, rep);     // items, resource, rep
    }

static TBool AskSecretL(const TDesC& aPrompt, TDes& aText)
    {
    TBuf<KMsgMax> typed;
    CAknTextQueryDialog* q = CAknTextQueryDialog::NewL(typed);
    q->PrepareLC(R_SUIS_SECRET);
    q->SetPromptL(aPrompt);
    q->SetMaxLength(KMsgMax);
    const TBool ok = q->RunLD();
    NormalizeMessage(typed, aText);
    typed.FillZ();
    return ok;
    }

static void TurnOffL(CRepository& aRep, TUint32 aHashKey, const TDesC& aTitle, const TDesC& aAsk)
    {
    HBufC* ask = aAsk.AllocLC();
    CAknMessageQueryDialog* q = CAknMessageQueryDialog::NewL(*ask);
    q->PrepareLC(R_AVKON_MESSAGE_QUERY_DIALOG);
    q->SetHeaderTextL(aTitle);
    q->ButtonGroupContainer().SetCommandSetL(R_AVKON_SOFTKEYS_OK_CANCEL);
    const TInt ok = q->RunLD();
    CleanupStack::PopAndDestroy(ask);
    if (ok) User::LeaveIfError(aRep.Set(aHashKey, KNullDesC8));
    }

// The duress PIN row when one is set.
static void PinOffL()
    {
    CRepository* rep = CRepository::NewLC(KCRUidWipe);
    TurnOffL(*rep, KWipeHash, _L("Duress PIN"), _L("Remove the duress PIN?"));
    CleanupStack::PopAndDestroy(rep);
    }

// The remote wipe row: off -> asks the message twice, shown as stars; on -> asks to turn it off.
static void RemoteL()
    {
    CRepository* rep = CRepository::NewLC(KCRUidWipe);
    if (HasSecret(*rep, KWipeMsgHash))
        {
        TurnOffL(*rep, KWipeMsgHash, _L("Remote wipe"), _L("Turn it off? The phone will no longer react to the message."));
        }
    else
        {
        OpenResourceLC();
        TBuf<KMsgMax> text, again;
        TPtrC prompt(_L("Remote wipe message (8 to 20 characters):"));
        while (AskSecretL(prompt, text))
            {
            if (text.Length() < KMsgMin) { prompt.Set(_L("Too short, at least 8 characters:")); continue; }
            if (!AskSecretL(_L("Same message again:"), again)) break;
            if (text != again) { prompt.Set(_L("Not the same. Remote wipe message:")); continue; }
            User::LeaveIfError(SetSecretL(*rep, KWipeMsgHash, KWipeMsgSalt, text));
            break;
            }
        text.FillZ(); again.FillZ();
        CleanupStack::PopAndDestroy();       // resource
        }
    CleanupStack::PopAndDestroy(rep);
    }

// The text of a row; EFalse = the feature is off, so no row.
static TBool RowValue(TInt aPage, TDes& aValue)
    {
    CCoeEnv* env = CCoeEnv::Static();
    if (!env || WipeMode(env->FsSession()) == EWipeOff) return EFalse;
    CRepository* rep = NULL;
    TRAPD(err, rep = CRepository::NewL(KCRUidWipe));
    if (err != KErrNone) return EFalse;
    TInt limit = 0;
    rep->Get(KWipeLimit, limit);
    if (aPage == CWipeUi::EPagePin) aValue.Copy(HasSecret(*rep, KWipeHash) ? _L("Set") : _L("Not set"));
    else if (aPage == CWipeUi::EPageRemote) aValue.Copy(HasSecret(*rep, KWipeMsgHash) ? _L("On") : _L("Off"));
    else if (limit == 0) aValue.Copy(_L("Off"));
    else aValue.Num(limit);
    delete rep;
    return ETrue;
    }

// gslistbox.dll (111.040.1511): CGSListBoxItemTextArray and its items, from its code.
struct TGsItem
    {
    TAny* iVtbl;
    TInt iValuePos;          // where the value starts in iText
    HBufC* iText;            // " \t<caption>\t\t<value>"
    TInt iHidden;
    TInt iId;
    TInt iValueLen;
    };
struct TGsArray
    {
    TAny* iVtbl;
    TAny* iVtbl2;
    RPointerArray<TGsItem> iAll;
    RPointerArray<TGsItem> iVisible;
    };
const TInt KGsRemoteLock = 18;       // the stock item "Remote phone locking"
const TInt KGsFirst = 40, KGsRows = 3;   // our ids; the page's own go up to 18, it ignores the others
// the list container of the page
const TInt KOffGsListBox = 52, KOffGsArray = 108;

static void AddRowsL(TGsArray* aArray)
    {
    if (aArray->iAll.Count() == 0) return;
    TInt at = aArray->iAll.Count() - 1;
    for (TInt i = 0; i < aArray->iAll.Count(); ++i) if (aArray->iAll[i]->iId == KGsRemoteLock) at = i;
    TInt vis = 0;                    // behind the last visible item up to there
    for (TInt i = 0; i <= at; ++i)
        {
        const TInt v = aArray->iVisible.Find(aArray->iAll[i]);
        if (v >= 0) vis = v + 1;
        }
    for (TInt k = 0; k < KGsRows; ++k)
        {
        TBuf<32> value;
        if (!RowValue(k, value)) return;
        TGsItem* it = static_cast<TGsItem*>(User::AllocZL(sizeof(TGsItem)));
        CleanupStack::PushL(it);
        HBufC* text = HBufC::NewLC(100);
        TPtr t = text->Des();
        t.Copy(_L(" \t"));
        t.Append(k == 0 ? _L("Duress PIN") : k == 1 ? _L("Wrong code limit") : _L("Remote wipe"));
        t.Append(_L("\t\t"));
        it->iVtbl = aArray->iAll[0]->iVtbl;      // its destructor frees iText and the item
        it->iValuePos = t.Length();
        it->iId = KGsFirst + k;
        t.Append(value);
        it->iText = text;
        aArray->iAll.InsertL(it, at + 1 + k);
        const TInt err = aArray->iVisible.Insert(it, vis + k);
        if (err != KErrNone) { aArray->iAll.Remove(at + 1 + k); User::Leave(err); }
        CleanupStack::Pop(2, it);
        }
    }

// Ordinal 6: the list of the page Phone and SIM card was just created, before it is shown.
extern "C" EXPORT_C void SecUiStyleGsRows(TAny* aArray)
    {
    if (aArray) TRAP_IGNORE(AddRowsL(static_cast<TGsArray*>(aArray)));
    }

// Ordinal 7: an item of that page was chosen.
extern "C" EXPORT_C void SecUiStyleGsSelect(TInt aId, TAny* aContainer)
    {
    const TInt page = aId - KGsFirst;
    if (page < 0 || page >= KGsRows || !aContainer) return;
    TRAP_IGNORE(AskAndOpenL(page));
    TState* s = State(EFalse);
    if (s && s->iRight)
        {
        s->iRight = EFalse;
        TRAPD(err, page == CWipeUi::EPagePin ? PinOffL() : page == CWipeUi::EPageLimit ? LimitL() : RemoteL());
        if (err != KErrNone && CCoeEnv::Static()) CCoeEnv::Static()->HandleError(err);
        }
    TUint8* c = static_cast<TUint8*>(aContainer);
    TGsArray* a = *reinterpret_cast<TGsArray**>(c + KOffGsArray);
    for (TInt i = 0; a && i < a->iAll.Count(); ++i)
        {
        TGsItem* it = a->iAll[i];
        TBuf<32> value;
        if (it->iId != aId || !RowValue(page, value)) continue;
        TPtr t = it->iText->Des();               // made by AddRowsL, long enough
        t.SetLength(it->iValuePos);
        t.Append(value);
        }
    CCoeControl* list = *reinterpret_cast<CCoeControl**>(c + KOffGsListBox);
    if (list) list->DrawDeferred();
    }

// ---- wipe: the message (rlock.exe, patched, see patch_wipe.py) -----------------------------------
// rlock.exe is the phone's own remote locking. It has no CCoeEnv, only an active scheduler.
static TWipeMode WipeModeNoEnv()
    {
    RFs fs;
    if (fs.Connect() != KErrNone) return EWipeOff;
    const TWipeMode m = WipeMode(fs);
    fs.Close();
    return m;
    }

const TInt KWatchOnly = 2;

// Ordinal 8: aState = remote locking on (1) or off (0). 2 = off, but watch the Inbox all the same.
// Always when the feature is on: rlock.exe does not hear about changes of our settings.
extern "C" EXPORT_C TInt SecUiStyleSmsArm(TInt aState)
    {
    return aState ? 1 : WipeModeNoEnv() != EWipeOff ? KWatchOnly : 0;
    }

static void CheckMessageL(const TDesC& aText)
    {
    TBuf<KMsgMax> norm;
    NormalizeMessage(aText, norm);
    if (norm.Length() < KMsgMin) return;
    const TWipeMode mode = WipeModeNoEnv();
    if (mode == EWipeOff) return;
    CRepository* rep = CRepository::NewLC(KCRUidWipe);
    if (IsSecretL(*rep, KWipeMsgHash, KWipeMsgSalt, norm)) TriggerL(*rep, _L("Remote wipe message"), mode, ETrue);
    CleanupStack::PopAndDestroy(rep);
    }

// Ordinal 9: a message of at most 20 characters arrived. Returns whether the stock check goes on: yes
// when remote locking is on, also after our message (the same text may be used for both).
extern "C" EXPORT_C TBool SecUiStyleSmsHook(TInt aState, const TDesC* aText)
    {
    if (aText) TRAP_IGNORE(CheckMessageL(*aText));
    return aState != KWatchOnly;
    }
