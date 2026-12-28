// lockprobe: show SecUi's CCodeQueryDialog (the boot lock-code query) on demand.
// SecUi ships no .lib in the SDK, so its exports are called by ordinal
// (from securitysrv BRANCH_RCL_3 EABI/Secuiu.def; firmware has the same 76):
//   7  CCodeQueryDialog::CCodeQueryDialog(TDes16&, int min, int max, int mode, int remote)
//   56 TSecUi::InitializeLibL()
// Resource 0x5c37c030 = what the firmware passes for the 5..10 digit code query.
// Tap the bottom half instead: SCPClient's lock-code query (CSCPQueryDialog), the one
// Settings shows, through RSCPClient (ordinals from SCPClient.dll of 111.040.1511):
//   9  RSCPClient::Connect()   3  RSCPClient::SecCodeQuery(TDes&, buttons, ecs, flags)
//   12 RSCPClient::RSCPClient() (called as "close" here: wrong, it only leaks the test's session)
// SCPServer crashes in EKA2L1, so when Connect fails the dialog launcher inside SCPClient
// (0x86c8, not exported; found from export 1 at 0x89e0) is called directly with its
// resources loaded: SCPNotifier.rsc (dialog 0x5bf22004) and SecUi.rsc (prompt 0x5c37c051).
#include <QApplication>
#include <QLabel>
#include <QTimer>
#include <QMouseEvent>
#include <QStringList>
#include <e32std.h>
#include <eikdialg.h>
#include <f32file.h>
#include <coemain.h>
#include <bautils.h>
#include <aknquerydialog.h>
#include <centralrepository.h>

typedef void (*TInitLib)();
typedef void* (*TCtor)(void*, TDes16&, int, int, int, int);
typedef TInt (*TScpConnect)(void*);
typedef TInt (*TScpQuery)(void*, TDes16&, int, int, int);
typedef void (*TScpClose)(void*);
// CSCPQueryDialog::CSCPQueryDialog (0x9cd0); the launcher allocates 0x584 bytes (AllocZL).
typedef void* (*TScpCtor)(void*, TDes16&, int aButtons, int aMin, int aMax, int aEcs, void* aObserver, int aAlphaMode);

