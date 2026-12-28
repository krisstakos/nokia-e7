/*
 * DualShock 3 for NFS Shift HD (the commercial Airplay/s3e game).
 *
 * This DLL stands in for hal.dll in NFSShift.exe: the exe imports one function
 * from it (ordinal 1, HAL::Get). Normal calls go on to the real HAL. Calls
 * with an id >= KOpFirst come from the small redirects patch.py puts into the
 * exe (OpFrame) and into NFSShift.s3e (the rest, through the engine's
 * s3eDebugOutputString, which does nothing in this build).
 *
 * A worker thread owns the Bluetooth sockets (same sequence as
 * common/e7pad, listen mode, DualShock 3 only, no Qt) and publishes the
 * last report. All game state is touched on the game's thread, in OpFrame.
 *
 * Steering follows the hardware (gInput): a connected pad, with the phone's keys
 * and tilt ignored; else the keys while the keyboard is slid out; else tilt.
 * Touch always works.
 */
#include <e32base.h>
#include <e32property.h>
#include <es_sock.h>
#include <bt_sock.h>
#include <bt_subscribe.h>
#include <f32file.h>
#include <hal.h>

/* NFSShift.exe. The loader moves it, so Frame() finds these from the address
 * OpFrame was called from (0x30bb3 in the file). */
static void (*KExeKeySet)(TInt, TInt);                  // s3e key event: key, down
static volatile TUint8 *KExeKeys;                       // bit 0 = down, 2 = just pressed, 4 = just released

enum { KOpFirst = 0xE00, KOpFrame = 0xE00, KOpHighlight = 0xE10, KOpAnalogOn = 0xE20,
       KOpAngle = 0xE30, KOpTouched = 0xE40, KOpScale = 0xE50, KOpTiltOn = 0xE60 };
enum { KKeyCount = 211 };

/* s3e key codes */
enum { KEnter = 3, KSpace = 8, KLeft = 9, KUp = 10, KRight = 11, KDown = 12, KA = 23 };
#define KEY(c) (KA + (c) - 'A')

/* DualShock 3 buttons: report bytes 2, 3, 4 */
enum { BSelect = 1, BL3 = 2, BR3 = 4, BStart = 8, BUp = 0x10, BRight = 0x20, BDown = 0x40, BLeft = 0x80,
       BL2 = 0x100, BR2 = 0x200, BL1 = 0x400, BR1 = 0x800,
       BTriangle = 0x1000, BCircle = 0x2000, BCross = 0x4000, BSquare = 0x8000, BPs = 0x10000 };

struct TMap { TInt iButtons; TInt iKey; };
/* The game only listens to the keys of its current screen (menu: arrows and
 * Space, race: arrows and letters), so one button can serve both. */
static const TMap KMap[] = {
    { BUp, KUp }, { BDown, KDown }, { BLeft, KLeft }, { BRight, KRight },
    { BCross, KSpace }, { BCross, KEY('S') },       // select / nitro
    { BSquare | BL2, KEY('Z') },                    // brake
    { BCircle | BR2, KEY('X') },                    // drift
    { BR1, KEY('Q') }, { BL1, KEY('A') },           // gears
    { BTriangle | BSelect, KEY('V') },              // camera
    { BStart, KEY('P') },                           // pause
};
enum { KMapCount = sizeof(KMap) / sizeof(KMap[0]) };

const TInt KDeadZone = 14;      // of 128
const TInt KMenuPush = 72;      // stick as arrow keys

/* worker -> game */
static volatile TInt gConnected, gButtons, gLx = 128, gLy = 128;
static volatile TUint32 gReports;
/* game thread only */
static TBool gStarted, gNavMode;
enum TInput { ETilt = 1, EKeys, EPad };
static TInt gInput = ETilt;
static TBool gHeld[KMapCount];
static TInt gSteer;             // -127..127

