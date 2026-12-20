#include "audio_output.hpp"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_init.h>
#include <pc/ax.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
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

double ms(double samples) { return samples * 1000.0 / kRate; }
int toSamples(int ms) { return ms * kRate / 1000; }

// How much AX keeps queued for the device. It starts at the setting; an underrun
// raises it (at most once a second, since one stall of the game, a load, can't
// be covered anyway), and each 10 s without one lowers it again. The device's
// requests come on SDL's thread; the frames on AX's.
using Clock = std::chrono::steady_clock;
constexpr int kStepMs = 5;
constexpr int kMostMs = 100;
int leastTarget;
std::atomic<int> target;
std::atomic<Clock::rep> lastUnderrun;
Clock::time_point lastRaise;  // SDL's thread only
Clock::time_point lastChange;  // AX's frames only

void raiseTarget(Clock::time_point now) {
  lastUnderrun = now.time_since_epoch().count();
  if (now - lastRaise < std::chrono::seconds(1)) {
    return;
  }
  lastRaise = now;
  const int raised = std::min(target.load() + toSamples(kStepMs), toSamples(kMostMs));
  target = raised;
  pcAXSetQueueTarget(raised);
}

void lowerTarget(Clock::time_point now) {
  const auto clean = std::chrono::seconds(10);
  if (target <= leastTarget || now - Clock::time_point(Clock::duration(lastUnderrun.load())) < clean ||
      now - lastChange < clean) {
    return;
  }
  lastChange = now;
  const int lowered = std::max(target.load() - toSamples(kStepMs), leastTarget);
  target = lowered;
  pcAXSetQueueTarget(lowered);
}

// --audio-stats.
bool statsOn;
std::atomic<bool> started;          // the first frame is queued: shortfalls from here on are underruns
std::atomic<u32> requests;
std::atomic<u32> underruns;
std::atomic<u32> missingBytes;
std::atomic<int> leastQueued{1 << 30};  // the fewest bytes queued when the device asked for its part
Clock::time_point statsSince;
u32 writes;
int queuedMin = 1 << 30;
int queuedMax;
double queuedSum;
int deviceFrames;
int deviceRate;

void onDeviceRequest(void*, SDL_AudioStream*, int additional, int) {
  if (!started) {
    return;
  }
  requests.fetch_add(1, std::memory_order_relaxed);
  if (additional > 0) {
    underruns.fetch_add(1, std::memory_order_relaxed);
    missingBytes.fetch_add(static_cast<u32>(additional), std::memory_order_relaxed);
    raiseTarget(Clock::now());
  }
  if (!statsOn) {
    return;
  }
  const int now = SDL_GetAudioStreamQueued(stream);
  int least = leastQueued.load(std::memory_order_relaxed);
  while (now < least && !leastQueued.compare_exchange_weak(least, now, std::memory_order_relaxed)) {
  }
}

// Every 10 s: what is queued ahead of each frame as it is written (a new sound's
// wait), the device's buffer, underruns, and how long a started voice waits for
// its first frame.
void reportStats(int queuedBefore) {
  ++writes;
  queuedMin = std::min(queuedMin, queuedBefore);
  queuedMax = std::max(queuedMax, queuedBefore);
  queuedSum += queuedBefore;
  const auto now = Clock::now();
  if (now - statsSince < std::chrono::seconds(10)) {
    return;
  }
  pcAXStats ax;
  pcAXTakeStats(&ax);
  const double seconds = std::chrono::duration<double>(now - statsSince).count();
  const double device = deviceRate > 0 ? deviceFrames * 1000.0 / deviceRate : 0;
  const double startToMix = ax.starts > 0 ? ax.startToMixMs / ax.starts : 0;
  const int least = leastQueued.exchange(1 << 30);
  std::fprintf(stderr,
               "audio: %.1f s, %u frames; queued ahead of a frame %.1f ms (%.1f-%.1f); device buffer %.1f ms "
               "(%d at %d Hz); underruns %u of %u requests (%.1f ms missing), least queued when the device asked %.1f ms; %u voices "
               "started, %.1f ms to their first frame (at most %.1f); frames waited %.2f ms for game code (at most %.1f, %u over 10 ms); "
               "kept queued %.0f ms; new sound to device about %.1f ms\n",
               seconds, ax.frames, ms(queuedSum / std::max(writes, 1u)), ms(queuedMin), ms(queuedMax), device,
               deviceFrames, deviceRate, underruns.exchange(0), requests.exchange(0),
               ms(missingBytes.exchange(0) / static_cast<double>(kSampleBytes)),
               least == 1 << 30 ? 0.0 : ms(least / static_cast<double>(kSampleBytes)), ax.starts, startToMix,
               ax.maxStartToMixMs, ax.frames > 0 ? ax.postToRunMs / ax.frames : 0.0, ax.maxPostToRunMs, ax.waitsOver10Ms,
               ms(target), startToMix + ms(queuedSum / std::max(writes, 1u)) + device);
  statsSince = now;
  writes = 0;
  queuedMin = 1 << 30;
  queuedMax = 0;
  queuedSum = 0;
}

void write(const s16* samples, u32 count) {
  if (stream != nullptr) {
    const int before = statsOn ? queued() : 0;
    SDL_PutAudioStreamData(stream, samples, static_cast<int>(count * kSampleBytes));
    started = true;
    lowerTarget(Clock::now());
    if (statsOn) {
      reportStats(before);
    }
  }
  if (wav != nullptr) {
    writeWav(samples, count);
  }
}

constexpr pcAXOutput kOutput{queued, write};

}  // namespace

void initAudio(bool play, const std::string& dumpPath, const AudioSettings& settings) {
  if (!dumpPath.empty()) {
    wav = std::fopen(dumpPath.c_str(), "wb");
    if (wav == nullptr) {
      std::fprintf(stderr, "can't write %s: %s\n", dumpPath.c_str(), std::strerror(errno));
    } else {
      const WavHeader header = wavHeader();
      std::fwrite(header.data(), sizeof header, 1, wav);
    }
  }
  leastTarget = toSamples(settings.bufferMs);
  target = leastTarget;
  pcAXSetQueueTarget(leastTarget);
  if (play) {
    // SDL converts to the device's format and follows the default device when it changes.
    const SDL_AudioSpec spec{SDL_AUDIO_S16, kChannels, kRate};
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
      stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    }
    if (stream == nullptr) {
      std::fprintf(stderr, "no sound: %s\n", SDL_GetError());
    } else {
      // The master volume is applied as SDL converts for the device: after the
      // game's mix (and the .wav), outside game memory.
      // Squared, so the setting sounds about even: 50 is -12 dB.
      setMasterVolume(settings.masterVolume);
      statsOn = settings.stats;
      SDL_AudioSpec device{};
      SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &device, &deviceFrames);
      deviceRate = device.freq;
      statsSince = Clock::now();
      SDL_SetAudioStreamGetCallback(stream, onDeviceRequest, nullptr);
      SDL_ResumeAudioStreamDevice(stream);
    }
  }
  if (stream != nullptr || wav != nullptr) {
    pcAXSetOutput(&kOutput);
  }
}

void setMasterVolume(int volume) {
  if (stream == nullptr) {
    return;
  }
  const float level = static_cast<float>(std::clamp(volume, 0, 100)) / 100.0f;
  if (!SDL_SetAudioStreamGain(stream, level * level)) {
    std::fprintf(stderr, "can't set the master volume: %s\n", SDL_GetError());
  }
}

}  // namespace pc
