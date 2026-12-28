#include <QApplication>
#include <QCloseEvent>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>
#include <QWidget>

#include <apgtask.h>
#include <centralrepository.h>
#include <eikenv.h>
#include <w32std.h>

namespace {
const TUid LightRepository = {0x10200c8c};
const TUint32 AmbientLightEnabled = 3;
const char SavedSetting[] = "previousAmbientLightSetting";
}

class BrightnessWindow : public QWidget, private CActive
{
    Q_OBJECT

public:
    BrightnessWindow()
        : CActive(CActive::EPriorityStandard), m_group(m_ws), m_screen(0),
          m_repository(0), m_status(new QLabel(this))
    {
        setWindowTitle(tr("Landscape Brightness"));
        m_status->setWordWrap(true);
        QPushButton *background = new QPushButton(tr("Run in background"), this);
        QPushButton *stop = new QPushButton(tr("Stop and restore"), this);
        QVBoxLayout *layout = new QVBoxLayout(this);
        layout->addWidget(m_status);
        layout->addWidget(background);
        layout->addWidget(stop);
        layout->addStretch();
        connect(background, SIGNAL(clicked()), this, SLOT(sendToBackground()));
        connect(stop, SIGNAL(clicked()), this, SLOT(close()));

        CActiveScheduler::Add(this);
        TRAPD(error, startL());
        if (error == KErrNone) {
            updateBrightness();
        } else {
            restore();
            background->setEnabled(false);
            showError(tr("Could not start"), error);
        }
    }

    ~BrightnessWindow()
    {
        Cancel();
        restore();
        delete m_repository;
        m_group.Close();
        delete m_screen;
        m_ws.Close();
    }

protected:
    void closeEvent(QCloseEvent *event)
    {
        const TInt error = restore();
        if (error != KErrNone) {
            showError(tr("Could not restore the light sensor"), error);
            event->ignore();
            return;
        }
        Cancel();
        event->accept();
    }

private slots:
    void sendToBackground()
    {
        CEikonEnv *env = CEikonEnv::Static();
        TApaTask task(env->WsSession());
        task.SetWgId(env->RootWin().Identifier());
        task.SendToBackground();
    }

private:
    void startL()
    {
        m_repository = CRepository::NewL(LightRepository);
        User::LeaveIfError(m_ws.Connect());
        m_screen = new (ELeave) CWsScreenDevice(m_ws);
        User::LeaveIfError(m_screen->Construct(0));
        User::LeaveIfError(m_group.Construct(1, EFalse));
        m_group.SetOrdinalPosition(-1);
        User::LeaveIfError(m_group.EnableScreenChangeEvents());
        requestEvent();
    }

    void requestEvent()
    {
        m_ws.EventReady(&iStatus);
        SetActive();
    }

    void RunL()
    {
        if (iStatus.Int() != KErrNone) {
            const TInt error = restore();
            if (error != KErrNone)
                showError(tr("Could not restore the light sensor"), error);
            else
                showError(tr("Screen monitoring stopped"), iStatus.Int());
            return;
        }
        TWsEvent event;
        m_ws.GetEvent(event);
        requestEvent();
        if (event.Type() == EEventScreenDeviceChanged)
            updateBrightness();
    }

    void DoCancel()
    {
        m_ws.EventReadyCancel();
    }

    void updateBrightness()
    {
        TPixelsAndRotation mode;
        m_screen->GetScreenModeSizeAndRotation(m_screen->CurrentScreenMode(), mode);
        const bool landscape = mode.iPixelSize.iWidth > mode.iPixelSize.iHeight;
        const TInt error = landscape ? disableSensor() : restore();
        if (error != KErrNone) {
            showError(tr("Could not update the light sensor"), error);
            return;
        }
        m_status->setText(landscape
            ? tr("Landscape. Automatic brightness is off.")
            : tr("Portrait. Your usual brightness setting is active."));
    }

    TInt disableSensor()
    {
        TInt current;
        const TInt error = m_repository->Get(AmbientLightEnabled, current);
        if (error != KErrNone || current == 0)
            return error;

        // Keep the original value across a forced close or restart.
        m_settings.setValue(SavedSetting, current);
        m_settings.sync();
        if (m_settings.status() != QSettings::NoError)
            return KErrWrite;
        return m_repository->Set(AmbientLightEnabled, 0);
    }

    TInt restore()
    {
        if (!m_settings.contains(SavedSetting))
            return KErrNone;
        if (!m_repository)
            return KErrNotReady;

        TInt current;
        TInt error = m_repository->Get(AmbientLightEnabled, current);
        if (error == KErrNone && current == 0)
            error = m_repository->Set(AmbientLightEnabled,
                                      m_settings.value(SavedSetting).toInt());
        if (error == KErrNone) {
            m_settings.remove(SavedSetting);
            m_settings.sync();
        }
        return error;
    }

    void showError(const QString &message, TInt error)
    {
        m_status->setText(tr("%1 (%2).").arg(message).arg(error));
    }

    RWsSession m_ws;
    RWindowGroup m_group;
    CWsScreenDevice *m_screen;
    CRepository *m_repository;
    QLabel *m_status;
    QSettings m_settings;
};

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setOrganizationName("NokiaDev");
    app.setApplicationName("Landscape Brightness");
    BrightnessWindow window;
    window.showMaximized();
    return app.exec();
}

#include "main.moc"
