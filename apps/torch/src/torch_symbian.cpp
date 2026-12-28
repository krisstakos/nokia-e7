#include "torch.h"

#include <QBasicTimer>
#include <QTimerEvent>
#include <ecam.h>
#include <ecamadvsettings.h>

namespace {

const int CameraReleaseDelayMs = 600;
const int CameraIdleHoldMs = 1500;
const int CameraStartupTimeoutMs = 8000;
const int FlashTimeoutMs = 2000;
const int FlashOffTimeoutMs = 350;
const int CameraStartupRetries = 3;

class SymbianTorch : public QObject, public TorchBackend, private MCameraObserver2
{
public:
    explicit SymbianTorch(Torch *torch)
        : m_torch(torch), m_camera(0), m_settings(0), m_stage(Idle),
          m_requested(false), m_reserved(false), m_powered(false), m_capturing(false),
          m_retries(0), m_failureStage(Idle), m_error(KErrNone)
    {
    }

    ~SymbianTorch() { closeCamera(); }

    void switchOn()
    {
        m_requested = true;
        m_retries = CameraStartupRetries;
        if (m_stage == Idle)
            reserveCamera();
        else if (m_stage == WarmOff)
            setFlash(true);
    }

    void switchOff()
    {
        m_requested = false;
        if (m_stage == Lit)
            setFlash(false);
    }

private:
    enum Stage {
        Idle, CoolingDown, Opening, Reserving, Powering, Preparing, StartingVideo,
        EnablingFlash, DisablingFlash, Lit, WarmOff, Cancelled, Failed
    };

    void reserveCamera()
    {
        m_stage = Opening;
        TRAPD(error, m_camera = CCamera::New2L(*this, 0, 0));
        if (error != KErrNone) {
            fail(error);
            return;
        }
        m_stage = Reserving;
        m_timer.start(CameraStartupTimeoutMs, this);
        m_camera->Reserve();
    }

    void releaseCamera(int delay = CameraReleaseDelayMs)
    {
        closeCamera();
        m_stage = CoolingDown;
        m_timer.start(delay, this);
    }

    void closeCamera()
    {
        m_timer.stop();
        m_stage = Idle;
        if (m_capturing)
            m_camera->StopVideoCapture();
        delete m_settings;
        m_settings = 0;
        if (m_powered)
            m_camera->PowerOff();
        if (m_reserved)
            m_camera->Release();
        delete m_camera;
        m_camera = 0;
        m_capturing = false;
        m_powered = false;
        m_reserved = false;
    }

    void HandleEvent(const TECAMEvent &event)
    {
        if (m_stage == Idle || m_stage == CoolingDown || m_stage == Cancelled || m_stage == Failed)
            return;
        const TUid type = event.iEventType;
        const TInt error = event.iErrorCode;
        if (type == KUidECamEventCameraNoLongerReserved) {
            m_reserved = m_powered = m_capturing = false;
            fail(KErrInUse);
        } else if (m_stage == Reserving && (type == KUidECamEventReserveComplete ||
                                            type == KUidECamEventNewReserveComplete)) {
            m_reserved = error == KErrNone;
            if (!m_requested) {
                finishCancellation();
                return;
            }
            if (error != KErrNone) {
                fail(error);
                return;
            }
            m_stage = Powering;
            m_camera->PowerOn();
        } else if (m_stage == Powering && type == KUidECamEventPowerOnComplete) {
            m_powered = error == KErrNone;
            if (!m_requested) {
                finishCancellation();
                return;
            }
            if (error != KErrNone) {
                fail(error);
                return;
            }
            m_stage = Preparing;
            TRAPD(prepareError, prepareVideoL());
            if (prepareError != KErrNone) {
                fail(prepareError);
                return;
            }
            m_stage = StartingVideo;
            m_capturing = true;
            m_camera->StartVideoCapture();
        } else if ((m_stage == EnablingFlash || m_stage == DisablingFlash) &&
                   type == KUidECamEventCameraSettingFlashMode) {
            const bool enabled = m_stage == EnablingFlash;
            if (!enabled && (error != KErrNone || m_settings->FlashMode() != flashMode(false))) {
                // Closing the camera also clears the LED. A queued on request
                // can start again after the release settles.
                finishCancellation();
            } else if (error != KErrNone) {
                fail(error);
            } else if (m_settings->FlashMode() == flashMode(enabled)) {
                flashSettled(enabled);
            } else {
                fail(KErrNotSupported);
            }
        }
    }

