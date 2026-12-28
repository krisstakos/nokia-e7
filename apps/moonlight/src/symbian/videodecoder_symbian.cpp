// DevVideo hardware decoding on Symbian^3/Anna/Belle (see videodecoder.h).
#include <QStringList>
#include "../videodecoder.h"

#include <QDebug>
#include <QMetaObject>
#include <QMutexLocker>
#include <QWidget>

#include <coecntrl.h>
#include <w32std.h>
#include <mmf/devvideo/devvideoplay.h>
#include <mmf/devvideo/devvideobase.h>
#include <mmf/common/mmfvideo.h>
#include <graphics/surface.h>

// ---------------------------------------------------------------------------
// The NGA post-processor's surface custom interface. It is not in the public
// SDK; the UID and the method order come from the E7 firmware itself
// (ngapostprochwdevice.dll: its CustomInterface UID table and its
// "CNGAPostProcHwDevice::Mmvss*" trace strings).
// ---------------------------------------------------------------------------
const TUid KUidMMFVideoSurfaceSupport = { 0x1028340E };

class MMMFVideoSurfaceObserver
{
public:
    virtual void MmvsoSurfaceCreated() = 0;
    virtual void MmvsoSurfaceParametersChanged() = 0;
    virtual void MmvsoRemoveSurface() = 0;
};

class MMMFVideoSurfaceSupport
{
public:
    virtual void MmvssUseSurfaces() = 0;
    virtual void MmvssSetObserver(MMMFVideoSurfaceObserver &aObserver) = 0;
    virtual void MmvssGetSurfaceParametersL(TSurfaceId &aSurfaceId, TRect &aCropRect,
                                            TVideoAspectRatio &aPixelAspectRatio) = 0;
    virtual void MmvssSurfaceRemovedL(const TSurfaceId &aSurfaceId) = 0;
};

static QString q(const TDesC &d) { return QString::fromUtf16(d.Ptr(), d.Length()); }
static QString q8(const TDesC8 &d) { return QString::fromLatin1(reinterpret_cast<const char *>(d.Ptr()), d.Length()); }

class DevVideoBackend : public MMMFDevVideoPlayObserver, public MMMFVideoSurfaceObserver
{
public:
    DevVideoBackend(VideoDecoder *owner, QWidget *window)
        : iOwner(owner), iWindow(window), iDev(0), iDecoder(0), iPostProc(0), iSurface(0),
          iReady(EFalse), iWaitingBuffers(EFalse), iFrame(0), iFps(60)
    {
        iSurfaceId = TSurfaceId::CreateNullId();
    }

    virtual ~DevVideoBackend()
    {
        DetachSurface();
        if (iDev) {
            if (iReady)
                iDev->Stop();
            delete iDev;
        }
    }

    void Log(const QString &s)
    {
        qDebug("[devvideo] %s", qPrintable(s));
        iOwner->backendLog("[devvideo] " + s);
    }

