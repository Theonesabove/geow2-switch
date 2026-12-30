#include "audio/device.h"

#include <SDL2/SDL.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "audio/engine.h"

namespace geow2::audio {

#ifdef __SWITCH__
extern "C" uint32_t svcGetCurrentProcessorNumber(void);  // libnx
#endif

AudioDevice::~AudioDevice() { close(); }

bool AudioDevice::open(AudioEngine& engine) {
  close();
  engine_ = &engine;
  buffer_.clear();
  SDL_AudioSpec want{};
  want.freq = kSampleRate;
  want.format = AUDIO_F32SYS;
  want.channels = 6;
  want.samples = 1024;
  want.callback = &AudioDevice::feed;
  want.userdata = this;
  // No changes allowed: SDL converts to the device (folding 5.1 to stereo).
  device_ = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
  if (!device_) {
    SDL_Log("no audio output: %s", SDL_GetError());
    return false;
  }
  SDL_PauseAudioDevice(device_, 0);
  return true;
}

void AudioDevice::close() {
  if (device_) SDL_CloseAudioDevice(device_);
  device_ = 0;
}

void SDLCALL AudioDevice::feed(void* self, uint8_t* out, int len) {
  auto* d = static_cast<AudioDevice*>(self);
  const uint64_t start = SDL_GetPerformanceCounter();
  const size_t want = size_t(len) / sizeof(float);
  if (!d->engine_) {
    std::memset(out, 0, size_t(len));
    return;
  }
  // Whole engine blocks until the pull is covered.
  while (d->buffer_.size() < want) {
    const size_t at = d->buffer_.size();
    d->buffer_.resize(at + size_t(kFrameSamples) * 6);
    d->engine_->render(d->buffer_.data() + at, size_t(kFrameSamples));
  }
  std::memcpy(out, d->buffer_.data(), want * sizeof(float));
  d->buffer_.erase(d->buffer_.begin(), d->buffer_.begin() + std::ptrdiff_t(want));
  // The mixer's cost, logged every 500 pulls (about 10 s) when GEOW2_ARGS
  // has --perf: on the Switch it competes with the game for a core.
  static const bool perf = [] {
    const char* a = std::getenv("GEOW2_ARGS");
    return a && std::strstr(a, "--perf");
  }();
  if (perf) {
    static uint64_t total = 0, worst = 0;
    static int pulls = 0;
    const uint64_t took = SDL_GetPerformanceCounter() - start;
    total += took;
    worst = std::max(worst, took);
    if (++pulls == 500) {
      const double ms = 1000.0 / double(SDL_GetPerformanceFrequency());
#ifdef __SWITCH__
      const int core = int(svcGetCurrentProcessorNumber());
#else
      const int core = -1;
#endif
      SDL_Log("audio: %d pulls of %zu frames, mixing %.2f ms mean, %.2f ms worst (core %d)", pulls, want / 6,
              double(total) * ms / pulls, double(worst) * ms, core);
      total = worst = 0;
      pulls = 0;
    }
  }
}

}  // namespace geow2::audio
