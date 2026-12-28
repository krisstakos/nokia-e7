// Phone: the rear camera through native ECam.
//
// Qt Mobility's QCamera draws its viewfinder straight to the screen and can't
// hand us pixels, so we ask ECam directly for:
//  - viewfinder bitmaps (640x480-ish): what's drawn on screen;
//  - video frames, as large as the phone gives (up to 1280x960): only their
//    Y (brightness) plane is kept, and decoded. More pixels per QR module
//    means the phone can be held further away, where the E7's fixed-focus
//    lens is sharp;
//  - a still photo on request: the E7's "full focus" (EDoF) processing makes
//    stills sharper up close than the viewfinder;
//  - the LED as a video light, for dim rooms.
// Every extra is optional: when the phone refuses one, the scanner falls back
// to decoding the viewfinder bitmaps.
#include "camerabackend.h"
#include "decoder.h"
#include "safety.h"

#include <QBasicTimer>
#include <QTime>
#include <QTimerEvent>
#include <QPixmap>
#include <QBuffer>
#include <QImageReader>
#include <QList>
#include <QPair>
#include <QtAlgorithms>
#include <ecam.h>
#include <ecamadvsettings.h>
#include <fbs.h>

namespace {

const int StartTimeoutMs = 8000;
const int SnapTimeoutMs = 8000;
const int MaxScanWidth = 1280, MaxScanHeight = 960;
const int MaxPhotoPixels = 3200000;   // ~2048x1536: enough, and quick to decode

struct FormatName { CCamera::TFormat format; const char *name; };
// Video formats we can take the Y plane from, best first.
const FormatName VideoFormats[] = {
    { CCamera::EFormatYUV420Planar, "YUV420P" },
    { CCamera::EFormatYUV420SemiPlanar, "YUV420SP" },
    { CCamera::EFormatYUV422, "UYVY" },
    { CCamera::EFormatYUV422Reversed, "YUV422R" },
    { CCamera::EFormatYUV222ReversedV2, "YUYV" },
    { CCamera::EFormatYUV420Interleaved, "YUV420I" },
    { CCamera::EFormatFbsBitmapColor16MU, "16MU" },
    { CCamera::EFormatFbsBitmapColor64K, "64K" },
    { CCamera::EFormatFbsBitmapColor16M, "16M" },
};
const FormatName PhotoFormats[] = {
    { CCamera::EFormatFbsBitmapColor16MU, "16MU" },
    { CCamera::EFormatExif, "Exif" },
    { CCamera::EFormatJpeg, "JPEG" },
    { CCamera::EFormatFbsBitmapColor16M, "16M" },
    { CCamera::EFormatFbsBitmapColor64K, "64K" },
};

bool isBitmapFormat(CCamera::TFormat f)
{
    return f == CCamera::EFormatFbsBitmapColor16MU || f == CCamera::EFormatFbsBitmapColor64K ||
           f == CCamera::EFormatFbsBitmapColor16M || f == CCamera::EFormatFbsBitmapColor4K;
}

QImage greyImage(int w, int h)
{
    QImage img(w, h, QImage::Format_Indexed8);
    QVector<QRgb> ramp(256);
    for (int i = 0; i < 256; ++i) ramp[i] = qRgb(i, i, i);
    img.setColorTable(ramp);
    return img;
}

// Grey copy of any image (photos: 4x less memory than RGB32).
QImage toGreyImage(const QImage &src)
{
    if (src.format() == QImage::Format_Indexed8) return src;
    const QImage rgb = src.format() == QImage::Format_RGB32 ? src : src.convertToFormat(QImage::Format_RGB32);
    QImage g = greyImage(rgb.width(), rgb.height());
    for (int y = 0; y < rgb.height(); ++y) {
        const QRgb *s = (const QRgb *)rgb.constScanLine(y);
        uchar *d = g.scanLine(y);
        for (int x = 0; x < rgb.width(); ++x)
            d[x] = (uchar)((qRed(s[x]) * 77 + qGreen(s[x]) * 150 + qBlue(s[x]) * 29) >> 8);
    }
    return g;
}

class SymbianCamera : public CameraBackend, private MCameraObserver2
{
public:
    explicit SymbianCamera(QObject *parent)
        : CameraBackend(parent), m_camera(0), m_settings(0), m_stage(Idle), m_reserved(false), m_powered(false),
          m_viewfinder(false), m_maxZoom(0), m_zoom(0),
          m_videoTried(false), m_videoOk(false), m_videoOn(false), m_videoFrames(0), m_videoDecoded(0), m_copyMs(0), m_copyCount(0), m_videoBuffers(1), m_vfLogged(false),
          m_videoFormat(CCamera::EFormatYUV420Planar), m_videoName(0),
          m_photoPrepared(false), m_photoFormat(CCamera::EFormatJpeg), m_photoName(0), m_snapping(false),
          m_lightOk(false), m_light(false)
    {
    }
    ~SymbianCamera() { close(); }

