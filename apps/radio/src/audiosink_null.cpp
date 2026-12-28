#include "audiosink.h"

namespace {
class NullSink : public AudioSink
{
public:
    bool open(int, int) { return true; }
    void write(const QByteArray &) {}
    int pending() const { return 0; }
    void close() {}
    void setVolume(int) {}
};
}

AudioSink *AudioSink::create(Listener *) { return new NullSink; }
