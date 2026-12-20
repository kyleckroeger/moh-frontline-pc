// --audio-probe: measures the time from AX mixing a frame to the sound leaving Windows' mixer, with a loopback
// capture of the default output device. AX's mix is replaced by silence with a quiet click every quarter of a second
// or so; the capture finds each click and its time stamp. Whatever else plays on the PC at the same time spoils it.

#define _WIN32_WINNT 0x0A00
#include <windows.h>
// clang-format off
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <ksmedia.h>
// clang-format on

#include "audio_probe.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

namespace pc::probe {
namespace {

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT and _PCM, which ksmedia.h only declares.
constexpr GUID kSubtypeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr GUID kSubtypePcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

using Clock = std::chrono::steady_clock;

std::atomic<bool> g_on;
bool g_tone;         // a steady tone instead, and the capture looks for gaps in it
double g_phase;      // AX's thread only
std::atomic<u32> g_gaps;
std::atomic<u32> g_gapSamples;
std::atomic<u32> g_captureGlitches;
int g_captureRate;
std::atomic<long long> g_clickAt;  // steady_clock ns when the waiting click was mixed; 0 if none waits
std::atomic<bool> g_clickVoice;    // it marks a voice's start, and g_clickAt is when the voice was started
u32 g_frames;                      // AX's thread only
u32 g_nextClick = 100;
std::mutex g_lock;
std::vector<double> g_delays;  // ms, since the last report
std::vector<double> g_voiceDelays;

long long nowNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }

void capture() {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  IMMDeviceEnumerator* enumerator = nullptr;
  IMMDevice* device = nullptr;
  IAudioClient* client = nullptr;
  IAudioCaptureClient* cap = nullptr;
  WAVEFORMATEX* f = nullptr;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                              reinterpret_cast<void**>(&enumerator))) ||
      FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
      FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client))) ||
      FAILED(client->GetMixFormat(&f)) ||
      FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 2000000, 0, f, nullptr)) ||
      FAILED(client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&cap))) ||
      FAILED(client->Start())) {
    std::fprintf(stderr, "--audio-probe: no loopback capture of the sound device\n");
    return;
  }
  bool isFloat = f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
  if (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
    isFloat = IsEqualGUID(reinterpret_cast<WAVEFORMATEXTENSIBLE*>(f)->SubFormat, kSubtypeFloat);
  }
  if (!isFloat || f->wBitsPerSample != 32) {
    std::fprintf(stderr, "--audio-probe: the device's mix isn't 32-bit float\n");
    return;
  }
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  for (;;) {
    Sleep(1);
    UINT32 n = 0;
    while (SUCCEEDED(cap->GetNextPacketSize(&n)) && n > 0) {
      BYTE* data = nullptr;
      UINT32 frames = 0;
      DWORD flags = 0;
      UINT64 position = 0;
      UINT64 qpc = 0;
      if (FAILED(cap->GetBuffer(&data, &frames, &flags, &position, &qpc))) {
        break;
      }
      if (g_tone) {
        // Gaps: a millisecond or more of nothing once the tone has begun.
        static bool begun;
        static u32 zeros;
        if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) {
          g_captureGlitches.fetch_add(1, std::memory_order_relaxed);
        }
        const auto* s = reinterpret_cast<const float*>(data);
        for (UINT32 i = 0; i < frames; ++i) {
          const bool quiet = (flags & AUDCLNT_BUFFERFLAGS_SILENT) || std::fabs(s[i * f->nChannels]) < 1e-4f;
          if (quiet) {
            ++zeros;
            continue;
          }
          if (begun && zeros >= f->nSamplesPerSec / 1000) {
            g_gaps.fetch_add(1, std::memory_order_relaxed);
            g_gapSamples.fetch_add(zeros, std::memory_order_relaxed);
          }
          begun = true;
          zeros = 0;
        }
        g_captureRate = static_cast<int>(f->nSamplesPerSec);
        cap->ReleaseBuffer(frames);
        continue;
      }
      const long long clickAt = g_clickAt;
      if (clickAt != 0 && !(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
        const auto* s = reinterpret_cast<const float*>(data);
        for (UINT32 i = 0; i < frames; ++i) {
          if (std::fabs(s[i * f->nChannels]) > 0.01f) {
            const double at = qpc * 100.0 + i * 1e9 / f->nSamplesPerSec;
            const double ms = (at - clickAt) / 1e6;
            g_clickAt = 0;
            if (ms > 0 && ms < 500) {
              const std::lock_guard lock(g_lock);
              (g_clickVoice ? g_voiceDelays : g_delays).push_back(ms);
            }
            break;
          }
        }
      }
      cap->ReleaseBuffer(frames);
    }
  }
}

}  // namespace

void start(bool tone) {
  g_tone = tone;
  g_on = true;
  std::thread(capture).detach();
}

bool on() { return g_on; }

void mark(s16* samples, u32 count, long long voiceStart) {
  if (g_tone) {
    for (u32 i = 0; i < count; ++i) {
      samples[i * 2] = samples[i * 2 + 1] = static_cast<s16>(1000 * std::sin(g_phase));
      g_phase = std::fmod(g_phase + 2 * 3.14159265358979 * 750 / 32000, 2 * 3.14159265358979);
    }
    return;
  }
  std::fill(samples, samples + count * 2, s16{0});
  ++g_frames;
  if (g_clickAt != 0) {
    return;
  }
  if (voiceStart != 0) {
    // A voice started: a click where it would be heard, timed from its start.
    g_clickVoice = true;
    samples[0] = samples[1] = 3000;
    g_clickAt = voiceStart;
    return;
  }
  if (g_frames < g_nextClick) {
    return;
  }
  g_nextClick = g_frames + 43 + g_frames % 17;  // about a quarter of a second, not in step with the device's periods
  g_clickVoice = false;
  samples[0] = samples[1] = 3000;
  g_clickAt = nowNs();
}

namespace {
std::string summary(const char* what, std::vector<double>& d) {
  if (d.empty()) {
    return std::string(what) + " none";
  }
  std::sort(d.begin(), d.end());
  double sum = 0;
  for (double x : d) {
    sum += x;
  }
  char text[160];
  std::snprintf(text, sizeof text, "%s %zu, %.1f ms (%.1f-%.1f, median %.1f)", what, d.size(), sum / d.size(),
                d.front(), d.back(), d[d.size() / 2]);
  return text;
}
}  // namespace

std::string report() {
  if (g_tone) {
    char text[160];
    const u32 samples = g_gapSamples.exchange(0);
    std::snprintf(text, sizeof text, "probe: %u gaps in the tone out of Windows' mixer (%.1f ms); %u capture glitches",
                  g_gaps.exchange(0), g_captureRate > 0 ? samples * 1000.0 / g_captureRate : 0.0,
                  g_captureGlitches.exchange(0));
    return text;
  }
  std::vector<double> d;
  std::vector<double> v;
  {
    const std::lock_guard lock(g_lock);
    d.swap(g_delays);
    v.swap(g_voiceDelays);
  }
  return "probe, out of Windows' mixer: from a frame's mix: " + summary("clicks", d) +
         "; from a voice's start: " + summary("voices", v);
}

}  // namespace pc::probe