    void start()
    {
        if (m_stage != Idle) return;
        m_stage = Reserving;
        qrLog("camera: open");
        TRAPD(err, m_camera = CCamera::New2L(*this, 0, 0));
        if (err != KErrNone) { m_camera = 0; fail(QString("Can't open the camera (%1)").arg(err)); return; }
        m_timer.start(StartTimeoutMs, this);
        m_camera->Reserve();
    }

    void stop() { close(); }

    int zoomLevels() const { return m_maxZoom > 0 ? 3 : 1; }

    void setZoomLevel(int level)
    {
        m_zoom = level;
        if (!m_camera || !m_viewfinder || m_maxZoom <= 0) return;
        const TInt factor = m_maxZoom * qBound(0, level, 2) / 2;
        TRAP_IGNORE(m_camera->SetDigitalZoomFactorL(factor));
    }

    bool hasLight() const { return m_lightOk && m_videoOn; }
    void setLight(bool on)
    {
        m_light = on;
        applyLight();
    }

    bool decodeStream() const { return m_videoOn && m_videoFrames > 0; }

    QString info() const
    {
        QString s;
        if (m_vfSize.iWidth > 0) s = QString("view %1x%2").arg(m_vfSize.iWidth).arg(m_vfSize.iHeight);
        if (m_videoOk)
            s += QString(" · video %1x%2 %3%4").arg(m_videoSize.iWidth).arg(m_videoSize.iHeight)
                     .arg(m_videoName).arg(m_videoFrames > 0 ? "" : " (waiting)");
        else if (m_videoTried)
            s += QString(" · video n/a (%1)").arg(m_videoError);
        if (m_photoPrepared)
            s += QString(" · photo %1x%2 %3").arg(m_photoSize.iWidth).arg(m_photoSize.iHeight).arg(m_photoName);
        return s;
    }

    void snap()
    {
        if (m_stage != Running || m_snapping) { emit failed("The camera isn't ready"); return; }
        if (guardDisabled("photo")) { emit failed("Photos are off (they crashed before)"); return; }
        m_snapping = true;
        guardBegin("photo");
        stopVideo();
        if (!m_photoPrepared) {
            TRAPD(err, preparePhotoL());
            if (err != KErrNone) {
                m_snapping = false;
                qrLog(QString("photo: prepare failed %1").arg(err));
                guardEnd("photo");
                startVideo();
                emit failed(QString("Photos not supported (%1)").arg(err));
                return;
            }
            emit infoChanged();
        }
        qrLog(QString("photo: capture %1x%2 %3").arg(m_photoSize.iWidth).arg(m_photoSize.iHeight).arg(m_photoName));
        m_snapTimer.start(SnapTimeoutMs, this);
        m_camera->CaptureImage();
    }

protected:
    void timerEvent(QTimerEvent *e)
    {
        if (e->timerId() == m_snapTimer.timerId()) {
            m_snapTimer.stop();
            if (!m_snapping) return;
            m_snapping = false;
            if (m_camera) m_camera->CancelCaptureImage();
            qrLog("photo: timed out");
            guardEnd("photo");
            startVideo();
            emit failed("The photo took too long");
            return;
        }
        if (e->timerId() != m_timer.timerId()) return;
        m_timer.stop();
        if (m_stage == Failed) {   // deferred: ECam owns the callback stack
            close();
            emit failed(m_message);
        } else if (m_stage != Running && m_stage != Idle) {
            close();
            emit failed("The camera didn't start. Is another app using it?");
        }
    }

private:
    enum Stage { Idle, Reserving, Powering, Running, Failed };