class Probe : public QLabel {
    Q_OBJECT
public:
    Probe() { setText("lockprobe: tap top half = SecUi code query, bottom half = SCP lock code query (Settings)"); setWordWrap(true); }
public slots:
    void run() {
        TBuf<256> code;
        if (iWipe) { TRAPD(werr, Wipe(code)); if (werr) Log(QString("wipe test left %1").arg(werr)); return; }
        // SCP passes a 256-character buffer (max length 255)
        TInt res = -999;
        TRAPD(err, res = iScp ? ShowScp(code) : Show(code));
        QString line = QString("result %1 err %2 code '%3'")
                .arg(res).arg(err)
                .arg(QString::fromUtf16(code.Ptr(), code.Length()));
        setText(line + "\ntap to open again");
        Log(line);
    }
protected:
    void mouseReleaseEvent(QMouseEvent* e) { iScp = e->y() > height() / 2; QTimer::singleShot(0, this, SLOT(run())); }
public:
    bool iScp = false;
    bool iWipe = false;
    // E:\lockprobe.wipe present: call secuistyle's ordinal 5, the hook that gets SCPServer's answer,
    // without any dialog (after a dialog closes nothing runs any more in EKA2L1). Needs a secuistyle.dll
    // built with SECUISTYLE_TEST=1. The file holds one step per line: "<answer> <code>", answer 1 =
    // right code with "Wipe options" chosen, 0 = right, -5040 = wrong, -22 = locked out. Tap = next step.
    void Wipe(TDes16& aCode) {
        static int step = 0;
        static RLibrary sty;
        static TBool loaded = EFalse;
        if (!loaded) { User::LeaveIfError(sty.Load(_L("secuistyle.dll"))); loaded = ETrue; }
        typedef TInt (*THook)(TInt, const TDesC*);
        THook hook = (THook)sty.Lookup(5);
        RFs fs; User::LeaveIfError(fs.Connect());
        RFile f; TBuf8<500> b;
        if (f.Open(fs, _L("e:\\lockprobe.wipe"), EFileRead | EFileShareReadersOnly) == KErrNone) { f.Read(b); f.Close(); }
        fs.Close();
        QStringList steps = QString::fromLatin1((const char*)b.Ptr(), b.Length()).split('\n', QString::SkipEmptyParts);
        if (step >= steps.size()) { setText("wipe test: all steps done"); Log("wipe: done"); return; }
        QStringList w = steps[step++].split(' ');
        QString code = w.value(1);
        aCode.Copy(TPtrC16(code.utf16(), code.length()));
        TInt res;
        if (w[0] == "arm") {                // "arm 0|1": ordinal 8, what rlock.exe asks about its state
            typedef TInt (*TArm)(TInt);
            res = ((TArm)sty.Lookup(8))(code.toInt());
        } else if (w[0] == "run") {         // "run rlock.exe": start it, 3 s later is it still alive?
            aCode.Copy(TPtrC16(code.utf16(), code.length()));
            RProcess p;
            res = p.Create(aCode, KNullDesC);
            if (res == KErrNone) {
                p.Resume();
                User::After(3000000);
                Log(QString("exit type %1 reason %2 category %3").arg(p.ExitType()).arg(p.ExitReason()).arg(QString::fromUtf16(p.ExitCategory().Ptr(), p.ExitCategory().Length())));
                p.Close();
            }
        } else if (w[0] == "sms1" || w[0] == "sms2") {   // ordinal 9: a message arrived, _ = space
            code.replace('_', ' ');
            aCode.Copy(TPtrC16(code.utf16(), code.length()));
            res = ((THook)sty.Lookup(9))(w[0] == "sms1" ? 1 : 2, &aCode);
        } else
            res = hook ? hook(w[0].toInt(), &aCode) : -999;
        QString line = QString("wipe step %1: answer %2 code '%3' -> %4").arg(step).arg(w[0]).arg(code).arg(res);
        setText(line + "\ntap for the next step");
        Log(line);
    }
protected:
public:
    static void Log(const QString& aLine) {      // c:\data\lockprobe.txt, native: no Qt file engine
        RFs fs; if (fs.Connect() != KErrNone) return;
        RFile f; _LIT(KName, "c:\\data\\lockprobe.txt");
        TInt err = f.Open(fs, KName, EFileWrite);
        if (err == KErrNotFound) err = f.Create(fs, KName, EFileWrite);
        if (err == KErrNone) {
            TInt pos = 0; f.Seek(ESeekEnd, pos);
            QByteArray b = aLine.toLatin1() + "\n";
            f.Write(TPtrC8((const TUint8*)b.constData(), b.size()));
            f.Close();
        }
        fs.Close();
    }
private:
    // E:\\lockprobe.msg present: at most 20 letters, like the query for the remote locking message
    static TInt MaxLen() { RFs fs; TEntry e; TInt r = 10; if (fs.Connect() == KErrNone) { if (fs.Entry(_L("e:\\lockprobe.msg"), e) == KErrNone) r = 20; fs.Close(); } return r; }
    static TInt ShowScp(TDes16& aCode) {
        static RLibrary lib;
        static TBool loaded = EFalse;
        if (!loaded) { User::LeaveIfError(lib.Load(_L("scpclient.dll"))); loaded = ETrue; }
        TScpConnect connect = (TScpConnect)lib.Lookup(9);
        TScpQuery query = (TScpQuery)lib.Lookup(3);
        TScpClose close = (TScpClose)lib.Lookup(12);
        if (!connect || !query || !close) User::Leave(KErrNotSupported);
        TUint32 cli[16] = {0};              // RSCPClient: RSessionBase + a few words
        TInt err = connect(cli);
        Log(QString("scp connect %1").arg(err));
        if (err != KErrNone) return ShowScpDirect(lib, aCode);
        Log("scp SecCodeQuery start");
        TInt res = query(cli, aCode, 1, 0, 0);   // OK + Cancel, no emergency calls
        Log("scp SecCodeQuery returned");
        close(cli);
        return res;
    }
    static TInt ShowScpDirect(RLibrary& aLib, TDes16& aCode) {
        static TBool res = EFalse;
        if (!res) {
            CCoeEnv* env = CCoeEnv::Static();
            TFileName f(_L("z:\\resource\\scpnotifier.rsc"));
            BaflUtils::NearestLanguageFile(env->FsSession(), f);
            env->AddResourceFileL(f);
            f = _L("z:\\resource\\secui.rsc");
            BaflUtils::NearestLanguageFile(env->FsSession(), f);
            env->AddResourceFileL(f);
            res = ETrue;
        }
        TLinAddr e1 = (TLinAddr)aLib.Lookup(1);
        if (!e1) User::Leave(KErrNotSupported);
        TScpCtor ctor = (TScpCtor)(e1 - 0x89e1 + 0x9cd1);   // the launcher checks a feature EKA2L1 lacks
        void* mem = User::AllocZL(0x600);
        CAknQueryDialog* dlg = (CAknQueryDialog*)ctor(mem, aCode, 1, 1, 255, 0, NULL, 0);
        CleanupStack::PushL(dlg);
        HBufC* prompt = CCoeEnv::Static()->AllocReadResourceLC(0x5c37c051);
        dlg->SetPromptL(*prompt);
        CleanupStack::PopAndDestroy(prompt);
        CleanupStack::Pop(dlg);
        Log("scp dialog (direct) start");
        TInt r = dlg->ExecuteLD(0x5bf22004);
        Log("scp dialog (direct) returned");
        return r;
    }
    static TInt Show(TDes16& aCode) {
        static RLibrary lib;               // kept loaded: SecUi keeps state in TLS
        static TBool loaded = EFalse;
        if (!loaded) { User::LeaveIfError(lib.Load(_L("secui.dll"))); loaded = ETrue; }
        TInitLib init = (TInitLib)lib.Lookup(56);
        TCtor ctor = (TCtor)lib.Lookup(7);
        if (!init || !ctor) User::Leave(KErrNotSupported);
        static TBool inited = EFalse;
        if (!inited) { init(); inited = ETrue; }
        void* mem = User::AllocZL(0x200);   // CBase new zero-fills; real size 0x100
        CEikDialog* dlg = (CEikDialog*)ctor(mem, aCode, 5, MaxLen(), 2, 0);
        Log("ExecuteLD start");
        TInt res = dlg->ExecuteLD(0x5c37c030);
        Log("ExecuteLD returned");
        return res;
    }
};

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    Probe p;
    {   // E:\lockprobe.wp present: set the idle wallpaper setting (0x101F876F key 9) to the
        // image path written in it, for testing secuistyle's wallpaper in EKA2L1.
        RFs fs; RFile f;
        if (fs.Connect() == KErrNone) {
            if (f.Open(fs, _L("e:\\lockprobe.wp"), EFileRead) == KErrNone) {
                TBuf8<200> b; f.Read(b); f.Close();
                TBuf<200> path; path.Copy(b); path.TrimAll();
                CRepository* rep = NULL;
                TRAPD(err, rep = CRepository::NewL(TUid::Uid(0x101F876F)));
                if (!err) { err = rep->Set(9, path); delete rep; }
                Probe::Log(QString("set wallpaper setting: %1").arg(err));
            }
            fs.Close();
        }
    }
    {   // E:\lockprobe.scp present: the automatic first query is SCP's (Settings) one
        RFs fs; TEntry e;
        if (fs.Connect() == KErrNone) { p.iScp = fs.Entry(_L("e:\\lockprobe.scp"), e) == KErrNone; fs.Close(); }
    }
    {
        RFs fs; TEntry e;
        if (fs.Connect() == KErrNone) { p.iWipe = fs.Entry(_L("e:\\lockprobe.wipe"), e) == KErrNone; fs.Close(); }
    }
    p.showFullScreen();
        QTimer::singleShot(1500, &p, SLOT(run()));
    return app.exec();
}
#include "main.moc"
