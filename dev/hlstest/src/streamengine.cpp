#include "streamengine.h"
#include "hlsclient.h"
#include "log.h"
#include <QTimer>
#include <QDir>
#include <QFile>

static const int kTargetBufferMs = 12000;     // fetch segments while less than this is queued
static const int kSampleRates[16] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050,
                                      16000, 12000, 11025, 8000, 7350, 0, 0, 0 };

static QString streamTypeName(int t)
{
    switch (t) {
    case 0: return "none";
    case 0x1B: return "H.264";
    case 0x24: return "HEVC (not supported by the E7)";
    case 0x02: return "MPEG-2 video (not supported)";
    case 0x0F: return "AAC";
    case 0x11: return "AAC-LATM (not handled yet)";
    case 0x03: case 0x04: return "MPEG audio (MP2/MP3)";
    case 0x81: return "AC-3 (not supported)";
    case 0x87: return "E-AC-3 (not supported)";
    default: return QString("type 0x%1").arg(t, 2, 16, QChar('0'));
    }
}

qint64 StreamEngine::Timeline::map(qint64 raw, qint64 step)
{
    const qint64 wrap = 1LL << 33;
    qint64 x = raw + offset;
    if (last >= 0) {
        qint64 d = x - last;
        if (d < -(wrap / 2)) { offset += wrap; x += wrap; d = x - last; }
        else if (d > wrap / 2) { offset -= wrap; x -= wrap; d = x - last; }
        if (rebase || d < -5 * 90000 || d > 10 * 90000) {
            offset += last + step - x;
            x = last + step;
            if (!rebase) Log::msg(QString("timestamps jumped by %1 ms, stitched").arg(d / 90));
            rebase = false;
        }
    }
    rebase = false;
    last = x;
    return x;
}

StreamEngine::StreamEngine(QObject *parent)
    : QObject(parent), m_hls(new HlsClient(this)), m_server(new RtspServer(this)), m_demux(this),
      m_poll(new QTimer(this)), m_ready(false), m_latm(true), m_saveNext(false), m_videoStarted(false),
      m_burstMs(3000), m_segments(0), m_variantKbps(0), m_videoType(0), m_audioType(0),
      m_haveAudioCfg(false), m_videoBytes(0), m_firstVideoTs(-1), m_lastVideoTs(-1)
{
#ifdef Q_OS_SYMBIAN
    m_dataDir = "C:/Data/hlstest";
#else
    m_dataDir = QDir::currentPath() + "/hlstest-data";
#endif
    QDir().mkpath(m_dataDir);
    Log::instance()->setFile(m_dataDir + "/log.txt");
    m_hls->setUserAgent("hlstest/1.0 (SymbianOS/9.4; Series60/5.2)");
    connect(m_hls, SIGNAL(variantsReady()), this, SLOT(onVariants()));
    connect(m_hls, SIGNAL(segment(QByteArray,bool,qint64,double)), this, SLOT(onSegment(QByteArray,bool,qint64,double)));
    connect(m_hls, SIGNAL(error(QString)), this, SLOT(onHlsError(QString)));
    connect(m_hls, SIGNAL(finished()), this, SLOT(onFinished()));
    connect(m_server, SIGNAL(stateChanged()), this, SIGNAL(changed()));
    connect(m_poll, SIGNAL(timeout()), this, SLOT(poll()));
    m_poll->start(500);
    m_server->setBurstMs(m_burstMs);
}

bool StreamEngine::startServer(quint16 port)
{
    return m_server->listen(port);
}

void StreamEngine::setStatus(const QString &s)
{
    m_status = s;
    Log::msg(s);
    emit changed();
}

void StreamEngine::resetStream()
{
    m_server->reset();
    m_demux.reset();
    m_vTl.reset();
    m_aTl.reset();
    m_sps.clear();
    m_pps.clear();
    m_spsInfo = SpsInfo();
    m_cfg = RtspServer::Config();
    m_haveAudioCfg = false;
    m_videoStarted = false;
    m_videoType = m_audioType = 0;
    m_segments = 0;
    m_videoBytes = 0;
    m_firstVideoTs = m_lastVideoTs = -1;
    m_videoInfo = m_audioInfo = m_netInfo = QString();
    if (m_ready) { m_ready = false; emit readyChanged(); }
}

void StreamEngine::load(const QString &url)
{
    stop();
    m_variantNames.clear();
    emit variantsChanged();
    setStatus("Loading playlist…");
    m_hls->loadMaster(QUrl(url.trimmed()));
}