    void close()
    {
        m_timer.stop();
        m_snapTimer.stop();
        if (m_camera) {
            if (m_snapping) m_camera->CancelCaptureImage();
            if (m_videoOn) {
                if (m_settings && m_light) m_settings->SetFlashMode(CCamera::EFlashNone);
                m_camera->StopVideoCapture();
            }
            if (m_viewfinder) m_camera->StopViewFinder();
            delete m_settings;
            if (m_powered) m_camera->PowerOff();
            if (m_reserved) m_camera->Release();
            delete m_camera;
        }
        m_camera = 0;
        m_settings = 0;
        m_viewfinder = m_powered = m_reserved = m_videoOn = m_snapping = false;
        m_photoPrepared = false;
        m_videoFrames = 0;
        m_stage = Idle;
    }

    void fail(const QString &message)
    {
        m_stage = Failed;
        m_message = message;
        m_timer.start(0, this);
    }

    // ---- video: the decode stream ----

    // (format, size) pairs to try: the biggest size within our limit first,
    // across all formats; for equal sizes the better format first.
    void videoCandidatesL(const TCameraInfo &info, QList<QPair<int, int> > *out)   // (format idx, size idx)
    {
        QList<QPair<qint64, QPair<int, int> > > all;   // (sort key, (format, size))
        const int nFormats = sizeof(VideoFormats) / sizeof(VideoFormats[0]);
        for (int f = 0; f < nFormats; ++f) {
            const CCamera::TFormat fmt = VideoFormats[f].format;
            if (!(info.iVideoFrameFormatsSupported & fmt)) continue;
            QString sizes;
            for (TInt s = 0; s < info.iNumVideoFrameSizesSupported; ++s) {
                TSize sz(0, 0);
                m_camera->EnumerateVideoFrameSizes(sz, s, fmt);
                sizes += QString(" %1x%2").arg(sz.iWidth).arg(sz.iHeight);
                if (sz.iWidth <= 0 || sz.iHeight <= 0) continue;
                if (sz.iWidth > MaxScanWidth || sz.iHeight > MaxScanHeight) continue;
                const qint64 key = -(qint64)sz.iWidth * sz.iHeight * 64 + f;
                all << qMakePair(key, qMakePair(f, (int)s));
            }
            qrLog(QString("video: %1 sizes:%2").arg(VideoFormats[f].name).arg(sizes));
        }
        qSort(all);
        for (int i = 0; i < all.size(); ++i) out->append(all.at(i).second);
    }

    void prepareVideoL()
    {
        TCameraInfo info;
        m_camera->CameraInfo(info);
        m_videoBuffers = qBound(1, (int)info.iMaxBuffersSupported, 2);
        qrLog(QString("video: formats %1, %2 sizes, %3 rates, max buffers %4")
                  .arg(info.iVideoFrameFormatsSupported, 0, 16).arg(info.iNumVideoFrameSizesSupported)
                  .arg(info.iNumVideoFrameRatesSupported).arg(info.iMaxBuffersSupported));
        QList<QPair<int, int> > cands;
        videoCandidatesL(info, &cands);
        if (cands.isEmpty()) User::Leave(KErrNotSupported);
        TInt lastErr = KErrNotSupported;
        for (int i = 0; i < cands.size(); ++i) {
            const CCamera::TFormat fmt = VideoFormats[cands.at(i).first].format;
            const TInt sizeIndex = cands.at(i).second;
            TSize sz(0, 0);
            m_camera->EnumerateVideoFrameSizes(sz, sizeIndex, fmt);
            // Not smaller than the preview (equal still helps: grey comes for free).
            if (sz.iWidth * sz.iHeight < m_vfSize.iWidth * m_vfSize.iHeight) continue;
            // highest frame rate for it
            TInt rateIndex = -1;
            TReal32 best = 0;
            for (TInt r = 0; r < info.iNumVideoFrameRatesSupported; ++r) {
                TReal32 rate = 0;
                m_camera->EnumerateVideoFrameRates(rate, r, fmt, sizeIndex);
                if (rate > best) { best = rate; rateIndex = r; }
            }
            if (rateIndex < 0) continue;
            qrLog(QString("video: try %1x%2 %3 at %4 fps").arg(sz.iWidth).arg(sz.iHeight)
                      .arg(VideoFormats[cands.at(i).first].name).arg(best));
            TRAPD(err, m_camera->PrepareVideoCaptureL(fmt, sizeIndex, rateIndex, m_videoBuffers, 1));
            if (err == KErrNone) {
                m_videoFormat = fmt;
                m_videoName = VideoFormats[cands.at(i).first].name;
                m_videoSize = sz;
                m_videoSizeIndex = sizeIndex;
                m_videoRateIndex = rateIndex;
                return;
            }
            lastErr = err;
        }
        User::Leave(lastErr);
    }

