// Diagnostic build only. Run on the GUI thread before starting Bluetooth work.
#include <QMessageBox>
#include <QTimerEvent>
#include <centralrepository.h>

class BluetoothTrial : public QObject {
    const QString marker;
    int timer;
    bool pending;

    // Refuse to overwrite an unexpected mode, even during recovery.
    static void changeL(TInt from, TInt to)
    {
        CRepository *repo = CRepository::NewLC(TUid::Uid(0x10204dac));
        User::LeaveIfError(repo->StartTransaction(CRepository::EConcurrentReadWriteTransaction));
        repo->CleanupCancelTransactionPushL();
        TInt value = -1;
        User::LeaveIfError(repo->Get(5, value));
        if (value == from)
            User::LeaveIfError(repo->Set(5, to));
        else if (to != 2 || value != 2)
            User::Leave(KErrInUse);
        TUint32 info = 0;
        TInt result = repo->CommitTransaction(info);
        CleanupStack::Pop(); // transaction ended
        User::LeaveIfError(result);
        User::LeaveIfError(repo->Get(5, value));
        if (value != to) User::Leave(KErrGeneral);
        CleanupStack::PopAndDestroy(repo);
    }

    void timerEvent(QTimerEvent *event)
    {
        if (event->timerId() == timer) restore();
    }

public:
    BluetoothTrial() : marker("C:/private/e1a57040/bt-mode-2.pending"),
                       timer(0), pending(false) {}

    void begin()
    {
        if (QFile::exists(marker)) {
            pending = true;
            restore();
            return;
        }
        if (QMessageBox::question(0, "Pad Test",
            "Try Bluetooth mode 1 for 90 seconds? This changes a system setting and may interrupt audio and keyboards. "
            "Exit to restore mode 2. If interrupted, reopen this version for recovery.",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;

        // Verify the starting mode before recording ownership of a change.
        TInt initial = -1;
        TRAPD(readError,
            CRepository *repo = CRepository::NewLC(TUid::Uid(0x10204dac));
            User::LeaveIfError(repo->Get(5, initial));
            CleanupStack::PopAndDestroy(repo);
        );
        QFile file(marker);
        if (readError || initial != 2 || !QDir().mkpath("C:/private/e1a57040") ||
            !file.open(QIODevice::WriteOnly) || file.write("2") != 1 || !file.flush()) {
            QMessageBox::warning(0, "Pad Test", "Cannot confirm mode 2 or save recovery marker. Test skipped.");
            return;
        }
        file.close();
        pending = true;
        timer = startTimer(90000);
        if (!timer) { restore(); return; }
        TRAPD(err, changeL(2, 1));
        if (err) {
            restore();
            QMessageBox::warning(0, "Pad Test", QString("Mode 1 test failed (%1).").arg(err));
        }
    }

    void restore()
    {
        if (!pending) return;
        if (timer) { killTimer(timer); timer = 0; }
        TRAPD(err, changeL(1, 2));
        if (err) {
            QMessageBox::critical(0, "Pad Test", QString("Cannot verify mode 2 (%1). Reopen this build to retry recovery.").arg(err));
            return;
        }
        pending = false;
        if (!QFile::remove(marker))
            QMessageBox::warning(0, "Pad Test", "Mode 2 verified. Recovery marker remains.");
        QMessageBox::information(0, "Pad Test", "Mode 2 verified. Exit and cycle Bluetooth off and on to reload services.");
    }
};
