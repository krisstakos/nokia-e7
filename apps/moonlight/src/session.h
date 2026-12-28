// One streaming session: moonlight-common-c's LiStartConnection() with our
// video (DevVideo), audio and connection callbacks. Only one can exist.
#ifndef SESSION_H
#define SESSION_H

#include <QObject>
#include <QString>
#include "gamestream.h"

class VideoDecoder;
class AudioOutput;

struct StreamParams {
    QString host;
    ServerInfo server;
    LaunchInfo launch;
    int width, height, fps, bitrateKbps, packetSize;
};

class Session : public QObject
{
    Q_OBJECT
public:
    Session(VideoDecoder *decoder, QObject *parent = 0);
    ~Session();

    static Session *instance() { return s_instance; }
    VideoDecoder *decoder() const { return m_decoder; }
    void setAudio(AudioOutput *a) { m_audio = a; }
    AudioOutput *audio() const { return m_audio; }

    // Blocking: RTSP handshake and stream setup. Call from a worker thread.
    bool start(const StreamParams &p, QString *error);
    // Blocking: tears the connection down. Any thread but a moonlight one.
    void stop();
    bool running() const { return m_running; }

    // Input, any thread.
    void mouseMoveAbs(int x, int y, int refW, int refH);
    void mouseButton(bool down, int button);
    void key(int vk, bool down, int modifiers);
    // On-screen gamepad as an Xbox controller (player 1).
    void gamepadArrived(quint32 supportedButtons);
    void gamepad(quint16 buttons, quint8 lt, quint8 rt, short lx, short ly, short rx, short ry);

    // Called by the C callbacks.
    void emitLog(const QString &s) { emit log(s); }
    void emitTerminated(int code) { m_running = false; emit terminated(code); }
    void emitStage(const QString &s) { emit stage(s); }
    void emitStarted() { emit started(); }
    void emitRumble(int low, int high) { emit rumble(low, high); }

signals:
    void log(const QString &line);
    void stage(const QString &text);
    void started();
    void terminated(int errorCode);
    void rumble(int lowFreq, int highFreq);   // player 1 only

private:
    static Session *s_instance;
    VideoDecoder *m_decoder;
    AudioOutput *m_audio;
    volatile bool m_running;
};

#endif