    void startVideo()
    {
        if (!m_camera || m_stage != Running) return;
        if (!m_videoTried) {
            m_videoTried = true;
            if (guardDisabled("video")) {
                m_videoOk = false;
                m_videoError = "crashed before";
                qrLog("video: off");
                emit infoChanged();
                return;
            }
            // Cleared after some frames went through the decoder (VideoBufferReady).
            guardBegin("video");
            TRAPD(err, prepareVideoL());
            m_videoOk = err == KErrNone;
            if (!m_videoOk) {
                m_videoError = QString::number(err);
                qrLog(QString("video: not available (%1)").arg(err));
                guardEnd("video");
            } else {
                qrLog(QString("video: prepared %1x%2 %3, %4 buffers").arg(m_videoSize.iWidth)
                          .arg(m_videoSize.iHeight).arg(m_videoName).arg(m_videoBuffers));
            }
            emit infoChanged();
        } else if (m_videoOk) {
            // After a photo the video setup may be gone: set it up again.
            TRAPD(err, m_camera->PrepareVideoCaptureL(m_videoFormat, m_videoSizeIndex, m_videoRateIndex, m_videoBuffers, 1));
            if (err != KErrNone) { m_videoOk = false; m_videoError = QString::number(err); emit infoChanged(); }
        }
        if (!m_videoOk) return;
        m_videoFrames = 0;
        m_videoOn = true;
        m_camera->StartVideoCapture();
        applyLight();
    }

    void stopVideo()
    {
        if (!m_videoOn) return;
        if (m_settings && m_light) m_settings->SetFlashMode(CCamera::EFlashNone);
        m_camera->StopVideoCapture();
        m_videoOn = false;
        m_videoFrames = 0;
    }

    void applyLight()
    {
        if (!m_settings || !m_lightOk || !m_videoOn) return;
        if (m_light) guardBegin("light");
        m_settings->SetFlashMode(m_light ? CCamera::EFlashVideoLight : CCamera::EFlashNone);
        if (m_light) guardEnd("light");
    }

    static int lastFrameBytes(MCameraBuffer &buffer)
    {
        TDesC8 *d = 0;
        TRAPD(err, d = buffer.DataL(0));
        return err == KErrNone && d ? d->Length() : -1;
    }

    // Y plane of a video frame, as a grey image.
    QImage lumaFrame(MCameraBuffer &buffer)
    {
        const int w = m_videoSize.iWidth, h = m_videoSize.iHeight;
        if (isBitmapFormat(m_videoFormat)) {
            CFbsBitmap *bmp = 0;
            TRAPD(err, bmp = &buffer.BitmapL(0));
            return err == KErrNone && bmp ? toGreyImage(copyBitmap(*bmp)) : QImage();
        }
        TDesC8 *data = 0;
        TRAPD(err, data = buffer.DataL(0));
        if (err != KErrNone || !data) return QImage();
        const uchar *p = data->Ptr();
        const int len = data->Length();
        QImage g = greyImage(w, h);
        switch (m_videoFormat) {
        case CCamera::EFormatYUV420Planar:
        case CCamera::EFormatYUV420SemiPlanar:
            if (len < w * h) return QImage();
            for (int y = 0; y < h; ++y) memcpy(g.scanLine(y), p + y * w, w);
            break;
        case CCamera::EFormatYUV422:            // U Y0 V Y1
        case CCamera::EFormatYUV222ReversedV2:  // Y0 U Y1 V
        case CCamera::EFormatYUV422Reversed: {  // Y1 V Y0 U
            if (len < w * h * 2) return QImage();
            for (int y = 0; y < h; ++y) {
                const uchar *s = p + y * w * 2;
                uchar *d = g.scanLine(y);
                if (m_videoFormat == CCamera::EFormatYUV422)
                    for (int x = 0; x < w; ++x) d[x] = s[2 * x + 1];
                else if (m_videoFormat == CCamera::EFormatYUV222ReversedV2)
                    for (int x = 0; x < w; ++x) d[x] = s[2 * x];
                else
                    for (int x = 0; x + 1 < w; x += 2) { d[x] = s[2 * x + 2]; d[x + 1] = s[2 * x]; }
            }
            break;
        }
        case CCamera::EFormatYUV420Interleaved: {   // per 2x2 block: Y00 Y01 Y10 Y11 U V
            if (len < w * h * 3 / 2) return QImage();
            for (int by = 0; by < h / 2; ++by) {
                uchar *d0 = g.scanLine(2 * by), *d1 = g.scanLine(2 * by + 1);
                const uchar *s = p + by * (w / 2) * 6;
                for (int bx = 0; bx < w / 2; ++bx, s += 6) {
                    d0[2 * bx] = s[0]; d0[2 * bx + 1] = s[1];
                    d1[2 * bx] = s[2]; d1[2 * bx + 1] = s[3];
                }
            }
            break;
        }
        default:
            return QImage();
        }
        return g;
    }

