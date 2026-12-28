/*
 * e7pad transport for Symbian^3: a minimal Bluetooth HID host.
 *
 *   pick     RNotifier device selection (KDeviceSelectionNotifierUid)
 *   connect  L2CAP out to the pad: PSM 0x11 (control), then 0x13 (interrupt)
 *   listen   bind PSM 0x11/0x13 and accept the pad (fails with KErrInUse if
 *            the phone's own HID service owns the PSMs: logged, that is the
 *            Phase 1 question of the plan)
 *   SDP      HID record (0x1124) attribute 0x0206 = report descriptor,
 *            Device ID record (0x1200) attributes 0x0201/0x0202 = vid/pid
 *   wake     Sony pads send nothing until spoken to (values from bthid-s60,
 *            tested there on S60 phones and the N8):
 *              DualShock 3: SET_REPORT feature 0xF4 = 42 03 00 00, sent to
 *                every pad on connect (other pads ignore it);
 *              DualShock 4: GET_REPORT feature 0x02, sent 1 s later unless
 *                the pad already streams DS3-sized reports. The DS4 then
 *                sends full reports 0x11 (decoded in e7pad_hid.cpp).
 *   output   rumble and the player light, DualShock 3 and 4 only (formats
 *            from bthid-s60): DS3 = SET_REPORT output 0x01 on the control
 *            channel, DS4 = DATA|Output 0x11 + CRC32 on the interrupt
 *            channel. The kind is known from SDP vid/pid or from the
 *            reports (DS3: 0x01 of 48+ bytes, DS4: full 0x11 report).
 *   security outgoing connections ask for authentication and encryption
 *            (a DS4 reconnecting without encryption drops with -6305);
 *            incoming ones ask for nothing, the pad asks if it wants to
 *
 * Interrupt channel packets are DATA|Input (0xA1) + report; that payload
 * goes to coreReport(). All of it runs as active objects on the main
 * thread's active scheduler (Qt's event loop).
 */
#include "e7pad.h"
#include "e7pad_internal.h"
#include "e7pad_sixaxis.h"

#include <QByteArray>
#include <QList>
#include <QString>

#include <e32base.h>
#include <es_sock.h>
#include <bt_sock.h>
#include <btdevice.h>
#include <btextnotifiers.h>
#include <btsdp.h>
#include <bt_subscribe.h>
#include <e32property.h>

using namespace e7pad;

