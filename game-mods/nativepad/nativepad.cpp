/*
 * DualShock 3 for commercial Symbian games: GT Racing Motor Academy HD,
 * Rally Master Pro, Dungeon Hunter 2 HD, Galaxy on Fire.
 *
 * The DLL stands in for remconinterfacebase.dll, from which each of these exes
 * imports the same two functions (ordinals 9 and 21), called once at start-up.
 * They go on to the real library; the call also starts the Bluetooth thread
 * and a timer on the game's own thread. Everything else is done from that
 * timer on the game's objects: no game code is changed. Addresses below are
 * those in the exe file (code from 0x8000), the loader moves them.
 *
 * Who is in control (gInput): a connected pad (phone keys and tilt off, the
 * on-screen controls hidden); else the slide-out keyboard while it is open
 * (tilt off); else tilt. Touch always works.
 *
 * The screen keeps a fixed brightness (nativelight.h); R3 or the L key switches Mid, High, phone.
 *
 * In menus a pointer is moved with the left stick, the D-pad or the arrow keys.
 */
#include <e32base.h>
#include <e32math.h>
#include <e32property.h>
#include <es_sock.h>
#include <bt_sock.h>
#include <bt_subscribe.h>
#include <f32file.h>
#include <coecntrl.h>
#include <coeaui.h>
#include <coemain.h>
#include <w32std.h>
#include <remconinterfaceselector.h>

/* DualShock 3 buttons: report bytes 2, 3, 4 */
enum { BSelect = 1, BL3 = 2, BR3 = 4, BStart = 8, BUp = 0x10, BRight = 0x20, BDown = 0x40, BLeft = 0x80,
       BL2 = 0x100, BR2 = 0x200, BL1 = 0x400, BR1 = 0x800,
       BTriangle = 0x1000, BCircle = 0x2000, BCross = 0x4000, BSquare = 0x8000, BPs = 0x10000 };


/* worker -> game */
static volatile TInt gPressed;           // buttons that went down since the game last looked: a slow picture must not lose a tap
struct TPad { TUint32 iMark; TInt iConnected, iButtons, iLx, iLy, iRx, iRy; };
static volatile TPad gPad = { 0x33534450, 0, 0, 128, 128, 128, 128 };     // the mark ("PDS3") lets a test find it in memory
static volatile TUint32 gReports;
/* game thread only */
enum TInput { ETilt = 1, EKeys, EPad };
static TInt gInput = ETilt;
static TInt gKeys;              // phone keys held, as pad buttons
static TUint32 gCode, gData;    // where the exe's code and data are now

/* ---- log: E:\gamepad.log, rewritten at each start ------------------------ */
static void Log(const char *aText, TInt aValue)
{
    static TBool started = EFalse;
    RFs fs; RFile f;
    if (fs.Connect() != KErrNone) return;
    _LIT(KLog, "e:\\gamepad.log");
    TInt err = started ? f.Open(fs, KLog, EFileWrite | EFileShareAny) : f.Replace(fs, KLog, EFileWrite | EFileShareAny);
    if (err == KErrNone) {
        started = ETrue;
        TInt pos = 0; f.Seek(ESeekEnd, pos);
        TBuf8<160> b;
        b.AppendNum((TInt)(User::NTickCount() / 1000)); b.Append(' ');
        b.Append(TPtrC8((const TUint8 *)aText)); b.Append(' '); b.AppendNum(aValue); b.Append('\n');
        f.Write(b); f.Close();
    }
    fs.Close();
}

#include "../../common/nativelight/nativelight.h"

/* ---- Bluetooth worker ---------------------------------------------------- */
static const TUint8 KEnable[] = { 0x53, 0xF4, 0x42, 0x03, 0x00, 0x00 };   // start sending reports

static void Report(const TUint8 *aData, TInt aLen)      // after the 0xA1 byte
{
    if (aLen < 48 || aData[0] != 0x01) return;
    gPad.iButtons = aData[2] | aData[3] << 8 | (aData[4] & 1) << 16;
    gPressed |= gPad.iButtons;
    gPad.iLx = aData[6]; gPad.iLy = aData[7]; gPad.iRx = aData[8]; gPad.iRy = aData[9];
    ++gReports;
}

class CReader : public CActive {
public:
    CReader(RSocket &aSock, TBool aIntr) : CActive(EPriorityStandard), iDead(EFalse), iSock(aSock), iIntr(aIntr)
    { CActiveScheduler::Add(this); }
    ~CReader() { Cancel(); }
    void Start() { iDead = EFalse; Arm(); }
    TBool iDead;
private:
    void Arm() { iBuf.Zero(); iSock.Recv(iBuf, 0, iStatus); SetActive(); }
    void RunL();
    void DoCancel() { iSock.CancelRecv(); }
    RSocket &iSock; TBool iIntr; TBuf8<1024> iBuf;
};

class CLink : public CActive {
public:
    static CLink *NewL()
    {
        CLink *s = new (ELeave) CLink;
        CleanupStack::PushL(s);
        User::LeaveIfError(s->iServ.Connect());
        User::LeaveIfError(s->iTimer.CreateLocal());
        s->iCtrlReader = new (ELeave) CReader(s->iCtrl, EFalse);
        s->iIntrReader = new (ELeave) CReader(s->iIntr, ETrue);
        s->iWatch = CPeriodic::NewL(CActive::EPriorityStandard);
        s->iWatch->Start(1000000, 1000000, TCallBack(&CLink::Watch, s));
        CleanupStack::Pop(s);
        return s;
    }
    void Listen()
    {
        TInt err = OpenListener(iListenCtrl, 0x11);
        if (err == KErrNone) err = OpenListener(iListenIntr, 0x13);
        if (err == KErrNone) err = iCtrl.Open(iServ);
        if (err != KErrNone) { Retry("listen error", err); return; }
        iListenCtrl.Accept(iCtrl, iStatus);
        iState = EAcceptCtrl;
        SetActive();
        if (iLastError != 0) { iLastError = 0; Log("listening, press PS on the pad", 0); }
    }
    void Lost(TInt aErr) { if (iState == EUp) { iState = EIdle; Log("pad gone", aErr); Retry("", 0); } }
private:
    enum TState { EIdle, EAcceptCtrl, EAcceptIntr, ESendEnable, ESendLight, EUp, EWait };
    CLink() : CActive(EPriorityStandard), iStuck(0), iLights(0), iState(EIdle), iLastError(1) { CActiveScheduler::Add(this); }
    TInt OpenListener(RSocket &aSock, TInt aPsm)
    {
        TInt err = aSock.Open(iServ, KBTAddrFamily, KSockSeqPacket, KL2CAP);
        if (err != KErrNone) return err;
        TBTServiceSecurity sec;
        sec.SetAuthentication(EFalse); sec.SetEncryption(EFalse); sec.SetAuthorisation(EFalse);
        TL2CAPSockAddr a;
        a.SetPort(aPsm); a.SetSecurity(sec);
        err = aSock.Bind(a);
        return err == KErrNone ? aSock.Listen(1) : err;
    }
    void CloseAll()
    {
        iCtrlReader->Cancel(); iIntrReader->Cancel();
        iIntr.Close(); iCtrl.Close(); iListenIntr.Close(); iListenCtrl.Close();
    }
    void Retry(const char *aWhat, TInt aErr)
    {
        gPad.iConnected = 0; gPad.iButtons = 0; gPad.iLx = gPad.iLy = gPad.iRx = gPad.iRy = 128;
        if (aErr != 0 && aErr != iLastError) { iLastError = aErr; Log(aWhat, aErr); }
        CloseAll();
        iTimer.After(iStatus, 2000000);
        iState = EWait;
        SetActive();
    }
    void DoCancel()
    {
        switch (iState) {
        case EAcceptCtrl: iListenCtrl.CancelAccept(); break;
        case EAcceptIntr: iListenIntr.CancelAccept(); break;
        case ESendEnable: case ESendLight: iCtrl.CancelWrite(); break;
        case EWait: iTimer.Cancel(); break;
        default: break;
        }
    }
    /* a pad that opens only half of the connection must not block the next try */
    static TInt Watch(TAny *aSelf)
    {
        CLink *s = (CLink *)aSelf;
        /* the pad ignores the light command until it is sending reports; again a few times to be sure */
        if (s->iState == EUp && gReports > 0 && s->iLights < 3) { ++s->iLights; s->SendLight(); return 1; }
        if (s->iState != EAcceptIntr && s->iState != ESendEnable && s->iState != ESendLight) s->iStuck = 0;
        else if (++s->iStuck > 5) { s->iStuck = 0; s->Cancel(); s->Retry("connection incomplete", KErrTimedOut); }
        return 1;
    }
    TInt RunError(TInt) { return KErrNone; }
    void CheckDead() { if (iCtrlReader->iDead || iIntrReader->iDead) Lost(KErrDisconnected); }
    void SendLight()        // light 1 steady, no rumble
    {
        static const TUint8 led[5] = { 0xFF, 0x27, 0x10, 0x00, 0x32 };
        Mem::FillZ(iOut, sizeof(iOut));
        iOut[0] = 0x52; iOut[1] = 0x01; iOut[11] = 2;
        for (TInt i = 0; i < 4; ++i) Mem::Copy(iOut + 12 + i * 5, led, 5);
        iPtr.Set(iOut, sizeof(iOut));
        iCtrl.Write(iPtr, iStatus);
        iState = ESendLight; SetActive();
    }
    void RunL()
    {
        const TInt err = iStatus.Int();
        switch (iState) {
        case EWait: Listen(); break;
        case EAcceptCtrl:
            if (err != KErrNone) { Retry("accept control", err); break; }
            if (iIntr.Open(iServ) != KErrNone) { Retry("socket", KErrNoMemory); break; }
            iListenIntr.Accept(iIntr, iStatus);
            iState = EAcceptIntr; SetActive();
            break;
        case EAcceptIntr:
            if (err != KErrNone) { Retry("accept data", err); break; }
            iPtr.Set(KEnable, sizeof(KEnable));
            iCtrl.Write(iPtr, iStatus);
            iState = ESendEnable; SetActive();
            iCtrlReader->Start(); iIntrReader->Start();
            break;
        case ESendEnable:
            if (err != KErrNone) { Retry("start pad", err); break; }
            iState = EUp; gPad.iConnected = 1; iLastError = 1; iLights = 0; gReports = 0;
            Log("pad connected", err);
            CheckDead();
            break;
        case ESendLight:
            iState = EUp;
            Log("light sent", err);
            CheckDead();
            break;
        default: break;
        }
    }
    RSocketServ iServ; RTimer iTimer;
    RSocket iCtrl, iIntr, iListenCtrl, iListenIntr;
    CReader *iCtrlReader, *iIntrReader;
    CPeriodic *iWatch; TInt iStuck, iLights;
    TState iState; TInt iLastError;
    TPtrC8 iPtr; TUint8 iOut[50];
};
static CLink *gLink;

void CReader::RunL()
{
    if (iStatus.Int() != KErrNone) { iDead = ETrue; gLink->Lost(iStatus.Int()); return; }
    if (iIntr && iBuf.Length() > 1 && iBuf[0] == 0xA1) Report(iBuf.Ptr() + 1, iBuf.Length() - 1);
    Arm();
}