    void VideoBufferReady(MCameraBuffer &buffer, TInt error)
    {
        if (error != KErrNone) {
            // The video stream failed: stop it, and decode the viewfinder.
            if (m_videoOn && m_videoFrames == 0 && m_camera) {
                qrLog(QString("video: stream failed (%1)").arg(error));
                guardEnd("video");
                m_camera->StopVideoCapture();
                m_videoOn = false;
                m_videoOk = false;
                m_videoError = QString::number(error);
                emit infoChanged();
            }
            return;
        }
        // Copy only when the decoder can take it: a frame is ~1 MB.
        QImage grey;
        if (m_videoOn && !m_snapping && (!m_decoder || m_decoder->isIdle()))
            grey = lumaFrame(buffer);
        const int firstBytes = m_videoFrames == 0 ? lastFrameBytes(buffer) : 0;
        buffer.Release();
        if (!m_videoOn) return;
        if (m_videoFrames++ == 0) {
            qrLog(QString("video: first frame, %1 bytes, grey %2x%3").arg(firstBytes).arg(grey.width()).arg(grey.height()));
            emit infoChanged();
        }
        if (!grey.isNull()) {
            if (++m_videoDecoded == 10) guardEnd("video");   // frames reached the decoder: video works
            emit decodeFrame(grey);
        }
    }

    // ---- still photo ----

    void preparePhotoL()
    {
        TCameraInfo info;
        m_camera->CameraInfo(info);
        for (unsigned f = 0; f < sizeof(PhotoFormats) / sizeof(PhotoFormats[0]); ++f) {
            const CCamera::TFormat fmt = PhotoFormats[f].format;
            if (!(info.iImageFormatsSupported & fmt)) continue;
            // the biggest size within our limit; else the smallest there is
            TInt best = -1, bestArea = 0, smallest = -1, smallestArea = 0;
            for (TInt s = 0; s < info.iNumImageSizesSupported; ++s) {
                TSize sz(0, 0);
                m_camera->EnumerateCaptureSizes(sz, s, fmt);
                const TInt area = sz.iWidth * sz.iHeight;
                if (area <= 0) continue;
                if (area <= MaxPhotoPixels && area > bestArea) { best = s; bestArea = area; }
                if (smallest < 0 || area < smallestArea) { smallest = s; smallestArea = area; }
            }
            const TInt idx = best >= 0 ? best : smallest;
            if (idx < 0) continue;
            TRAPD(err, m_camera->PrepareImageCaptureL(fmt, idx));
            if (err != KErrNone) continue;
            m_photoFormat = fmt;
            m_photoName = PhotoFormats[f].name;
            m_camera->EnumerateCaptureSizes(m_photoSize, idx, fmt);
            m_photoPrepared = true;
            return;
        }
        User::Leave(KErrNotSupported);
    }