void StreamEngine::onVariants()
{
    m_variantNames.clear();
    foreach (const HlsClient::Variant &v, m_hls->variants()) m_variantNames << v.describe();
    emit variantsChanged();
    setStatus(QString("%1 quality level(s) — pick one").arg(m_variantNames.size()));
    if (m_variantNames.size() == 1) emit autoPlay();
}

void StreamEngine::playVariant(int index)
{
    QList<HlsClient::Variant> v = m_hls->variants();
    if (index < 0 || index >= v.size()) return;
    resetStream();
    m_variantKbps = v[index].bandwidth / 1000;
    setStatus("Buffering " + v[index].describe());
    m_hls->startMedia(v[index].url);
}

void StreamEngine::stop()
{
    m_hls->stop();
    resetStream();
    setStatus("Stopped");
}

void StreamEngine::onHlsError(const QString &msg)
{
    setStatus("Error: " + msg);
}

void StreamEngine::onFinished()
{
    m_demux.flush();
    Log::msg("HLS: end of VOD playlist");
}

void StreamEngine::onSegment(const QByteArray &ts, bool discontinuity, qint64 seq, double duration)
{
    if (m_saveNext) {
        m_saveNext = false;
        QFile f(m_dataDir + "/segment.ts");
        if (f.open(QIODevice::WriteOnly)) {
            f.write(ts);
            Log::msg(QString("saved %1 bytes to %2").arg(ts.size()).arg(f.fileName()));
        }
    }
    if (discontinuity) {
        m_demux.flush();
        m_demux.reset();
        m_vTl.rebase = m_aTl.rebase = true;
        Log::msg(QString("HLS: discontinuity at #%1").arg(seq));
    }
    m_demux.feed(ts);
    ++m_segments;
    Log::msg(QString("segment #%1: %2 KB, %3 s, %4 kbps download, %5 ms queued")
             .arg(seq).arg(ts.size() / 1024).arg(duration, 0, 'f', 1)
             .arg(m_hls->downloadKbps()).arg(m_server->queuedMs()));
    tryConfigure();
    poll();
}

void StreamEngine::poll()
{
    if (m_server->queuedMs() < kTargetBufferMs) m_hls->requestNext();
    int kbps = 0;
    if (m_lastVideoTs > m_firstVideoTs && m_firstVideoTs >= 0)
        kbps = (int)(m_videoBytes * 8 * 90 / (m_lastVideoTs - m_firstVideoTs));
    m_netInfo = QString("%1 segments · download %2 kbps · stream %3 kbps · buffer %4 s · sent %5 KB")
                .arg(m_segments).arg(m_hls->downloadKbps()).arg(kbps)
                .arg(m_server->queuedMs() / 1000.0, 0, 'f', 1).arg(m_server->bytesSent() / 1024);
    emit changed();
}

void StreamEngine::tryConfigure()
{
    if (m_ready) return;
    const bool videoOk = m_videoType == 0x1B ? (!m_sps.isEmpty() && !m_pps.isEmpty()) : true;
    const bool audioKnown = m_haveAudioCfg || m_audioType == 0 || m_segments >= 2 ||
                            !(m_audioType == 0x0F || m_audioType == 0x03 || m_audioType == 0x04);
    if (!videoOk || !audioKnown) return;
    if (m_videoType != 0x1B && !m_haveAudioCfg) {
        setStatus("Nothing playable: video " + streamTypeName(m_videoType) + ", audio " + streamTypeName(m_audioType));
        return;
    }
    m_cfg.hasVideo = m_videoType == 0x1B;
    m_cfg.sps = m_sps;
    m_cfg.pps = m_pps;
    m_cfg.width = m_spsInfo.width;
    m_cfg.height = m_spsInfo.height;
    m_cfg.latm = m_latm;
    m_cfg.bitrateKbps = m_variantKbps;
    if (!m_haveAudioCfg) m_cfg.audio = RtspServer::NoAudio;
    m_server->setConfig(m_cfg);
    m_ready = true;
    setStatus("Ready — handing the stream to the phone's player");
    emit readyChanged();
}

void StreamEngine::tsProgram(int videoType, int audioType)
{
    m_videoType = videoType;
    m_audioType = audioType;
    Log::msg("TS: video " + streamTypeName(videoType) + ", audio " + streamTypeName(audioType));
    if (videoType != 0x1B) m_videoInfo = "Video: " + streamTypeName(videoType);
    if (!(audioType == 0x0F || audioType == 0x03 || audioType == 0x04))
        m_audioInfo = "Audio: " + streamTypeName(audioType);
    emit changed();
}

