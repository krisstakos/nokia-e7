#ifndef AUDIOSINK_H
#define AUDIOSINK_H

#include <QByteArray>

// Where the stream player's compressed audio goes. On the phone: DevSound's
// MP3 decoder (CMdaAudioOutputStream). Elsewhere: nowhere (the Simulator has
// no audio), so the rest of the player can still be exercised.
class AudioSink
{
public:
    class Listener {
    public:
        virtual ~Listener() {}
        virtual void sinkStarved() = 0;            // ran out of data (rebuffer)
        virtual void sinkError(int code) = 0;
    };
    virtual ~AudioSink() {}
    // Open the decoder for MP3 at this rate/channel count.
    virtual bool open(int sampleRate, int channels) = 0;
    virtual void write(const QByteArray &mp3) = 0;
    virtual int pending() const = 0;               // bytes handed over but not yet consumed
    virtual void close() = 0;
    virtual void setVolume(int percent) = 0;
    virtual void setSpeaker(bool) {}               // loudspeaker instead of the headset
    static AudioSink *create(Listener *listener);
};

#endif