    QImage photoImage(MCameraBuffer &buffer)
    {
        if (isBitmapFormat(m_photoFormat)) {
            CFbsBitmap *bmp = 0;
            TRAPD(err, bmp = &buffer.BitmapL(0));
            return err == KErrNone && bmp ? toGreyImage(copyBitmap(*bmp)) : QImage();
        }
        TDesC8 *data = 0;
        TRAPD(err, data = buffer.DataL(0));
        if (err != KErrNone || !data) return QImage();
        QByteArray bytes = QByteArray::fromRawData((const char *)data->Ptr(), data->Length());
        QBuffer io(&bytes);
        io.open(QIODevice::ReadOnly);
        QImageReader reader(&io);
        QSize sz = reader.size();
        if (sz.isValid() && sz.width() * sz.height() > MaxPhotoPixels) {   // JPEG decodes smaller for free
            while (sz.width() * sz.height() > MaxPhotoPixels) sz /= 2;
            reader.setScaledSize(sz);
        }
        return toGreyImage(reader.read());
    }

    void ImageBufferReady(MCameraBuffer &buffer, TInt error)
    {
        m_snapTimer.stop();
        if (!m_snapping) { if (error == KErrNone) buffer.Release(); return; }
        m_snapping = false;
        QImage grey;
        if (error == KErrNone) {
            grey = photoImage(buffer);
            buffer.Release();
        }
        qrLog(QString("photo: done (%1) %2x%3").arg(error).arg(grey.width()).arg(grey.height()));
        guardEnd("photo");
        startVideo();
        if (grey.isNull()) emit failed(QString("The photo failed (%1)").arg(error));
        else emit still(grey);
    }

    // ---- viewfinder: the preview ----

    static QImage copyBitmap(CFbsBitmap &bmp)
    {
        const TSize s = bmp.SizeInPixels();
        const TDisplayMode mode = bmp.DisplayMode();
        QImage::Format fmt = QImage::Format_Invalid;
        if (mode == EColor16MU || mode == EColor16MA || mode == EColor16MAP) fmt = QImage::Format_RGB32;
        else if (mode == EColor64K) fmt = QImage::Format_RGB16;
        if (fmt == QImage::Format_Invalid)   // anything else: let Qt convert it
            return QPixmap::fromSymbianCFbsBitmap(&bmp).toImage();
        const int stride = CFbsBitmap::ScanLineLength(s.iWidth, mode);
        QImage img(s.iWidth, s.iHeight, fmt);
        bmp.LockHeap();
        const uchar *src = (const uchar *)bmp.DataAddress();
        if (fmt == QImage::Format_RGB32) {
            // The camera leaves the 4th byte undefined; the GPU path may read
            // it as alpha (flicker, see-through patches). Make it opaque.
            for (int y = 0; y < s.iHeight; ++y) {
                const quint32 *sp = (const quint32 *)(src + y * stride);
                quint32 *dp = (quint32 *)img.scanLine(y);
                for (int x = 0; x < s.iWidth; ++x) dp[x] = sp[x] | 0xFF000000u;
            }
        } else {
            const int bytes = qMin(stride, img.bytesPerLine());
            for (int y = 0; y < s.iHeight; ++y) memcpy(img.scanLine(y), src + y * stride, bytes);
        }
        bmp.UnlockHeap();
        return img;
    }

    void ViewFinderReady(MCameraBuffer &buffer, TInt error)
    {
        if (error != KErrNone) return;
        CFbsBitmap *bmp = 0;
        TRAPD(err, bmp = &buffer.BitmapL(0));
        QImage img;
        QTime t;
        t.start();
        if (err == KErrNone && bmp) img = copyBitmap(*bmp);
        buffer.Release();
        m_copyMs += t.elapsed();
        if (++m_copyCount == 50) {
            qrLog(QString("perf: preview copy %1 ms per frame").arg(m_copyMs / 50.0, 0, 'f', 1));
            m_copyMs = m_copyCount = 0;
        }
        if (m_stage == Running && !img.isNull()) {
            if (m_vfSize.iWidth != img.width() || !m_vfLogged) {
                m_vfLogged = true;
                qrLog(QString("viewfinder: first frame %1x%2 format %3").arg(img.width()).arg(img.height()).arg(img.format()));
                m_vfSize = TSize(img.width(), img.height());
                emit infoChanged();
            }
            emit frame(img);
        }
    }

    // ---- startup ----