static void WorkL()
{
    {       // for the emulator, whose Bluetooth crashes: an e:\\gamepad.off file keeps the radio out of it
        RFs fs; TUint att; _LIT(KOff, "e:\\gamepad.off");
        User::LeaveIfError(fs.Connect());
        const TBool off = fs.Att(KOff, att) == KErrNone;
        fs.Close();
        if (off) { Log("switched off by gamepad.off", 0); return; }
    }
    CActiveScheduler *as = new (ELeave) CActiveScheduler;
    CActiveScheduler::Install(as);
    TPckgBuf<TBTDevAddr> a;
    TInt err = RProperty::Get(KPropertyUidBluetoothCategory, KPropertyKeyBluetoothGetLocalDeviceAddress, a);
    if (err == KErrNone) {      // a DS3 only calls the address stored in it
        Log("this phone's Bluetooth address, first half", a()[0] << 16 | a()[1] << 8 | a()[2]);
        Log("second half", a()[3] << 16 | a()[4] << 8 | a()[5]);
    }
    gLink = CLink::NewL();
    gLink->Listen();
    CActiveScheduler::Start();
}

static TInt Worker(TAny *)
{
    CTrapCleanup *c = CTrapCleanup::New();
    if (!c) return KErrNoMemory;
    TRAPD(err, WorkL());
    if (err != KErrNone) Log("Bluetooth not available", err);
    return err;
}

const TInt KDeadZone = 14;      // of 128

/* ---- game side ------------------------------------------------------------ */
/* the slide-out keyboard: 1 open, 0 closed, -1 not known */
static TInt KeyboardOut()
{
    const TUid hwrm = { 0x10205047 };
    for (TUint key = 0x101; key <= 0x102; ++key) {          // grip status, flip status: 1 open, 2 closed
        TInt v = 0;
        if (RProperty::Get(hwrm, key, v) == KErrNone && (v == 1 || v == 2)) return v == 1;
    }
    return -1;
}

static inline TUint32 &U32(TUint32 a) { return *(TUint32 *)a; }
static inline float &F32(TUint32 a) { return *(float *)a; }
static inline TUint32 Code(TUint32 a) { return gCode + a - 0x8000; }

struct TGame {
    TUint32 iUid;
    TUint32 iUiVt;                      // the app UI's vtable
    TInt iView;                         // app UI -> view
    TBool iTilt;                        // the view listens to the accelerometer (object at view + 60)
    TPoint iSelect;                     // what Select taps in play; 0,0 nothing
    TPoint iBack, iPause;               // on-screen buttons that Circle (menus) and Start (play) press
    TBool (*iPlaying)(TUint32 aView);   // false: menus, pointer
    void (*iPlay)(TUint32 aView, TInt aButtons, TInt aOld, float aX, float aY);
    void (*iShow)(TUint32 aView, TBool aShow);      // the on-screen controls; called three times a second while playing
    void (*iMenu)(TUint32 aView);       // outside play, whatever the input
    TInt (*iTargets)(TUint32 aView, TRect *aRects, TInt aMax);  // the buttons that can be tapped now, for the D-pad
    TUint32 (*iAt)(TPoint aAt);     // what a tap there would reach, 0: nothing; a cheap test if the menu changed
    TPoint (*iBackAt)();                // where Circle taps, if that is not always iBack
    TBool iFly;                         // steers up and down too, although it listens to the accelerometer; X is not "continue"
    TBool (*iScroll)(TUint32 aView, const TRect &aFrom, TInt aDx, TInt aDy);    // moves a slider or a list at its end; true if it did
};
static TUint32 gView;
static TInt gPosX = 320 * 16, gPosY = 180 * 16;     // the pointer or the last tap in the menus, 1/16 pixel
static const TGame *gGame;

/* -- GT Racing -- */
static TUint32 GtGame() { return U32(gData + 0xafd8); }
static TBool GtPlaying(TUint32)
{
    const TUint32 g = GtGame();
    if (!g) return EFalse;
    const TInt top = (TInt)U32(g + 0x1ae4);
    if (top < 0 || top > 9) return EFalse;
    const TUint32 screen = U32(g + 0x1abc + 4 * top);
    return screen && U32(screen) == Code(0x1a2648);     // GS_Run
}
static void GtPlay(TUint32, TInt b, TInt old, float x, float)
{
    TUint32 pad = U32(GtGame() + 0x16f8);
    if (!pad || !(pad = U32(pad + 4))) return;
    static const TInt map[][2] = { { BSquare | BL2 | BDown, 4 }, { BCross | BR2 | BUp, 8 } };
    for (TInt i = 0; i < 2; ++i) {
        const TBool now = (b & map[i][0]) != 0, was = (old & map[i][0]) != 0;
        if (now) U32(pad + 16) |= map[i][1];
        else if (was) U32(pad + 20) |= map[i][1];
    }
    /* the game steers by the angle between Y and the other two axes, so they must be there: with zeros the smallest
       rest of Y is 90 degrees. Full lock is at 10 to 35 degrees by the sensitivity setting, after 1 degree of nothing */
    const TInt sens = (TInt)U32(gData + 0xa434 + 76);
    float deg = 0;
    if (x != 0) deg = (x < 0 ? -1.0f : 1.0f) + x * (10.0f + 35.0f * (100 - Max(0, Min(100, sens))) / 100.0f);
    TReal si, co;
    const TReal rad = (deg + (TInt)U32(gData + 0xa440)) * 0.01745329;
    Math::Sin(si, rad); Math::Cos(co, rad);
    F32(gData + 0xa420) = 0; F32(gData + 0xa424) = (float)si; F32(gData + 0xa428) = (float)co;
}
static void GtShow(TUint32, TBool aShow)
{
    static const char *const names[3] = { "HUD.AccelBrake", "HUD.Direction", "HUD.Gears" };
    static TInt hidden = 0;
    const TUint32 movie = U32(GtGame() + 0x1a48);
    if (!movie) return;
    TAny *(*find)(TUint32, const char *) = (TAny *(*)(TUint32, const char *))(Code(0x1397ec) | 1);
    for (TInt i = 0; i < 3; ++i) {
        if (aShow && !(hidden & 1 << i)) continue;
        TUint8 *c = (TUint8 *)find(movie, names[i]);
        if (!c) continue;
        if (aShow) { c[222] = 1; hidden &= ~(1 << i); }
        else if (c[222]) { c[222] = 0; hidden |= 1 << i; }
    }
}

/* Both Gameloft games draw their menus with gameswf: a tree of characters. Walk it and ask each one if it takes taps and
   how big it is. (Trying taps on a grid finds the same buttons, but takes up to 2.8 s on the phone.) */
const TInt KMaxTargets = 40;
static TPoint gTargetAt[KMaxTargets];          // where to tap each of them
static TRect gTargets[KMaxTargets];
static TInt gTargetCount, gSelected = -1;       // gSelected: index in gTargets, -1: the free pointer
static TInt gNodes, gHits;
/* iX0.. : pixels to twips; iSprite: the vtable of a character with children. The games have different versions of
   gameswf: iBound, iTakes are slots of the vtable; iVisible, iMatrix, iKids places in a character; iSkip: no button for us;
   iColour: a character to its colour change (times, plus for red, green, blue, alpha) with that of all around it */