namespace {

const TInt KPsmControl = 0x11;
const TInt KPsmInterrupt = 0x13;
const TInt KMaxPacket = 1024;
const TInt KAcceptIntrUs = 5000000;     // incoming: control is up, wait this long for interrupt
const TInt KWakeDs4Us = 1000000;        // after connect: then ask a silent pad for feature 0x02

const TUint8 KDs3Enable[] = { 0x53, 0xF4, 0x42, 0x03, 0x00, 0x00 }; // SET_REPORT feature 0xF4
const TUint8 KDs4Wake[] = { 0x43, 0x02 };                           // GET_REPORT feature 0x02
#ifdef PADTEST_GYRO_PROBE
const TUint8 KDs3Enable0c[] = { 0x53, 0xF4, 0x42, 0x0C, 0x00, 0x00 };
const TInt KGyroStageUs = 3500000;
const TInt KGyroSettleReports = 40;
const TUint8 KTestSixaxisTrim = 0x75;
#endif

QByteArray addrText(const TBTDevAddr &a)
{
    TBuf<16> s;
    a.GetReadable(s);
    return QString::fromUtf16(s.Ptr(), s.Length()).toLatin1().toLower();
}

class CPadLink;

/* reads packets from one L2CAP channel until it fails */
class CReader : public CActive {
public:
    CReader(CPadLink &aOwner, RSocket &aSock, TBool aInterrupt)
        : CActive(EPriorityStandard), iOwner(aOwner), iSock(aSock), iInterrupt(aInterrupt), iBuf(0, 0)
    { CActiveScheduler::Add(this); }
    ~CReader() { Cancel(); delete iData; }
    void StartL()
    {
        if (!iData) { iData = HBufC8::NewL(KMaxPacket); }
        Arm();
    }
protected:
    void Arm()
    {
        iBuf.Set(iData->Des());
        iBuf.Zero();
        iSock.Recv(iBuf, 0, iStatus);
        SetActive();
    }
    void RunL();
    void DoCancel() { iSock.CancelRecv(); }
private:
    CPadLink &iOwner;
    RSocket &iSock;
    TBool iInterrupt;
    HBufC8 *iData;
    TPtr8 iBuf;
    TBuf8<KMaxPacket> iPacket;
};

/* writes packets to one L2CAP channel, one at a time. A packet sent with a
 * key replaces a queued one with the same key (rumble updates coalesce). */
class CChanWriter : public CActive {
public:
    explicit CChanWriter(RSocket &aSock) : CActive(EPriorityStandard), iSock(aSock), iPtr(0, 0)
    { CActiveScheduler::Add(this); }
    ~CChanWriter() { Cancel(); }
    void Send(const TUint8 *aData, int aLen, int aKey = 0)
    {
        QByteArray d((const char *)aData, aLen);
        if (aKey) {
            for (int i = 0; i < iQueue.size(); ++i)
                if (iKeys[i] == aKey) { iQueue[i] = d; return; }
        }
        iQueue.append(d);
        iKeys.append(aKey);
        if (!IsActive()) Next();
    }
    void Reset() { Cancel(); iQueue.clear(); iKeys.clear(); }
protected:
    void RunL()
    {
        if (iStatus.Int() != KErrNone)
            coreLog("write %s: error %d", iCur.left(8).toHex().constData(), iStatus.Int());
        Next();
    }
    void DoCancel() { iSock.CancelWrite(); }
private:
    void Next()
    {
        if (iQueue.isEmpty()) return;
        iCur = iQueue.takeFirst();
        iKeys.removeFirst();
        iPtr.Set((const TUint8 *)iCur.constData(), iCur.size());
        iSock.Write(iPtr, iStatus);
        SetActive();
    }
    RSocket &iSock;
    QList<QByteArray> iQueue;
    QList<int> iKeys;
    QByteArray iCur;
    TPtrC8 iPtr;
};

/* one-shot timer that calls CPadLink::Timeout(id) */
class CLinkTimer : public CTimer {
public:
    static CLinkTimer *NewL(CPadLink &aOwner, TInt aId)
    {
        CLinkTimer *self = new (ELeave) CLinkTimer(aOwner, aId);
        CleanupStack::PushL(self);
        self->ConstructL();
        CleanupStack::Pop(self);
        return self;
    }
protected:
    void RunL();
private:
    CLinkTimer(CPadLink &aOwner, TInt aId) : CTimer(EPriorityStandard), iOwner(aOwner), iId(aId)
    { CActiveScheduler::Add(this); }
    CPadLink &iOwner;
    TInt iId;
};

void linkSdpIds(int aVid, int aPid);  // CPadLink::SdpIds, defined after it

class CSdpQuery : public CBase, public MSdpAgentNotifier, public MSdpAttributeValueVisitor {
public:
    explicit CSdpQuery(const TBTDevAddr &aAddr)
        : iAddr(aAddr), iAgent(0), iPattern(0), iMatch(0), iPhase(EHid), iVid(-1), iPid(-1) {}
    ~CSdpQuery() { delete iAgent; delete iPattern; delete iMatch; }
    void StartL()
    {
        iAgent = CSdpAgent::NewL(*this, iAddr);
        StartPhaseL(EHid);
    }
    // MSdpAgentNotifier
    void NextRecordRequestComplete(TInt aError, TSdpServRecordHandle aHandle, TInt aTotal)
    {
        TRAPD(err, NextRecordL(aError, aHandle, aTotal));
        if (err != KErrNone) Finish(err);
    }
    void AttributeRequestResult(TSdpServRecordHandle, TSdpAttributeID aId, CSdpAttrValue *aValue)
    {
        if (!aValue) return;
        if (aId == 0x0206) { TRAP_IGNORE(aValue->AcceptVisitorL(*this)); }
        else if (aId == 0x0201 && aValue->Type() == ETypeUint) iVid = aValue->Uint();
        else if (aId == 0x0202 && aValue->Type() == ETypeUint) iPid = aValue->Uint();
        delete aValue;
    }
    void AttributeRequestComplete(TSdpServRecordHandle, TInt aError)
    {
        if (aError != KErrNone) coreLog("SDP attributes: error %d", aError);
        TRAPD(err, NextPhaseL());
        if (err != KErrNone) Finish(err);
    }
    // MSdpAttributeValueVisitor: the descriptor is the first string in the 0x0206 lists
    void VisitAttributeValueL(CSdpAttrValue &aValue, TSdpElementType aType)
    {
        if (aType == ETypeString && iDesc.isEmpty()) {
            TPtrC8 d = aValue.Des();
            iDesc = QByteArray((const char *)d.Ptr(), d.Length());
        }
    }
    void StartListL(CSdpAttrValueList &) {}
    void EndListL() {}
private:
    enum TPhase { EHid, EPnp, EDone };
    void StartPhaseL(TPhase aPhase)
    {
        iPhase = aPhase;
        delete iPattern; iPattern = 0;
        iPattern = CSdpSearchPattern::NewL();
        iPattern->AddL(TUUID(aPhase == EHid ? 0x1124 : 0x1200));
        iAgent->SetRecordFilterL(*iPattern);
        iAgent->NextRecordRequestL();
    }
    void NextRecordL(TInt aError, TSdpServRecordHandle aHandle, TInt aTotal)
    {
        if (aError != KErrNone || aTotal == 0) {
            if (aError != KErrEof) coreLog("SDP %s record: error %d", iPhase == EHid ? "HID" : "DeviceID", aError);
            NextPhaseL();
            return;
        }
        if (iPhase == EHid) {
            iAgent->AttributeRequestL(aHandle, 0x0206);
        } else {
            delete iMatch; iMatch = 0;
            iMatch = CSdpAttrIdMatchList::NewL();
            iMatch->AddL(TAttrRange(0x0201, 0x0202));
            iAgent->AttributeRequestL(aHandle, *iMatch);
        }
    }
    void NextPhaseL()
    {
        if (iPhase == EHid) StartPhaseL(EPnp);
        else if (iPhase == EPnp) Finish(KErrNone);
    }
    void Finish(TInt aErr)
    {
        if (iPhase == EDone) return;
        iPhase = EDone;
        if (aErr != KErrNone) coreLog("SDP: error %d", aErr);
        coreDescriptor((const unsigned char *)iDesc.constData(), iDesc.size(), iVid, iPid);
        linkSdpIds(iVid, iPid);
    }

    TBTDevAddr iAddr;
    CSdpAgent *iAgent;
    CSdpSearchPattern *iPattern;
    CSdpAttrIdMatchList *iMatch;
    TPhase iPhase;
    QByteArray iDesc;
    int iVid, iPid;
};

/* picker, connect/accept sequence and the two channels */
class CPadLink : public CActive {
public:
    static CPadLink *NewL()
    {
        CPadLink *self = new (ELeave) CPadLink;
        CleanupStack::PushL(self);
        self->ConstructL();
        CleanupStack::Pop(self);
        return self;
    }
    ~CPadLink()
    {
        Teardown();
        delete iWriter;
        delete iIntrWriter;
        delete iAcceptTimer;
        delete iWakeTimer;
#ifdef PADTEST_GYRO_PROBE
        delete iGyroTimer;
#endif
        delete iCtrlReader;
        delete iIntrReader;
        iServ.Close();
    }

