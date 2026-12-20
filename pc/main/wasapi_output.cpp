// Sound output straight to WASAPI.
//
// Windows' shared mode takes each program's sound a period at a time (10 ms on most drivers; some offer less through
// IAudioClient3) and then needs about another period to mix it and pass it on. Whatever waits in the stream's buffer
// before the period that takes it is delay added on top. SDL's output kept 20 ms queued in its stream and more in its
// own buffers: a new sound took about 45 to 55 ms to leave Windows' mixer (--audio-probe).
//
// Here AX is asked for its frames just in time instead: the device thread learns when each period is taken (the
// stream's event), and slack() tells AX's frame clock how long until the next period would find too little. AX mixes
// when that drops below its target (the lead: the time its frames need to be mixed, plus a margin for game code that
// takes its interrupts late), and each frame goes into the device's buffer at once. A sound started in game code is
// then mixed into the next pair of frames and heard about a period and the lead later. An underrun, a period that
// found too little, shows as the device's clock falling behind the wall clock (IAudioClock stops while the stream
// starves); audio_output.cpp raises the lead after one.
//
// Exclusive mode, an option, takes the device for the game alone at its shortest period (often 3 ms): the device
// asks for a whole buffer at each period, filled here from what AX has mixed.
//
// The device's own format and rate: SDL converts AX's 32 kHz stereo to them (an audio stream with no device). The
// thread follows the default device when it changes and reopens one that goes away.

#define _WIN32_WINNT 0x0A00
#include <windows.h>
// clang-format off
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <ksmedia.h>
// clang-format on

#include "wasapi_output.hpp"

#include <pc/ax.h>

#include <SDL3/SDL_audio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pc::wasapi {
namespace {

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT and _PCM, which ksmedia.h only declares.
constexpr GUID kSubtypeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr GUID kSubtypePcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

using Clock = std::chrono::steady_clock;
constexpr int kRate = 32000;

template <typename T>
void release(T*& p) {
  if (p != nullptr) {
    p->Release();
    p = nullptr;
  }
}

long long nowNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }

// QueryPerformanceCounter in 100 ns units, as IAudioClock gives it, to steady_clock nanoseconds (which is QPC on Windows).
long long qpc100nsToNs(UINT64 t) { return static_cast<long long>(t) * 100; }

Mode g_mode;
std::thread g_thread;
HANDLE g_dataEvent;  // AX wrote: copy it to the device (shared mode)

// The device, as the device thread opened it. The converter and the timing below are read by AX's threads too.
std::mutex g_lock;  // the converter's lifetime
SDL_AudioStream* g_converter;
float g_gain = 1.0f;
int g_frameBytes;
std::atomic<bool> g_open;
std::atomic<long long> g_periodNs;
std::atomic<int> g_periodFrames;
std::atomic<long long> g_anchorNs;   // when a period was taken; the next are a period apart
std::atomic<int> g_paddingFrames;    // shared mode: in the device's buffer, as of the last period or copy

// Frames two at a time (a 10 ms period): the game's sound driver starts voices after every other frame
// (pcAXStartPhase), and a new voice is heard soonest when that frame is the first of its pair, so the second, mixed
// straight after, has it. Otherwise it waits for the next pair, 10 ms. Only the number of frames the device has taken
// decides where the pairs start, so to move them a frame is left out, crossfaded into the next. That happens once
// after something upset the pairs (an underrun), seldom: a 5 ms splice is hard to hear, a 10 ms wait on every new
// sound easy to feel.
std::atomic<bool> g_wantDrop;
std::atomic<long long> g_lastDrop;  // at most one each 2 s, whatever goes wrong
std::atomic<bool> g_dropArmed;      // the next pair starts early, for the third frame
constexpr long long kDropExtraNs = 5'000'000;

// Device thread only.
IMMDeviceEnumerator* g_enumerator;
IMMDevice* g_device;
IAudioClient* g_client;
IAudioRenderClient* g_render;
IAudioClock* g_clock;
HANDLE g_event;
UINT32 g_bufferFrames;
UINT64 g_clockFreq;
std::wstring g_deviceId;
long long g_prevLagNs;
bool g_havePrevLag;
long long g_leastLate = LLONG_MAX;  // notePeriod
int g_lateCount;
bool g_lowLatency;
long long g_lastEvent;  // exclusive mode

