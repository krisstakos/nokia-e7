// libultraship audio player for the Nokia E7: hands s16 PCM to the Qt
// frontend (QAudioOutput). Play() runs on the game's audio thread; the
// frontend queues it under a lock and feeds the device from the Qt thread.
#include "ship/audio/AudioPlayer.h"
#include "e7_frontend.h"

namespace Ship {
namespace {
class E7AudioPlayer final : public AudioPlayer {
  public:
    explicit E7AudioPlayer(AudioSettings settings) : AudioPlayer(settings) {
    }
    ~E7AudioPlayer() {
        DoClose();
    }

    int32_t Buffered() override {
        return mChannels ? e7fe_audio_queued_bytes() / (int32_t)(sizeof(int16_t) * mChannels) : 0;
    }

  protected:
    bool DoInit() override {
        // the E7 only does stereo; 5.1 settings get downmixed upstream of us
        mChannels = 2;
        return e7fe_audio_open(GetSampleRate(), mChannels) != 0;
    }

    void DoClose() override {
        if (mChannels) {
            e7fe_audio_close();
            mChannels = 0;
        }
    }

    void DoPlay(const uint8_t* buf, size_t len) override {
        // same overflow guard as the SDL player: drop rather than build latency
        if (Buffered() < 6000) {
            e7fe_audio_write(buf, (int)len);
        }
    }

  private:
    int32_t mChannels = 0;
};
} // namespace

std::shared_ptr<AudioPlayer> E7CreateAudioPlayer(AudioSettings settings) {
    settings.ChannelSetting = AudioChannelsSetting::audioStereo;
    return std::make_shared<E7AudioPlayer>(settings);
}
} // namespace Ship