/* ---- log: E:\nfspad.log, rewritten at each start ------------------------ */
static void Log(const char *aText, TInt aValue)
{
    static TBool started = EFalse;
    RFs fs; RFile f;
    if (fs.Connect() != KErrNone) return;
    _LIT(KLog, "e:\\nfspad.log");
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

/* ---- Bluetooth worker ---------------------------------------------------- */
static const TUint8 KEnable[] = { 0x53, 0xF4, 0x42, 0x03, 0x00, 0x00 };   // start sending reports

static void Report(const TUint8 *aData, TInt aLen)      // after the 0xA1 byte
{
    if (aLen < 48 || aData[0] != 0x01) return;
    gButtons = aData[2] | aData[3] << 8 | (aData[4] & 1) << 16;
    gLx = aData[6]; gLy = aData[7];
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
        gConnected = 0; gButtons = 0; gLx = gLy = 128;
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
            iState = EUp; gConnected = 1; iLastError = 1; iLights = 0; gReports = 0;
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
    {       // for the emulator, whose Bluetooth crashes: an e:\\nfspad.off file keeps the radio out of it
        RFs fs; TUint att; _LIT(KOff, "e:\\nfspad.off");
        User::LeaveIfError(fs.Connect());
        const TBool off = fs.Att(KOff, att) == KErrNone;
        fs.Close();
        if (off) { Log("switched off by nfspad.off", 0); return; }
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

#include "../../common/nativelight/nativelight.h"

static TBool PadHolds(TInt aKey)
{
    for (TInt i = 0; i < KMapCount; ++i) if (gHeld[i] && KMap[i].iKey == aKey) return ETrue;
    return EFalse;
}

static void PickInput()
{
    static TInt slide = -2;
    static TUint32 polled;
    static TBool arrows = EFalse;           // only used if the phone does not tell where the slide is
    const TUint32 now = User::NTickCount();
    if (slide == -2 || now - polled >= 300) { slide = KeyboardOut(); polled = now; }
    if (slide < 0 && !gConnected && ((KExeKeys[KLeft] | KExeKeys[KRight]) & 2)) arrows = ETrue;
    const TInt input = gConnected ? EPad : slide == 1 || (slide < 0 && arrows) ? EKeys : ETilt;
    static TInt logged = 0;
    if (input != logged) { logged = input; Log("steering with (1 tilt, 2 keyboard, 3 pad)", input); }
    gInput = input;
}

static void Frame(TUint32 aCaller)
{
    if (!gStarted) {
        const TUint32 moved = aCaller - 0x30bb3;
        KExeKeySet = (void (*)(TInt, TInt))(moved + 0x309d9);
        KExeKeys = *(volatile TUint8 **)(moved + 0x30bec) + 288;
        gStarted = ETrue;
        RThread t;
        _LIT(KName, "nfspad");
        TInt err = t.Create(KName, Worker, 0x4000, 0x4000, 0x40000, NULL);
        if (err == KErrNone) { t.SetPriority(EPriorityMore); t.Resume(); t.Close(); }
        else Log("thread", err);
    }
    PickInput();
    LightTick();
    static TBool lightKey = EFalse;         // R3 or the L key: brightness Mid, High, phone
    const TBool light = gInput == EPad ? (gButtons & BR3) != 0 : (KExeKeys[KEY('L')] & 1) != 0;
    if (light && !lightKey) LightNext();
    lightKey = light;
    TInt i;
    if (gInput == EPad) {           // the phone's own keys do nothing
        for (i = 0; i < KKeyCount; ++i) {
            const TUint8 v = KExeKeys[i];
            if (v && !PadHolds(i)) KExeKeys[i] = (v & 3) == 1 ? 4 : 0;     // held since before the pad came: let go
        }
    } else {                        // a menu key: the game shows its highlight
        for (i = KSpace; i <= KDown; ++i) if (KExeKeys[i] & 2) gNavMode = ETrue;
    }

    TInt b = gButtons, x = gLx - 128, y = gLy - 128;

    /* steering: past the dead zone the stick runs smoothly from 0 to full */
    gSteer = 0;
    if (b & BLeft) gSteer = -127;
    else if (b & BRight) gSteer = 127;
    else if (x > KDeadZone) gSteer = (x - KDeadZone) * 127 / (127 - KDeadZone);
    else if (x < -KDeadZone) gSteer = -((-x - KDeadZone) * 127 / (128 - KDeadZone));

    if (x < -KMenuPush) b |= BLeft; else if (x > KMenuPush) b |= BRight;
    if (y < -KMenuPush) b |= BUp; else if (y > KMenuPush) b |= BDown;

    for (i = 0; i < KMapCount; ++i) {
        const TBool down = (b & KMap[i].iButtons) != 0;
        if (down == gHeld[i]) continue;
        gHeld[i] = down;
        KExeKeySet(KMap[i].iKey, down);
        if (down && KMap[i].iKey <= KDown) gNavMode = ETrue;
    }
}

/* Each frame, a menu screen asks whether to highlight its default item now;
 * aDue: it is time to. Right after a real tap this would open the item instead,
 * so in touch mode it waits until a key or the pad is used. */
static TInt Highlight(TBool aDue)
{
    static TBool waiting = EFalse;
    if (!gNavMode) { if (aDue) waiting = ETrue; return 0; }
    const TBool now = aDue || waiting;
    waiting = EFalse;
    return now;
}

/* arguments depend on the op, see patch.py */
extern "C" EXPORT_C TInt NfsPad(TInt aOp, TAny *aArg, const TInt *aArg2)
{
    switch (aOp) {
    case KOpFrame: Frame((TUint32)__builtin_return_address(0)); return 0;
    case KOpHighlight: return Highlight((TBool)aArg);
    case KOpAnalogOn: return gInput != EKeys;   // the game's tilt steering code also serves the stick
    case KOpAngle:              // aArg: float for the tilt angle: 90 = straight, more = left. Called from 0x11551c.
        if (gInput != EPad) {   // tilt: the game's own reading; 0 = lying flat, no angle
            const TUint32 moved = (TUint32)__builtin_return_address(0) - 0x115520;
            TAny *sensor = ((TAny *(*)())(moved + 0x9e860))();
            return ((TInt (*)(TAny *, TAny *))(moved + 0xd15c8))(sensor, aArg);
        }
        *(float *)aArg = 90.0f - (float)gSteer * (30.0f / 127.0f);  // steering keys also stop at 30
        return 1;
    case KOpScale: {            // aArg: the game's settings, aArg2: float angle. Returns the float angle * sensitivity
        union { float f; TInt i; } v;
        v.i = *aArg2;
        if (gInput != EPad) v.f *= *(const float *)((const TUint8 *)aArg + 1256);
        return v.i;
    }
    case KOpTiltOn: return gInput == ETilt;     // shake to drift, camera lean
    case KOpTouched: {          // aArg: bit 0 = the menu keys' own fake touch, bit 1 = the game wants those now
        const TInt a = (TInt)aArg;
        if (a & 1) return a >> 1;
        gNavMode = EFalse;      // a finger: back to touch menus
        return 1;               // accepted
    }
    default: break;
    }
    if (aOp >= KOpFirst || aOp < 0) return 0;     // a real debug print: its text pointer
    return HAL::Get((HALData::TAttribute)aOp, *(TInt *)aArg);
}