    void Pick()
    {
        Teardown();
        TInt err = iNotifier.Connect();
        if (err != KErrNone) { coreLog("RNotifier: error %d", err); coreStatus(E7PAD_IDLE); return; }
        iNotifierOpen = ETrue;
        iSelect = TBTDeviceSelectionParamsPckg();
        iState = EPicking;
        coreStatus(E7PAD_PICKING);
        iNotifier.StartNotifierAndGetResponse(iStatus, KDeviceSelectionNotifierUid, iSelect, iResponse);
        SetActive();
    }

    void Connect(const char *aAddr, const char *aName)
    {
        Teardown();
        QString s = QString::fromLatin1(aAddr);
        TPtrC p(reinterpret_cast<const TUint16 *>(s.utf16()), s.length());
        if (iAddr.SetReadable(p) <= 0) { coreLog("bad address '%s'", aAddr); coreStatus(E7PAD_IDLE); return; }
        iName = QByteArray(aName ? aName : "");
        coreDevice(addrText(iAddr).constData(), aName);
        StartConnect();
    }

    RSocketServ &Serv() { return iServ; }

    void Listen()
    {
        Teardown();
        {
            // A DualShock 3 only ever calls the address written into it over USB
            // (ds3pair.py): log ours so a changed one (e.g. after a flash) shows.
            TPckgBuf<TBTDevAddr> local;
            const TInt got = RProperty::Get(KPropertyUidBluetoothCategory,
                                            KPropertyKeyBluetoothGetLocalDeviceAddress, local);
            if (got == KErrNone) {
                const TBTDevAddr &a = local();
                coreLog("this phone's Bluetooth address %02x:%02x:%02x:%02x:%02x:%02x (a DS3 must be set to call it)",
                        a[0], a[1], a[2], a[3], a[4], a[5]);
            } else {
                coreLog("this phone's Bluetooth address: unavailable (%d)", got);
            }
        }
        TInt err = OpenListener(iListenCtrl, KPsmControl);
        if (err == KErrNone) err = OpenListener(iListenIntr, KPsmInterrupt);
        if (err != KErrNone) {
            Teardown();
            if (err == KErrInUse) {
                TFindProcess finder(_L("bthidserver*"));
                TFullName name;
                TInt scan = finder.Next(name);
                if (scan == KErrNone) {
                    RProcess server;
                    TInt opened = server.Open(finder);
                    if (opened == KErrNone) {
                        coreLog("bthidserver present sid %08x", (unsigned)server.SecureId().iId);
                        server.Close();
                    } else coreLog("bthidserver found, open error %d", opened);
                } else coreLog("bthidserver lookup %d", scan);
                // Compare with a non-HID PSM. No Accept, no persistent listener.
                RSocket probe;
                TInt test = OpenListener(probe, 0x1001);
                probe.Close();
                coreLog("comparison PSM 1001: %d (0 = available)", test);
            }
            coreStatus(E7PAD_IDLE);
            return;
        }
        err = iCtrl.Open(iServ);
        if (err != KErrNone) { Fail("blank socket", err); return; }
        iCtrlOpen = ETrue;
        iListenCtrl.Accept(iCtrl, iStatus);
        iState = EAcceptCtrl;
        SetActive();
        coreLog("listening on PSM 0x11/0x13, press the pad's connect/home button");
        coreStatus(E7PAD_LISTENING);
    }

    void Disconnect()
    {
        Teardown();
        coreStatus(E7PAD_IDLE);
    }

    void Lost(TBool aInterrupt, TInt aErr)
    {
        coreLog("%s channel closed: %d", aInterrupt ? "interrupt" : "control", aErr);
        Teardown();
        coreStatus(E7PAD_IDLE);
    }

    TBool IsUp() const { return iState == EUp; }

    void InterruptReport(const TUint8 *aData, TInt aLen)
    {
        // DualShock 3 input report: ID 0x01, 48 bytes or more (a DS4's 0x01 is 9);
        // DualShock 4 full report: ID 0x11, 77 bytes
        if (aLen >= 48 && aData[0] == 0x01) { iSawDs3 = ETrue; SetKind(EKindDs3); }
        else if (aLen >= 70 && aData[0] == 0x11) SetKind(EKindDs4);
#ifdef PADTEST_GYRO_PROBE
        if (iGyroStage != EGyroIdle && aLen >= 49 && aData[0] == 0x01) {
            if (!iGyroSamples)
                coreLog("gyro bytes %s", QByteArray((const char *)aData + 47, 2).toHex().constData());
            const TInt raw = (aData[47] << 8) | aData[48];
            if (++iGyroSamples > KGyroSettleReports && raw <= 1023) {
                if (raw < iGyroMin) iGyroMin = raw;
                if (raw > iGyroMax) iGyroMax = raw;
                ++iGyroMeasured;
            }
        }
#endif
        coreReport(aData, aLen);
    }

#ifdef PADTEST_GYRO_PROBE
    void ProbeGyro()
    {
        if (!IsUp() || iKind != EKindDs3) {
            coreLog("gyro test: Connect a Sixaxis first");
            return;
        }
        if (iGyroStage == EGyroIdle) StartGyroStage(EGyroBaseline);
    }
#endif

    void SdpIds(int aVid, int aPid)
    {
        if (iState != EUp || aVid != 0x054C) return;
        if (aPid == 0x0268) SetKind(EKindDs3);
        else if (aPid == 0x05C4 || aPid == 0x09CC) SetKind(EKindDs4);
    }

    /* main thread, from the core: 0..255 each, player 1..4 */
    void Output(int aStrong, int aWeak, int aPlayer)
    {
        iWantStrong = aStrong; iWantWeak = aWeak; iWantPlayer = aPlayer;
        Flush();
    }

