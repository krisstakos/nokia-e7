#include "session.h"
#include "videodecoder.h"
#include "audiooutput.h"

#include <QByteArray>
#include <QDebug>
#include <QMetaObject>
#include <QThread>
#include <QVector>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

extern "C" {
#include <Limelight.h>
#include <opus_multistream.h>
}

Session *Session::s_instance = 0;

namespace {

// Blocking call into a GUI-thread object; direct when already on its thread
// (e.g. LiStopConnection from the GUI thread), where a blocking queued call
// would deadlock.
Qt::ConnectionType blockingFor(QObject *o)
{
    return QThread::currentThread() == o->thread() ? Qt::DirectConnection : Qt::BlockingQueuedConnection;
}

// ---- video ------------------------------------------------------------------
int drSetup(int videoFormat, int width, int height, int fps, void *, int)
{
    Session *s = Session::instance();
    s->emitLog(QString("video setup: format 0x%1 %2x%3@%4").arg(videoFormat, 0, 16).arg(width).arg(height).arg(fps));
    if (!(videoFormat & VIDEO_FORMAT_MASK_H264)) {
        s->emitLog("server picked a codec other than H.264");
        return -1;
    }
    bool ok = false;
    QMetaObject::invokeMethod(s->decoder(), "setup", Qt::BlockingQueuedConnection,
                              Q_RETURN_ARG(bool, ok), Q_ARG(int, width), Q_ARG(int, height), Q_ARG(int, fps));
    return ok ? 0 : -1;
}

void drCleanup()
{
    Session *s = Session::instance();
    if (s)
        QMetaObject::invokeMethod(s->decoder(), "stop", blockingFor(s->decoder()));
}

int drSubmit(PDECODE_UNIT du)
{
    QByteArray au;
    au.reserve(du->fullLength);
    for (PLENTRY e = du->bufferList; e; e = e->next)
        au.append(e->data, e->length);
    bool ok = Session::instance()->decoder()->submit(au, du->frameType == FRAME_TYPE_IDR);
    return ok ? DR_OK : DR_NEED_IDR;
}

// ---- audio ------------------------------------------------------------------
// Opus (fixed point) on moonlight-common-c's audio thread, PCM to AudioOutput.
OpusMSDecoder *s_opus = 0;
QVector<opus_int16> s_pcm;
int s_channels = 2, s_frameSamples = 240;

int arInit(int audioConfiguration, const POPUS_MULTISTREAM_CONFIGURATION cfg, void *, int)
{
    Session *s = Session::instance();
    s->emitLog(QString("audio: config 0x%1, %2 Hz, %3 ch, %4 samples/frame")
                   .arg(audioConfiguration, 0, 16).arg(cfg->sampleRate)
                   .arg(cfg->channelCount).arg(cfg->samplesPerFrame));
    int err = 0;
    s_opus = opus_multistream_decoder_create(cfg->sampleRate, cfg->channelCount, cfg->streams,
                                             cfg->coupledStreams, cfg->mapping, &err);
    if (!s_opus) {
        s->emitLog(QString("audio: Opus decoder failed (%1)").arg(err));
        return -1;
    }
    s_channels = cfg->channelCount;
    s_frameSamples = cfg->samplesPerFrame;
    s_pcm.resize(cfg->samplesPerFrame * cfg->channelCount);
    bool ok = false;
    if (s->audio())
        QMetaObject::invokeMethod(s->audio(), "start", blockingFor(s->audio()), Q_RETURN_ARG(bool, ok),
                                  Q_ARG(int, cfg->sampleRate), Q_ARG(int, cfg->channelCount));
    if (!ok)
        s->emitLog("audio: no output, the stream continues without sound");
    return 0;   // never fail the stream over sound
}

void arCleanup()
{
    Session *s = Session::instance();
    if (s && s->audio())
        QMetaObject::invokeMethod(s->audio(), "stop", blockingFor(s->audio()));
    if (s_opus) {
        opus_multistream_decoder_destroy(s_opus);
        s_opus = 0;
    }
}

// data == 0 means a lost packet: Opus conceals it.
void arDecodeAndPlay(char *data, int length)
{
    if (!s_opus)
        return;
    int frames = opus_multistream_decode(s_opus, reinterpret_cast<const unsigned char *>(data), length,
                                         s_pcm.data(), s_frameSamples, 0);
    if (frames > 0 && Session::instance()->audio())
        Session::instance()->audio()->push(s_pcm.constData(), frames);
}

// ---- connection ---------------------------------------------------------------
void clStageStarting(int stage)
{
    Session::instance()->emitStage(QString("Starting %1...").arg(LiGetStageName(stage)));
}
void clStageComplete(int stage)
{
    Session::instance()->emitLog(QString("stage done: %1").arg(LiGetStageName(stage)));
}
static QString s_failure;
void clStageFailed(int stage, int err)
{
    char ports[128] = "";
    LiStringifyPortFlags(LiGetPortFlagsFromStage(stage), ", ", ports, sizeof(ports));
    s_failure = QString("%1 failed (error %2)").arg(LiGetStageName(stage)).arg(err);
    if (ports[0])
        s_failure += QString(". Check that the PC firewall allows %1").arg(ports);
    Session::instance()->emitLog(QString("stage FAILED: %1 (error %2)").arg(LiGetStageName(stage)).arg(err));
}
void clStarted()
{
    Session::instance()->emitStarted();
}
void clTerminated(int err)
{
    Session::instance()->emitLog(QString("connection terminated: %1").arg(err));
    Session::instance()->emitTerminated(err);
}
void clLog(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    QString s = QString::fromUtf8(buf).trimmed();
    qDebug("[limelight] %s", buf);
    if (Session::instance())
        Session::instance()->emitLog(s);
}
void clRumble(unsigned short controller, unsigned short low, unsigned short high)
{
    if (controller == 0)
        Session::instance()->emitRumble(low, high);
}
void clStatus(int status)
{
    Session::instance()->emitLog(status == CONN_STATUS_POOR ? "connection: poor" : "connection: okay");
}

} // namespace