    TInt SetupL(TInt aWidth, TInt aHeight, TInt aFps)
    {
        iFps = aFps;
        iDev = CMMFDevVideoPlay::NewL(*this);

        // ---- decoder: every H.264 decoder, hardware ones preferred --------
        RArray<TUid> decoders;
        CleanupClosePushL(decoders);
        TRAPD(err, iDev->FindDecodersL(_L8("video/h264"), 0, decoders, EFalse));
        Log(QString("FindDecodersL(video/h264): err %1, %2 found").arg(err).arg(decoders.Count()));
        if (decoders.Count() == 0)
            User::Leave(KErrNotFound);

        TUid chosen = KNullUid;
        HBufC8 *mime = 0;
        for (TInt i = 0; i < decoders.Count(); i++) {
            CVideoDecoderInfo *info = 0;
            TRAPD(e, info = iDev->VideoDecoderInfoLC(decoders[i]); CleanupStack::Pop(info));
            if (e != KErrNone || !info) {
                Log(QString("  decoder 0x%1: info error %2").arg(decoders[i].iUid, 0, 16).arg(e));
                continue;
            }
            TSize max = info->MaxPictureSize();
            Log(QString("  decoder 0x%1 \"%2\" by \"%3\" accel=%4 directDisplay=%5 max=%6x%7 maxBitrate=%8")
                    .arg(decoders[i].iUid, 0, 16).arg(q(info->Identifier())).arg(q(info->Manufacturer()))
                    .arg(info->Accelerated()).arg(info->SupportsDirectDisplay())
                    .arg(max.iWidth).arg(max.iHeight).arg(info->MaxBitrate()));
            const RPointerArray<CCompressedVideoFormat> &fmts = info->SupportedFormats();
            {   // one line: the profile-level-ids it accepts
                QStringList ids;
                for (TInt f = 0; f < fmts.Count(); f++) {
                    QString m = q8(fmts[f]->MimeType());
                    int p = m.indexOf("profile-level-id=");
                    ids << (p >= 0 ? m.mid(p + 17) : m);
                }
                Log("    formats: " + ids.join(" "));
            }

            TBool better = chosen == KNullUid || info->Accelerated();
            if (better) {
                chosen = decoders[i];
                // Highest profile-level-id the decoder lists, else plain video/h264.
                delete mime;
                mime = 0;
                TUint bestPli = 0;
                for (TInt f = 0; f < fmts.Count(); f++) {
                    QString m = q8(fmts[f]->MimeType()).toLower();
                    if (!m.startsWith("video/h264"))
                        continue;
                    int p = m.indexOf("profile-level-id=");
                    bool ok = false;
                    uint pli = p >= 0 ? m.mid(p + 17, 6).toUInt(&ok, 16) : 0;
                    if (!mime || (ok && pli > bestPli)) {
                        delete mime;
                        mime = fmts[f]->MimeType().AllocL();
                        bestPli = pli;
                    }
                }
            }
            delete info;
        }
        CleanupStack::PopAndDestroy(&decoders);
        if (!mime)
            mime = _L8("video/h264").AllocL();
        CleanupStack::PushL(mime);
        Log(QString("using decoder 0x%1, input format \"%2\"").arg(chosen.iUid, 0, 16).arg(q8(*mime)));
        iDecoder = iDev->SelectDecoderL(chosen);

        CCompressedVideoFormat *cfmt = CCompressedVideoFormat::NewL(*mime);
        CleanupStack::PushL(cfmt);
        iDev->SetInputFormatL(iDecoder, *cfmt, EDuCodedPicture, EDuElementaryStream, ETrue);
        CleanupStack::PopAndDestroy(cfmt);
        CleanupStack::PopAndDestroy(mime);

        // ---- post-processor: the NGA one puts frames on a GCE surface -----
        RArray<TUid> pps;
        CleanupClosePushL(pps);
        TRAP(err, iDev->GetPostProcessorListL(pps));
        Log(QString("post-processors: err %1, %2 found").arg(err).arg(pps.Count()));
        TUid ppUid = KNullUid;
        CPostProcessorInfo *ppInfo = 0;
        for (TInt i = 0; i < pps.Count(); i++) {
            CPostProcessorInfo *info = 0;
            TRAPD(e, info = iDev->PostProcessorInfoLC(pps[i]); CleanupStack::Pop(info));
            if (e != KErrNone || !info)
                continue;
            QString ident = q(info->Identifier());
            Log(QString("  postproc 0x%1 \"%2\" by \"%3\" accel=%4 directDisplay=%5")
                    .arg(pps[i].iUid, 0, 16).arg(ident).arg(q(info->Manufacturer()))
                    .arg(info->Accelerated()).arg(info->SupportsDirectDisplay()));
            if (ppUid == KNullUid && ident.contains("Post Processor", Qt::CaseInsensitive)) {
                ppUid = pps[i];
                ppInfo = info;
            } else {
                delete info;
            }
        }
        CleanupStack::PopAndDestroy(&pps);

        // Decoder output format, matched to what the post-processor takes.
        RArray<TUncompressedVideoFormat> outs;
        CleanupClosePushL(outs);
        TRAP(err, iDev->GetOutputFormatListL(iDecoder, outs));
        Log(QString("decoder output formats: err %1, %2").arg(err).arg(outs.Count()));
        {   // 390 entries on the E7, nearly all the same: log the distinct data formats
            QStringList kinds;
            for (TInt i = 0; i < outs.Count(); i++) {
                QString k = QString("0x%1").arg(TUint(outs[i].iDataFormat), 0, 16);
                if (!kinds.contains(k))
                    kinds << k;
            }
            Log("    distinct: " + kinds.join(" "));
        }
        TUncompressedVideoFormat common;
        TBool haveCommon = EFalse;
        if (ppInfo && outs.Count())
            haveCommon = CMMFDevVideoPlay::FindCommonFormat(outs.Array(), ppInfo->SupportedFormats().Array(), common);
        if (!haveCommon && outs.Count()) {
            common = outs[0];
            haveCommon = ETrue;
        }
        CleanupStack::PopAndDestroy(&outs);
        if (haveCommon) {
            TRAP(err, iDev->SetOutputFormatL(iDecoder, common));
            Log(QString("decoder SetOutputFormatL(0x%1): %2").arg(TUint(common.iDataFormat), 0, 16).arg(err));
        }

        if (ppUid != KNullUid) {
            iPostProc = iDev->SelectPostProcessorL(ppUid);
            if (haveCommon) {
                TRAP(err, iDev->SetInputFormatL(iPostProc, common));
                Log(QString("postproc SetInputFormatL: %1").arg(err));
            }
            iSurface = static_cast<MMMFVideoSurfaceSupport *>(
                iDev->CustomInterface(iPostProc, KUidMMFVideoSurfaceSupport));
            Log(QString("surface custom interface: %1").arg(iSurface ? "yes" : "NO"));
            if (iSurface) {
                iSurface->MmvssSetObserver(*this);
                iSurface->MmvssUseSurfaces();
            }
        }
        delete ppInfo;

        TRAP(err, iDev->SetVideoDestScreenL(ETrue));
        Log(QString("SetVideoDestScreenL: %1").arg(err));
        // Show frames as soon as they are decoded: no clock, no A/V sync.
        iDev->SynchronizeDecoding(EFalse);

        Log(QString("Initialize() for %1x%2@%3").arg(aWidth).arg(aHeight).arg(aFps));
        iDev->Initialize();
        return KErrNone;
    }

