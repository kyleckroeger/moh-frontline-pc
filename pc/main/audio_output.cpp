#include "audio_output.hpp"

#include "audio_probe.hpp"
#include "wasapi_output.hpp"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_init.h>
#include <pc/ax.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <cstring>

namespace pc {
namespace {

constexpr int kRate = 32000;
constexpr int kChannels = 2;
constexpr int kSampleBytes = kChannels * sizeof(s16);

SDL_AudioStream* stream;  // --audio-output sdl
bool wasapiOpen;          // the others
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
  if (wasapiOpen) {
    return wasapi::slack(true);
  }
  if (stream == nullptr) {
    return -1;
  }
  const int bytes = SDL_GetAudioStreamQueued(stream);
  return bytes < 0 ? -1 : bytes / kSampleBytes;
}

double ms(double samples) { return samples * 1000.0 / kRate; }
int toSamples(int ms) { return ms * kRate / 1000; }

// How much AX keeps queued for the device (SDL), or how long before the device needs them it mixes its frames
// (WASAPI: the lead). It starts at the setting. With SDL an underrun raises it by 5 ms (at most once a second, since one
// stall of the game, a load, can't be covered anyway). With WASAPI a frame ready less than a millisecond before the
// device took it, or too late, raises the lead at once towards what that frame needed and 2 ms more, by 1 to 3 ms: game
// code that takes AX's interrupts late under load, or on a slow PC, sets it. Each 10 s without either lowers it again: SDL by a step,
// WASAPI by a quarter of the way to the setting, at least 1 ms.
// The device's requests come on SDL's thread; the frames on AX's.
using Clock = std::chrono::steady_clock;
int stepMs = 5;  // 1 with WASAPI
int mostMs = 100;
int leastTarget;
std::atomic<int> target;
std::atomic<Clock::rep> lastUnderrun;
Clock::time_point lastRaise;  // SDL's thread only
Clock::time_point lastChange;  // AX's frames only

void setTarget(int samples) {
  target = samples;
  pcAXSetQueueTarget(samples);
}

void raiseTarget(Clock::time_point now) {
  lastUnderrun = now.time_since_epoch().count();
  if (now - lastRaise < std::chrono::seconds(1)) {
    return;
  }
  lastRaise = now;
  setTarget(std::min(target.load() + toSamples(stepMs), toSamples(mostMs)));
}

// WASAPI: a frame needed `neededMs` of the lead (the lead less how long before the device took it it was ready).
void raiseLead(Clock::time_point now, double neededMs) {
  lastUnderrun = now.time_since_epoch().count();
  // At most 3 ms at a time: a stall of the game longer than that (a hitch, a load) is seldom, and a long lead would make
  // every sound late for it.
  const int wanted = toSamples(static_cast<int>(std::ceil(neededMs)) + 2);
  const int raised =
      std::min({std::max(target.load() + toSamples(1), wanted), target.load() + toSamples(3), toSamples(mostMs)});
  if (raised > target) {
    setTarget(raised);
  }
}

void lowerTarget(Clock::time_point now) {
  const auto clean = std::chrono::seconds(10);
  if (target <= leastTarget || now - Clock::time_point(Clock::duration(lastUnderrun.load())) < clean ||
      now - lastChange < clean) {
    return;
  }
  lastChange = now;
  // WASAPI: a quarter of the way back down, at least a step, so one stall doesn't hold a long lead for minutes.
  const int step = std::max(toSamples(stepMs), stepMs == 1 ? (target - leastTarget) / 4 : 0);
  setTarget(std::max(target.load() - step, leastTarget));
}

// --audio-stats.
bool statsOn;
std::atomic<u32> nearMisses;  // WASAPI: frames ready less than kNearMissMs before the device took them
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

// The statistics are printed on a thread of their own: writing to a pipe can block for longer than a frame lasts.
std::mutex printLock;
std::condition_variable printReady;
std::string printing;

void printLater(const char* line) {
  static std::once_flag started;
  std::call_once(started, [] {
    std::thread([] {
      std::unique_lock lock(printLock);
      for (;;) {
        printReady.wait(lock, [] { return !printing.empty(); });
        const std::string text = std::move(printing);
        printing.clear();
        lock.unlock();
        std::fputs(text.c_str(), stderr);
        lock.lock();
      }
    }).detach();
  });
  const std::lock_guard lock(printLock);
  printing += line;
  printReady.notify_one();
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
  const double startToMix = ax.starts > 0 ? ax.startToMixMs / ax.starts : 0;
  const double ahead = ms(queuedSum / std::max(writes, 1u));
  const double postToRun = ax.frames > 0 ? ax.postToRunMs / ax.frames : 0.0;
  char line[1024];
  if (wasapiOpen) {
    // A frame written now is taken with the next period that finds it; Windows' mixer passes it on a period later,
    // and the device adds what it says (the stream latency).
    const wasapi::Stats w = wasapi::takeStats();
    std::snprintf(line, sizeof line,
                 "audio: %.1f s, %u frames; WASAPI %s, period %.2f ms, buffer %.1f ms, %d Hz, %d channels, stream "
                 "latency %.1f ms; frames ready %.1f ms before their period (least %.1f); "
                 "woke up to %.1f ms late for a period (%u short reads); underruns %u in %u periods (%.1f ms silent), %u near misses, %u frames left out; %u voices started, %.1f ms to their first frame (at "
                 "most %.1f); frames waited %.2f ms for game code (at most %.1f, %u over 10 ms); lead %.0f ms; new "
                 "sound out of Windows' mixer about %.1f ms%s%s\n",
                 seconds, ax.frames, w.mode, w.periodMs, w.bufferMs, w.rate, w.channels, w.streamLatencyMs, w.marginMs,
                 w.leastMarginMs, w.lateWakeMs, w.shortReads, w.underruns, w.periods, w.missingMs, nearMisses.exchange(0), w.drops, ax.starts, startToMix,
                 ax.maxStartToMixMs, postToRun, ax.maxPostToRunMs, ax.waitsOver10Ms, ms(target),
                 startToMix + ahead + w.periodMs, probe::on() ? "; " : "", probe::on() ? probe::report().c_str() : "");
  } else {
    const double device = deviceRate > 0 ? deviceFrames * 1000.0 / deviceRate : 0;
    const int least = leastQueued.exchange(1 << 30);
    std::snprintf(line, sizeof line,
                 "audio: %.1f s, %u frames; queued ahead of a frame %.1f ms (%.1f-%.1f); device buffer %.1f ms "
                 "(%d at %d Hz); underruns %u of %u requests (%.1f ms missing), least queued when the device asked %.1f "
                 "ms; %u voices started, %.1f ms to their first frame (at most %.1f); frames waited %.2f ms for game "
                 "code (at most %.1f, %u over 10 ms); kept queued %.0f ms; new sound to device about %.1f ms%s%s\n",
                 seconds, ax.frames, ahead, ms(queuedMin), ms(queuedMax), device, deviceFrames, deviceRate,
                 underruns.exchange(0), requests.exchange(0),
                 ms(missingBytes.exchange(0) / static_cast<double>(kSampleBytes)),
                 least == 1 << 30 ? 0.0 : ms(least / static_cast<double>(kSampleBytes)), ax.starts, startToMix,
                 ax.maxStartToMixMs, postToRun, ax.maxPostToRunMs, ax.waitsOver10Ms, ms(target),
                 startToMix + ahead + device, probe::on() ? "; " : "", probe::on() ? probe::report().c_str() : "");
  }
  printLater(line);
  statsSince = now;
  writes = 0;
  queuedMin = 1 << 30;
  queuedMax = 0;
  queuedSum = 0;
}

long long seenUnderrun;  // WASAPI's last underrun, as AX's thread last saw it
constexpr double kNearMissMs = 1.0;

void write(const s16* samples, u32 count) {
  if (wav != nullptr) {
    writeWav(samples, count);
  }
  s16 marked[2 * 160];
  if (probe::on() && count <= 160) {
    std::copy(samples, samples + count * 2, marked);
    probe::mark(marked, count, pcAXFrameFirstStart());
    samples = marked;
  }
  if (stream == nullptr && !wasapiOpen) {
    return;
  }
  const int before = !statsOn ? 0 : wasapiOpen ? wasapi::slack(false) : queued();
  if (wasapiOpen) {
    wasapi::write(samples, count);
    const long long last = wasapi::lastUnderrun();
    const double margin = wasapi::lastMarginMs();
    if (margin < kNearMissMs) {
      // Nearly too late, or too late: more lead before it is.
      nearMisses.fetch_add(1, std::memory_order_relaxed);
      raiseLead(Clock::now(), ms(target) - margin);
    } else if (last != seenUnderrun) {
      raiseLead(Clock::time_point(Clock::duration(last)), ms(target) + 1);
    }
    seenUnderrun = last;
  } else {
    SDL_PutAudioStreamData(stream, samples, static_cast<int>(count * kSampleBytes));
  }
  started = true;
  lowerTarget(Clock::now());
  if (statsOn) {
    reportStats(before);
  }
}

constexpr pcAXOutput kOutput{queued, write};

bool openSdl() {
  // SDL converts to the device's format and follows the default device when it changes.
  const SDL_AudioSpec spec{SDL_AUDIO_S16, kChannels, kRate};
  if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
  }
  if (stream == nullptr) {
    std::fprintf(stderr, "no sound: %s\n", SDL_GetError());
    return false;
  }
  SDL_AudioSpec device{};
  SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &device, &deviceFrames);
  deviceRate = device.freq;
  SDL_SetAudioStreamGetCallback(stream, onDeviceRequest, nullptr);
  SDL_ResumeAudioStreamDevice(stream);
  return true;
}

}  // namespace

