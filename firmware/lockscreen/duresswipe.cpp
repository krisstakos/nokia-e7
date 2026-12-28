// duresswipe.exe: erase the phone. Started by secuistyle.dll when the duress PIN, the wrong code limit or
// the remote wipe message triggers, and only with wipe=real in Z:\resource\secuistyle.ini.
// It asks for the same reset as *#7370# (RFS.DLL, CRfsHandler::ActivateRfsL, deep): the phone restarts and
// its own formatterrfsplugin.dll formats the mass memory (E:) and clears C: before it starts up again.
// A process of its own, because the reset needs PowerMgmt, which rlock.exe and autolock.exe do not have.
#include <e32std.h>
#include <e32base.h>
#include <e32property.h>
#include <f32file.h>
#include <centralrepository.h>

const TInt KDeepRfsReset = 102;      // RStarterSession::EDeepRFSReset
typedef TInt (*TConnect)(TAny*);
typedef TInt (*TReset)(TAny*, TInt);

static TBool RealMode(RFs& aFs)
    {
    RFile f;
    if (f.Open(aFs, _L("Z:\\resource\\secuistyle.ini"), EFileRead | EFileShareReadersOnly) != KErrNone) return EFalse;
    TBuf8<128> b;
    f.Read(b);
    f.Close();
    return b.Find(_L8("wipe=real")) >= 0;
    }

static void WipeL()
    {
    // any program can start an exe: only one that may change device settings gets further
    if (!User::CreatorHasCapability(ECapabilityWriteDeviceData)) User::Leave(KErrPermissionDenied);
    RFs fs;
    User::LeaveIfError(fs.Connect());
    CleanupClosePushL(fs);
    if (!RealMode(fs)) User::Leave(KErrNotSupported);
#ifdef SECUISTYLE_TEST
    RFile f;                         // emulator: only leave a trace
    User::LeaveIfError(f.Replace(fs, _L("C:\\data\\duresswipe.txt"), EFileWrite));
    f.Write(_L8("deep reset would start now"));
    f.Close();
#else
    // what the dialler does before the reset: this setting back to default, and a mark on an encrypted phone
    CRepository* rep = NULL;
    TRAPD(err, rep = CRepository::NewL(TUid::Uid(0x1020503B)));
    if (err == KErrNone) { rep->Reset(1); delete rep; }
    TInt enc = 0;
    if (RProperty::Get(TUid::Uid(0x100039E3), 0x2000005, enc) == KErrNone && enc == 10)
        {
        RFile f;
        if (f.Replace(fs, _L("E:\\cdriveencrfs"), EFileWrite) == KErrNone) f.Close();
        }
    RLibrary lib;
    User::LeaveIfError(lib.Load(_L("starterclient.dll")));
    CleanupClosePushL(lib);
    TConnect connect = reinterpret_cast<TConnect>(lib.Lookup(1));
    TReset reset = reinterpret_cast<TReset>(lib.Lookup(3));
    if (!connect || !reset) User::Leave(KErrNotSupported);
    TUint32 session[8];
    Mem::FillZ(session, sizeof(session));
    User::LeaveIfError(connect(session));
    User::LeaveIfError(reset(session, KDeepRfsReset));
    CleanupStack::PopAndDestroy(&lib);
#endif
    CleanupStack::PopAndDestroy(&fs);
    }

TInt E32Main()
    {
    CTrapCleanup* cleanup = CTrapCleanup::New();
    if (!cleanup) return KErrNoMemory;
    TRAPD(err, WipeL());
    delete cleanup;
    return err;
    }