// Stats.
std::atomic<u32> s_periods;
std::atomic<u32> s_underruns;
std::atomic<long long> s_missingNs;
std::atomic<long long> s_lastUnderrun;
std::atomic<u32> s_reopens;
std::atomic<int> s_rate;
std::atomic<int> s_channels;
std::atomic<long long> s_bufferNs;
std::atomic<long long> s_latencyNs;
std::atomic<bool> s_started;  // AX has written: from here on a starved period is an underrun
std::atomic<u32> s_drops;
std::atomic<long long> s_marginSum;
std::atomic<u32> s_marginCount;
std::atomic<long long> s_marginLeast{LLONG_MAX};
std::atomic<long long> s_lastMargin{1'000'000'000};  // shared mode only
std::atomic<long long> s_lateWake;
std::atomic<u32> s_shortReads;  // the converter gave less than it said it had  // the device thread woke this late for a period, at most

void underrun(long long missingNs) {
  if (!s_started) {
    return;
  }
  s_underruns.fetch_add(1, std::memory_order_relaxed);
  s_missingNs.fetch_add(missingNs, std::memory_order_relaxed);
  s_lastUnderrun = Clock::now().time_since_epoch().count();
}

std::wstring defaultDeviceId() {
  IMMDevice* device = nullptr;
  std::wstring id;
  if (SUCCEEDED(g_enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))) {
    LPWSTR text = nullptr;
    if (SUCCEEDED(device->GetId(&text))) {
      id = text;
      CoTaskMemFree(text);
    }
    device->Release();
  }
  return id;
}

void closeDevice() {
  g_open = false;
  if (g_client != nullptr) {
    g_client->Stop();
  }
  release(g_clock);
  release(g_render);
  release(g_client);
  release(g_device);
  const std::lock_guard lock(g_lock);
  if (g_converter != nullptr) {
    SDL_DestroyAudioStream(g_converter);
    g_converter = nullptr;
  }
}

// The SDL format of a device format, or SDL_AUDIO_UNKNOWN.
SDL_AudioFormat sdlFormat(const WAVEFORMATEX* f) {
  bool isFloat = f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
  bool isPcm = f->wFormatTag == WAVE_FORMAT_PCM;
  if (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
    const auto* x = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(f);
    isFloat = IsEqualGUID(x->SubFormat, kSubtypeFloat);
    isPcm = IsEqualGUID(x->SubFormat, kSubtypePcm);
  }
  if (isFloat && f->wBitsPerSample == 32) {
    return SDL_AUDIO_F32LE;
  }
  if (isPcm && f->wBitsPerSample == 16) {
    return SDL_AUDIO_S16LE;
  }
  if (isPcm && f->wBitsPerSample == 32) {
    return SDL_AUDIO_S32LE;  // 24 bits in 32 too: the low byte is ignored
  }
  return SDL_AUDIO_UNKNOWN;
}

WAVEFORMATEXTENSIBLE makeFormat(int rate, int channels, bool isFloat, int bits, int validBits) {
  WAVEFORMATEXTENSIBLE x{};
  x.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
  x.Format.nChannels = static_cast<WORD>(channels);
  x.Format.nSamplesPerSec = static_cast<DWORD>(rate);
  x.Format.wBitsPerSample = static_cast<WORD>(bits);
  x.Format.nBlockAlign = static_cast<WORD>(channels * bits / 8);
  x.Format.nAvgBytesPerSec = x.Format.nSamplesPerSec * x.Format.nBlockAlign;
  x.Format.cbSize = sizeof x - sizeof x.Format;
  x.Samples.wValidBitsPerSample = static_cast<WORD>(validBits);
  x.dwChannelMask = channels == 2 ? KSAUDIO_SPEAKER_STEREO
                    : channels == 6 ? KSAUDIO_SPEAKER_5POINT1
                    : channels == 8 ? KSAUDIO_SPEAKER_7POINT1_SURROUND
                    : channels == 4 ? KSAUDIO_SPEAKER_QUAD
                                    : 0;
  x.SubFormat = isFloat ? kSubtypeFloat : kSubtypePcm;
  return x;
}