struct THit {
    TUint32 iRoot, iFn, iSprite, iColour;
    TInt iBound, iTakes, iVisible, iMatrix, iKids;
    const char *(*iName)(TUint32 aChar);
    TBool (*iSkip)(TUint32 aChar);
    float iX0, iY0, iXs, iYs;
};
static TUint32 HitAt(const THit &h, TInt x, TInt y)
{
    ++gHits;
    return ((TUint32 (*)(TUint32, float, float))h.iFn)(h.iRoot, (x - h.iX0) * h.iXs, (y - h.iY0) * h.iYs);
}
struct TMat { float a, b, x, c, d, y; };
static void Times(TMat &r, const TMat &m, const TMat &n)        // first n, then m
{
    r.a = m.a * n.a + m.b * n.c; r.b = m.a * n.b + m.b * n.d; r.x = m.a * n.x + m.b * n.y + m.x;
    r.c = m.c * n.a + m.d * n.c; r.d = m.c * n.b + m.d * n.d; r.y = m.c * n.x + m.d * n.y + m.y;
}
/* where a character is on the screen; its bounds (x0, x1, y0, y1) are in the space of its parent, aOuter */
static TBool Place(const THit &h, TUint32 aChar, const TMat &aOuter, TRect &aRect)
{
    float b[4] = { 0, 0, 0, 0 };
    ((void (*)(TUint32, float *))U32(U32(aChar) + h.iBound))(aChar, b);
    if (!(b[1] > b[0] && b[3] > b[2] && b[0] > -1e6f && b[1] < 1e6f && b[2] > -1e6f && b[3] < 1e6f)) return EFalse;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (TInt i = 0; i < 4; ++i) {
        const float px = b[i & 1], py = b[2 + (i >> 1)];
        const float x = (aOuter.a * px + aOuter.b * py + aOuter.x) / h.iXs + h.iX0, y = (aOuter.c * px + aOuter.d * py + aOuter.y) / h.iYs + h.iY0;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    if (x1 < 4 || y1 < 4 || x0 > 636 || y0 > 356) return EFalse;
    aRect = TRect(Max(0, (TInt)x0), Max(0, (TInt)y0), Min(640, (TInt)x1), Min(360, (TInt)y1));
    return aRect.Width() >= 8 && aRect.Height() >= 8;
}
/* closed dialogs stay where they are, only faded out */
static TBool Faded(const THit &h, TUint32 aChar)
{
    const float *colour = ((const float *(*)(TUint32))h.iColour)(aChar);
    return colour[6] * 255.0f + colour[7] < 8.0f;
}
static void Walk(const THit &h, TUint32 aChar, const TMat &aOuter, TInt aDepth, TUint32 *aIds, TRect *aRects, TInt aMax, TInt &aCount)
{
    if (!aChar || !*(TUint8 *)(aChar + h.iVisible) || aDepth > 24 || ++gNodes > 3000) return;
    const TBool sprite = U32(aChar) == h.iSprite;
    const TUint32 kids = sprite ? U32(aChar + h.iKids) : 0;
    const TInt n = kids ? (TInt)U32(aChar + h.iKids + 4) : 0;
    if (h.iSkip && h.iSkip(aChar)) return;
    TMat inner;
    if (n > 0) Times(inner, aOuter, *(const TMat *)U32(aChar + h.iMatrix));
    if (aDepth && ((TInt (*)(TUint32))U32(U32(aChar) + h.iTakes))(aChar)) {      // takes taps; what is inside belongs to it
        TRect r;
        TBool found = EFalse;
        for (TInt i = 0; i < n && !found; ++i) {
            const TUint32 kid = U32(kids + 4 * i);
            if (kid && TPtrC8((const TUint8 *)h.iName(kid)) == _L8("hitzone"))
                found = Place(h, kid, inner, r);
        }
        if (found && Faded(h, aChar)) return;       // without a hitzone it is an invisible tap area over a picture
        if (!found) found = Place(h, aChar, aOuter, r);
        if (found && aCount < aMax) { aIds[aCount] = aChar; aRects[aCount++] = r; }
        return;
    }
    if (n <= 0) return;
    if (Faded(h, aChar)) return;
    for (TInt i = 0; i < n; ++i) Walk(h, U32(kids + 4 * i), inner, aDepth + 1, aIds, aRects, aMax, aCount);
}
static TInt HitTargets(const THit &h, TRect *aRects, TInt aMax)
{
    TUint32 ids[KMaxTargets];
    TInt n = 0, m = 0;
    const TMat one = { 1, 0, 0, 0, 1, 0 };
    gNodes = gHits = 0;
    Walk(h, h.iRoot, one, 0, ids, aRects, Min(aMax, KMaxTargets), n);
    for (TInt i = 0; i < n; ++i) {
        const TRect a = aRects[i];
        if (a.Width() * a.Height() >= 640 * 360 / 2 || a.Width() >= 560) continue;      // "touch anywhere" is no button
        /* the middle, or if that is a hole, a point around it; if none hits, something lies over the button */
        static const TInt8 KTry[5][2] = { { 0, 0 }, { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
        for (TInt k = 0; k < 5; ++k) {
            const TPoint p(a.Center().iX + KTry[k][0] * a.Width() / 4, a.Center().iY + KTry[k][1] * a.Height() / 4);
            if (HitAt(h, p.iX, p.iY) != ids[i]) continue;
            aRects[m] = a; gTargetAt[m++] = p;
            break;
        }
    }
    return m;
}
static const char *GtName(TUint32 aChar) { return ((const char *(*)(TUint32))(Code(0x27e58) | 1))(aChar + 120); }
static TBool GtHit(THit &h)
{
    const TUint32 g = GtGame();
    if (!g) return EFalse;
    const TInt top = (TInt)U32(g + 0x1ae4);
    if (top < 0 || top > 9) return EFalse;
    const TUint32 screen = U32(g + 0x1abc + 4 * top);
    if (!screen) return EFalse;
    const TUint32 touch = U32(U32(screen) + 48) - gCode + 0x8000;       // the screen's touch handler tells where its movie is
    const TUint32 fx = touch == 0x84fd9 ? U32(screen + 248)
                     : touch == 0x839f9 || touch == 0x85d39 || touch == 0x84b69 ? U32(screen + 236) : 0;
    const TUint32 root = fx && U32(fx + 64) ? U32(fx + 60) : 0;
    if (!root || !U32(root + 16) || !U32(root + 12) || !U32(root + 44) || !U32(root + 48)) return EFalse;
    const TUint32 b = U32(root + 12) + 180;     // the movie's size: x0, x1, y0, y1 in twips
    h.iRoot = U32(root + 16); h.iFn = U32(U32(h.iRoot) + 96); h.iSprite = Code(0x1b3b78);
    h.iBound = 292; h.iTakes = 336; h.iVisible = 222; h.iMatrix = 144; h.iKids = 236; h.iName = GtName; h.iSkip = NULL; h.iColour = Code(0xccca8) | 1;
    h.iX0 = (float)(TInt)U32(root + 36); h.iY0 = (float)(TInt)U32(root + 40);
    h.iXs = (F32(b + 4) - F32(b)) / (float)(TInt)U32(root + 44); h.iYs = (F32(b + 12) - F32(b + 8)) / (float)(TInt)U32(root + 48);
    return ETrue;
}
static TInt GtTargets(TUint32, TRect *aRects, TInt aMax) { THit h; return GtHit(h) ? HitTargets(h, aRects, aMax) : 0; }
static TUint32 GtAt(TPoint aAt) { THit h; return GtHit(h) ? HitAt(h, aAt.iX, aAt.iY) : 0; }

/* -- Rally Master Pro -- */
static TUint32 RmInput(TUint32 v) { const TUint32 a = U32(v + 104); return a ? U32(a + 64) : 0; }
static TBool RmPlaying(TUint32 v)
{
    const TUint32 in = RmInput(v), screen = in ? U32(in + 100) : 0;
    /* ModGame; its state bits: 0 the pause menu, 10 and 14 other buttons, 17 and up boxes with buttons over the race */
    return screen && U32(screen) == Code(0x14c728) && !(U32(screen + 28) & 0xfffe4401);
}
static void RmPlay(TUint32 v, TInt b, TInt old, float x, float)
{
    static const TInt map[][2] = { { BCross | BR2 | BUp, 16 }, { BSquare | BL2 | BDown, 17 } };
    for (TInt i = 0; i < 2; ++i) {
        const TBool now = (b & map[i][0]) != 0, was = (old & map[i][0]) != 0;
        if (now != was) ((void (*)(TUint32, TInt))(Code(now ? 0xa328 : 0xa35c) | 1))(v, map[i][1]);
    }
    if (!*(TUint8 *)(gData + 0xa40)) {          // "Digital" is chosen in Controls: only left and right, as the arrows on the screen
        const TUint32 screen = U32(RmInput(v) + 100);
        *(TUint8 *)(screen + 93) = x < -0.35f; *(TUint8 *)(screen + 94) = x > 0.35f;
    }
    gPosX = 90 * 16; gPosY = 343 * 16;          // the pause menu starts at Back, not at Abort
    /* the game multiplies the tilt by its sensitivity setting and the car's handling and cuts it off at 1: undo that, so
       that the end of the stick is full lock. A tilt of exactly 0 would leave the wheels where they were. */
    float gain = 2.0f;
    if (U32(gData + 0xcc44)) gain += 0.035f * *(TInt16 *)(gData + 0xa42) * ((float (*)())(Code(0xc11a8) | 1))();
    if (!(gain >= 1.0f && gain <= 20.0f)) gain = 2.35f;
    F32(v + 84) = 0; F32(v + 88) = x > -0.001f && x < 0.001f ? 0.0001f : x / gain; F32(v + 92) = 0;
}
/* the controls on the screen: without a picture the game draws nothing there. The brake pedal, its glow in the tutorial,
   and the arrows and pedals of the "Digital" setting */
static void RmShow(TUint32, TBool aShow)
{
    static const TUint16 at[8] = { 0x57ac, 0x57b0, 0x57b8, 0x57bc, 0x57c0, 0x5850, 0x5854, 0x5858 };
    static TUint32 kept[8];
    for (TInt i = 0; i < 8; ++i) {
        TUint32 &id = U32(gData + at[i]);
        if (!aShow && id != 0x7fffffff) { kept[i] = id; id = 0x7fffffff; }
        else if (aShow && id == 0x7fffffff) id = kept[i];
    }
}

/* The buttons: every touch area of the game (x, y, width, height as 16 bit numbers, hit flag at +8) is asked by one
   function, and patch.py makes that function end in RmAsked. So "the finger moved" far outside the screen makes the
   screen or box on top ask all the buttons it listens to at the moment, and we note them. */
struct TArea { TUint32 iId; TRect iRect; };
static TArea gAreas[KMaxTargets];
static TInt gAreaCount = -1;                    // -1: not asking
static TUint32 RmAsked(TUint32 a)
{
    if (gAreaCount < 0) return *(TUint8 *)(a + 8);
    const TUint16 *p = (const TUint16 *)a;
    TRect r(TPoint(p[0], p[1]), TSize(p[2], p[3]));
    r.Intersection(TRect(0, 0, 640, 360));
    TInt i = 0;
    while (i < gAreaCount && gAreas[i].iRect != r) ++i;
    if (i == gAreaCount && i < KMaxTargets && r.Width() >= 12 && r.Height() >= 12) { gAreas[i].iId = a; gAreas[i].iRect = r; ++gAreaCount; }
    return 0;
}
static TUint32 RmArea(TUint32 a, TInt aField) { const TUint32 o = U32(gData + a); return o ? U32(o + aField) : 0; }
static TInt RmAsk(TUint32 v)
{
    const TUint32 in = RmInput(v), screen = in ? U32(in + 100) : 0;
    if (!screen) return 0;
    const TUint32 vt = U32(screen);
    const TBool race = vt == Code(0x14c728);
    gAreaCount = 0;
    /* the race and the menus have their own functions for this, both are in every screen's vtable */
    if (race) ((void (*)(TUint32, TInt, TInt, TInt))U32(vt + 40))(screen, 60000, 60000, 0);
    else ((void (*)(TUint32, TInt, TInt))U32(vt + 28))(screen, 60000, 60000);
    /* the switches in Controls and Sound are only asked when a finger comes down. Not on other screens: there a finger
       anywhere can mean "continue" */
    if (race && U32(screen + 28) & 1) ((void (*)(TUint32, TInt, TInt, TInt))U32(vt + 36))(screen, 60000, 60000, 0);
    else if (vt == Code(0x159818)) ((void (*)(TUint32, TInt, TInt))U32(vt + 24))(screen, 60000, 60000);
    TInt n = gAreaCount;
    gAreaCount = -1;
    /* leave out sliders (a tap does nothing useful) and switches that are off duty */
    TUint32 out[10];
    TInt k = 0;
    for (TInt i = 0; i < 5; ++i) out[k++] = RmArea(0x62c8 + 4 * i, 4);
    const TBool digital = *(TUint8 *)(gData + 0x4ea8);
    if (!*(TUint8 *)(gData + 0xa34)) { out[k++] = U32(gData + 0x62e0); out[k++] = U32(gData + 0x62e4); }        // all sound off: effects, music
    if (digital) out[k++] = U32(gData + 0x62e8);                                                                // autogas
    if (digital && *(TUint8 *)(gData + 0x4eaa)) out[k++] = U32(gData + 0x62ec);
    if (!digital) out[k++] = U32(gData + 0x62f0);
    TInt m = 0;
    for (TInt i = 0; i < n; ++i) {
        TInt o = 0;
        while (o < k && out[o] != gAreas[i].iId) ++o;
        if (o == k) gAreas[m++] = gAreas[i];
    }
    return m;
}
static TInt RmTargets(TUint32 v, TRect *aRects, TInt aMax)
{
    const TInt n = Min(RmAsk(v), aMax);
    static TBool begun = EFalse;
    if (n && !begun) { begun = ETrue; gPosY = 120 * 16; }       // the main menu starts at Start
    for (TInt i = 0; i < n; ++i) aRects[i] = gAreas[i].iRect;
    return n;
}
static TUint32 RmAt(TPoint aAt)
{
    const TInt n = RmAsk(gView);
    for (TInt i = 0; i < n; ++i) if (gAreas[i].iRect.Contains(aAt)) return gAreas[i].iId ^ (n << 24) ^ (gAreas[i].iRect.iTl.iX << 10) ^ gAreas[i].iRect.iTl.iY;
    return 0;
}

/* -- Dungeon Hunter 2: has gamepad code of its own, only nothing on Symbian fed it -- */
static TUint32 DhPad() { const TUint32 m = U32(gData + 0x5955c); return m ? m + 3664 : 0; }
static TUint32 DhMovies();
static TUint32 DhActive(TInt &aAt);
/* the HUD is there: the game hides it during dialogs, tutorials and cutscenes, which wait for a tap */
static TBool DhHud(TUint32 aHolder)
{
    static TBool seen = EFalse;
    static TInt count = 0;
    if (++count % 5) return seen;                   // ten times a second is enough for a search by name
    seen = EFalse;
    const TUint32 movie = U32(aHolder + 320);
    static const char *const names[4] = { "_root.menu_HUD_0", "_root.menu_HUD_1", "_root.menu_HUD_2", "_root.menu_HUD_3" };
    for (TInt i = 0; movie && !seen && i < 4; ++i) {
        const TUint8 *c = ((const TUint8 *(*)(TUint32, const char *))Code(0x3e75ac))(movie, names[i]);
        seen = c && c[155];
    }
    TInt at;
    if (seen && DhActive(at)) seen = EFalse;         // a question or a list over the game
    gPosX = 320 << 4; gPosY = (seen ? 100 : 300) << 4;      // the pause menu starts at Continue; in a dialog X taps here, not on SKIP
    return seen;
}
/* +296: 0 in the dungeon, 1 pause menu or loading screen, 3 character screen; the global is 0 in the main menu */
static TBool DhPlaying(TUint32)
{
    const TUint32 m = DhMovies();
    return U32(gData + 0x58aec) == 1 && m && U32(m + 296) == 0 && DhHud(m);
}
static TUint32 DhMovies()
{
    const TUint32 g = U32(gData + 0x492c + 80);     // the menu manager
    return g ? U32(g + 200) : 0;
}
static void DhPlay(TUint32, TInt b, TInt, float x, float y)
{
    const TUint32 p = DhPad();
    if (!p) return;
    /* the game's own button numbers: 0 attack, 2 3 1 the three skill slots, 8 faery spell, 6 use what is targeted, 10 potion */
    static const TInt map[][2] = { { BCross, 0 }, { BSquare, 2 }, { BTriangle, 3 }, { BCircle, 1 }, { BR1, 8 }, { BL1, 6 }, { BL2 | BR2, 10 } };
    *(TUint8 *)(p + 1880) = gInput != ETilt;
    for (TInt i = 0; i < 7; ++i) F32(p + 12 + 32 * map[i][1]) = b & map[i][0] ? 1.0f : 0.0f;
    F32(p + 1452) = x; F32(p + 1484) = y;
}
static void DhShow(TUint32, TBool aShow)
{
    static TBool hidden = EFalse;
    const TUint32 m = DhMovies(), movie = m ? U32(m + 320) : 0;
    if (!movie || (aShow && !hidden)) return;
    TAny *(*find)(TUint32, const char *) = (TAny *(*)(TUint32, const char *))Code(0x3e75ac);
    static const char *const names[4] = { "_root.menu_HUD_0.HUDelements.controls", "_root.menu_HUD_1.HUDelements.controls",
                                          "_root.menu_HUD_2.HUDelements.controls", "_root.menu_HUD_3.HUDelements.controls" };
    for (TInt i = 0; i < 4; ++i) {
        TUint8 *c = (TUint8 *)find(movie, names[i]);
        if (c) c[155] = (TUint8)aShow;
    }
    hidden = !aShow;
}

/* Each movie holds all of its menus and shows some. The children of the movie's root: +68 name, +155 visible */
static const char *DhName(TUint32 aClip)
{
    const TUint32 n = U32(aClip + 68);
    const char *t = !n ? NULL : *(const signed char *)(n + 4) == -1 ? (const char *)U32(n + 16) : (const char *)(n + 5);
    return t ? t : "";
}
static TBool DhNamed(TUint32 aClip, const char *aStart)
{
    const char *t = DhName(aClip);
    while (*aStart) if (*t++ != *aStart++) return EFalse;
    return ETrue;
}
static TUint32 DhRoot(TInt aAt)
{
    const TUint32 m = DhMovies(), fx = m ? U32(m + aAt) : 0, r = fx && U32(fx + 64) ? U32(fx + 60) : 0;
    return r && U32(r + 16) && U32(r + 12) && U32(r + 44) && U32(r + 48) ? r : 0;
}
/* the main menu's "More games!" and "Gameloft LIVE!" buttons only open a web shop and an online service */
static void DhMenu(TUint32)
{
    const TUint32 r = DhRoot(316);
    if (!r) return;
    const TUint32 c = U32(r + 16), list = U32(c + 168);
    const TInt n = (TInt)U32(c + 172);
    for (TInt i = 0; list && i < n; ++i) {
        const TUint32 k = U32(list + 4 * i);
        if (!k || U32(k) != Code(0x8a55b0) || !DhNamed(k, "menu_MainMenu")) continue;
        const TUint32 kids = U32(k + 168);
        const TInt m = (TInt)U32(k + 172);
        for (TInt j = 0; kids && j < m; ++j) {
            const TUint32 b = U32(kids + 4 * j);
            if (b && (DhNamed(b, "btn_MENU_MORE_GAMES") || DhNamed(b, "btn_GLLive"))) *(TUint8 *)(b + 155) = 0;
        }
    }
}
/* the first visible child whose name starts with one of aNames */
static TUint32 DhShown(TInt aAt, const char *const *aNames)
{
    const TUint32 r = DhRoot(aAt);
    if (!r) return 0;
    const TUint32 c = U32(r + 16), list = U32(c + 168);
    const TInt n = (TInt)U32(c + 172);
    for (; *aNames; ++aNames) for (TInt i = 0; list && i < n; ++i) {
        const TUint32 k = U32(list + 4 * i);
        if (k && *(const TUint8 *)(k + 155) && DhNamed(k, *aNames)) return k;
    }
    return 0;
}
/* what gets the taps now: one menu, or a whole movie. aAt: which movie. 0: nothing to choose from */
static TUint32 DhActive(TInt &aAt)
{
    static const char *const over[] = { "menu_confirm", "menu_Help", "menu_About", "menu_Achievements", "menu_Options", NULL };
    static const char *const load[] = { "menu_Loading", NULL };
    static const char *const pause[] = { "menu_hud_confirm", "menu_FastTravel", "menu_playlist", "menu_Ingame", NULL };
    static const char *const ask[] = { "menu_confirm2", NULL };
    static const char *const hero[] = { "menu_Merchant", "menu_Char", "menu_Inv", "menu_Skill", "menu_Faery", "menu_Quest", "menu_Map", "menu_Spec",
                                        "menu_Multi", "menu_Friend", NULL };
    static const char *const idle[] = { "menu_splash", "menu_StringLoading", "menu_VerificationLoading", NULL };      // "touch the screen", waiting
    TUint32 k;
    aAt = 308; if ((k = DhShown(308, over)) != 0) return k;
    if (DhShown(308, load)) return 0;
    aAt = 320; if ((k = DhShown(320, pause)) != 0) return k;
    aAt = 312; if ((k = DhShown(312, ask)) != 0) return k;
    if (DhShown(312, hero)) return U32(DhRoot(312) + 16);
    aAt = 316; if (!DhShown(316, idle) && (k = DhRoot(316)) != 0) return U32(k + 16);
    return 0;
}
/* invisible areas: the makers' corners in the pause menu; leftovers in the header of the quest journal (+64: parent) */
static TBool DhSkip(TUint32 aClip)
{
    if (!DhNamed(aClip, "btn")) return EFalse;
    if (DhNamed(aClip, "btn_Cheat") || DhNamed(aClip, "btn_ClickPreventer")) return ETrue;
    return (DhNamed(aClip, "btnStats") || DhNamed(aClip, "btnInventory")) && U32(aClip + 64) && DhNamed(U32(aClip + 64), "menu_QuestLog");
}
static TBool DhHit(THit &h)
{
    TInt at = 0;
    h.iRoot = DhActive(at);
    if (!h.iRoot) return EFalse;
    const TUint32 root = DhRoot(at), b = U32(root + 12) + 180;      // as in GT Racing: x0, x1, y0, y1 in twips
    h.iFn = U32(U32(h.iRoot) + 104); h.iSprite = Code(0x8a55b0); h.iColour = Code(0x425510);
    h.iBound = 300; h.iTakes = 348; h.iVisible = 155; h.iMatrix = 76; h.iKids = 168; h.iName = DhName; h.iSkip = DhSkip;
    h.iX0 = (float)(TInt)U32(root + 36); h.iY0 = (float)(TInt)U32(root + 40);
    h.iXs = (F32(b + 4) - F32(b)) / (float)(TInt)U32(root + 44); h.iYs = (F32(b + 12) - F32(b + 8)) / (float)(TInt)U32(root + 48);
    return ETrue;
}
static TInt DhTargets(TUint32, TRect *aRects, TInt aMax)
{
    THit h;
    if (DhHit(h)) return HitTargets(h, aRects, aMax);
    gPosX = 320 << 4; gPosY = 300 << 4;             // title, loading: a tap anywhere goes on
    return 0;
}
static TUint32 DhAt(TPoint aAt) { THit h; return DhHit(h) ? HitAt(h, aAt.iX, aAt.iY) : 0; }
/* Circle: No in a question, Continue in the pause menu, else the arrow in the corner, where SKIP is as well */
static TPoint DhBackAt()
{
    THit h;
    if (DhHit(h)) for (TInt i = 0; i < KMaxTargets && gTargetAt[i].iX >= 0; ++i) {
        const TUint32 id = HitAt(h, gTargetAt[i].iX, gTargetAt[i].iY);
        if (id && (DhNamed(id, "btn_no") || DhNamed(id, "btn_MENU_CONTINUE"))) return gTargetAt[i];
    }
    const TUint32 m = DhMovies();
    return m && U32(m + 296) == 1 ? TPoint(320, 100) : TPoint(25, 25);
}

/* -- Galaxy on Fire: the engine of Rally Master Pro, but each screen looks for its buttons in its own way. What they share
   is how they draw: patch.py sends the last look-up before each picture here (GfDrawn), so we know the pictures on the
   screen, their places and how opaque they are -- */
struct TDrawn { TInt iId; TRect iRect; TInt iAlpha; };
const TInt KMaxDrawn = 160;
static TDrawn gDrawn[2][KMaxDrawn];             // being filled, last complete
static TInt gDrawnCount[2] = { 0, 0 };
static TInt gFilling;
/* the size of picture aId (element of the list at aVector), 0 if there is none; aMaterial: the texture it is on */
static TSize GfSize(TUint32 aVector, TUint32 aId, TUint32 &aMaterial)
{
    if (aId >= U32(aVector)) return TSize(0, 0);
    const TUint32 picture = U32(U32(aVector + 4) + 4 * aId), mesh = picture ? U32(picture) : 0, corners = mesh ? U32(mesh + 4) : 0;
    if (!corners) return TSize(0, 0);
    aMaterial = U32(picture + 4);
    return TSize((TInt)U32(corners + 12) >> 8, (TInt)U32(corners + 28) >> 8);
}
static TPoint gGfKnob;                          // the knob of the last slider that was drawn
static TUint32 GfDrawn(TUint32 aVector, TUint32 aId, TUint32 aFrame, TUint32 aFrom)
{
    const TUint32 result = U32(aVector + 4) + 4 * aId;
    /* where each of the five functions keeps its matrix: scale x, 0, 0, x, 0, scale y, 0, y, ... (scale times 256) */
    TInt at;
    switch ((aFrom & ~1) - gCode + 0x8000) {
    case 0x13b3ea: at = 68; break;
    case 0x13b606: at = 64; break;
    case 0x13bc70: at = 92; break;
    case 0x13b878: case 0x13c340: at = 96; break;
    default: return result;
    }
    const TInt *m = (const TInt *)(aFrame - at);
    TUint32 material;
    const TSize size = GfSize(aVector, aId, material);
    TInt &n = gDrawnCount[gFilling];
    if (!size.iWidth || n >= KMaxDrawn || aId == 1) return result;      // 1: the tiles of the background
    TDrawn &d = gDrawn[gFilling][n];
    const TInt w = size.iWidth * m[0] / 256, h = size.iHeight * m[5] / 256;
    d.iId = aId; d.iAlpha = *(TUint8 *)(aVector - 368 + 36);
    d.iRect = TRect(Min(m[3], m[3] + w), Min(m[7], m[7] + h), Max(m[3], m[3] + w), Max(m[7], m[7] + h));
    if (n && gDrawn[gFilling][n - 1].iRect.Height() == 54 && d.iRect.Width() < 40 && gDrawn[gFilling][n - 1].iRect.Contains(d.iRect.Center())) gGfKnob = d.iRect.Center();
    if (d.iRect.Width() >= 18 && d.iRect.Height() >= 18) ++n;
    /* the selected button is drawn as if a finger were on it. The game loads the two pictures of a button one after the
       other: for the buttons at the bottom the lit one is the second, for the others the first */
    if (gSelected >= 0 && gInput != ETilt && d.iAlpha >= 100 && d.iRect == gTargets[gSelected] && d.iRect.Height() != 26) {
        const TUint32 lit = size.iHeight == 31 ? aId + 1 : aId - 1;
        TUint32 other;
        if (GfSize(aVector, lit, other) == size && other == material) return U32(aVector + 4) + 4 * lit;
    }
    return result;
}
/* the game draws a whole picture in one go, so between two of our ticks there are whole pictures or none */
static void GfNewPicture()
{
    if (!gDrawnCount[gFilling]) return;
    gFilling ^= 1; gDrawnCount[gFilling] = 0;
}
static TUint8 U8(TUint32 a) { return *(TUint8 *)a; }
#define KGfStation Code(0x362898)
const TInt KGfStarX = 36, KGfStarY = 40;
static TUint32 GfScreen(TUint32 v)
{
    const TUint32 a = U32(v + 92), in = a ? U32(a + 64) : 0;
    return in && U32(in + 68) == 5 ? U32(in + 100) : 0;     // 5: loaded
}
/* MGame, loaded, with a HUD and a ship; else 0 */
static TUint32 GfFlight(TUint32 v)
{
    const TUint32 g = GfScreen(v);
    return g && U32(g) == Code(0x32a310) && U32(g + 32) && U32(g + 24) ? g : 0;
}
static TBool GfPlaying(TUint32 v)
{
    GfNewPicture();
    const TUint32 g = GfFlight(v);
    /* not paused (+176 by the phone, +90 by the player), no box to answer (+93) */
    return g && !*(TUint8 *)(g + 176) && !*(TUint8 *)(g + 90) && !*(TUint8 *)(g + 93);
}
/* the game's own touch stick serves as the pad's. "Touch" or "Accelerometer" is an option of the player: kept and given back */
static TInt gGfMode = -1;
#ifdef GOFTEST
static volatile TInt gTestGo = -1;              // a test puts the number of a screen here
#endif
static TBool gGfFlying = EFalse;
static void GfMode(TBool aStick)
{
    TUint8 &mode = *(TUint8 *)(gData + 0x3374 + 14);
    if (aStick && gGfMode < 0) { gGfMode = mode; mode = 1; }
    else if (!aStick && gGfMode >= 0) { mode = (TUint8)gGfMode; gGfMode = -1; }
}
static void GfPlay(TUint32 v, TInt b, TInt old, float x, float y)
{
    const TUint32 g = GfFlight(v);
    if (!g) return;                                 // the last call, when a flight is over
    const TUint32 hud = U32(g + 32), ship = U32(g + 24);
    const TInt down = b & ~old;
#ifdef GOFTEST
    if (gTestGo >= 0) { ((void (*)(TUint32, TInt))(Code(0x1296c4) | 1))(U32(gData + 0x33a8), gTestGo); gTestGo = -1; return; }
#endif
    GfMode(gInput != ETilt);
    gGfFlying = ETrue;
    /* D-pad and keys push the stick gradually */
    static float px = 0, py = 0;
    if (b & (BLeft | BRight | BUp | BDown)) {
        px += Max(-0.1f, Min(0.1f, x - px)); py += Max(-0.1f, Min(0.1f, y - py));
    } else { px = x; py = y; }
    TInt16 *p = (TInt16 *)(hud + 162);              // knob x, y, and at +6 the middle; 50 is the edge
    /* the game turns with the square of this, which leaves little for small moves: lift those */
    /* the game's option "Inverted Controls" is on from the start and makes stick up a dive: turned round for the pad */
    const float lx = px * (1.35f - 0.35f * Abs(px)), ly = (gInput == EPad ? -py : py) * (1.35f - 0.35f * Abs(py));
    TUint32 &held = U32(hud + 236);                 // 32: the stick is held, 16: fire
    /* with the phone's keys a finger may steer as well while no arrow is down */
    static TBool steered = EFalse;
    const TBool steer = gInput == EPad || (gInput == EKeys && b & (BLeft | BRight | BUp | BDown));
    if (steer || steered) {
        p[0] = (TInt16)(p[3] + (TInt)(lx * 50)); p[1] = (TInt16)(p[4] + (TInt)(ly * 50));
        if (steer) held |= 32; else held &= ~32;
    }
    steered = steer;
    const TInt fire = BCross | BR2;
    if (b & fire) held |= 16; else if (old & fire) held &= ~16;
    if (*(TUint8 *)(g + 91) || *(TUint8 *)(g + 92)) return;         // docking and other scenes
    typedef TInt (*TShip)(TUint32);
    if (down & (BCircle | BL2) && !((TShip)(Code(0xda690) | 1))(ship)) ((TShip)(Code(0xda624) | 1))(ship);       // boost
    if (down & (BSquare | BR1) && *(TUint8 *)(hud + 258)) *(TUint8 *)(g + 89) = 1;                                  // rocket
    if (down & (BTriangle | BL1) && *(TUint8 *)(hud + 0x103) && (TInt)U32(hud + 316) <= 0) {                        // next weapon
        ((TShip)(Code(0xdad08) | 1))(ship);
        U32(g + 112) = ((TShip)(Code(0xdad74) | 1))(ship); U32(hud + 316) = 1000;
    }
}
/* the touch controls, two pictures each: fire, next weapon, rocket, pause, boost, stick; then the stick's ring. A picture
   number the game does not have draws nothing. The weapon's name, shield and hull stay */
static void GfShow(TUint32 v, TBool aShow)
{
    const TUint32 g = GfFlight(v), hud = g ? U32(g + 32) : 0;
    if (!hud) return;
    static TUint32 kept[13];
    for (TInt i = 0; i < 13; ++i) {
        TUint32 &id = U32(hud + 40 + 4 * i);
        if (!aShow && id != 0x7fffffff) { kept[i] = id; id = 0x7fffffff; }
        else if (aShow && id == 0x7fffffff) id = kept[i];
    }
}
/* the main menu, on its own screen or in a station (there also while it is not shown) */
static TUint32 GfMenuOf(TUint32 s) { return !s ? 0 : U32(s) == Code(0x346aa8) ? U32(s + 24) : U32(s) == KGfStation ? U32(s + 28) : 0; }
/* outside play: the player's own steering choice again, and no "More Games" (a web shop) in the main menu: its place is
   used for the picture, the text and the touch area */
static void GfMenu(TUint32 v)
{
    GfMode(EFalse);
    static TBool begun = EFalse;
    if (!begun) { begun = ETrue; gPosY = 0; }                                   // starts at the top of the first menu
    if (gGfFlying) { gGfFlying = EFalse; gPosX = 320 << 4; gPosY = 0; }         // and of the pause menu
#ifdef GOFTEST
    if (gTestGo >= 0) { ((void (*)(TUint32, TInt))(Code(0x1296c4) | 1))(U32(gData + 0x33a8), gTestGo); gTestGo = -1; return; }
#endif
    const TUint32 s = GfScreen(v), menu = GfMenuOf(s);
    if (menu && (TInt)U32(menu + 384) < 1000) { U32(menu + 384) += 2000; U32(menu + 392) += 2000; }
    /* a new part of the star map: start at the game's own cross */
    static TInt level = -1;
    const TInt now = s && U32(s) == Code(0x354ea0) ? (TInt)U32(s + 64) : -1;
    if (now != level && now >= 0) { gPosX = U32(s + 88) << 4; gPosY = U32(s + 92) << 4; }
    level = now;
}
/* the list on the screen: the saved games, the hangar's ship, cargo and shop pages or the job board; 0: none */
static TBool gGfSlots = EFalse;                 // the page of saved games is shown
static TUint32 GfList(TUint32 s)
{
    if (gGfSlots) return U32(GfMenuOf(s) + 20);
    if (!s || U32(s) != KGfStation) return 0;
    if (U8(s + 188)) {
        const TUint32 hangar = U32(s + 184), page = U32(hangar + 72);
        return page - 1 < 3 ? U32(hangar + 16) : page - 4 < 3 ? U32(hangar + 20) : 0;
    }
    return U8(s + 82) ? U32(U32(s + 36)) : 0;
}
/* the star map: four quadrants, then a grid of systems, then stations at places in percent of the map */
static TInt GfStars(TUint32 s, TRect *aRects, TInt aMax)
{
    if (U8(s + 60) || U8(s + 61)) return 0;
    const TInt level = (TInt)U32(s + 64), x0 = (TInt)U32(s + 96), y0 = (TInt)U32(s + 100);
    const TRect map(x0, y0, x0 + (TInt)U32(s + 324), y0 + (TInt)U32(s + 328));
    TInt n = 0;
    if (level == 2) {
        const TUint32 list = U32(s + 32);
        for (TUint i = 0; list && i < U32(list) && n < aMax; ++i) {
            const TUint32 star = U32(U32(list + 4) + 4 * i);
            if (!star) continue;
            const TPoint p(x0 + (TInt)(U32(star + KGfStarX) * U32(s + 348) / 100), y0 + (TInt)(U32(star + KGfStarY) * U32(s + 352) / 100));
            if (map.Contains(p)) aRects[n++] = TRect(p.iX - 22, p.iY - 22, p.iX + 22, p.iY + 22);
        }
    } else if (level == 0 || level == 1) {
        const TInt w = (TInt)U32(s + 168 + 8 * level), h = (TInt)U32(s + 172 + 8 * level), count = (TInt)U32(s + 184 + 4 * level);
        for (TInt i = 0; w > 0 && h > 0 && i < count * count && n < aMax; ++i) {
            const TPoint p(x0 + w * (i % count) + w / 2, y0 + h * (i / count) + h / 2);
            if (map.Contains(p)) aRects[n++] = TRect(p.iX - 26, p.iY - 26, p.iX + 26, p.iY + 26);
        }
    }
    return n;
}
#ifdef GOFTEST
static void GfTestList(TUint32 v);
#endif
static TInt GfTargets(TUint32 v, TRect *aRects, TInt aMax)
{
    /* the pictures' numbers change from screen to screen, the sizes do not: dialog, menu, corner, page tab, tab, Buy and
       Info, the picture at the end of a line of a list, Info and Accept of the job board, a slider */
    static const TInt16 buttons[][2] = { { 193, 33 }, { 207, 33 }, { 117, 31 }, { 119, 26 }, { 137, 26 }, { 97, 23 }, { 30, 20 }, { 83, 21 }, { 207, 54 } };
    gGfSlots = EFalse;
    const TUint32 s = GfScreen(v), list = GfList(s);
    const TDrawn *d = gDrawn[gFilling ^ 1];
    TBool dialog = EFalse;
    TInt n = 0, tabs = 0;
    TRect first;
#ifdef GOFTEST
    if (gTestGo == -100) { gTestGo = -1; GfTestList(v); }
#endif
    for (TInt i = 0; i < gDrawnCount[gFilling ^ 1] && n < aMax; ++i, ++d) {
        TUint k = 0;
        while (k < 9 && (buttons[k][0] != d->iRect.Width() || buttons[k][1] != d->iRect.Height())) ++k;
        if (k == 9 || d->iAlpha < 100) continue;
        TRect r = d->iRect;
        if (!k && !dialog) { dialog = ETrue; n = 0; }           // a question: only its own buttons
        if (k && dialog) continue;
        if (k == 4) {
            if (s && U32(s) == KGfStation && !U8(s + 188) && !U8(U32(U32(s + 164) + 148) + (r.iTl.iX - 20) / 137)) continue;    // greyed out
            if (++tabs == 1) { first = r; continue; }           // one tab alone is only a title
            if (tabs == 2) aRects[n++] = first;
        }
        if (k == 6) {
            if (!list || r.iTl.iX != 271 || r.iTl.iY < 62 || r.iTl.iY > 274) continue;
            r.SetRect(43, r.iTl.iY - 3, 303, r.iTl.iY + 27);
        }
        TInt j = 0;
        while (j < n && aRects[j] != r) ++j;
        if (j == n && n < aMax) aRects[n++] = r;
    }
    /* after a question, back to the button from before it */
    static TUint32 asked = 0;                       // the screen that asks
    static TInt x = 0, y = 0;
    if (dialog && asked != s) { x = gPosX; y = gPosY; }
    if (!dialog && asked == s && n && s) { gPosX = x; gPosY = y; }
    if (dialog || n) asked = dialog ? s : 0;
    if (dialog || !s) return n;
    if (U32(s) == Code(0x354ea0)) n += GfStars(s, aRects + n, aMax - n);
    /* saved games: two tabs, none of the menu's buttons, and no station below */
    gGfSlots = tabs == 2 && GfMenuOf(s) && U32(GfMenuOf(s) + 20) && (U32(s) != KGfStation || U8(s + 80));
    for (TInt i = 0; i < n; ++i) if (aRects[i].Width() == 207) gGfSlots = EFalse;
    if (gGfSlots || (list && !U8(s + 188) && !U32(U32(s + 36) + 20))) {         // these and the job board have no pictures
        const TUint32 rows = GfList(s), pages = rows ? U32(rows + 16) : 0, page = pages && U32(rows + 56) < U32(pages) ? U32(U32(pages + 4) + 4 * U32(rows + 56)) : 0;
        for (TUint i = 0; page && i < U32(page) && n < aMax; ++i) {
            const TInt y = (TInt)U32(rows + 76) + 34 * (TInt)i;
            if (y >= 56 && y <= 271) aRects[n++] = TRect(43, y, 303, y + 30);
        }
    }
    return n;
}
/* changes when anything on the screen does that can be selected; costs next to nothing, unlike in the other games */
static TUint32 GfAt(TPoint)
{
    TRect r[KMaxTargets];
    const TInt n = GfTargets(gView, r, KMaxTargets);
    TUint32 sum = n + 1;
    for (TInt i = 0; i < n; ++i) sum = sum * 31 + r[i].iTl.iX + 640 * r[i].iTl.iY;
    return sum;
}
static void Drag(TUint32 aView, TPoint aFrom, TPoint aTo);
static void Select(TInt i);
/* left and right on a slider move its knob; up and down on a page of text without other buttons than Back move the text;
   up or down at the end of the visible part of a list: the list moves one line */
static TBool GfScroll(TUint32 v, const TRect &aFrom, TInt aDx, TInt aDy)
{
    if (aDx && aFrom.Height() == 54) {
        if (aFrom.Contains(gGfKnob)) Drag(v, gGfKnob, TPoint(Max(aFrom.iTl.iX + 8, Min(aFrom.iBr.iX - 8, gGfKnob.iX + 10 * aDx)), gGfKnob.iY));
        return ETrue;
    }
    /* from a line of a list to Buy, Info or Accept beside it, and back to that line */
    static TInt line = 0;
    const TInt w = aFrom.Width();
    if (aDx > 0 && w == 260) {
        for (TInt i = 0; i < gTargetCount; ++i) if (gTargets[i].Width() == 97 || gTargets[i].Width() == 83) {
            TInt to = i;
            for (TInt j = i + 1; j < gTargetCount; ++j) if (gTargets[j].Width() == gTargets[i].Width() && gTargets[j].iTl.iY < gTargets[to].iTl.iY) to = j;
            line = aFrom.iTl.iY;
            Select(to);
            return ETrue;
        }
    }
    if (aDx < 0 && (w == 97 || w == 83)) {
        TInt to = -1;
        for (TInt i = 0; i < gTargetCount; ++i) if (gTargets[i].Width() == 260 && (to < 0 || Abs(gTargets[i].iTl.iY - line) < Abs(gTargets[to].iTl.iY - line))) to = i;
        if (to >= 0) { Select(to); return ETrue; }
    }
    if (!aDy) return EFalse;
    if (gTargetCount == 1 && aFrom.iTl == TPoint(22, 320)) { Drag(v, TPoint(300, 180), TPoint(300, 180 - 40 * aDy)); return ETrue; }
    const TUint32 list = GfList(GfScreen(v));
    if (!list || aFrom.Width() != 260 || !U8(list + 144)) return EFalse;
    for (TInt i = 0; i < gTargetCount; ++i)
        if (gTargets[i].Width() == 260 && (gTargets[i].iTl.iY - aFrom.iTl.iY) * aDy > 0) return EFalse;
    TInt &top = *(TInt *)(list + 76);
    const TInt to = Max((TInt)U32(list + 140), Min((TInt)*(TInt16 *)(list + 136), top - 34 * aDy));
    if (to == top) return EFalse;
    top = to;
    return ETrue;
}
#ifdef GOFTEST
/* a list too long for the screen: the game lays it out again for a lower window */
static void GfTestList(TUint32 v)
{
    const TUint32 list = GfList(GfScreen(v));
    if (!list) return;
    U32(list + 40) = 140;
    ((void (*)(TUint32))U32(U32(list) + 64))(list);
}
#endif
/* Circle: No or OK in a question, else the button on the left below (Back, Menu), "Go on" in the station's menu,
   "Continue" in the pause menu. Nothing in the main menu */
static TPoint GfBackAt()
{
    TRect r[KMaxTargets];
    const TInt n = GfTargets(gView, r, KMaxTargets);
    TPoint at(639, 359);
    if (n && r[n - 1].Width() == 193) return r[n - 1].Center();
    for (TInt i = 0; i < n; ++i) if (r[i].iTl.iY == 320 && r[i].iTl.iX == 501) at = r[i].Center();
    for (TInt i = 0; i < n; ++i) if (r[i].iTl.iY == 320 && r[i].iTl.iX == 22) return r[i].Center();
    const TUint32 s = GfScreen(gView);
    if (n && s && U32(s) == Code(0x32a310) && r[0].Width() == 207) return r[0].Center();
    return at;
}

static const TGame KGames[] = {
    { 0x2002fea0, 0x154708, 132, ETrue, TPoint(0, 0), TPoint(60, 345), TPoint(620, 20), GfPlaying, GfPlay, GfShow, GfMenu, GfTargets, GfAt, GfBackAt, ETrue, GfScroll },
    { 0x20030e79, 0x19f378, 124, ETrue, TPoint(0, 0), TPoint(28, 18), TPoint(22, 18), GtPlaying, GtPlay, GtShow, NULL, GtTargets, GtAt, NULL },
    { 0x20030e46, 0x10eda0, 132, ETrue, TPoint(0, 0), TPoint(90, 343), TPoint(617, 26), RmPlaying, RmPlay, RmShow, NULL, RmTargets, RmAt, NULL },
    { 0x2003b2ce, 0x886608, 124, EFalse, TPoint(40, 40), TPoint(25, 25), TPoint(30, 104), DhPlaying, DhPlay, DhShow, DhMenu, DhTargets, DhAt, DhBackAt },
};

/* a finger on one of our windows is meant for the game below */
static void PassOnL(const CCoeControl &aFrom, const TPointerEvent &aEvent)
{
    TPointerEvent e = aEvent;
    e.iPosition += aFrom.PositionRelativeToScreen(); e.iParentPosition = e.iPosition;
    if (gView) ((CCoeControl *)gView)->HandlePointerEventL(e);
}

/* -- the pointer: a small window of its own over the game's picture -- */
class CPointer : public CCoeControl {
public:
    static CPointer *NewL()
    {
        CPointer *s = new (ELeave) CPointer;
        CleanupStack::PushL(s);
        s->CreateWindowL();
        RWindow &w = *(RWindow *)s->DrawableWindow();
        w.SetRequiredDisplayMode(EColor16MA);
        if (w.SetTransparencyAlphaChannel() == KErrNone) w.SetBackgroundColor(~0);
        w.SetShadowDisabled(ETrue);
        w.SetOrdinalPosition(0);
        s->SetExtent(TPoint(320, 180), TSize(KW, KH));
        s->MakeVisible(EFalse);
        s->ActivateL();
        CleanupStack::Pop(s);
        return s;
    }
    void HandlePointerEventL(const TPointerEvent &aEvent) { PassOnL(*this, aEvent); }
private:
    enum { KW = 22, KH = 30 };
    void Draw(const TRect &) const
    {
        static const TInt8 shape[7][2] = { { 1, 1 }, { 1, 23 }, { 6, 18 }, { 10, 27 }, { 14, 25 }, { 10, 17 }, { 17, 17 } };
        TPoint p[7];
        for (TInt i = 0; i < 7; ++i) p[i] = TPoint(shape[i][0], shape[i][1]);
        CWindowGc &gc = SystemGc();
        gc.SetPenStyle(CGraphicsContext::ESolidPen); gc.SetPenSize(TSize(2, 2)); gc.SetPenColor(KRgbBlack);
        gc.SetBrushStyle(CGraphicsContext::ESolidBrush); gc.SetBrushColor(TRgb(255, 200, 0));
        gc.DrawPolygon(p, 7);
    }
};

/* -- the D-pad's selection: a thin ice blue line with round corners and hairline dark edges, just outside the button --
 * Solid colours carry the look: partly see-through pixels may come out solid (they do in the emulator), so only the
 * dark edges use them, and look right either way. Not gold: GT Racing's pause menu has golden boxes of its own. */
class CFrame : public CCoeControl {
public:
    static CFrame *NewL()
    {
        CFrame *s = new (ELeave) CFrame;
        CleanupStack::PushL(s);
        s->CreateWindowL();
        RWindow &w = *(RWindow *)s->DrawableWindow();
        w.SetRequiredDisplayMode(EColor16MA);
        if (w.SetTransparencyAlphaChannel() == KErrNone) w.SetBackgroundColor(~0);
        w.SetShadowDisabled(ETrue);
        w.SetPointerGrab(EFalse);
        s->Corner();
        s->SetExtent(TPoint(0, 0), TSize(2 * KCorner, 2 * KCorner));
        s->MakeVisible(EFalse);
        s->ActivateL();
        CleanupStack::Pop(s);
        return s;
    }
    /* the window for a button: a little larger, all of it on the screen */
    static TRect Around(const TRect &aButton)
    {
        TRect r = aButton;
        r.Grow(KGap + KRings, KGap + KRings);
        const TInt w = 2 * KCorner - r.Width(), h = 2 * KCorner - r.Height();
        if (w > 0) r.Grow((w + 1) / 2, 0);
        if (h > 0) r.Grow(0, (h + 1) / 2);
        r.Intersection(TRect(0, 0, 640, 360));
        return r;
    }
    void HandlePointerEventL(const TPointerEvent &aEvent) { PassOnL(*this, aEvent); }
private:
    enum { KLine = 3, KRings = KLine + 2, KRound = 7, KCorner = KRound + KLine + 1, KGap = 2 };
    static TInt Mix(TInt aFrom, TInt aTo, TInt aPart) { return aFrom + (aTo - aFrom) * aPart / 256; }
    /* aLine 0..256: from the dark edge to the line; aDown 0..256: the line is pale at the top, deeper at the bottom */
    static TRgb Shade(TInt aLine, TInt aAlpha, TInt aDown)
    {
        return TRgb(Mix(4, Mix(176, 30, aDown), aLine), Mix(20, Mix(238, 160, aDown), aLine), Mix(40, 255, aLine), aAlpha);
    }
    /* the top left corner, worked out once: how much of each pixel is line, and how solid it is */
    void Corner()
    {
        for (TInt y = 0; y < KCorner; ++y) for (TInt x = 0; x < KCorner; ++x) {
            const TInt dx = 2 * (KCorner - x) - 1, dy = 2 * (KCorner - y) - 1, sq = 64 * (dx * dx + dy * dy);
            TInt d = 0;
            for (TInt bit = 256; bit; bit >>= 1) if ((d + bit) * (d + bit) <= sq) d += bit;     // 16ths of a pixel
            const TInt in = d - 16 * KRound, out = 16 * (KRound + KLine) - d;                   // inside the line's two edges
            iLine[y][x] = (TInt16)Max(0, Min(256, 16 * (Min(in, out) + 8)));
            iAlpha[y][x] = (TUint8)(Min(in, out) >= 0 ? 255 : Min(in, out) >= -12 ? KEdge : 0);
        }
    }
    void Draw(const TRect &) const
    {
        CWindowGc &gc = SystemGc();
        const TInt w = Size().iWidth, h = Size().iHeight;
        gc.SetBrushStyle(CGraphicsContext::ENullBrush);
        gc.SetPenStyle(CGraphicsContext::ESolidPen); gc.SetPenSize(TSize(1, 1));
        for (TInt i = 0; i < KRings; ++i) {
            const TInt line = i == 0 || i == KRings - 1 ? 0 : 256, alpha = line ? 255 : KEdge;
            gc.SetPenColor(Shade(line, alpha, 0)); gc.DrawLine(TPoint(KCorner, i), TPoint(w - KCorner, i));
            gc.SetPenColor(Shade(line, alpha, 256)); gc.DrawLine(TPoint(KCorner, h - 1 - i), TPoint(w - KCorner, h - 1 - i));
            const TInt steps = line ? 12 : 1, side = h - 2 * KCorner;
            for (TInt k = 0; k < steps; ++k) {
                const TInt y0 = KCorner + side * k / steps, y1 = KCorner + side * (k + 1) / steps;
                if (y1 <= y0) continue;
                gc.SetPenColor(Shade(line, alpha, 128 * (y0 + y1) / h));
                gc.DrawLine(TPoint(i, y0), TPoint(i, y1)); gc.DrawLine(TPoint(w - 1 - i, y0), TPoint(w - 1 - i, y1));
            }
        }
        for (TInt y = 0; y < KCorner; ++y) for (TInt x = 0; x < KCorner; ++x) {
            const TInt alpha = iAlpha[y][x];
            if (!alpha) continue;
            gc.SetPenColor(Shade(iLine[y][x], alpha, 256 * y / h)); gc.Plot(TPoint(x, y)); gc.Plot(TPoint(w - 1 - x, y));
            gc.SetPenColor(Shade(iLine[y][x], alpha, 256 * (h - 1 - y) / h)); gc.Plot(TPoint(x, h - 1 - y)); gc.Plot(TPoint(w - 1 - x, h - 1 - y));
        }
    }
    enum { KEdge = 150 };
    TInt16 iLine[KCorner][KCorner];
    TUint8 iAlpha[KCorner][KCorner];
};
static CFrame *gFrame;

/* look for the buttons again; true if they are others than before */
static TInt gScans;
static TBool Scan(TUint32 aView)
{
    static TInt logged = -1;
    static TRect was[KMaxTargets];
    const TInt wasCount = gTargetCount;
    for (TInt i = 0; i < wasCount; ++i) was[i] = gTargets[i];
    for (TInt i = 0; i < KMaxTargets; ++i) gTargetAt[i] = TPoint(-1, -1);
    const TUint32 t = User::NTickCount();
    gTargetCount = gGame->iTargets(aView, gTargets, KMaxTargets);
    ++gScans;
    if (gTargetCount != logged) { logged = gTargetCount; Log("buttons found", gTargetCount); Log("ms", User::NTickCount() - t); Log("characters", gNodes); Log("test taps", gHits); }
    TBool other = gTargetCount != wasCount;
    for (TInt i = 0; i < gTargetCount; ++i) {
        if (gTargetAt[i].iX < 0) gTargetAt[i] = gTargets[i].Center();
        if (!other && gTargets[i] != was[i]) other = ETrue;
    }
    return other;
}
/* the button whose tap point is closest to aFrom; -1: none */
static TInt Closest(TPoint aFrom)
{
    TInt best = -1, least = KMaxTInt;
    for (TInt i = 0; i < gTargetCount; ++i) {
        const TPoint d = gTargetAt[i] - aFrom;
        const TInt cost = Abs(d.iX) + Abs(d.iY);
        if (cost < least) { least = cost; best = i; }
    }
    return best;
}
/* the next button from aFrom to one side: those straight ahead first */
static TInt Next(TInt aFrom, TInt aDx, TInt aDy)
{
    const TRect f = gTargets[aFrom];
    const TPoint c = f.Center();
    TInt best = -1, least = KMaxTInt;
    for (TInt i = 0; i < gTargetCount; ++i) {
        if (i == aFrom) continue;
        const TRect t = gTargets[i];
        const TPoint d = t.Center() - c;
        const TInt along = d.iX * aDx + d.iY * aDy, side = Abs(d.iX * aDy) + Abs(d.iY * aDx);
        if (along < 8) continue;
        const TInt gapX = Max(0, Max(t.iTl.iX - f.iBr.iX, f.iTl.iX - t.iBr.iX)), gapY = Max(0, Max(t.iTl.iY - f.iBr.iY, f.iTl.iY - t.iBr.iY));
        const TInt cost = (aDx ? gapX + 3 * gapY : gapY + 3 * gapX) * 4 + along + side + ((aDx ? gapY : gapX) ? 3000 : 0);
        if (cost < least) { least = cost; best = i; }
    }
    return best;
}

/* -- hooks: our copies of two vtables, one entry changed in each -- */
static TAny *gUiVt[190], *gTiltVt[12];
typedef TKeyResponse (*TKeyFn)(TAny *, const TKeyEvent &, TEventCode);
typedef void (*TTiltFn)(TAny *, TAny *, TInt, TInt);
static TKeyFn gKeyOld;
static TTiltFn gTiltOld;

static TInt KeyButton(TInt aScan)
{
    switch (aScan) {
    case EStdKeyLeftArrow: return BLeft;
    case EStdKeyRightArrow: return BRight;
    case EStdKeyUpArrow: return BUp;
    case EStdKeyDownArrow: return BDown;
    case EStdKeyEnter: case EStdKeySpace: case EStdKeyDevice3: return BCross;
    case EStdKeyBackspace: return BCircle;
    case 'A': return BSquare;
    case 'S': return BTriangle;
    case 'D': return BR1;
    case 'P': return BStart;
    default: return 0;
    }
}
static TKeyResponse OnKey(TAny *aUi, const TKeyEvent &aKey, TEventCode aType)
{
    if (aKey.iScanCode == 'L') { if (aType == EEventKeyDown && gInput != EPad) LightNext(); return EKeyWasConsumed; }
    const TInt b = KeyButton(aKey.iScanCode);
    if (!b) return gKeyOld(aUi, aKey, aType);
    if (gInput == EPad) gKeys = 0;
    else if (aType == EEventKeyDown) gKeys |= b;
    else if (aType == EEventKeyUp) gKeys &= ~b;
    return EKeyWasConsumed;
}
static void OnTilt(TAny *aSelf, TAny *aChannel, TInt aCount, TInt aLost)
{
    if (gInput == ETilt) gTiltOld(aSelf, aChannel, aCount, aLost);
}

static void Hook(TUint32 aObject, TAny **aCopy, TInt aCount, TInt aSlot, TAny *aNew, TAny **aOld)
{
    TAny **vt = *(TAny ***)aObject;
    if (vt == aCopy + 2) return;
    Mem::Copy(aCopy, vt - 2, aCount * 4);
    *aOld = aCopy[2 + aSlot];
    aCopy[2 + aSlot] = aNew;
    *(TAny ***)aObject = aCopy + 2;
}

static CPointer *gPointer;
static TPoint TipOf() { return TPoint(gPosX >> 4, gPosY >> 4); }
static TUint32 gSelectedId;
static TBool gGone;         // the button that was pressed is no longer there: no outline until the next search
static void Select(TInt i)
{
    gSelected = i; gGone = EFalse;
    if (i < 0) return;
    gPosX = gTargetAt[i].iX << 4; gPosY = gTargetAt[i].iY << 4;
    gSelectedId = gGame->iAt ? gGame->iAt(gTargetAt[i]) : 0;
}
/* menus: one button is always lit, D-pad and stick go to the next one. False: no buttons here, X taps where the last one was */
static TBool Steer(TUint32 aView, TInt aB, float aX, float aY, TBool aFresh)
{
    static TInt oldDir = 0, held = 0, wait = 0, settle = 0;
    if (gInput == ETilt) { gSelected = -1; oldDir = 0; return EFalse; }
    TInt dir = aB & (BLeft | BRight | BUp | BDown);
    if (!dir && (Abs(aX) > 0.5f || Abs(aY) > 0.5f)) dir = Abs(aX) > Abs(aY) ? (aX < 0 ? BLeft : BRight) : aY < 0 ? BUp : BDown;
    held = dir && dir == oldDir ? held + 1 : 0;
    const TBool step = dir && (dir != oldDir || (held > 20 && held % 8 == 0));
    oldDir = dir;
    ++wait;
    if (aFresh) { settle = 3; wait = 0; gSelected = -1; }
    if (aB & BCross) { settle = 3; wait = 0; return gSelected >= 0; }     // a press mostly brings up something new

    if (settle > 0 && gSelected >= 0 && !gGone && gGame->iAt && wait % 4 == 3) gGone = gGame->iAt(TipOf()) != gSelectedId;

    /* a whole search takes a while, so only after a change, and until the new menu stands still */
    TBool look = step && gSelected < 0;
    if (gSelected < 0) look = look || wait >= 25;
    else if (settle > 0) look = wait >= 15;
    else if (wait % 10 == 0) look = wait >= 250 || (gGame->iAt ? gGame->iAt(TipOf()) != gSelectedId : wait >= 35);
    if (look) {
        const TBool other = Scan(aView);
        wait = 0;
        settle = other ? 3 : Max(0, settle - 1);
        const TBool had = gSelected >= 0;
        Select(Closest(TipOf()));
        if (!had) return gSelected >= 0;        // the first press only shows where we are
    }
    if (step && gSelected >= 0) {
        if (gGame->iScroll && gGame->iScroll(aView, gTargets[gSelected], dir & BLeft ? -1 : dir & BRight ? 1 : 0, dir & (BLeft | BRight) ? 0 : dir & BUp ? -1 : 1)) { settle = 3; wait = 8; return ETrue; }
        const TInt next = Next(gSelected, dir & BLeft ? -1 : dir & BRight ? 1 : 0, dir & (BLeft | BRight) ? 0 : dir & BUp ? -1 : 1);
        if (next >= 0) Select(next);
    }
    return gSelected >= 0;
}

static void TouchL(TUint32 aView, TPointerEvent::TType aType, TPoint aPos)
{
    TPointerEvent e;
    e.iType = aType; e.iModifiers = 0; e.iPosition = aPos; e.iParentPosition = aPos;
    ((CCoeControl *)aView)->HandlePointerEventL(e);
}
static void Touch(TUint32 aView, TPointerEvent::TType aType, TPoint aPos)
{
    TRAPD(err, TouchL(aView, aType, aPos));
    if (err != KErrNone) Log("touch", err);
}
static void Drag(TUint32 aView, TPoint aFrom, TPoint aTo)
{
    Touch(aView, TPointerEvent::EButton1Down, aFrom);
    for (TInt i = 1; i <= 4; ++i) Touch(aView, TPointerEvent::EDrag, TPoint(aFrom.iX + (aTo.iX - aFrom.iX) * i / 4, aFrom.iY + (aTo.iY - aFrom.iY) * i / 4));
    Touch(aView, TPointerEvent::EButton1Up, aTo);
}

static float Axis(TInt v)               // 0..255 -> -1..1 with a dead zone
{
    v -= 128;
    if (v > -KDeadZone && v < KDeadZone) return 0;
    const float f = v > 0 ? (float)(v - KDeadZone) / (127 - KDeadZone) : (float)(v + KDeadZone) / (128 - KDeadZone);
    return f > 1.0f ? 1.0f : f;
}

static void PickInput()
{
    static TInt slide = -2, logged = 0;
    static TUint32 polled;
    static TBool used = EFalse;             // only if the phone does not tell where the slide is
    const TUint32 now = User::NTickCount();
    if (slide == -2 || now - polled >= 300) { slide = KeyboardOut(); polled = now; }
    if (gKeys) used = ETrue;
    const TInt input = gPad.iConnected ? EPad : slide == 1 || (slide < 0 && used) ? EKeys : ETilt;
    if (input != EKeys) gKeys = 0;
    if (input != logged) { logged = input; Log("playing with (1 tilt, 2 keyboard, 3 pad)", input); }
    gInput = input;
}

static TInt Tick(TAny *)
{
    static TInt old = 0, idle = 0, frame = 0, pressing = 0;
    static TPoint pressAt;
    static TBool wasPlaying = EFalse, ready = EFalse;
    static float steer = 0;

    CCoeEnv *env = CCoeEnv::Static();
    const TUint32 ui = env ? (TUint32)env->AppUi() : 0;
    if (!ui) return 1;
    if (!ready && U32(ui) != Code(gGame->iUiVt)) return 1;
    const TUint32 view = U32(ui + gGame->iView);
    if (!view) return 1;
    gView = view;
    if (!ready) {
        ready = ETrue;
        Hook(ui, gUiVt, 190, 7, (TAny *)&OnKey, (TAny **)&gKeyOld);
        if (gGame->iTilt) Hook(view + 60, gTiltVt, 12, 0, (TAny *)&OnTilt, (TAny **)&gTiltOld);
        TRAPD(err, gFrame = CFrame::NewL(); gPointer = CPointer::NewL());
        Log("ready, pointer", err);
    }
    PickInput();
    LightTick();
    ++frame;
    const TInt pressed = gPressed; gPressed = 0;
    TInt b = gInput == EPad ? gPad.iButtons | pressed : gInput == EKeys ? gKeys : 0;
    float x = 0, y = 0;
    if (gInput == EPad) { x = Axis(gPad.iLx); y = Axis(gPad.iLy); }
    const float dx = b & BLeft ? -1.0f : b & BRight ? 1.0f : 0, dy = b & BUp ? -1.0f : b & BDown ? 1.0f : 0;
    const TBool playing = gGame->iPlaying(view);
    if (gInput == EPad && (b & BR3) && !(old & BR3)) LightNext();

    /* the phone does not see the pad: without this it dims and locks, and Rally Master stops drawing after 30 s */
    static TBool touched = EFalse;          // short taps count too
    if (gInput == EPad && (b || x != 0 || y != 0)) touched = ETrue;
    if (touched && (frame & 31) == 0) { User::ResetInactivityTime(); touched = EFalse; }

    if (pressing > 0 && --pressing == 0) Touch(view, TPointerEvent::EButton1Up, pressAt);

    if (playing) {
        /* buttons steer gradually, the stick directly */
        static TBool stick = EFalse;
        if (x != 0) { steer = x; stick = ETrue; }
        else if (stick) { steer = 0; stick = EFalse; }
        else if (dx > steer) { steer += 0.12f; if (steer > dx) steer = dx; }
        else if (dx < steer) { steer -= 0.12f; if (steer < dx) steer = dx; }
        if (gInput != ETilt) gGame->iPlay(view, b, wasPlaying ? old : 0, gGame->iTilt && !gGame->iFly ? steer : x + dx, gGame->iTilt && !gGame->iFly ? 0 : y + dy);
        else if (old) gGame->iPlay(view, 0, old, 0, 0);
        if ((frame & 15) == 0) gGame->iShow(view, gInput != EPad);
        if ((b & BStart) && !(old & BStart) && !pressing) {
            pressAt = gGame->iPause; pressing = 5;
            Touch(view, TPointerEvent::EButton1Down, pressAt);
        }
        /* "touch the screen to continue" over a race that has not started or was paused */
        if (gGame->iTilt && !gGame->iFly && (b & BCross) && !(old & BCross) && !pressing) {
            pressAt = TPoint(320, 200); pressing = 4;
            Touch(view, TPointerEvent::EButton1Down, pressAt);
        }
        if ((b & BSelect) && !(old & BSelect) && !pressing && gGame->iSelect.iX) {
            pressAt = gGame->iSelect; pressing = 5;
            Touch(view, TPointerEvent::EButton1Down, pressAt);
        }
        idle = 1000;
    } else {
        steer = 0;
        if (gGame->iMenu) gGame->iMenu(view);
        if (wasPlaying && old) gGame->iPlay(view, 0, old, 0, 0);
        const TBool jumps = gGame->iTargets != NULL;
        if (jumps) { Steer(view, b, x, y, wasPlaying || frame < 3); idle = 1000; }      // no arrow at all
        else { x += dx; y += dy; }
        if (!jumps && (x != 0 || y != 0)) {
            const TPoint was = TipOf();
            /* fine near the middle of the stick, fast at the end */
            gPosX += (TInt)(x * (x < 0 ? -x : x) * 9 * 16); gPosY += (TInt)(y * (y < 0 ? -y : y) * 9 * 16);
            gPosX = Max(0, Min(639 * 16, gPosX)); gPosY = Max(0, Min(359 * 16, gPosY));
            if ((old & BCross) && TipOf() != was) Touch(view, TPointerEvent::EDrag, TipOf());
            idle = 0;
        }
        if ((b ^ old) & BCross && wasPlaying == playing) {
            if (!jumps) idle = 0;
            Touch(view, b & BCross ? TPointerEvent::EButton1Down : TPointerEvent::EButton1Up, TipOf());
        }
        if ((b & BCircle) && !(old & BCircle) && !pressing) {
            pressAt = gGame->iBackAt ? gGame->iBackAt() : gGame->iBack; pressing = 5;
            Touch(view, TPointerEvent::EButton1Down, pressAt);
        }
        if (idle < 1000) ++idle;
    }
    if (playing || gInput == ETilt) gSelected = -1;
    const TBool frame_on = gSelected >= 0 && !gGone;
    const TBool show = gInput != ETilt && idle < 250 && gSelected < 0;      // gone after 5 s without use
    if (gFrame) {
        if (frame_on) {
            const TRect r = CFrame::Around(gTargets[gSelected]);
            if (r != gFrame->Rect() || !gFrame->IsVisible()) {
                gFrame->SetExtent(r.iTl, r.Size());
                if (!gFrame->IsVisible()) { gFrame->MakeVisible(ETrue); gFrame->DrawableWindow()->SetOrdinalPosition(0); }
                gFrame->DrawNow();
                env->WsSession().Flush();
            }
        } else if (gFrame->IsVisible()) { gFrame->MakeVisible(EFalse); env->WsSession().Flush(); }
    }
    if (gPointer) {
        if (show) gPointer->SetPosition(TipOf());
        if (show != gPointer->IsVisible()) { gPointer->MakeVisible(show); if (show) { gPointer->DrawableWindow()->SetOrdinalPosition(0); gPointer->DrawNow(); } env->WsSession().Flush(); }
    }
    wasPlaying = playing;
    old = b;
    return 1;
}

static void Start()
{
    TProcessMemoryInfo mem;
    RProcess me;
    if (gGame || me.GetMemoryInfo(mem) != KErrNone) return;
    const TUint32 uid = me.SecureId().iId;
    for (TUint i = 0; i < sizeof(KGames) / sizeof(KGames[0]); ++i) if (KGames[i].iUid == uid) gGame = &KGames[i];
    if (!gGame) return;
    gCode = (TUint32)mem.iCodeBase; gData = (TUint32)mem.iInitialisedDataBase;
    Log("game", uid);
    TRAPD(err, CPeriodic *t = CPeriodic::NewL(CActive::EPriorityHigh); t->Start(20000, 20000, TCallBack(&Tick, NULL)));
    if (err != KErrNone) Log("timer", err);
    RThread t;
    _LIT(KName, "gamepad");
    err = t.Create(KName, Worker, 0x4000, 0x4000, 0x40000, NULL);
    if (err == KErrNone) { t.SetPriority(EPriorityMore); t.Resume(); t.Close(); }
    else Log("thread", err);
}

/* ordinals 21 and 9 of remconinterfacebase.dll */
static CRemConInterfaceSelector *gSelector;
extern "C" EXPORT_C CRemConInterfaceSelector *PadNewL()
{
    CRemConInterfaceSelector *s = CRemConInterfaceSelector::NewL();
    gSelector = s;
    Start();
    return s;
}
/* the caller's frame (r7 in the unoptimised Galaxy on Fire) and return address are handed on */
asm(".text\n.align 2\n.global PadOpenTargetL\n.thumb\n.thumb_func\n.type PadOpenTargetL, %function\nPadOpenTargetL:\n"
    "push {r4, lr}\nmov r2, r7\nmov r3, lr\nbl PadHook\npop {r4, pc}\n");
/* patch.py also sends GT Racing's atan2f(y, x) for the camera's bank angle here: it leans the picture against the
   phone's tilt, which only makes sense while the phone is what steers */
extern "C" TUint32 PadHook(TUint32 a, TUint32 b, TUint32 aFrame, TUint32 aFrom)
{
    if (a == (TUint32)gSelector) { gSelector->OpenTargetL(); return 0; }
    if (gGame && gGame->iFly) return GfDrawn(a, b, aFrame, aFrom);
    if (gGame && gGame->iUid == 0x20030e46) return RmAsked(a);      // Rally Master Pro: a touch area was asked, see there
    union { TUint32 u; float f; } y, x, r;
    y.u = a; x.u = b; r.f = 0;
    TReal v;
    if (gInput != ETilt) r.f = (float)(TInt)U32(gData + 0xa440) * 0.0174533f;   // the player's calibration angle, subtracted next
    else if (Math::ATan(v, y.f, x.f) == KErrNone) r.f = (float)v;
    return r.u;
}
/* the other ordinals up to 21 are not used by these games */
#define NONE(n) extern "C" EXPORT_C void PadNone##n() { User::Invariant(); }
NONE(1) NONE(2) NONE(3) NONE(4) NONE(5) NONE(6) NONE(7) NONE(8) NONE(10) NONE(11) NONE(12) NONE(13) NONE(14) NONE(15) NONE(16) NONE(17) NONE(18) NONE(19) NONE(20)