bool parseAudioOutput(const std::string& text, AudioOutput* out) {
  if (text == "shared") {
    *out = AudioOutput::Shared;
  } else if (text == "exclusive") {
    *out = AudioOutput::Exclusive;
  } else if (text == "sdl") {
    *out = AudioOutput::Sdl;
  } else {
    return false;
  }
  return true;
}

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
  if (play) {
    if (settings.output != AudioOutput::Sdl) {
      std::string why;
      wasapiOpen = wasapi::open(
          settings.output == AudioOutput::Exclusive ? wasapi::Mode::Exclusive : wasapi::Mode::Shared, &why);
      if (!wasapiOpen) {
        std::fprintf(stderr, "sound: WASAPI %s: %s; using SDL's output instead\n",
                     settings.output == AudioOutput::Exclusive ? "exclusive mode" : "shared mode", why.c_str());
      }
    }
    if (!wasapiOpen) {
      openSdl();
    }
  }
  // With WASAPI the target is the lead: how long before the device's next period AX starts mixing for it.
  stepMs = wasapiOpen ? 1 : 5;
  mostMs = wasapiOpen ? 30 : 100;
  const int least = settings.bufferMs > 0 ? settings.bufferMs : wasapiOpen ? kDefaultLeadMs : kDefaultBufferMs;
  leastTarget = toSamples(least);
  target = leastTarget;
  pcAXSetQueueTarget(leastTarget);
  if (stream != nullptr || wasapiOpen) {
    // The master volume is applied as the sound is converted for the device: after the
    // game's mix (and the .wav), outside game memory.
    // Squared, so the setting sounds about even: 50 is -12 dB.
    setMasterVolume(settings.masterVolume);
    statsOn = settings.stats;
    statsSince = Clock::now();
    if (settings.probe != 0) {
      probe::start(settings.probe == 2);
    }
  }
  if (stream != nullptr || wasapiOpen || wav != nullptr) {
    pcAXSetOutput(&kOutput);
  }
}

void setMasterVolume(int volume) {
  const float level = static_cast<float>(std::clamp(volume, 0, 100)) / 100.0f;
  if (wasapiOpen) {
    wasapi::setGain(level * level);
    return;
  }
  if (stream == nullptr) {
    return;
  }
  if (!SDL_SetAudioStreamGain(stream, level * level)) {
    std::fprintf(stderr, "can't set the master volume: %s\n", SDL_GetError());
  }
}

}  // namespace pc
