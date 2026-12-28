/* Pad Test: Bluetooth gamepad tester for the Nokia E7. See padview.h. */
#include <QApplication>
#include <QDir>
#include <QThread>

#include "e7pad.h"
#include "padview.h"

#ifdef Q_OS_SYMBIAN
#include <QFile>
#include <ecom/ecom.h>
#include <ecom/implementationinformation.h>
#include "e7pad_internal.h"
#include "../hidprobe/ids.h"
#ifdef PADTEST_BTTRIAL
#include "bttrial.h"
#endif

#ifdef PADTEST_BTWATCH
#include <centralrepository.h>
#include <QCryptographicHash>

// Observe a manual Bluetooth cycle without opening a Bluetooth session.
class BluetoothWatch : public QObject {
    int samples, lastError, lastMode, lastScan;
    TUint lastPid;
    QByteArray lastEngine;

    static TInt library(const TDesC &pattern)
    {
        TFindLibrary finder(pattern);
        TFullName name;
        return finder.Next(name);
    }

#ifdef PADTEST_BTTRIAL
    // Compare the same ROM getter used by the E7 engine, in PadTest's process.
    // Only call the exact Thumb entry point verified on RM-626 111.040.1511.
    void checkFeature(TInt stored)
    {
        RLibrary lib;
        TInt load = lib.Load(_L("Z:\\sys\\bin\\btfeatures.dll"),
                             TUidType(TUid::Uid(0x10000079), TUid::Uid(0x1000008d), TUid::Uid(0x20029f17)));
        if (load) {
            e7pad::coreLog("BT feature DLL load error %d", load);
            return;
        }
        TLibraryFunction getMode = lib.Lookup(1);
        if (reinterpret_cast<TUint>(getMode) == 0x81949c95u) {
            TInt value = -1;
            TRAPD(err, value = getMode());
            e7pad::coreLog("BT feature in PadTest stored %d getter %d error %d", stored, value, err);
        } else {
            e7pad::coreLog("BT feature skipped: unverified ROM entry");
        }
        lib.Close();
    }
#endif

    void engine()
    {
        TFindProcess finder(_L("btengsrv*"));
        TFullName name;
        TInt scan = finder.Next(name);
        TUint pid = 0;
        if (!scan) {
            RProcess manager;
            scan = manager.Open(finder);
            if (!scan) {
                pid = manager.Id().Id();
                manager.Close();
            }
        }
        // Global library name matches are hints, not process ownership.
        QByteArray state = QString("manager scan %1 pid %2 HID plugin %3 client %4 features %5")
            .arg(scan).arg(pid).arg(library(_L("*bthidengplugin*")))
            .arg(library(_L("*bthidclient*"))).arg(library(_L("*btfeatures*"))).toLatin1();
        if (state != lastEngine || samples == 90)
            e7pad::coreLog("BT engine %d %s", samples, state.constData());
        lastEngine = state;
    }

public:
    BluetoothWatch() : samples(0), lastError(0), lastMode(0), lastScan(0), lastPid(0)
    {
        QFile image("Z:/sys/bin/btengsrv.exe");
        if (image.open(QIODevice::ReadOnly)) {
            QByteArray bytes = image.readAll();
            QByteArray digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex();
            e7pad::coreLog("BT manager bytes %d SHA1 %s", bytes.size(), digest.constData());
        } else {
            e7pad::coreLog("BT manager image unavailable Qt error %d", (int)image.error());
        }
        sample();
        startTimer(1000);
    }
    void timerEvent(QTimerEvent *event)
    {
        sample();
        if (samples >= 91) {
            killTimer(event->timerId());
            e7pad::coreLog("BT watch finished");
        }
    }
    void sample()
    {
        TInt mode = -1;
        TRAPD(err,
            CRepository *repo = CRepository::NewLC(TUid::Uid(0x10204dac));
            User::LeaveIfError(repo->Get(5, mode));
            CleanupStack::PopAndDestroy(repo);
        );
        TFindProcess finder(_L("bthidserver*"));
        TFullName name;
        TInt scan = finder.Next(name);
        TUint pid = 0;
        if (scan == KErrNone) {
            RProcess server;
            scan = server.Open(finder);
            if (!scan) {
                pid = server.Id().Id();
                server.Close();
            }
        }
        if (!samples || samples == 90 || err != lastError || mode != lastMode ||
            scan != lastScan || pid != lastPid) {
            e7pad::coreLog("BT watch %d mode %d read %d server scan %d pid %u",
                           samples, mode, err, scan, pid);
#ifdef PADTEST_BTTRIAL
            if (!err) checkFeature(mode);
#endif
        }
        engine();
        lastError = err;
        lastMode = mode;
        lastScan = scan;
        lastPid = pid;
        ++samples;
    }
};
#endif

// Enumerate only. Creating the implementation here would muddy the test.
static void CheckHidProbe()
{
    RImplInfoPtrArray entries;
    TRAPD(err, REComSession::ListImplementationsL(TUid::Uid(E7_HID_INTERFACE), entries));
    bool visible = false;
    for (TInt i = 0; i < entries.Count(); ++i) {
        const TUid uid = entries[i]->ImplementationUid();
        e7pad::coreLog("HID implementation %08x", (unsigned)uid.iUid);
        if (uid == TUid::Uid(E7_HID_PROBE_IMPL)) visible = true;
    }
    entries.ResetAndDestroy();
    entries.Close();
    QFile trace(E7_HID_PROBE_LOG);
    int attempts = 0;
    if (trace.open(QIODevice::ReadOnly)) {
        attempts = trace.read(33000).count("bthidserver factory reached");
    } else if (trace.exists()) {
        attempts = -1;
    }
    if (err) e7pad::coreLog("HID probe registry error %d", err);
    else e7pad::coreLog("HID probe %s, server calls %d", visible ? "visible" : "missing", attempts);
}
#endif

// Qt supplies the Symbian active scheduler for this event loop. Keep all
// socket creation, commands and teardown on the same thread.
class PadThread : public QThread {
public:
    QByteArray logPath;
    void run()
    {
        e7pad_set_log_file(logPath.constData());
        e7pad_init();
        e7pad_set_autoreconnect(0);
#ifdef Q_OS_SYMBIAN
        CheckHidProbe();
#ifdef PADTEST_BTWATCH
        BluetoothWatch watch;
#endif
#endif
        exec();
#if defined(Q_OS_SYMBIAN) && defined(PADTEST_BTWATCH)
        watch.sample();
        CheckHidProbe();
#endif
        e7pad_shutdown();
#ifdef Q_OS_SYMBIAN
        REComSession::FinalClose();
#endif
    }
};

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
#ifdef PADTEST_BTTRIAL
    BluetoothTrial trial;
    trial.begin();
#endif

    // Debug log where it can be read over USB (mass memory), else the private dir
    QString log = QDir("E:/").exists() ? QString("E:/padtest-log.txt")
                                       : QApplication::applicationDirPath() + "/padtest-log.txt";
    PadThread worker;
    worker.setStackSize(128 * 1024);
    worker.logPath = QDir::toNativeSeparators(log).toLocal8Bit();
    PadCommands *commands = new PadCommands;
    commands->moveToThread(&worker);
    QObject::connect(&worker, SIGNAL(finished()), commands, SLOT(deleteLater()));
    worker.start();

    PadView view(commands);
    view.showFullScreen();
    view.setFocus();

    int rc = app.exec();
#ifdef PADTEST_BTTRIAL
    trial.restore();
#endif
    worker.quit();
    worker.wait();
    return rc;
}
