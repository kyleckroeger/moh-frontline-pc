#include "audio_output.hpp"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_init.h>
#include <pc/ax.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>

namespace pc {
namespace {

constexpr int kRate = 32000;
constexpr int kChannels = 2;
constexpr int kSampleBytes = kChannels * sizeof(s16);

SDL_AudioStream* stream;
std::FILE* wav;
u32 wavBytes;

using WavHeader = std::array<u32, 11>;

WavHeader wavHeader() {
  return {0x46464952, 36 + wavBytes, 0x45564157,  // RIFF, size, WAVE
          0x20746D66, 16, 1 | kChannels << 16,    // "fmt ", its size, PCM
          kRate, kRate * kSampleBytes, kSampleBytes | 16 << 16,
          0x61746164, wavBytes};  // data, size
}

// The sizes are brought up to date every second, so the file is good however the game ends.
void writeWav(const s16* samples, u32 count) {
  std::fwrite(samples, kSampleBytes, count, wav);
  wavBytes += count * kSampleBytes;
  if (wavBytes % (kRate * kSampleBytes) == 0) {
    const WavHeader header = wavHeader();
    std::fseek(wav, 0, SEEK_SET);
    std::fwrite(header.data(), sizeof header, 1, wav);
    std::fseek(wav, 0, SEEK_END);
    std::fflush(wav);
  }
}

int queued() {
  if (stream == nullptr) {
    return -1;
  }
  const int bytes = SDL_GetAudioStreamQueued(stream);
  return bytes < 0 ? -1 : bytes / kSampleBytes;
}

void write(const s16* samples, u32 count) {
  if (stream != nullptr) {
    SDL_PutAudioStreamData(stream, samples, static_cast<int>(count * kSampleBytes));
  }
  if (wav != nullptr) {
    writeWav(samples, count);
  }
}

constexpr pcAXOutput kOutput{queued, write};

}  // namespace

void initAudio(bool play, const std::string& dumpPath) {
  if (!dumpPath.empty()) {
    wav = std::fopen(dumpPath.c_str(), "wb");
    if (wav == nullptr) {
      std::fprintf(stderr, "can't write %s: %s\n", dumpPath.c_str(), std::strerror(errno));
    } else {
      const WavHeader header = wavHeader();
      std::fwrite(header.data(), sizeof header, 1, wav);
    }
  }
  if (play) {
    // SDL converts to the device's format and follows the default device when it changes.
    const SDL_AudioSpec spec{SDL_AUDIO_S16, kChannels, kRate};
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
      stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    }
    if (stream == nullptr) {
      std::fprintf(stderr, "no sound: %s\n", SDL_GetError());
    } else {
      SDL_ResumeAudioStreamDevice(stream);
    }
  }
  if (stream != nullptr || wav != nullptr) {
    pcAXSetOutput(&kOutput);
  }
}

}  // namespace pc