    // Feed one access unit. KErrNotReady = no free input buffer yet.
    TInt Write(const QByteArray &au)
    {
        if (!iReady)
            return KErrNotReady;
        TVideoInputBuffer *buf = 0;
        TRAPD(err, buf = iDev->GetBufferL(TUint(au.size())));
        if (err != KErrNone) {
            Log(QString("GetBufferL(%1): %2").arg(au.size()).arg(err));
            return err;
        }
        if (!buf) {
            iWaitingBuffers = ETrue;
            return KErrNotReady;
        }
        if (buf->iData.MaxLength() < au.size()) {
            Log(QString("input buffer too small: %1 < %2").arg(buf->iData.MaxLength()).arg(au.size()));
            return KErrOverflow;
        }
        buf->iData.Copy(reinterpret_cast<const TUint8 *>(au.constData()), au.size());
        TInt64 us = TInt64(iFrame++) * 1000000 / iFps;
        buf->iOptions = TVideoInputBuffer::EDecodingTimestamp | TVideoInputBuffer::EPresentationTimestamp;
        buf->iDecodingTimestamp = us;
        buf->iPresentationTimestamp = us;
        TRAP(err, iDev->WriteCodedDataL(buf));
        if (err != KErrNone)
            Log(QString("WriteCodedDataL: %1").arg(err));
        return err;
    }