    void HandleEvent(const TECAMEvent &event)
    {
        const TUid type = event.iEventType;
        const TInt err = event.iErrorCode;
        if (m_stage == Idle || m_stage == Failed) return;
        if (m_stage != Running)
            qrLog(QString("camera: event %1 (%2)").arg((uint)type.iUid, 0, 16).arg(err));
        if (type == KUidECamEventCameraNoLongerReserved) {
            m_reserved = m_powered = m_viewfinder = m_videoOn = false;
            fail("Another app took the camera");
        } else if (m_stage == Reserving && (type == KUidECamEventReserveComplete ||
                                            type == KUidECamEventNewReserveComplete)) {
            if (err != KErrNone) { fail(QString("The camera is busy (%1)").arg(err)); return; }
            m_reserved = true;
            m_stage = Powering;
            m_camera->PowerOn();
        } else if (m_stage == Powering && type == KUidECamEventPowerOnComplete) {
            if (err != KErrNone) { fail(QString("Can't power on the camera (%1)").arg(err)); return; }
            m_powered = true;
            TCameraInfo info;
            m_camera->CameraInfo(info);
            m_maxZoom = info.iMaxDigitalZoom;
            // A short exposure: more preview frames per second indoors and
            // less motion blur, for a darker, noisier picture (QR codes don't
            // mind; the Light button helps).
            if (info.iExposureModesSupported & CCamera::EExposureSport) {
                TRAPD(xErr, m_camera->SetExposureL(CCamera::EExposureSport));
                qrLog(QString("camera: exposure modes %1, sport: %2").arg(info.iExposureModesSupported, 0, 16).arg(xErr));
            } else {
                qrLog(QString("camera: exposure modes %1, no sport").arg(info.iExposureModesSupported, 0, 16));
            }
            // A small preview, scaled up by the GPU: it's only for aiming.
            // Decoding uses the 640x480 video stream. At 640x480 the preview
            // alone took ~90 ms of the main thread per frame (copy 25 ms,
            // upload and draw 65 ms): 6-7 fps, and little time left to decode.
            // ECam picks the nearest size it supports and writes it back.
            TSize size(320, 240);
            qrLog(QString("camera: powered on, zoom max %1").arg(m_maxZoom));
            TRAPD(vfErr, m_camera->StartViewFinderBitmapsL(size));
            if (vfErr != KErrNone) { fail(QString("Can't start the viewfinder (%1)").arg(vfErr)); return; }
            m_vfSize = size;
            m_viewfinder = true;
            m_stage = Running;
            m_timer.stop();
            qrLog(QString("viewfinder: started, asked 320x240, got %1x%2").arg(size.iWidth).arg(size.iHeight));
            if (!m_settings && !guardDisabled("settings")) {
                guardBegin("settings");
                TRAPD(sErr, m_settings = CCamera::CCameraAdvancedSettings::NewL(*m_camera));
                if (sErr != KErrNone) m_settings = 0;
                m_lightOk = m_settings && (m_settings->SupportedFlashModes() & CCamera::EFlashVideoLight)
                            && !guardDisabled("light");
                guardEnd("settings");
                qrLog(QString("settings: %1, light %2").arg(sErr).arg(m_lightOk));
            }
            if (m_zoom) setZoomLevel(m_zoom);
            startVideo();
            emit infoChanged();
        }
    }

    CCamera *m_camera;
    CCamera::CCameraAdvancedSettings *m_settings;
    Stage m_stage;
    bool m_reserved, m_powered, m_viewfinder;
    TInt m_maxZoom;
    int m_zoom;
    TSize m_vfSize;
    // video
    bool m_videoTried, m_videoOk, m_videoOn;
    int m_videoFrames;
    int m_videoDecoded;
    int m_copyMs, m_copyCount;
    int m_videoBuffers;
    bool m_vfLogged;
    CCamera::TFormat m_videoFormat;
    const char *m_videoName;
    TSize m_videoSize;
    TInt m_videoSizeIndex, m_videoRateIndex;
    QString m_videoError;
    // photo
    bool m_photoPrepared;
    CCamera::TFormat m_photoFormat;
    const char *m_photoName;
    TSize m_photoSize;
    bool m_snapping;
    // light
    bool m_lightOk, m_light;
    QString m_message;
    QBasicTimer m_timer, m_snapTimer;
};

} // namespace

CameraBackend *CameraBackend::create(QObject *parent) { return new SymbianCamera(parent); }