    enum { ETimerAcceptIntr, ETimerWake, ETimerGyro };
    enum { EKindNone = E7PAD_OUT_NONE, EKindDs3 = E7PAD_OUT_DS3, EKindDs4 = E7PAD_OUT_DS4 };
    void Timeout(TInt aId)
    {
        if (aId == ETimerAcceptIntr && iState == EAcceptIntr) {
            Fail("incoming: no interrupt channel within 5 s", KErrTimedOut);
        } else if (aId == ETimerWake && iState == EUp) {
            if (iSawDs3 || iName.contains("PLAYSTATION(R)3")) return;
            coreLog("asking for feature report 0x02 (wakes a DualShock 4)");
            iWriter->Send(KDs4Wake, sizeof(KDs4Wake));
        }
#ifdef PADTEST_GYRO_PROBE
        else if (aId == ETimerGyro && iState == EUp) FinishGyroStage();
#endif
    }

    void ControlPacket(const TDesC8 &aData)
    {
        if (aData.Length() == 1 && aData[0] == 0) return;
        // HANDSHAKE / HID_CONTROL messages from the pad (e.g. 0x15 = virtual cable unplug)
        QByteArray hex = QByteArray((const char *)aData.Ptr(), aData.Length() > 16 ? 16 : aData.Length()).toHex();
        coreLog("ctrl %s", hex.constData());
        if (aData.Length() >= 1 && aData[0] == 0x15) Lost(EFalse, KErrDisconnected);
    }

protected:
    void RunL()
    {
        TInt err = iStatus.Int();
        switch (iState) {
        case EPicking: {
            iNotifier.CancelNotifier(KDeviceSelectionNotifierUid);
            iNotifier.Close();
            iNotifierOpen = EFalse;
            iState = EIdle;
            if (err != KErrNone) {
                coreLog("device picker: %d%s", err, err == KErrCancel ? " (cancelled)" : "");
                coreStatus(E7PAD_IDLE);
                return;
            }
            iAddr = iResponse().BDAddr();
            QByteArray name;
            if (iResponse().IsValidDeviceName()) {
                const TDesC &n = iResponse().DeviceName();
                name = QString::fromUtf16(n.Ptr(), n.Length()).toUtf8();
            }
            iName = name;
            coreDevice(addrText(iAddr).constData(), name.constData());
            StartConnect();
            break;
        }
        case EConnCtrl:
            if (err != KErrNone) { Fail("connect PSM 0x11", err); return; }
            err = OpenL2cap(iIntr);
            if (err != KErrNone) { Fail("open interrupt socket", err); return; }
            iIntrOpen = ETrue;
            Address(KPsmInterrupt);
            iIntr.Connect(iSockAddr, iStatus);
            iState = EConnIntr;
            SetActive();
            break;
        case EConnIntr:
            if (err != KErrNone) { Fail("connect PSM 0x13", err); return; }
            Up();
            break;
        case EAcceptCtrl: {
            if (err != KErrNone) { Fail("accept PSM 0x11", err); return; }
            TBTSockAddr remote;
            iCtrl.RemoteName(remote);
            iAddr = remote.BTAddr();
            iName.clear();
            coreDevice(addrText(iAddr).constData(), "");
            err = iIntr.Open(iServ);
            if (err != KErrNone) { Fail("blank socket", err); return; }
            iIntrOpen = ETrue;
            iListenIntr.Accept(iIntr, iStatus);
            iState = EAcceptIntr;
            SetActive();
            iAcceptTimer->After(KAcceptIntrUs);
            break;
        }
        case EAcceptIntr:
            iAcceptTimer->Cancel();
            if (err != KErrNone) { Fail("accept PSM 0x13", err); return; }
            Up();
            break;
        default:
            break;
        }
    }

    void DoCancel()
    {
        switch (iState) {
        case EPicking: iNotifier.CancelNotifier(KDeviceSelectionNotifierUid); break;
        case EConnCtrl: iCtrl.CancelConnect(); break;
        case EConnIntr: iIntr.CancelConnect(); break;
        case EAcceptCtrl: iListenCtrl.CancelAccept(); break;
        case EAcceptIntr: iListenIntr.CancelAccept(); break;
        default: break;
        }
    }

    TInt RunError(TInt aError) { Fail("RunL", aError); return KErrNone; }

private:
    enum TState { EIdle, EPicking, EConnCtrl, EConnIntr, EAcceptCtrl, EAcceptIntr, EUp };

    CPadLink() : CActive(EPriorityStandard), iState(EIdle) { CActiveScheduler::Add(this); }
    void ConstructL()
    {
        User::LeaveIfError(iServ.Connect());
        iCtrlReader = new (ELeave) CReader(*this, iCtrl, EFalse);
        iIntrReader = new (ELeave) CReader(*this, iIntr, ETrue);
        iWriter = new (ELeave) CChanWriter(iCtrl);
        iIntrWriter = new (ELeave) CChanWriter(iIntr);
        iWantPlayer = 1;
        iAcceptTimer = CLinkTimer::NewL(*this, ETimerAcceptIntr);
        iWakeTimer = CLinkTimer::NewL(*this, ETimerWake);
#ifdef PADTEST_GYRO_PROBE
        iGyroTimer = CLinkTimer::NewL(*this, ETimerGyro);
#endif
    }

    TInt OpenL2cap(RSocket &aSock) { return aSock.Open(iServ, KBTAddrFamily, KSockSeqPacket, KL2CAP); }

    void Address(TInt aPsm)
    {
        TBTServiceSecurity sec;
        sec.SetAuthentication(ETrue);       // bond on first connect (PIN 0000 or SSP)
        sec.SetEncryption(ETrue);           // a DS4 reconnecting without it drops with -6305
        sec.SetAuthorisation(EFalse);
        iSockAddr = TL2CAPSockAddr();
        iSockAddr.SetBTAddr(iAddr);
        iSockAddr.SetPort(aPsm);
        iSockAddr.SetSecurity(sec);
    }