    // ---- surfaces --------------------------------------------------------
    void AttachSurface()
    {
        if (!iSurface)
            return;
        TSurfaceId id;
        TRect crop;
        TVideoAspectRatio par;
        TRAPD(err, iSurface->MmvssGetSurfaceParametersL(id, crop, par));
        Log(QString("surface params: err %1 id %2:%3:%4:%5 crop %6x%7")
                .arg(err).arg(id.iInternal[0], 0, 16).arg(id.iInternal[1], 0, 16)
                .arg(id.iInternal[2], 0, 16).arg(id.iInternal[3], 0, 16)
                .arg(crop.Width()).arg(crop.Height()));
        if (err != KErrNone || id.IsNull())
            return;
        if (!iSurfaceId.IsNull() && iSurfaceId != id)
            DetachSurface();
        iSurfaceId = id;
        RWindow *win = Window();
        if (!win) {
            Log("no native window to put the surface on");
            return;
        }
        TInt r = win->SetBackgroundSurface(iSurfaceId);
        Log(QString("RWindow::SetBackgroundSurface: %1").arg(r));
        if (r == KErrNone)
            emit iOwner->surfaceShown(true);
    }

    void DetachSurface()
    {
        emit iOwner->surfaceShown(false);
        if (iSurfaceId.IsNull())
            return;
        if (RWindow *win = Window())
            win->RemoveBackgroundSurface(ETrue);
        if (iSurface)
            TRAP_IGNORE(iSurface->MmvssSurfaceRemovedL(iSurfaceId));
        iSurfaceId = TSurfaceId::CreateNullId();
    }

    RWindow *Window()
    {
        CCoeControl *c = iWindow ? reinterpret_cast<CCoeControl *>(iWindow->effectiveWinId()) : 0;
        return c ? static_cast<RWindow *>(c->DrawableWindow()) : 0;
    }

    // ---- MMMFVideoSurfaceObserver ----------------------------------------
    // Each event just re-reads the surface parameters, so a different
    // callback order in the firmware still ends up in the right state.
    void MmvsoSurfaceCreated() { Log("event: surface created"); AttachSurface(); }
    void MmvsoSurfaceParametersChanged() { Log("event: surface parameters changed"); AttachSurface(); }
    void MmvsoRemoveSurface() { Log("event: remove surface"); DetachSurface(); }

    // ---- MMMFDevVideoPlayObserver ----------------------------------------
    void MdvpoNewBuffers()
    {
        iWaitingBuffers = EFalse;
        QMetaObject::invokeMethod(iOwner, "pump", Qt::QueuedConnection);
    }
    void MdvpoReturnPicture(TVideoPicture *) {}
    void MdvpoSupplementalInformation(const TDesC8 &, const TTimeIntervalMicroSeconds &, const TPictureId &) {}
    void MdvpoPictureLoss() { Log("picture loss"); }
    void MdvpoPictureLoss(const TArray<TPictureId> &) { Log("picture loss (list)"); }
    void MdvpoSliceLoss(TUint, TUint, const TPictureId &) {}
    void MdvpoReferencePictureSelection(const TDesC8 &) {}
    void MdvpoTimedSnapshotComplete(TInt, TPictureData *, const TTimeIntervalMicroSeconds &, const TPictureId &) {}
    void MdvpoNewPictures()
    {
        // Only reached when frames come back to memory instead of a surface.
        TVideoPicture *pic = 0;
        for (;;) {
            TRAPD(err, pic = iDev->NextPictureL());
            if (err != KErrNone || !pic)
                break;
            if (!iLoggedMemoryOutput) {
                Log(QString("decoded picture returned to memory (format 0x%1, %2x%3): no surface path")
                        .arg(TUint(pic->iData.iDataFormat), 0, 16)
                        .arg(pic->iData.iDataSize.iWidth).arg(pic->iData.iDataSize.iHeight));
                iLoggedMemoryOutput = ETrue;
            }
            iDev->ReturnPicture(pic);
        }
    }
    void MdvpoFatalError(TInt aError)
    {
        Log(QString("FATAL error %1").arg(aError));
        iReady = EFalse;
        emit iOwner->fatal(QString("DevVideo fatal error %1").arg(aError));
    }
    void MdvpoInitComplete(TInt aError)
    {
        Log(QString("InitComplete: %1").arg(aError));
        if (aError != KErrNone) {
            emit iOwner->fatal(QString("DevVideo init failed: %1").arg(aError));
            return;
        }
        if (iSurface)
            AttachSurface();
        iDev->Start();
        iReady = ETrue;
        Log("started");
        QMetaObject::invokeMethod(iOwner, "pump", Qt::QueuedConnection);
    }
    void MdvpoStreamEnd() { Log("stream end"); }

