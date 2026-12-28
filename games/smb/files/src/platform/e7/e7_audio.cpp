// NES APU synthesis for the E7 port: the same Nes_Snd_Emu setup as audio_sdl.cpp,
// minus SDL. The frontend pulls the samples out after every frame.
#include "e7_audio.h"
#include "nes_apu/Nes_Apu.h"

#include <stdint.h>

namespace {

class NesAudio {
public:
  explicit NesAudio(int32_t samplerate) : _buf(), _apu(), _clock(0), _frame(0), _valid(false) {
    _buf.clock_rate(1789773);
    if (_buf.set_sample_rate(samplerate)) {
      return;
    }
    _apu.dmc_reader = null_dmc_reader;
    _apu.set_output(&_buf);
    _valid = true;
  }

  bool valid() const { return _valid; }

  void write_register(uint16_t addr, uint8_t data) {
    _apu.write_register(_clock, addr, data);
    _clock += 4;
  }

  int end_frame(int16_t *out, size_t count) {
    _clock = 0;
    // 29780.5 clocks per NTSC frame on average
    _frame = (_frame + 1) % 2;
    blip_time_t len = _frame == 0 ? 29780 : 29781;
    _apu.end_frame(len);
    _buf.end_frame(len);
    return _buf.read_samples(out, count);
  }

private:
  static int null_dmc_reader(int) { return 0x55; }

  Blip_Buffer _buf;
  Nes_Apu _apu;
  blip_time_t _clock;
  int _frame;
  bool _valid;
};

NesAudio *g_audio = 0;

} // namespace

extern "C" {

int e7audio_init(int samplerate) {
  g_audio = new NesAudio(samplerate);
  if (!g_audio->valid()) {
    delete g_audio;
    g_audio = 0;
    return 0;
  }
  return 1;
}

void e7audio_fini(void) {
  delete g_audio;
  g_audio = 0;
}

void e7audio_write_register(uint16_t addr, uint8_t data) {
  if (g_audio) g_audio->write_register(addr, data);
}

int e7audio_end_frame(int16_t *out, int max) {
  return g_audio ? g_audio->end_frame(out, (size_t)max) : 0;
}

} // extern "C"
