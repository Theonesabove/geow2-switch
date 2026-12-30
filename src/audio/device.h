#pragma once

#include <cstdint>
#include <vector>

namespace geow2::audio {

class AudioEngine;

// The audio output: SDL2 6-channel float at 48 kHz, the
// engine's 5.1 mix in SDL's 5.1 order (FL FR C LFE BL BR, which is the
// original's FL FR C LFE SL SR). SDL folds it down to the device's layout.
// SDL's audio thread pulls the frames from the engine, which renders
// whole blocks; what a pull leaves over waits in `buffer_`.
class AudioDevice {
 public:
  AudioDevice() = default;
  AudioDevice(const AudioDevice&) = delete;
  AudioDevice& operator=(const AudioDevice&) = delete;
  ~AudioDevice();

  // Opens the default output; false (and silence) when there is none.
  bool open(AudioEngine& engine);
  void close();

 private:
  static void feed(void* self, uint8_t* out, int len);

  AudioEngine* engine_ = nullptr;
  uint32_t device_ = 0;
  std::vector<float> buffer_;
};

}  // namespace geow2::audio