// Exclusive mode: the first of these the device takes, at its own rate and channels, then in stereo.
bool exclusiveFormat(const WAVEFORMATEX* mix, WAVEFORMATEXTENSIBLE* out) {
  const int rates[] = {static_cast<int>(mix->nSamplesPerSec), 48000, 44100};
  const int channels[] = {mix->nChannels, 2};
  struct Kind {
    bool isFloat;
    int bits;
    int valid;
  };
  const Kind kinds[] = {{true, 32, 32}, {false, 32, 32}, {false, 32, 24}, {false, 16, 16}};
  for (int rate : rates) {
    for (int ch : channels) {
      for (const Kind& k : kinds) {
        WAVEFORMATEXTENSIBLE x = makeFormat(rate, ch, k.isFloat, k.bits, k.valid);
        if (g_client->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &x.Format, nullptr) == S_OK) {
          *out = x;
          return true;
        }
      }
    }
  }
  return false;
}

bool openDevice(std::string* why) {
  auto fail = [&](const char* what, HRESULT hr) {
    if (why != nullptr) {
      char text[128];
      std::snprintf(text, sizeof text, "%s failed (0x%08lx)", what, static_cast<unsigned long>(hr));
      *why = text;
    }
    closeDevice();
    return false;
  };
  HRESULT hr = g_enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &g_device);
  if (FAILED(hr)) {
    return fail("finding the default sound device", hr);
  }
  LPWSTR id = nullptr;
  if (SUCCEEDED(g_device->GetId(&id))) {
    g_deviceId = id;
    CoTaskMemFree(id);
  }
  hr = g_device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&g_client));
  if (FAILED(hr)) {
    return fail("IMMDevice::Activate", hr);
  }
  WAVEFORMATEX* mix = nullptr;
  hr = g_client->GetMixFormat(&mix);
  if (FAILED(hr)) {
    return fail("IAudioClient::GetMixFormat", hr);
  }
  WAVEFORMATEXTENSIBLE chosen{};
  std::memcpy(&chosen, mix, std::min<size_t>(sizeof chosen, sizeof(WAVEFORMATEX) + mix->cbSize));
  REFERENCE_TIME defaultPeriod = 0;
  REFERENCE_TIME minPeriod = 0;
  g_client->GetDevicePeriod(&defaultPeriod, &minPeriod);
  g_lowLatency = false;
  UINT32 periodFrames = 0;
  if (g_mode == Mode::Exclusive) {
    if (!exclusiveFormat(mix, &chosen)) {
      CoTaskMemFree(mix);
      return fail("finding a format for exclusive mode", AUDCLNT_E_UNSUPPORTED_FORMAT);
    }
    CoTaskMemFree(mix);
    REFERENCE_TIME period = minPeriod;
    hr = g_client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, period,
                              &chosen.Format, nullptr);
    if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
      // Some drivers want the buffer aligned: the size they offer, as a period.
      UINT32 frames = 0;
      g_client->GetBufferSize(&frames);
      period = static_cast<REFERENCE_TIME>(10000.0 * 1000 * frames / chosen.Format.nSamplesPerSec + 0.5);
      release(g_client);
      hr = g_device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&g_client));
      if (SUCCEEDED(hr)) {
        hr = g_client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, period,
                                  &chosen.Format, nullptr);
      }
    }
    if (FAILED(hr)) {
      return fail("IAudioClient::Initialize in exclusive mode", hr);
    }
    g_client->GetBufferSize(&g_bufferFrames);
    periodFrames = g_bufferFrames;
  } else {
    // The shortest period the driver offers in shared mode (IAudioClient3, Windows 10), else its default.
    IAudioClient3* client3 = nullptr;
    if (SUCCEEDED(g_client->QueryInterface(__uuidof(IAudioClient3), reinterpret_cast<void**>(&client3)))) {
      UINT32 def = 0, fundamental = 0, least = 0, most = 0;
      if (SUCCEEDED(client3->GetSharedModeEnginePeriod(mix, &def, &fundamental, &least, &most)) && least < def &&
          SUCCEEDED(client3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, least, mix, nullptr))) {
        g_lowLatency = true;
        periodFrames = least;
      }
      client3->Release();
    }
    if (!g_lowLatency) {
      hr = g_client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, mix, nullptr);
      if (FAILED(hr)) {
        CoTaskMemFree(mix);
        return fail("IAudioClient::Initialize", hr);
      }
      periodFrames = static_cast<UINT32>((defaultPeriod * mix->nSamplesPerSec + 5000000) / 10000000);
    }
    CoTaskMemFree(mix);
    g_client->GetBufferSize(&g_bufferFrames);
  }
  const WAVEFORMATEX& f = chosen.Format;
  const SDL_AudioFormat format = sdlFormat(&f);
  if (format == SDL_AUDIO_UNKNOWN) {
    return fail("the device's format", AUDCLNT_E_UNSUPPORTED_FORMAT);
  }
  hr = g_client->SetEventHandle(g_event);
  if (FAILED(hr)) {
    return fail("IAudioClient::SetEventHandle", hr);
  }
  hr = g_client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&g_render));
  if (FAILED(hr)) {
    return fail("IAudioClient::GetService(IAudioRenderClient)", hr);
  }
  hr = g_client->GetService(__uuidof(IAudioClock), reinterpret_cast<void**>(&g_clock));
  if (FAILED(hr)) {
    return fail("IAudioClient::GetService(IAudioClock)", hr);
  }
  g_clock->GetFrequency(&g_clockFreq);
  REFERENCE_TIME latency = 0;
  g_client->GetStreamLatency(&latency);

  const SDL_AudioSpec src{SDL_AUDIO_S16, 2, kRate};
  const SDL_AudioSpec dst{format, f.nChannels, static_cast<int>(f.nSamplesPerSec)};
  SDL_AudioStream* converter = SDL_CreateAudioStream(&src, &dst);
  if (converter == nullptr) {
    return fail("SDL_CreateAudioStream", E_FAIL);
  }
  g_frameBytes = f.nBlockAlign;
  // The resampler holds back a few samples until it has those after them. Some silence first, all but a few frames
  // of it dropped: then each frame AX writes makes as many device frames available as it lasts, and two make a 10 ms
  // period, not one less than it, which would take a third frame and 5 ms more delay.
  {
    s16 zeros[2 * 320] = {};
    SDL_PutAudioStreamData(converter, zeros, sizeof zeros);
    int extra = SDL_GetAudioStreamAvailable(converter) / g_frameBytes - 4;
    std::vector<unsigned char> drop(static_cast<size_t>(std::max(extra, 0)) * g_frameBytes);
    if (extra > 0) {
      SDL_GetAudioStreamData(converter, drop.data(), static_cast<int>(drop.size()));
    }
  }
  {
    const std::lock_guard lock(g_lock);
    g_converter = converter;
    SDL_SetAudioStreamGain(g_converter, g_gain);
  }

  // Silence until AX's first frames: a period's worth (shared), the whole buffer (exclusive).
  const UINT32 prime = g_mode == Mode::Exclusive ? g_bufferFrames : std::min(periodFrames, g_bufferFrames);
  BYTE* data = nullptr;
  if (SUCCEEDED(g_render->GetBuffer(prime, &data))) {
    g_render->ReleaseBuffer(prime, AUDCLNT_BUFFERFLAGS_SILENT);
  }
  g_periodFrames = static_cast<int>(periodFrames);
  g_periodNs = static_cast<long long>(periodFrames) * 1'000'000'000LL / f.nSamplesPerSec;
  g_paddingFrames = g_mode == Mode::Exclusive ? 0 : static_cast<int>(prime);
  g_havePrevLag = false;
  g_leastLate = LLONG_MAX;
  g_lateCount = 0;
  g_lastEvent = 0;
  s_rate = static_cast<int>(f.nSamplesPerSec);
  s_channels = f.nChannels;
  s_bufferNs = static_cast<long long>(g_bufferFrames) * 1'000'000'000LL / f.nSamplesPerSec;
  s_latencyNs = latency * 100;
  hr = g_client->Start();
  if (FAILED(hr)) {
    return fail("IAudioClient::Start", hr);
  }
  g_anchorNs = nowNs();
  g_open = true;
  return true;
}

