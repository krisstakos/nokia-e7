#include "decoder.h"

#include <QMutexLocker>
#include <QTime>
#include <string.h>
#include <time.h>
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#endif

extern "C" {
#include "quirc/quirc.h"
}
#include "safety.h"
#include <QFile>
#include <QDir>

QrDecoder::QrDecoder(QObject *parent) : QThread(parent), m_working(false), m_quit(false)
{
    // quirc_decode keeps ~20 KB of buffers on the stack; Symbian threads
    // start with 8 KB.
    setStackSize(256 * 1024);
}

QrDecoder::~QrDecoder() { shutdown(); }

void QrDecoder::submit(const QImage &frame)
{
    QMutexLocker lock(&m_lock);
    m_pending = frame;
    m_wake.wakeOne();
}

void QrDecoder::submitStill(const QImage &photo)
{
    QMutexLocker lock(&m_lock);
    m_still = photo;
    m_wake.wakeOne();
}

bool QrDecoder::isIdle()
{
    QMutexLocker lock(&m_lock);
    return !m_working && m_pending.isNull() && m_still.isNull();
}

void QrDecoder::shutdown()
{
    {
        QMutexLocker lock(&m_lock);
        m_quit = true;
        m_wake.wakeOne();
    }
    wait();
}

static bool validUtf8(const QByteArray &b)
{
    const unsigned char *p = (const unsigned char *)b.constData();
    int n = b.size(), i = 0;
    while (i < n) {
        unsigned char c = p[i];
        int extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (extra < 0) return false;
        for (int k = 1; k <= extra; ++k)
            if (i + k >= n || (p[i + k] & 0xC0) != 0x80) return false;
        i += extra + 1;
    }
    return true;
}

QString QrDecoder::payloadText(const QByteArray &bytes)
{
    QByteArray b = bytes;
    if (b.startsWith("\xEF\xBB\xBF")) b = b.mid(3);   // UTF-8 BOM
    return validUtf8(b) ? QString::fromUtf8(b.constData(), b.size())
                        : QString::fromLatin1(b.constData(), b.size());
}

// ---- grey buffers ---------------------------------------------------------

struct Grey {
    QByteArray px;
    int w, h;
    Grey() : w(0), h(0) {}
    uint8_t *data() { return (uint8_t *)px.data(); }
    const uint8_t *data() const { return (const uint8_t *)px.constData(); }
};

static Grey toGrey(const QImage &src)
{
    Grey g;
    g.w = src.width(); g.h = src.height();
    g.px.resize(g.w * g.h);
    uint8_t *dst = g.data();
    const int w = g.w, h = g.h;
    if (src.format() == QImage::Format_Indexed8) {   // already grey (the camera's Y plane)
        for (int y = 0; y < h; ++y) memcpy(dst + y * w, src.constScanLine(y), w);
        return g;
    }
    if (src.format() == QImage::Format_RGB16) {
        for (int y = 0; y < h; ++y) {
            const quint16 *s = (const quint16 *)src.constScanLine(y);
            uint8_t *d = dst + y * w;
            for (int x = 0; x < w; ++x) {
                const unsigned p = s[x];
                const unsigned r = (p >> 8) & 0xF8, gg = (p >> 3) & 0xFC, b = (p << 3) & 0xF8;
                d[x] = (uint8_t)((r * 77 + gg * 150 + b * 29) >> 8);
            }
        }
        return g;
    }
    QImage rgb = (src.format() == QImage::Format_RGB32 || src.format() == QImage::Format_ARGB32)
                 ? src : src.convertToFormat(QImage::Format_RGB32);
    for (int y = 0; y < h; ++y) {
        const QRgb *s = (const QRgb *)rgb.constScanLine(y);
        uint8_t *d = dst + y * w;
        for (int x = 0; x < w; ++x) {
            const QRgb p = s[x];
            d[x] = (uint8_t)((qRed(p) * 77 + qGreen(p) * 150 + qBlue(p) * 29) >> 8);
        }
    }
    return g;
}