    TInt OpenListener(RSocket &aSock, TInt aPsm)
    {
        TInt err = OpenL2cap(aSock);
        if (err != KErrNone) {
            coreLog("PSM %04x open error %d", aPsm, err);
            return err;
        }
        if (&aSock == &iListenCtrl) iListenCtrlOpen = ETrue;
        if (&aSock == &iListenIntr) iListenIntrOpen = ETrue;
        TBTServiceSecurity sec;
        sec.SetAuthentication(EFalse);
        sec.SetEncryption(EFalse);
        sec.SetAuthorisation(EFalse);
        TL2CAPSockAddr a;
        a.SetPort(aPsm);
        a.SetSecurity(sec);
        err = aSock.Bind(a);
        if (err != KErrNone) {
            coreLog("PSM %04x bind error %d", aPsm, err);
            return err;
        }
        err = aSock.Listen(1);
        coreLog("PSM %04x listen result %d", aPsm, err);
        return err;
    }

    void StartConnect()
    {
        TInt err = OpenL2cap(iCtrl);
        if (err != KErrNone) { Fail("open control socket", err); return; }
        iCtrlOpen = ETrue;
        Address(KPsmControl);
        coreLog("connecting to %s...", addrText(iAddr).constData());
        coreStatus(E7PAD_CONNECTING);
        iCtrl.Connect(iSockAddr, iStatus);
        iState = EConnCtrl;
        SetActive();
    }

    void Up()
    {
        iState = EUp;
        iSawDs3 = EFalse;
        TRAPD(err, iCtrlReader->StartL(); iIntrReader->StartL());
        if (err != KErrNone) { Fail("reader", err); return; }
        coreConnected();
        iWriter->Send(KDs3Enable, sizeof(KDs3Enable));
        iWakeTimer->After(KWakeDs4Us);
        delete iSdp; iSdp = 0;
        iSdp = new CSdpQuery(iAddr);
        if (iSdp) {
            TRAP(err, iSdp->StartL());
            if (err != KErrNone) coreLog("SDP start: error %d", err);
        }
    }

    void Fail(const char *aWhat, TInt aErr)
    {
        coreLog("%s: error %d", aWhat, aErr);
        Teardown();
        coreStatus(E7PAD_IDLE);
    }

    void Teardown()
    {
        Cancel();
        if (iCtrlReader) iCtrlReader->Cancel();
        if (iIntrReader) iIntrReader->Cancel();
        if (iWriter) iWriter->Reset();
        if (iIntrWriter) iIntrWriter->Reset();
        if (iKind != EKindNone) { iKind = EKindNone; coreOutputKind(EKindNone); }
        if (iAcceptTimer) iAcceptTimer->Cancel();
        if (iWakeTimer) iWakeTimer->Cancel();
#ifdef PADTEST_GYRO_PROBE
        if (iGyroTimer) iGyroTimer->Cancel();
        if (iGyroStage != EGyroIdle) coreLog("gyro test: Controller disconnected");
        iGyroStage = EGyroIdle;
#endif
        iGyroTrim = 0;
        iFactoryGyroTrim = 0;
        delete iSdp; iSdp = 0;
        if (iNotifierOpen) { iNotifier.CancelNotifier(KDeviceSelectionNotifierUid); iNotifier.Close(); iNotifierOpen = EFalse; }
        if (iIntrOpen) { iIntr.Close(); iIntrOpen = EFalse; }
        if (iCtrlOpen) { iCtrl.Close(); iCtrlOpen = EFalse; }
        if (iListenIntrOpen) { iListenIntr.Close(); iListenIntrOpen = EFalse; }
        if (iListenCtrlOpen) { iListenCtrl.Close(); iListenCtrlOpen = EFalse; }
        iState = EIdle;
    }

    RSocketServ iServ;
    RSocket iCtrl, iIntr, iListenCtrl, iListenIntr;
    TBool iCtrlOpen, iIntrOpen, iListenCtrlOpen, iListenIntrOpen;
    RNotifier iNotifier;
    TBool iNotifierOpen;
    TBTDeviceSelectionParamsPckg iSelect;
    TBTDeviceResponseParamsPckg iResponse;
    TBTDevAddr iAddr;
    TL2CAPSockAddr iSockAddr;
    TState iState;
    CReader *iCtrlReader, *iIntrReader;
    CChanWriter *iWriter, *iIntrWriter;
    CLinkTimer *iAcceptTimer, *iWakeTimer;
    CSdpQuery *iSdp;
    QByteArray iName;               // from the picker or the saved device, "" for incoming
    TBool iSawDs3;
    TInt iKind;                     // EKind*: which output format the pad takes
    TInt iWantStrong, iWantWeak, iWantPlayer;
    TInt iSentStrong, iSentWeak, iSentPlayer;   // what the pad has; strong -1 = nothing yet
    TUint8 iGyroTrim, iFactoryGyroTrim;

#ifdef PADTEST_GYRO_PROBE
    enum GyroStage { EGyroIdle, EGyroBaseline, EGyroEnable0c, EGyroSixaxisTrim };
    CLinkTimer *iGyroTimer;
    GyroStage iGyroStage;
    TInt iGyroSamples, iGyroMeasured, iGyroMin, iGyroMax;

    void StartGyroStage(GyroStage aStage)
    {
        iGyroStage = aStage;
        iGyroSamples = iGyroMeasured = 0;
        iGyroMin = 1024;
        iGyroMax = -1;
        if (aStage == EGyroEnable0c) {
            coreLog("gyro test: Alternate startup. Keep turning left/right");
            iWriter->Send(KDs3Enable0c, sizeof(KDs3Enable0c));
        } else if (aStage == EGyroSixaxisTrim) {
            iGyroTrim = iFactoryGyroTrim ? iFactoryGyroTrim : KTestSixaxisTrim;
            coreLog("gyro test: Sixaxis trim %02x. Keep turning left/right", int(iGyroTrim));
            iSentStrong = -1;
            Flush();
        } else {
            coreLog("gyro test: Turn left/right with the pad flat");
        }
        iGyroTimer->After(KGyroStageUs);
    }