// The period's grid: the event comes as the device takes a period, or later if this thread woke late, which under load
// can be several milliseconds. An early event moves the grid back at once. Later ones only count through their least
// lateness over half a second, which then moves it on: that follows the device's clock drifting against the PC's,
// while late wakes don't shift it.
void notePeriod(long long now) {
  const long long period = g_periodNs;
  const long long anchor = g_anchorNs;
  // The period this event is for: up to three quarters of a period late counts as late, not as early for the next.
  const long long n = std::max<long long>(1, (now - anchor + period / 4) / period);
  const long long predicted = anchor + n * period;
  const long long err = now - predicted;
  if (err < 0) {
    g_anchorNs = now;
    g_leastLate = LLONG_MAX;
    g_lateCount = 0;
    return;
  }
  g_anchorNs = predicted;
  s_lateWake = std::max(s_lateWake.load(), err);
  g_leastLate = std::min(g_leastLate, err);
  if (++g_lateCount >= 50) {
    g_anchorNs = predicted + g_leastLate;
    g_leastLate = LLONG_MAX;
    g_lateCount = 0;
  }
}

// Shared mode: the device's clock stops while the stream starves, so it falls behind the wall clock by the time the
// device played silence.
void checkClock() {
  UINT64 position = 0;
  UINT64 at = 0;
  if (FAILED(g_clock->GetPosition(&position, &at)) || g_clockFreq == 0) {
    return;
  }
  const long long lag = qpc100nsToNs(at) - static_cast<long long>(position * 1'000'000'000.0 / g_clockFreq);
  // The clock's reading wanders by a millisecond or so under load; a starved period stops it for longer.
  if (g_havePrevLag && position > 0 && lag - g_prevLagNs > 3'000'000) {
    underrun(lag - g_prevLagNs);
  }
  g_prevLagNs = lag;
  g_havePrevLag = position > 0;
}

// Shared mode: whatever AX has mixed goes into the device's buffer.
HRESULT copyShared() {
  UINT32 padding = 0;
  HRESULT hr = g_client->GetCurrentPadding(&padding);
  if (FAILED(hr)) {
    return hr;
  }
  int available = 0;
  {
    const std::lock_guard lock(g_lock);
    available = SDL_GetAudioStreamAvailable(g_converter) / g_frameBytes;
  }
  const UINT32 n = std::min<UINT32>(g_bufferFrames - padding, static_cast<UINT32>(std::max(available, 0)));
  if (n > 0) {
    BYTE* data = nullptr;
    hr = g_render->GetBuffer(n, &data);
    if (FAILED(hr)) {
      return hr;
    }
    UINT32 frames = 0;
    {
      // With the padding, so slack() never sees the frames in neither. The converter may give less than it said it
      // had: only what it gave goes to the device, never silence in its place.
      const std::lock_guard lock(g_lock);
      const int got = SDL_GetAudioStreamData(g_converter, data, static_cast<int>(n) * g_frameBytes);
      frames = static_cast<UINT32>(std::max(got, 0) / g_frameBytes);
      if (frames < n) {
        s_shortReads.fetch_add(1, std::memory_order_relaxed);
      }
      g_paddingFrames = static_cast<int>(padding + frames);
    }
    return g_render->ReleaseBuffer(frames, 0);
  }
  const std::lock_guard lock(g_lock);
  g_paddingFrames = static_cast<int>(padding);
  return S_OK;
}

// Exclusive mode: the device wants its whole buffer at each period. A period this thread didn't wake for plays the
// buffer again.
HRESULT fillExclusive() {
  const long long now = nowNs();
  if (g_lastEvent != 0 && s_started) {
    const long long missed = (now - g_lastEvent + g_periodNs / 4) / g_periodNs - 1;  // two periods apart: one missed
    if (missed > 0) {
      underrun(missed * g_periodNs);
    }
  }
  g_lastEvent = now;
  BYTE* data = nullptr;
  HRESULT hr = g_render->GetBuffer(g_bufferFrames, &data);
  if (FAILED(hr)) {
    return hr;
  }
  const int want = static_cast<int>(g_bufferFrames) * g_frameBytes;
  int got = 0;
  {
    const std::lock_guard lock(g_lock);
    got = std::max(SDL_GetAudioStreamData(g_converter, data, want), 0);
  }
  if (got < want) {
    std::memset(data + got, 0, want - got);
    underrun(static_cast<long long>(want - got) / g_frameBytes * 1'000'000'000LL / s_rate);
  }
  return g_render->ReleaseBuffer(g_bufferFrames, 0);
}

void deviceThread(HANDLE ready, std::string* why, bool* opened) {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  DWORD task = 0;
  HANDLE avrt = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
  if (avrt == nullptr) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
  }
  CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                   reinterpret_cast<void**>(&g_enumerator));
  *opened = g_enumerator != nullptr && openDevice(why);
  SetEvent(ready);
  if (!*opened) {
    release(g_enumerator);
    CoUninitialize();
    return;
  }
  auto lastCheck = Clock::now();
  for (;;) {
    const auto now = Clock::now();
    if (now - lastCheck > std::chrono::milliseconds(500)) {
      lastCheck = now;
      // The default device changed, or the open one went away: open the default one.
      if (!g_open || defaultDeviceId() != g_deviceId) {
        closeDevice();
        if (openDevice(nullptr)) {
          s_reopens.fetch_add(1, std::memory_order_relaxed);
        }
      }
    }
    if (!g_open) {
      Sleep(100);
      continue;
    }
    const HANDLE handles[2] = {g_event, g_dataEvent};
    const DWORD which = WaitForMultipleObjects(2, handles, FALSE, 100);
    HRESULT hr = S_OK;
    if (which == WAIT_OBJECT_0) {
      s_periods.fetch_add(1, std::memory_order_relaxed);
      notePeriod(nowNs());
      if (g_mode == Mode::Exclusive) {
        hr = fillExclusive();
      } else {
        checkClock();
        hr = copyShared();
      }
    } else if (which == WAIT_OBJECT_0 + 1 && g_mode == Mode::Shared) {
      hr = copyShared();
    }
    if (FAILED(hr)) {
      closeDevice();  // reopened on the next check
    }
  }
}

}  // namespace