static qint64 diff33(qint64 a, qint64 b)
{
    qint64 d = (a - b) & ((1LL << 33) - 1);
    if (d >= (1LL << 32)) d -= (1LL << 33);
    return d;
}

void StreamEngine::tsVideo(qint64 pts, qint64 dts, const QByteArray &annexB)
{
    if (m_videoType != 0x1B) return;
    QList<QByteArray> nals = splitAnnexB(annexB);
    QList<QByteArray> out;
    bool idr = false, hasSps = false;
    foreach (const QByteArray &n, nals) {
        if (n.isEmpty()) continue;
        const int type = n.at(0) & 0x1F;
        if (type == 9) continue;                         // access unit delimiter
        if (type == 7) {
            hasSps = true;
            if (n != m_sps) {
                SpsInfo info = parseSps(n);
                if (!m_sps.isEmpty()) Log::msg("H.264: SPS changed: " + info.describe());
                m_sps = n;
                m_spsInfo = info;
                m_videoInfo = "Video: " + info.describe();
                Log::msg("H.264: " + info.describe());
                emit changed();
            }
        } else if (type == 8) {
            m_pps = n;
        } else if (type == 5) {
            idr = true;
        }
        out.append(n);
    }
    if (!m_videoStarted) {
        if (!idr || m_sps.isEmpty() || m_pps.isEmpty()) return;   // wait for a keyframe
        m_videoStarted = true;
        Log::msg("H.264: first keyframe");
    }
    if (idr && !hasSps) {                                // make every keyframe self-contained
        out.prepend(m_pps);
        out.prepend(m_sps);
    }
    const qint64 d = m_vTl.map(dts, 3600);
    const qint64 p = d + diff33(pts, dts);
    if (m_firstVideoTs < 0) m_firstVideoTs = d;
    m_lastVideoTs = d;
    m_videoBytes += annexB.size();
    m_server->pushVideo(p, d, out);
}

void StreamEngine::tsAudio(qint64 pts, const QByteArray &payload, int streamType)
{
    if (m_videoType == 0x1B && !m_videoStarted) return;  // start audio with the first keyframe
    if (streamType == 0x03 || streamType == 0x04) {
        if (!m_haveAudioCfg) {
            m_cfg.audio = RtspServer::Mpa;
            m_haveAudioCfg = true;
            m_audioInfo = "Audio: MPEG audio (MP2/MP3), sent as RTP MPA";
            emit changed();
        }
        m_server->pushAudio(m_aTl.map(pts, 2160), payload);
        return;
    }
    if (streamType != 0x0F) return;
    const unsigned char *b = (const unsigned char *)payload.constData();
    const int n = payload.size();
    const qint64 base = m_aTl.map(pts, 1920);
    int i = 0, k = 0;
    while (i + 7 <= n) {
        if (b[i] != 0xFF || (b[i + 1] & 0xF6) != 0xF0) { ++i; continue; }
        const int len = ((b[i + 3] & 3) << 11) | (b[i + 4] << 3) | (b[i + 5] >> 5);
        const int hdr = (b[i + 1] & 1) ? 7 : 9;
        if (len <= hdr || i + len > n) break;
        if (!m_haveAudioCfg) {
            const int profile = b[i + 2] >> 6;
            const int sfi = (b[i + 2] >> 2) & 0xF;
            const int ch = ((b[i + 2] & 1) << 2) | (b[i + 3] >> 6);
            m_cfg.audio = RtspServer::Aac;
            m_cfg.aacObjectType = profile + 1;
            m_cfg.sampleRateIndex = sfi;
            m_cfg.sampleRate = kSampleRates[sfi] ? kSampleRates[sfi] : 44100;
            m_cfg.channels = ch ? ch : 2;
            m_haveAudioCfg = true;
            m_audioInfo = QString("Audio: AAC %1, %2 Hz, %3 ch").arg(profile == 1 ? "LC" : QString("object %1").arg(profile + 1))
                          .arg(m_cfg.sampleRate).arg(m_cfg.channels);
            Log::msg(m_audioInfo);
            emit changed();
        }
        const qint64 t = base + (qint64)k * 1024 * 90000 / m_cfg.sampleRate;
        m_server->pushAudio(t, payload.mid(i + hdr, len - hdr));
        i += len;
        ++k;
    }
}