    void FinishGyroStage()
    {
        const char *mode = iGyroStage == EGyroBaseline ? "baseline" :
                           iGyroStage == EGyroEnable0c ? "F4 42 0C" : "Sixaxis trim";
        const TInt low = iGyroMeasured ? iGyroMin : -1;
        coreLog("gyro test: %s measured %d/%d reports, raw %d..%d",
                mode, iGyroMeasured, iGyroSamples, low, iGyroMax);
        if (iGyroMeasured >= 8 && iGyroMax - iGyroMin >= 12 &&
            iGyroMax >= 32 && iGyroMin <= 991) {
            iGyroStage = EGyroIdle;
            coreLog("gyro test: Responding (%s). Hold still to center", mode);
        } else if (iGyroStage == EGyroBaseline) {
            StartGyroStage(EGyroEnable0c);
        } else if (iGyroStage == EGyroEnable0c) {
            StartGyroStage(EGyroSixaxisTrim);
        } else {
            iGyroStage = EGyroIdle;
            iGyroTrim = iFactoryGyroTrim;
            iWriter->Send(KDs3Enable, sizeof(KDs3Enable));
            iSentStrong = -1;
            Flush();
            if (iGyroMeasured)
                coreLog("gyro test: No clear yaw response (last raw %d..%d)", low, iGyroMax);
            else
                coreLog("gyro test: No usable gyro reports in final test");
        }
    }
#endif

    void SetKind(TInt aKind)
    {
        if (aKind == iKind) return;
        iKind = aKind;
        coreLog("output: %s (rumble, player light)", aKind == EKindDs3 ? "DualShock 3" : "DualShock 4");
        coreOutputKind(aKind);
        iFactoryGyroTrim = aKind == EKindDs3 && hasSixaxisCalibration(addrText(iAddr).constData())
                         ? KFactorySixaxisTrim : 0;
        iGyroTrim = iFactoryGyroTrim;
        if (iFactoryGyroTrim)
            coreLog("Sixaxis: Applying factory gyro trim %02x", unsigned(iFactoryGyroTrim));
        iSentStrong = -1;
        Flush();
    }

    void Flush()
    {
        if (iState != EUp || iKind == EKindNone) return;
        if (iWantStrong == iSentStrong && iWantWeak == iSentWeak && iWantPlayer == iSentPlayer) return;
        iSentStrong = iWantStrong; iSentWeak = iWantWeak; iSentPlayer = iWantPlayer;
        int pl = (iWantPlayer < 1 ? 1 : iWantPlayer > 4 ? 4 : iWantPlayer) - 1;
        if (iKind == EKindDs3) {
            static const TUint8 led[5] = { 0xFF, 0x27, 0x10, 0x00, 0x32 };  // LED blink/duty: always on
            TUint8 r[50];
            Mem::FillZ(r, sizeof(r));
            r[0] = 0x52;                // SET_REPORT output
            r[1] = 0x01;
            r[3] = iWantWeak ? 0xFE : 0;    // small motor: duration, on/off only
            r[4] = iWantWeak ? 1 : 0;
            r[5] = iWantStrong ? 0xFE : 0;  // big motor: duration, force
            r[6] = (TUint8)iWantStrong;
            // On a Sixaxis these two bytes carry volatile gyro trim.
            if (iGyroTrim) { r[5] = 0xFF; r[6] = iGyroTrim; }
            r[11] = (TUint8)(2 << pl);      // LED 1..4
            for (int i = 0; i < 4; i++) Mem::Copy(r + 12 + i * 5, led, 5);
            iWriter->Send(r, sizeof(r), 1);
        } else {
            static const TUint8 colors[4][3] = { { 0, 0, 64 }, { 64, 0, 0 }, { 0, 64, 0 }, { 64, 0, 32 } };
            TUint8 r[79];
            Mem::FillZ(r, sizeof(r));
            r[0] = 0xA2;                // DATA | Output
            r[1] = 0x11;
            r[2] = 0xC0;                // HID + CRC
            r[4] = 0x07;                // motors + light bar + flash
            r[7] = (TUint8)iWantWeak;   // right (small) motor
            r[8] = (TUint8)iWantStrong; // left (big) motor
            r[9] = colors[pl][0]; r[10] = colors[pl][1]; r[11] = colors[pl][2];
            TUint32 crc = 0xFFFFFFFFu;  // CRC32 of bytes 0..74, little endian at 75
            for (int i = 0; i < 75; i++) {
                crc ^= r[i];
                for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
            }
            crc = ~crc;
            r[75] = (TUint8)crc; r[76] = (TUint8)(crc >> 8); r[77] = (TUint8)(crc >> 16); r[78] = (TUint8)(crc >> 24);
            iIntrWriter->Send(r, sizeof(r), 1);
        }
    }
};

void CLinkTimer::RunL() { iOwner.Timeout(iId); }

void CReader::RunL()
{
    TInt err = iStatus.Int();
    if (err != KErrNone) { iOwner.Lost(iInterrupt, err); return; }
    if (iInterrupt) {
        // Keep normal scheduler priority so input cannot preempt UI work.
        iPacket.Copy(iBuf);
        Arm();
        if (iPacket.Length() >= 1 && iPacket[0] == 0xA1)
            iOwner.InterruptReport(iPacket.Ptr() + 1, iPacket.Length() - 1);
        else if (iPacket.Length() >= 1)
            coreLog("intr: header %02x, %d bytes", iPacket[0], iPacket.Length());
        return;
    } else {
        iOwner.ControlPacket(iBuf);
    }
    // ControlPacket() may have torn the link down (sockets closed)
    if (iOwner.IsUp()) Arm();
}


/* ---- diagnostics (padtest "Diag"): who owns the HID channels? ----------
 * 1. every process and the Bluetooth-looking threads, with secure ids
 * 2. bind+listen probes on PSM 0x11/0x13 (and an unused dynamic PSM as a
 *    control) with each security combination, to see what the stack allows
 * 3. for 90 s, once a second, the list of connected Bluetooth devices: shows
 *    whether the pad's call ever reaches the link layer, and when it drops */
#ifndef E7PAD_GAME_BUILD
class CDiag : public CBase, public MBluetoothPhysicalLinksNotifier {
public:
    static CDiag *NewL(RSocketServ &aServ)
    {
        CDiag *d = new (ELeave) CDiag(aServ);
        CleanupStack::PushL(d);
        d->iTimer = CPeriodic::NewL(CActive::EPriorityLow);
        d->iLinks = CBluetoothPhysicalLinks::NewL(*d, aServ);
        CleanupStack::Pop(d);
        return d;
    }
    void StopWatch() { iTimer->Cancel(); }
    ~CDiag() { delete iTimer; delete iLinks; }
    void HandleCreateConnectionCompleteL(TInt) {}
    void HandleDisconnectCompleteL(TInt) {}
    void HandleDisconnectAllCompleteL(TInt) {}