bool open(Mode mode, std::string* why) {
  g_mode = mode;
  g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_dataEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  bool opened = false;
  g_thread = std::thread(deviceThread, ready, why, &opened);
  WaitForSingleObject(ready, INFINITE);
  CloseHandle(ready);
  if (!opened) {
    g_thread.join();
    return false;
  }
  g_thread.detach();
  return true;
}

bool state(long long now, long long* buffered, long long* next, long long* raw = nullptr);

void write(const s16* samples, u32 count) {
  // A frame left out: held back, and the next crossfades from it, so the sound goes on without a step.
  static s16 held[2 * 160];
  static bool holding;
  s16 spliced[2 * 160];
  if (holding && count == 160) {
    holding = false;
    for (u32 i = 0; i < count * 2; ++i) {
      const float w = static_cast<float>(i / 2 + 1) / (count + 1);
      spliced[i] = static_cast<s16>(std::lround(held[i] * (1.0f - w) + samples[i] * w));
    }
    samples = spliced;
    g_dropArmed = false;
    s_drops.fetch_add(1, std::memory_order_relaxed);
  } else if (g_wantDrop && count == 160) {
    g_wantDrop = false;
    g_lastDrop = nowNs();
    std::copy(samples, samples + count * 2, held);
    holding = true;
    return;
  }
  // For the statistics: how long before the period it is for this frame is ready.
  const long long now = nowNs();
  long long buffered = 0;
  long long next = 0;
  long long raw = 0;
  if (state(now, &buffered, &next, &raw) && g_mode == Mode::Shared) {
    // A period went by that this frame was for: late, by how long ago that was.
    const long long margin =
        raw < 0 ? next - g_periodNs - now : next + buffered / g_periodFrames * g_periodNs - now;
    s_lastMargin = margin;
    s_marginSum.fetch_add(margin, std::memory_order_relaxed);
    s_marginCount.fetch_add(1, std::memory_order_relaxed);
    long long least = s_marginLeast.load(std::memory_order_relaxed);
    while (margin < least && !s_marginLeast.compare_exchange_weak(least, margin, std::memory_order_relaxed)) {
    }
  }
  {
    const std::lock_guard lock(g_lock);
    if (g_converter == nullptr) {
      return;
    }
    SDL_PutAudioStreamData(g_converter, samples, static_cast<int>(count * 2 * sizeof(s16)));
  }
  s_started = true;
  if (g_mode == Mode::Shared) {
    SetEvent(g_dataEvent);
  }
}