    void prepareVideoL()
    {
        m_settings = CCamera::CCameraAdvancedSettings::NewL(*m_camera);
        TCameraInfo info;
        m_camera->CameraInfo(info);
        const TInt buffers = Min(2, info.iMaxBuffersSupported);

        // Choose a small, slow video stream. The camera buffers are released
        // immediately, with no viewfinder, recording, or file output.
        for (TUint32 bit = 1; bit; bit <<= 1) {
            if (!(info.iVideoFrameFormatsSupported & bit))
                continue;
            const CCamera::TFormat format = static_cast<CCamera::TFormat>(bit);
            for (TInt s = info.iNumVideoFrameSizesSupported - 1; s >= 0; --s) {
                TSize size(0, 0);
                m_camera->EnumerateVideoFrameSizes(size, s, format);
                if (size.iWidth <= 0 || size.iHeight <= 0)
                    continue;
                for (TInt r = info.iNumVideoFrameRatesSupported - 1; r >= 0; --r) {
                    TReal32 rate = 0;
                    m_camera->EnumerateVideoFrameRates(rate, r, format, s);
                    if (rate <= 0)
                        continue;
                    TRAPD(error, m_camera->PrepareVideoCaptureL(format, s, r, buffers, 1));
                    if (error == KErrNotSupported)
                        continue;
                    User::LeaveIfError(error);
                    return;
                }
            }
        }
        User::Leave(KErrNotSupported);
    }

    void VideoBufferReady(MCameraBuffer &buffer, TInt error)
    {
        if (error == KErrNone)
            buffer.Release();

        if (m_stage == StartingVideo) {
            if (error != KErrNone) {
                fail(error);
                return;
            }
            if (!(m_settings->SupportedFlashModes() & CCamera::EFlashVideoLight))
                fail(KErrNotSupported);
            else
                setFlash(m_requested);
        } else if ((m_stage == Lit || m_stage == WarmOff ||
                    m_stage == EnablingFlash || m_stage == DisablingFlash) &&
                   error != KErrNone && !m_camera->VideoCaptureActive()) {
            fail(error);
        }
    }

    void ViewFinderReady(MCameraBuffer &buffer, TInt error)
    {
        if (error == KErrNone)
            buffer.Release();
    }

    void ImageBufferReady(MCameraBuffer &buffer, TInt error)
    {
        if (error == KErrNone)
            buffer.Release();
    }

    CCamera::TFlash flashMode(bool enabled) const
    {
        return enabled ? CCamera::EFlashVideoLight : CCamera::EFlashNone;
    }

    void setFlash(bool enabled)
    {
        const CCamera::TFlash mode = flashMode(enabled);
        m_stage = enabled ? EnablingFlash : DisablingFlash;
        m_timer.start(enabled ? FlashTimeoutMs : FlashOffTimeoutMs, this);
        if (m_settings->FlashMode() == mode)
            flashSettled(enabled);
        else
            m_settings->SetFlashMode(mode);
    }

    void flashSettled(bool enabled)
    {
        if (enabled != m_requested) {
            setFlash(m_requested);
            return;
        }
        if (!enabled) {
            // Reuse the camera for a quick second tap after the LED is off.
            m_stage = WarmOff;
            m_timer.start(CameraIdleHoldMs, this);
            return;
        }
        m_timer.stop();
        m_stage = Lit;
        m_torch->backendLit(true);
    }

    void fail(TInt error)
    {
        m_failureStage = m_stage;
        m_stage = Failed;
        m_error = error;
        // ECam owns the callback stack. Release the camera after it returns.
        m_timer.start(0, this);
    }

    void finishCancellation()
    {
        m_stage = Cancelled;
        m_timer.start(0, this);
    }

    void timerEvent(QTimerEvent *event)
    {
        if (event->timerId() != m_timer.timerId())
            return;
        if (m_stage == CoolingDown) {
            m_timer.stop();
            m_stage = Idle;
            if (m_requested)
                reserveCamera();
            return;
        }
        if (m_stage == Cancelled || m_stage == WarmOff || m_stage == DisablingFlash) {
            releaseCamera();
            return;
        }
        const Stage stage = m_stage == Failed ? m_failureStage : m_stage;
        const TInt error = m_stage == Failed ? m_error : KErrTimedOut;
        if (m_requested && m_retries > 0 &&
            (error == KErrInUse || error == KErrServerBusy || error == KErrAlreadyExists ||
             error == KErrAccessDenied || error == KErrNotReady ||
             (error == KErrTimedOut && m_stage == Failed))) {
            releaseCamera(CameraReleaseDelayMs * (CameraStartupRetries - m_retries + 1));
            --m_retries;
            return;
        }
        releaseCamera();
        if (!m_requested)
            return;
        m_requested = false;
        const char *operation = "Camera video";
        switch (stage) {
        case Opening:       operation = "Open rear camera"; break;
        case Reserving:     operation = "Reserve rear camera"; break;
        case Powering:      operation = "Power on rear camera"; break;
        case Preparing:     operation = "Prepare camera video"; break;
        case StartingVideo: operation = "Start camera video"; break;
        case EnablingFlash: operation = "Enable rear video light"; break;
        case DisablingFlash: operation = "Disable rear video light"; break;
        default: break;
        }
        m_torch->backendFailed(QString("%1 failed (%2)").arg(operation).arg(error));
    }

    Torch *m_torch;
    CCamera *m_camera;
    CCamera::CCameraAdvancedSettings *m_settings;
    Stage m_stage;
    bool m_requested;
    bool m_reserved;
    bool m_powered;
    bool m_capturing;
    int m_retries;
    Stage m_failureStage;
    TInt m_error;
    QBasicTimer m_timer;
};

} // namespace

TorchBackend *TorchBackend::create(Torch *torch)
{
    return new SymbianTorch(torch);
}