    void Run()
    {
        coreLog("diag: start");
        Processes();
        Probes();
        iTicks = 0;
        iLast.clear();
        iTimer->Cancel();
        iTimer->Start(1000000, 1000000, TCallBack(&CDiag::Tick, this));
        coreLog("diag: watching links 90 s, press PS on the pad");
    }

private:
    CDiag(RSocketServ &aServ) : iServ(aServ), iTimer(0), iLinks(0), iTicks(0) {}

    static QByteArray nameText(const TDesC &aName)
    {
        return QString::fromUtf16(aName.Ptr(), aName.Length()).toLatin1();
    }

    void Processes()
    {
        TFindProcess fp;
        TFullName name;
        int n = 0;
        while (fp.Next(name) == KErrNone) {
            RProcess p;
            TUint32 sid = 0;
            if (p.Open(fp) == KErrNone) { sid = p.SecureId().iId; p.Close(); }
            coreLog("proc %08x %.100s", (unsigned)sid, nameText(name).constData());
            ++n;
        }
        coreLog("diag: %d processes", n);
        TFindThread ft;
        TFullName tn;
        while (ft.Next(tn) == KErrNone) {
            QByteArray t = nameText(tn).toLower();
            if (t.contains("hid") || t.contains("bt") || t.contains("l2c") || t.contains("blue") || t.contains("esock"))
                coreLog("thread %.120s", nameText(tn).constData());
        }
    }

    // 0x1001 is the first user PSM and may already be allocated.
    // Ask the stack for a free one, then check it again by number after close.
    void AutoPsmProbe()
    {
        TUint port = KL2CAPPassiveAutoBind;
        for (int pass = 0; pass < 2; ++pass) {
            RSocket socket;
            TInt err = socket.Open(iServ, KBTAddrFamily, KSockSeqPacket, KL2CAP);
            if (err) { coreLog("probe dynamic open %d", err); return; }
            TL2CAPSockAddr addr;
            addr.SetPort(port);
            TBTServiceSecurity sec;
            sec.SetAuthentication(ETrue);
            sec.SetEncryption(ETrue);
            addr.SetSecurity(sec);
            err = socket.Bind(addr);
            if (err) {
                coreLog("probe dynamic %04x bind %d, listen skipped", port, err);
                socket.Close();
                return;
            }
            TL2CAPSockAddr local;
            socket.LocalName(local);
            TInt listen = socket.Listen(1);
            socket.Close();
            coreLog("probe dynamic requested %04x assigned %04x bind 0 listen %d",
                    port, local.Port(), listen);
            port = local.Port();
            if (port < KMinUserPSM || port > KMaxPSM || (port & 0x101) != 1) return;
        }
    }

    void Probes()
    {
        const TInt psms[] = { 0x1001, 0x11, 0x13 };
        for (int i = 0; i < 3; ++i) {
            const TInt psm = psms[i];
            for (int v = 0; v < 6; ++v) {
                RSocket s;
                TInt err = (v == 5) ? s.Open(iServ, _L("L2CAP"))
                                    : s.Open(iServ, KBTAddrFamily, KSockSeqPacket, KL2CAP);
                if (err != KErrNone) { coreLog("probe %04x v%d: open %d", psm, v, err); continue; }
                TL2CAPSockAddr a;
                a.SetPort(psm);
                TBTServiceSecurity sec;
                switch (v) {
                case 0: sec.SetAuthentication(ETrue); sec.SetEncryption(ETrue); a.SetSecurity(sec); break; // as before
                case 1: break;                                                  // no security object at all
                case 2: sec.SetUid(TUid::Uid(0xE1A57040)); a.SetSecurity(sec); break;
                case 3: sec.SetUid(TUid::Uid(0xE1A57040)); sec.SetAuthentication(ETrue); sec.SetEncryption(ETrue); a.SetSecurity(sec); break;
                case 4: a.SetBTAddr(TBTDevAddr()); sec.SetUid(TUid::Uid(0xE1A57040)); a.SetSecurity(sec); break;
                case 5: break;                                                  // protocol opened by name
                }
                err = s.Bind(a);
                TInt bindErr = err;
                if (err == KErrNone) err = s.Listen(1);
                coreLog("probe %04x v%d: bind %d listen %d", psm, v, bindErr, err);
                s.Close();
            }
        }
        AutoPsmProbe();
        BtSocketProbe();
        RfcommProbe();
    }

