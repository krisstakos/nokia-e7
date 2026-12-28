#include "foregroundbrightness.h"

#include <centralrepository.h>
#include <eikenv.h>

namespace {
const TUid LightRepository = {0x10200c8c};
const TUint32 AmbientLightEnabled = 3;
_LIT(BrightnessMutex, "NokiaDev.LandscapeBrightness");
_LIT(StateDir, "C:\\Data\\NokiaDev\\");
_LIT(StateFile, "C:\\Data\\NokiaDev\\landscape-brightness.dat");
_LIT(TempFile, "C:\\Data\\NokiaDev\\landscape-brightness.tmp");

struct BrightnessState
{
    TUint64 owner;
    TInt previous;
};

TInt readState(RFs &files, BrightnessState &state)
{
    RFile source;
    TInt error = source.Open(files, StateFile, EFileRead);
    if (error == KErrNotFound)
        return KErrNone;
    if (error != KErrNone)
        return error;

    TPckgBuf<BrightnessState> data;
    error = source.Read(data);
    source.Close();
    if (error == KErrNone && data.Length() != sizeof(BrightnessState))
        return KErrCorrupt;
    if (error == KErrNone)
        state = data();
    return error;
}

TInt saveState(RFs &files, const BrightnessState &state)
{
    RFile target;
    TInt error = target.Replace(files, TempFile, EFileWrite);
    if (error != KErrNone)
        return error;

    TPckgBuf<BrightnessState> data(state);
    error = target.Write(data);
    if (error == KErrNone)
        error = target.Flush();
    target.Close();
    if (error == KErrNone)
        error = files.Replace(TempFile, StateFile);
    if (error != KErrNone)
        files.Delete(TempFile);
    return error;
}

bool exited(TUint64 owner)
{
    RProcess process;
    const TInt error = process.Open(TProcessId(owner));
    if (error != KErrNone)
        return error == KErrNotFound || error == KErrDied;
    const bool stopped = process.ExitType() != EExitPending;
    process.Close();
    return stopped;
}
}

ForegroundBrightness::ForegroundBrightness()
    : CActive(CActive::EPriorityStandard), m_group(m_ws), m_screen(0),
      m_repository(0), m_appGroup(0), m_started(false)
{
    m_release.setSingleShot(true);
    m_release.setInterval(150);
    connect(&m_release, SIGNAL(timeout()), this, SLOT(updateForFocus()));
    CActiveScheduler::Add(this);
    TRAPD(error, startL());
    if (error != KErrNone)
        qWarning("Could not monitor brightness: %d", error);
}

ForegroundBrightness::~ForegroundBrightness()
{
    Cancel();
    m_release.stop();
    if (m_started)
        update(false);
    m_group.Close();
    delete m_screen;
    m_ws.Close();
    delete m_repository;
    m_mutex.Close();
    m_files.Close();
}

void ForegroundBrightness::startL()
{
    CEikonEnv *env = CEikonEnv::Static();
    if (!env)
        User::Leave(KErrNotReady);
    m_appGroup = env->RootWin().Identifier();
    User::LeaveIfError(m_files.Connect());
    const TInt dirError = m_files.MkDirAll(StateDir);
    if (dirError != KErrAlreadyExists)
        User::LeaveIfError(dirError);

    TInt error = m_mutex.CreateGlobal(BrightnessMutex);
    if (error == KErrAlreadyExists)
        error = m_mutex.OpenGlobal(BrightnessMutex);
    User::LeaveIfError(error);
    m_repository = CRepository::NewL(LightRepository);
    User::LeaveIfError(m_ws.Connect());
    m_screen = new (ELeave) CWsScreenDevice(m_ws);
    User::LeaveIfError(m_screen->Construct(0));
    User::LeaveIfError(m_group.Construct(1, EFalse));
    m_group.SetOrdinalPosition(-1);
    User::LeaveIfError(m_group.EnableFocusChangeEvents());
    User::LeaveIfError(m_group.EnableScreenChangeEvents());

    m_started = true;
    requestEvent();
    updateForFocus();
}

bool ForegroundBrightness::eligible() const
{
    if (m_ws.GetFocusWindowGroup() != m_appGroup)
        return false;
    TPixelsAndRotation mode;
    m_screen->GetScreenModeSizeAndRotation(m_screen->CurrentScreenMode(), mode);
    return mode.iPixelSize.iWidth > mode.iPixelSize.iHeight;
}

void ForegroundBrightness::update(bool trackFocus)
{
    m_mutex.Wait();
    const bool foregroundLandscape = trackFocus && eligible();
    BrightnessState state = {0, 0};
    const TUint64 pid = RProcess().Id().Id();
    TInt current;
    TInt error = readState(m_files, state);
    if (error == KErrNone)
        error = m_repository->Get(AmbientLightEnabled, current);

    if (error == KErrNone && foregroundLandscape && (current != 0 || state.previous != 0)) {
        if (state.owner != pid || current != 0) {
            state.owner = pid;
            if (current != 0)
                state.previous = current;
            error = saveState(m_files, state);
            if (error == KErrNone && current != 0)
                error = m_repository->Set(AmbientLightEnabled, 0);
        }
    } else if (error == KErrNone && !foregroundLandscape && state.owner
               && (state.owner == pid || exited(state.owner))) {
        if (current == 0 && state.previous != 0)
            error = m_repository->Set(AmbientLightEnabled, state.previous);
        if (error == KErrNone)
            error = m_files.Delete(StateFile);
    }

    m_mutex.Signal();
    if (error != KErrNone)
        qWarning("Could not change landscape brightness: %d", error);
}

void ForegroundBrightness::updateForFocus()
{
    update(true);
}

void ForegroundBrightness::requestEvent()
{
    m_ws.EventReady(&iStatus);
    SetActive();
}

void ForegroundBrightness::RunL()
{
    if (iStatus.Int() != KErrNone) {
        m_release.stop();
        update(false);
        return;
    }
    TWsEvent event;
    m_ws.GetEvent(event);
    requestEvent();
    if (event.Type() != EEventFocusGroupChanged && event.Type() != EEventScreenDeviceChanged)
        return;

    if (eligible()) {
        m_release.stop();
        update(true);
    } else {
        // Let the newly foregrounded app take ownership before restoring the setting.
        m_release.start();
    }
}

void ForegroundBrightness::DoCancel()
{
    m_ws.EventReadyCancel();
}