// Shared mode: the device takes a period a little before the stream's event says so: writes later than about 1.5 ms
// before the event miss it (measured on a 10 ms Realtek driver).
constexpr long long kEarlyNs = 2'000'000;

// What the device has for the periods to come, and when the next is taken (kEarlyNs before its event). False if no
// device is open.
bool state(long long now, long long* buffered, long long* next, long long* raw) {
  int converted = 0;
  int padding = 0;
  {
    const std::lock_guard lock(g_lock);
    if (!g_open || g_converter == nullptr) {
      return false;
    }
    converted = SDL_GetAudioStreamAvailable(g_converter) / g_frameBytes;
    padding = g_paddingFrames;
  }
  const long long period = g_periodNs;
  const long long anchor = g_anchorNs - (g_mode == Mode::Shared ? kEarlyNs : 0);
  // Periods the device took since the thread last saw one: it may not have woken yet.
  const long long unseen = std::max<long long>(0, (now - anchor) / period);
  *next = anchor + (unseen + 1) * period;
  const long long left = padding + converted - unseen * static_cast<long long>(g_periodFrames.load());
  *buffered = std::max<long long>(0, left);
  if (raw != nullptr) {
    *raw = left;
  }
  return true;
}

int slack(bool forMixing) {
  const long long now = nowNs();
  long long buffered = 0;
  long long next = 0;
  if (!state(now, &buffered, &next)) {
    return -1;
  }
  const long long period = g_periodNs;
  const int periodFrames = g_periodFrames;
  const int frameFrames = s_rate * 160 / kRate;  // an AX frame, in device frames
  if (forMixing && std::abs(periodFrames - 2 * frameFrames) <= 2 && buffered < frameFrames) {
    // The next frame mixed is the first of a pair: it should follow the driver's frame. If it doesn't, the pair after
    // this one is started early, to have time for a third frame, and the first of them left out.
    const int phase = pcAXStartPhase();
    const bool wrong =
        phase >= 0 && static_cast<int>(pcAXFramesMixed() & 1) == phase && now - g_lastDrop > 2'000'000'000LL;
    g_wantDrop = wrong && g_dropArmed;
    g_dropArmed = wrong;
  }
  long long ns = buffered / periodFrames * period + (next - now);
  if (g_dropArmed && !g_wantDrop) {
    ns -= kDropExtraNs;
  }
  return static_cast<int>(std::max<long long>(ns, 0) * kRate / 1'000'000'000LL);
}

void setGain(float gain) {
  const std::lock_guard lock(g_lock);
  g_gain = gain;
  if (g_converter != nullptr) {
    SDL_SetAudioStreamGain(g_converter, gain);
  }
}

Stats takeStats() {
  Stats s{};
  s.periods = s_periods.exchange(0);
  s.underruns = s_underruns.exchange(0);
  s.missingMs = s_missingNs.exchange(0) / 1e6;
  s.periodMs = g_periodNs / 1e6;
  s.bufferMs = s_bufferNs / 1e6;
  s.streamLatencyMs = s_latencyNs / 1e6;
  s.rate = s_rate;
  s.channels = s_channels;
  s.reopens = s_reopens;
  s.drops = s_drops.exchange(0);
  s.lateWakeMs = s_lateWake.exchange(0) / 1e6;
  s.shortReads = s_shortReads.exchange(0);
  const u32 margins = s_marginCount.exchange(0);
  s.marginMs = margins > 0 ? s_marginSum.exchange(0) / 1e6 / margins : 0;
  const long long least = s_marginLeast.exchange(LLONG_MAX);
  s.leastMarginMs = least == LLONG_MAX ? 0 : least / 1e6;
  s.mode = g_mode == Mode::Exclusive ? "exclusive" : g_lowLatency ? "shared, low-latency" : "shared";
  return s;
}

long long lastUnderrun() { return s_lastUnderrun; }

double lastMarginMs() { return s_lastMargin / 1e6; }

}  // namespace pc::wasapi