Session::Session(VideoDecoder *decoder, QObject *parent)
    : QObject(parent), m_decoder(decoder), m_audio(0), m_running(false)
{
    s_instance = this;
}

Session::~Session()
{
    stop();
    s_instance = 0;
}

bool Session::start(const StreamParams &p, QString *error)
{
    SERVER_INFORMATION si;
    LiInitializeServerInformation(&si);
    QByteArray addr = p.host.toUtf8(), appVer = p.server.appVersion.toUtf8(),
               gfeVer = p.server.gfeVersion.toUtf8(), rtsp = p.launch.rtspUrl.toUtf8();
    si.address = addr.constData();
    si.serverInfoAppVersion = appVer.constData();
    si.serverInfoGfeVersion = gfeVer.isEmpty() ? 0 : gfeVer.constData();
    si.rtspSessionUrl = rtsp.isEmpty() ? 0 : rtsp.constData();
    si.serverCodecModeSupport = p.server.codecModeSupport;

    STREAM_CONFIGURATION sc;
    LiInitializeStreamConfiguration(&sc);
    sc.width = p.width;
    sc.height = p.height;
    sc.fps = p.fps;
    sc.bitrate = p.bitrateKbps;
    sc.packetSize = p.packetSize;
    sc.streamingRemotely = STREAM_CFG_LOCAL;
    sc.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
    sc.supportedVideoFormats = VIDEO_FORMAT_H264;
    sc.clientRefreshRateX100 = p.fps * 100;
    sc.colorSpace = COLORSPACE_REC_601;
    sc.colorRange = COLOR_RANGE_LIMITED;
    sc.encryptionFlags = ENCFLG_AUDIO; // video in the clear on the LAN: AES on ARM11 costs too much
    memcpy(sc.remoteInputAesKey, p.launch.riKey.constData(), 16);
    memcpy(sc.remoteInputAesIv, p.launch.riIv.constData(), 16);

    DECODER_RENDERER_CALLBACKS dr;
    LiInitializeVideoCallbacks(&dr);
    dr.setup = drSetup;
    dr.cleanup = drCleanup;
    dr.submitDecodeUnit = drSubmit;
    dr.capabilities = 0;

    AUDIO_RENDERER_CALLBACKS ar;
    LiInitializeAudioCallbacks(&ar);
    ar.init = arInit;
    ar.cleanup = arCleanup;
    ar.decodeAndPlaySample = arDecodeAndPlay;
    ar.capabilities = CAPABILITY_SLOW_OPUS_DECODER;

    CONNECTION_LISTENER_CALLBACKS cl;
    LiInitializeConnectionCallbacks(&cl);
    cl.stageStarting = clStageStarting;
    cl.stageComplete = clStageComplete;
    cl.stageFailed = clStageFailed;
    cl.connectionStarted = clStarted;
    cl.connectionTerminated = clTerminated;
    cl.logMessage = clLog;
    cl.rumble = clRumble;
    cl.connectionStatusUpdate = clStatus;

    emitLog(QString("LiStartConnection %1 %2x%3@%4 %5 kbps, rtsp %6")
                .arg(p.host).arg(p.width).arg(p.height).arg(p.fps).arg(p.bitrateKbps).arg(p.launch.rtspUrl));
    s_failure.clear();
    int rc = LiStartConnection(&si, &sc, &cl, &dr, &ar, 0, 0, 0, 0);
    if (rc != 0) {
        *error = s_failure.isEmpty() ? QString("connection failed (%1)").arg(rc) : s_failure;
        return false;
    }
    m_running = true;
    return true;
}

void Session::stop()
{
    if (!m_running)
        return;
    m_running = false;
    LiStopConnection();
}

void Session::mouseMoveAbs(int x, int y, int refW, int refH)
{
    if (m_running)
        LiSendMousePositionEvent(short(x), short(y), short(refW), short(refH));
}

void Session::mouseButton(bool down, int button)
{
    if (m_running)
        LiSendMouseButtonEvent(down ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, button);
}

void Session::key(int vk, bool down, int modifiers)
{
    if (m_running)
        LiSendKeyboardEvent(short(0x8000 | vk), down ? KEY_ACTION_DOWN : KEY_ACTION_UP, char(modifiers));
}

void Session::gamepadArrived(quint32 supportedButtons)
{
    if (m_running)
        LiSendControllerArrivalEvent(0, 0x1, LI_CTYPE_XBOX, supportedButtons, LI_CCAP_ANALOG_TRIGGERS);
}

void Session::gamepad(quint16 buttons, quint8 lt, quint8 rt, short lx, short ly, short rx, short ry)
{
    if (m_running)
        LiSendMultiControllerEvent(0, 0x1, buttons, lt, rt, lx, ly, rx, ry);
}