    /* does ANY listener work from this app? (RFCOMM, channel 20) */
    void RfcommProbe()
    {
        RSocket s;
        TInt err = s.Open(iServ, KBTAddrFamily, KSockStream, KRFCOMM);
        if (err != KErrNone) { coreLog("probe RFCOMM: open %d", err); return; }
        TRfcommSockAddr a;
        a.SetPort(20);
        err = s.Bind(a);
        TInt bindErr = err;
        if (err == KErrNone) err = s.Listen(1);
        coreLog("probe RFCOMM ch20: bind %d listen %d", bindErr, err);
        s.Close();
    }

public:
    /* Stop the system HID service, then probe again. Needs PowerMgmt. */
    void StopHid()
    {
        iTimer->Cancel();
        coreLog("stophid: start");
        TFindProcess fp(_L("bthidserver*"));
        TFullName name;
        int found = 0;
        while (fp.Next(name) == KErrNone) {
            ++found;
            RProcess p;
            TInt err = p.Open(fp);
            if (err != KErrNone) { coreLog("stophid: open %.60s: %d", nameText(name).constData(), err); continue; }
            if (p.SecureId().iId != 0x2001e301) {
                p.Close();
                continue;
            }
            coreLog("stophid: killing %.60s (sid %08x)", nameText(name).constData(), (unsigned)p.SecureId().iId);
            p.Kill(0);
            p.Close();
            break;
        }
        if (!found) coreLog("stophid: no bthidserver process");
        coreLog("stophid: cycle Bluetooth, then tap Listen");
    }

private:

    /* the high-level API most Symbian apps use for listening */
    class CBtProbe : public CBase, public MBluetoothSocketNotifier {
    public:
        void HandleConnectCompleteL(TInt) {}
        void HandleAcceptCompleteL(TInt) {}
        void HandleShutdownCompleteL(TInt) {}
        void HandleSendCompleteL(TInt) {}
        void HandleReceiveCompleteL(TInt) {}
        void HandleIoctlCompleteL(TInt) {}
        void HandleActivateBasebandEventNotifierCompleteL(TInt, TBTBasebandEventNotification &) {}
    };

    void BtSocketProbe()
    {
        CBtProbe probe;
        const TInt psms[] = { 0x1001, 0x11 };
        for (int i = 0; i < 2; ++i) {
            CBluetoothSocket *bs = 0;
            TRAPD(le, bs = CBluetoothSocket::NewL(probe, iServ, KSockSeqPacket, KL2CAP));
            if (le != KErrNone) { coreLog("probe %04x CBluetoothSocket: new %d", psms[i], le); continue; }
            TL2CAPSockAddr a;
            a.SetPort(psms[i]);
            TInt err = bs->Bind(a);
            TInt bindErr = err;
            if (err == KErrNone) err = bs->Listen(1);
            coreLog("probe %04x CBluetoothSocket: bind %d listen %d", psms[i], bindErr, err);
            delete bs;
        }
    }

    static TInt Tick(TAny *aSelf) { static_cast<CDiag *>(aSelf)->DoTick(); return 0; }

    void DoTick()
    {
        QList<QByteArray> now;
        RBTDevAddrArray arr;
        TInt e = iLinks->Enumerate(arr, 8);
        if (e == KErrNone) {
            for (TInt i = 0; i < arr.Count(); ++i) now.append(addrText(arr[i]));
        } else if (iTicks == 0) {
            coreLog("diag: enumerate links error %d", e);
        }
        arr.Close();
        for (int i = 0; i < now.size(); ++i)
            if (!iLast.contains(now[i])) coreLog("link UP   %s", now[i].constData());
        for (int i = 0; i < iLast.size(); ++i)
            if (!now.contains(iLast[i])) coreLog("link DOWN %s", iLast[i].constData());
        iLast = now;
        if (++iTicks >= 90) {
            iTimer->Cancel();
            coreLog("diag: done");
        }
    }

    RSocketServ &iServ;
    CPeriodic *iTimer;
    CBluetoothPhysicalLinks *iLinks;
    int iTicks;
    QList<QByteArray> iLast;
};

CDiag *g_diag = 0;
#endif

CPadLink *g_link = 0;
bool g_failed = false;

CPadLink *link()
{
    if (!g_link && !g_failed) {
        TRAPD(err, g_link = CPadLink::NewL());
        if (err != KErrNone) { g_failed = true; g_link = 0; coreLog("Bluetooth sockets: error %d", err); }
    }
    return g_link;
}

void linkSdpIds(int aVid, int aPid) { if (g_link) g_link->SdpIds(aVid, aPid); }

} // namespace

bool e7pad::btAvailable() { return link() != 0; }
void e7pad::btPick() { if (link()) link()->Pick(); }
void e7pad::btConnect(const char *a, const char *n) { if (link()) link()->Connect(a, n); }
void e7pad::btListen()
{

#ifndef E7PAD_GAME_BUILD
    if (g_diag) g_diag->StopWatch();
#endif
    if (link()) link()->Listen();
}
void e7pad::btDisconnect() { if (link()) link()->Disconnect(); }
#ifdef PADTEST_GYRO_PROBE
void e7pad::btProbeGyro()
{
    if (link()) link()->ProbeGyro();
    else coreLog("gyro test: Bluetooth unavailable");
}
#endif
#ifndef E7PAD_GAME_BUILD
void e7pad::btStopHid()
{
    if (!link()) return;
    if (!g_diag) {
        TRAPD(err, g_diag = CDiag::NewL(link()->Serv()));
        if (err != KErrNone) { g_diag = 0; coreLog("diag: error %d", err); return; }
    }
    g_diag->StopHid();
}

void e7pad::btDiagnose()
{
    if (!link()) return;
    if (!g_diag) {
        TRAPD(err, g_diag = CDiag::NewL(link()->Serv()));
        if (err != KErrNone) { g_diag = 0; coreLog("diag: error %d", err); return; }
    }
    g_diag->Run();
}
#else
void e7pad::btStopHid() {}
void e7pad::btDiagnose() {}
#endif
void e7pad::btShutdown()
{
#ifndef E7PAD_GAME_BUILD
    delete g_diag;
    g_diag = 0;
#endif
    delete g_link;
    g_link = 0;
}
void e7pad::btOutput(int s, int w, int p) { if (g_link) g_link->Output(s, w, p); }