// Unsharp mask: p + (p - 3x3 mean). Puts back some of the edge contrast a
// fixed-focus lens loses up close, which is often enough for the finder
// patterns and modules to threshold cleanly.
static Grey sharpened(const Grey &in)
{
    Grey out = in;
    const int w = in.w, h = in.h;
    if (w < 3 || h < 3) return out;
    const uint8_t *s = in.data();
    uint8_t *d = out.data();
    for (int y = 1; y < h - 1; ++y) {
        const uint8_t *a = s + (y - 1) * w, *b = s + y * w, *c = s + (y + 1) * w;
        uint8_t *o = d + y * w;
        for (int x = 1; x < w - 1; ++x) {
            const int sum = a[x - 1] + a[x] + a[x + 1] + b[x - 1] + b[x] + b[x + 1] + c[x - 1] + c[x] + c[x + 1];
            int v = 2 * b[x] - ((sum * 7282) >> 16);   // sum / 9 (exact here); no divide instruction on ARM11
            o[x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    }
    return out;
}

static Grey inverted(const Grey &in)
{
    Grey out = in;
    uint8_t *d = out.data();
    for (int i = 0; i < out.px.size(); ++i) d[i] = 255 - d[i];
    return out;
}

static Grey halved(const Grey &in)
{
    Grey out;
    out.w = in.w / 2; out.h = in.h / 2;
    out.px.resize(out.w * out.h);
    const uint8_t *s = in.data();
    uint8_t *d = out.data();
    for (int y = 0; y < out.h; ++y) {
        const uint8_t *a = s + 2 * y * in.w, *b = a + in.w;
        for (int x = 0; x < out.w; ++x)
            d[y * out.w + x] = (uint8_t)((a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2);
    }
    return out;
}

static qint64 threadCpuMicros();

// Where a frame's time goes (thread CPU, microseconds). prof: the current
// frame; added to the total only for frames with a code in view, and the
// total is logged every 16 of those.
struct Profile {
    qint64 grey, identify, decode, sharpen, all;
    int passes, codes, frames;
};
static Profile prof;

// The first few frames with a code in view can be saved to the memory card
// as PGM files, for profiling and testing the decoder on a PC.
static void saveFrame(const uchar *data, int w, int h, bool ok)
{
#ifdef Q_OS_SYMBIAN
    // Only when E:/qrscan-frames/save.on exists.
    static const bool wanted = QFile::exists("E:/qrscan-frames/save.on");
    static int saved = 0;
    if (!wanted || saved >= 6) return;
    QFile f(QString("E:/qrscan-frames/frame%1-%2.pgm").arg(saved++).arg(ok ? "read" : "missed"));
    if (!f.open(QIODevice::WriteOnly)) return;
    f.write(QString("P5\n%1 %2\n255\n").arg(w).arg(h).toLatin1());
    f.write((const char *)data, w * h);
#else
    Q_UNUSED(data); Q_UNUSED(w); Q_UNUSED(h); Q_UNUSED(ok);
#endif
}

// One quirc pass. *seen: whether any code outline was found at all (decoded
// or not), so the caller knows a sharpened retry is worth it.
static bool decodeGrey(struct quirc *q, const Grey &g, qreal scale, QString *text, QPolygonF *corners, bool *seen)
{
    if (seen) *seen = false;
    if (g.w <= 0 || g.h <= 0) return false;
    int w = 0, h = 0;
    quirc_begin(q, &w, &h);
    // quirc_resize reallocates (and zeroes) all its buffers, even for the
    // same size: only when the size really changes.
    if ((w != g.w || h != g.h) && quirc_resize(q, g.w, g.h) < 0) return false;
    uint8_t *buf = quirc_begin(q, &w, &h);
    memcpy(buf, g.data(), g.w * g.h);
    qint64 c0 = threadCpuMicros();
    quirc_end(q);
    qint64 c1 = threadCpuMicros();
    prof.identify += c1 - c0;
    ++prof.passes;

    const int count = quirc_count(q);
    prof.codes += count;
    if (seen) *seen = count > 0;
    struct DecodeTimer {    // adds the decode time, however the loop ends
        qint64 start;
        ~DecodeTimer() { prof.decode += threadCpuMicros() - start; }
    } decodeTimer = { c1 };
    for (int i = 0; i < count; ++i) {
        struct quirc_code code;
        struct quirc_data data;
        quirc_extract(q, i, &code);
        quirc_decode_error_t err = quirc_decode(&code, &data);
        if (err == QUIRC_ERROR_DATA_ECC) {     // maybe a mirrored code
            quirc_flip(&code);
            err = quirc_decode(&code, &data);
        }
        if (err != QUIRC_SUCCESS) continue;
        *text = QrDecoder::payloadText(QByteArray((const char *)data.payload, data.payload_len));
        corners->clear();
        for (int k = 0; k < 4; ++k)
            *corners << QPointF(code.corners[k].x * scale, code.corners[k].y * scale);
        return true;
    }
    return false;
}

// CPU time this thread has used, in microseconds: the decode time without
// the time spent waiting for other threads.
static qint64 threadCpuMicros()
{
#ifdef Q_OS_SYMBIAN
    TTimeIntervalMicroSeconds t(0);
    if (RThread().GetCpuTime(t) != KErrNone) return 0;
    return t.Int64();
#else
    return qint64(clock()) * 1000000 / CLOCKS_PER_SEC;
#endif
}

QString QrDecoder::decodeImage(const QImage &image)
{
    struct quirc *q = quirc_new();
    if (!q) return QString();
    QString text;
    QPolygonF corners;
    decodeGrey(q, toGrey(image), 1, &text, &corners, 0);
    quirc_destroy(q);
    return text;
}

void QrDecoder::run()
{
    struct quirc *q = quirc_new();
    if (!q) return;
    unsigned frameNo = 0;
    Profile total;
    memset(&total, 0, sizeof total);
    for (;;) {
        QImage frame;
        bool still = false;
        {
            QMutexLocker lock(&m_lock);
            m_working = false;
            while (!m_quit && m_pending.isNull() && m_still.isNull())
                m_wake.wait(&m_lock);
            if (m_quit) break;
            if (!m_still.isNull()) { frame = m_still; m_still = QImage(); still = true; }
            else { frame = m_pending; m_pending = QImage(); }
            m_working = true;
        }
        QTime t;
        t.start();
        const qint64 cpu0 = threadCpuMicros();
        memset(&prof, 0, sizeof prof);
        const qint64 g0 = threadCpuMicros();
        const Grey g = toGrey(frame);
        prof.grey += threadCpuMicros() - g0;
        frame = QImage();   // let the camera's copy go early
        QString text;
        QPolygonF corners;
        bool seen = false, ok = false;
        ++frameNo;
        if (still) {
            // A photo: try everything. Big photos first at half size: quicker,
            // and a close-up code is then still several pixels per module.
            if (g.w > 1400) {
                const Grey half = halved(g);
                ok = decodeGrey(q, half, 2, &text, &corners, &seen)
                  || decodeGrey(q, sharpened(half), 2, &text, &corners, 0);
            }
            ok = ok || decodeGrey(q, g, 1, &text, &corners, &seen)
                    || decodeGrey(q, sharpened(g), 1, &text, &corners, 0)
                    || decodeGrey(q, inverted(g), 1, &text, &corners, 0);
        } else {
            // Sharpened first: without autofocus the picture is always a bit
            // soft, and on real E7 frames only the sharpened pass read codes.
            // The plain frame every 3rd time, for codes sharpening overdoes.
            {
                const qint64 s0 = threadCpuMicros();
                const Grey sharp = sharpened(g);
                prof.sharpen += threadCpuMicros() - s0;
                ok = decodeGrey(q, sharp, 1, &text, &corners, &seen);
            }
            if (!ok && frameNo % 3 == 0)
                ok = decodeGrey(q, g, 1, &text, &corners, 0);
            // Light-on-dark codes, now and then.
            if (!ok && frameNo % 10 == 5)
                ok = decodeGrey(q, inverted(g), 1, &text, &corners, 0);
        }
        const qint64 cpuUs = threadCpuMicros() - cpu0;
        const int cpuMs = int(cpuUs / 1000);
        if (!still && (seen || ok)) {
            saveFrame(g.data(), g.w, g.h, ok);
            total.grey += prof.grey; total.identify += prof.identify;
            total.decode += prof.decode; total.sharpen += prof.sharpen;
            total.all += cpuUs; total.passes += prof.passes; total.codes += prof.codes;
            if (++total.frames == 16) {
                const double n = total.frames * 1000.0;
                qrLog(QString("profile (per frame with a code, ms): total %1 = grey %2, find %3, read %4, "
                              "sharpen %5; %6 passes, %7 code outlines")
                          .arg(total.all / n, 0, 'f', 1).arg(total.grey / n, 0, 'f', 1)
                          .arg(total.identify / n, 0, 'f', 1).arg(total.decode / n, 0, 'f', 1)
                          .arg(total.sharpen / n, 0, 'f', 1)
                          .arg(total.passes / double(total.frames), 0, 'f', 1)
                          .arg(total.codes / double(total.frames), 0, 'f', 1));
                memset(&total, 0, sizeof total);
            }
        }
        emit decodeTime(t.elapsed(), cpuMs, QSize(g.w, g.h));
        if (ok) emit found(text, corners, QSize(g.w, g.h), still);
        else if (still) emit stillMissed();
        // The phone has one core. With a code in view a frame can take a few
        // hundred ms; rest about as long again so the preview keeps moving
        // (it fell to 3-5 fps without this). Empty frames (~40 ms) don't rest.
        else if (cpuMs > 60)
            msleep(qMin(cpuMs, 200));
    }
    quirc_destroy(q);
}