    VideoDecoder *iOwner;
    QWidget *iWindow;
    CMMFDevVideoPlay *iDev;
    THwDeviceId iDecoder, iPostProc;
    MMMFVideoSurfaceSupport *iSurface;
    TSurfaceId iSurfaceId;
    TBool iReady, iWaitingBuffers;
    TBool iLoggedMemoryOutput;
    TInt iFrame, iFps;
};

// ===========================================================================

VideoDecoder::VideoDecoder(QWidget *videoWindow, QObject *parent)
    : QObject(parent), m_window(videoWindow), m_backend(0), m_needIdr(false), m_pumpPosted(false),
      m_framesIn(0), m_framesWritten(0), m_framesDropped(0)
{
}

VideoDecoder::~VideoDecoder()
{
    stop();
}

bool VideoDecoder::setup(int width, int height, int fps)
{
    stop();
    m_backend = new DevVideoBackend(this, m_window);
    m_backend->iLoggedMemoryOutput = EFalse;
    TRAPD(err, m_backend->SetupL(width, height, fps));
    if (err != KErrNone) {
        m_backend->Log(QString("setup failed: %1").arg(err));
        emit fatal(QString("hardware decoder setup failed (%1)").arg(err));
        delete m_backend;
        m_backend = 0;
        // The controller ends the stream when it gets fatal().
        return true;
    }
    return true;
}

void VideoDecoder::stop()
{
    delete m_backend;
    m_backend = 0;
    QMutexLocker l(&m_lock);
    m_queue.clear();
}

bool VideoDecoder::submit(const QByteArray &au, bool idr)
{
    QMutexLocker l(&m_lock);
    m_framesIn++;
    if (m_needIdr && !idr) {
        m_framesDropped++;
        return false;
    }
    if (idr) {
        m_needIdr = false;
    }
    if (m_queue.size() >= 3) {
        // The decoder fell behind: drop everything and restart from an IDR.
        m_framesDropped += m_queue.size() + 1;
        m_queue.clear();
        m_needIdr = true;
        return false;
    }
    m_queue.enqueue(au);
    if (!m_pumpPosted) {
        m_pumpPosted = true;
        QMetaObject::invokeMethod(this, "pump", Qt::QueuedConnection);
    }
    return true;
}

void VideoDecoder::pump()
{
    {
        QMutexLocker l(&m_lock);
        m_pumpPosted = false;
    }
    if (!m_backend) {
        QMutexLocker l(&m_lock);
        m_framesDropped += m_queue.size();
        m_queue.clear();
        return;
    }
    for (;;) {
        QByteArray au;
        {
            QMutexLocker l(&m_lock);
            if (m_queue.isEmpty())
                return;
            au = m_queue.head();
        }
        TInt err = m_backend->Write(au);
        if (err == KErrNotReady)
            return; // MdvpoNewBuffers / InitComplete will pump again
        QMutexLocker l(&m_lock);
        if (!m_queue.isEmpty())
            m_queue.dequeue();
        if (err == KErrNone)
            m_framesWritten++;
        else {
            m_framesDropped++;
            m_needIdr = true;
        }
    }
}
