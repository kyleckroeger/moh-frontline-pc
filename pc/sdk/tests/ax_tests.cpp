// Tests for AX (pc/sdk/ax), used the way Frontline's sound driver
// (src/ea/snddrv.c) uses it.

#include <dolphin/ai.h>
#include <dolphin/ax.h>
#include <dolphin/os.h>
#include <pc/ax.h>
#include <pc/os.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>

#include "fake_aram.hpp"
#include "test.hpp"

using test::ms;
using test::sleepMs;

static int g_frames;
static BOOL g_irq = TRUE;
static void* g_context;
static bool g_silent = true;
static OSThreadQueue g_queue;

static void countFrame(void* buses, void* context) {
  g_irq = OSDisableInterrupts();
  OSRestoreInterrupts(g_irq);
  g_context = context;
  for (int bus = 0; bus < 3; ++bus) {
    s32* samples = static_cast<s32**>(buses)[bus];
    for (int i = 0; i < 160; ++i) {
      g_silent = g_silent && samples[i] == 0;
      samples[i] = i + 1;  // the driver writes its mix here
    }
  }
  ++g_frames;
  OSWakeupThread(&g_queue);
}

static void start() {
  OSInitThreadQueue(&g_queue);
  AIInit(nullptr);
  AXInit();
  AXSetMode(0);
}

// Waits for whole AX frames, as the sound driver's thread does.
static void waitFrames(int n) {
  const BOOL enabled = OSDisableInterrupts();
  const int until = g_frames + n;
  while (g_frames < until) {
    OSSleepThread(&g_queue);
  }
  OSRestoreInterrupts(enabled);
}

TEST(ax, aux_callback_every_5_ms) {
  start();
  static int context;
  AXRegisterAuxACallback(countFrame, &context);
  waitFrames(1);
  const OSTime begin = OSGetTime();
  waitFrames(40);
  const OSTime took = OSGetTime() - begin;
  CHECK(took > ms(190));
  CHECK(took < ms(215));
  CHECK(g_context == &context);
  CHECK(!g_irq);     // it runs as an interrupt handler
  CHECK(g_silent);   // every frame starts from silent buses
  AXRegisterAuxACallback(nullptr, nullptr);
  const int frames = g_frames;
  sleepMs(30);
  CHECK(g_frames == frames);
}

TEST(ax, late_frames_are_made_up) {
  // Streams are timed by the frames, so a slow game frame mustn't lose them.
  start();
  AXRegisterAuxACallback(countFrame, nullptr);
  waitFrames(1);
  const int before = g_frames;
  const OSTime begin = OSGetTime();
  const BOOL enabled = OSDisableInterrupts();
  while (OSGetTime() - begin < ms(40)) {
  }
  CHECK(g_frames == before);
  OSRestoreInterrupts(enabled);
  sleepMs(60);
  CHECK(g_frames - before >= 16);  // 100 ms is 20
  CHECK(g_frames - before <= 21);
}

TEST(ax, quit_and_init_again) {
  start();
  AXRegisterAuxACallback(countFrame, nullptr);
  waitFrames(2);
  AXQuit();
  const int frames = g_frames;
  sleepMs(30);
  CHECK(g_frames == frames);
  AXInit();
  AXRegisterAuxACallback(countFrame, nullptr);
  waitFrames(2);
}

static u32 address(u16 hi, u16 lo) { return static_cast<u32>(hi) << 16 | lo; }
static u32 current(const AXVPB* v) { return address(v->pb.addr.currentAddressHi, v->pb.addr.currentAddressLo); }

static AXVPB* play(u16 format, bool loops, u32 from, u32 loop, u32 end, float ratio) {
  AXVPB* v = AXAcquireVoice(15, nullptr, 0);
  AXPBADDR addr{};
  addr.loopFlag = loops;
  addr.format = format;
  addr.loopAddressHi = loop >> 16;
  addr.loopAddressLo = loop;
  addr.endAddressHi = end >> 16;
  addr.endAddressLo = end;
  addr.currentAddressHi = from >> 16;
  addr.currentAddressLo = from;
  AXSetVoiceSrcType(v, AX_SRC_TYPE_LINEAR);
  AXSetVoiceSrcRatio(v, ratio);
  AXSetVoiceAddr(v, &addr);
  AXSetVoiceState(v, 1);
  return v;
}

TEST(ax, voices_end) {
  start();
  AXRegisterAuxACallback(countFrame, nullptr);
  waitFrames(1);
  const BOOL enabled = OSDisableInterrupts();
  AXVPB* pcm = play(10, false, 0x1FFC0, 0x100, 0x1FFC0 + 479, 1.0f);            // 480 samples: 3 frames
  AXVPB* fast = play(10, false, 0x8000, 0x100, 0x8000 + 639, 2.0f);             // 640 at twice the rate: 2
  AXVPB* adpcm = play(0, false, 0x40002, 0x102, 0x40000 + 23 * 16 - 1, 1.0f);   // 23 * 14 = 322 samples: 3
  AXVPB* idle = AXAcquireVoice(15, nullptr, 0);
  // The game sees where the DSP got to at the start of the next frame
  // (__AXSyncPBs), so each frame's progress shows a frame late.
  waitFrames(1);
  CHECK(current(pcm) == 0x1FFC0 && pcm->pb.state == 1);
  waitFrames(1);
  CHECK(current(pcm) == 0x1FFC0 + 160);  // carries into the high half
  CHECK(current(fast) == 0x8000 + 320);
  CHECK(current(adpcm) == 0x40000 + 11 * 16 + 2 + 6);  // 160 = 11 frames of 14, and 6
  waitFrames(1);
  CHECK(pcm->pb.state == 1 && adpcm->pb.state == 1);
  CHECK(fast->pb.state == 0);
  waitFrames(1);
  CHECK(pcm->pb.state == 0 && adpcm->pb.state == 0);
  CHECK(current(pcm) == 0x1FFC0 + 479);
  CHECK(idle->pb.state == 0 && current(idle) == 0);
  OSRestoreInterrupts(enabled);
}

TEST(ax, looping_voice_goes_round) {
  // A packet player's voice: 1536 samples in two halves that the driver refills
  // as playback passes the middle.
  start();
  AXRegisterAuxACallback(countFrame, nullptr);
  waitFrames(1);
  const BOOL enabled = OSDisableInterrupts();
  AXVPB* v = play(10, true, 0x4000, 0x4000, 0x4000 + 1535, 1.0f);
  waitFrames(1);  // what the game sees is a frame behind
  int swaps = 0;
  bool half = false;
  for (int i = 1; i <= 48; ++i) {  // 7680 samples: 5 times round
    waitFrames(1);
    CHECK(current(v) == 0x4000 + static_cast<u32>(i) * 160 % 1536);
    const bool now = current(v) >= 0x4000 + 768;
    swaps += now != half;
    half = now;
  }
  CHECK(v->pb.state == 1);
  CHECK(swaps == 10);
  AXFreeVoice(v);
  CHECK(v->pb.state == 0);
  OSRestoreInterrupts(enabled);
}

static std::vector<u32> g_dropped;
static void dropped(void* p) { g_dropped.push_back(static_cast<AXVPB*>(p)->userContext); }

TEST(ax, higher_priority_takes_the_oldest_voice) {
  start();
  AXVPB* voice[AX_MAX_VOICES];
  for (u32 i = 0; i < AX_MAX_VOICES; ++i) {
    voice[i] = AXAcquireVoice(i < 2 ? 5 : 10, dropped, i);
    CHECK(voice[i] != nullptr);
  }
  CHECK(AXAcquireVoice(5, dropped, 100) == nullptr);  // nothing lower
  CHECK(AXAcquireVoice(6, dropped, 101) == voice[0]);
  CHECK(AXAcquireVoice(11, dropped, 102) == voice[1]);
  CHECK(AXAcquireVoice(11, dropped, 103) == voice[0]);  // now at priority 6
  CHECK(AXAcquireVoice(11, dropped, 104) == voice[2]);
  CHECK((g_dropped == std::vector<u32>{0, 1, 101, 2}));
  AXFreeVoice(voice[30]);
  AXFreeVoice(voice[30]);  // twice does no harm
  CHECK(AXAcquireVoice(1, dropped, 105) == voice[30]);
  CHECK(AXAcquireVoice(1, dropped, 106) == nullptr);
  CHECK(g_dropped.size() == 4);
}

// What AX writes out, without a sound device to pace it.
static std::vector<s16> g_left;
static std::vector<s16> g_right;
static void record(const s16* samples, u32 count) {
  for (u32 i = 0; i < count; ++i) {
    g_left.push_back(samples[i * 2]);
    g_right.push_back(samples[i * 2 + 1]);
  }
}
static int noDevice() { return -1; }
static const pcAXOutput kRecorder{noDevice, record};

static void wakeOnly(void*, void*) {
  ++g_frames;
  OSWakeupThread(&g_queue);
}

// Starts AX with interrupts off; only waitFrames lets frames through.
static void startRecording() {
  OSDisableInterrupts();
  pcAXSetOutput(&kRecorder);
  start();
  AXRegisterAuxACallback(wakeOnly, nullptr);
}

static void setVolume(AXVPB* v, u16 volume, u16 left, u16 right) {
  v->pb.ve.currentVolume = volume;
  v->pb.ve.currentDelta = 0;
  v->pb.mix.vL = left;
  v->pb.mix.vR = right;
  v->pb.mixerCtrl = 0;
  v->sync |= AX_SYNC_FLAG_COPYVOL | AX_SYNC_FLAG_COPYAXPBMIX | AX_SYNC_FLAG_COPYMXRCTRL;  // as the driver does
}

static void pokePcm(u32 address, s16 sample) {
  fakeAram[address * 2] = static_cast<u8>(static_cast<u16>(sample) >> 8);
  fakeAram[address * 2 + 1] = static_cast<u8>(sample);
}

TEST(ax, plays_pcm_at_its_volume) {
  for (int i = 0; i < 400; ++i) {
    pokePcm(0x1000 + i, static_cast<s16>(i * 50 - 10000));
  }
  startRecording();
  setVolume(play(10, false, 0x1000, 0x100, 0x1000 + 399, 1.0f), 0x8000, 0x8000, 0x4000);
  waitFrames(2);
  // At a ratio of 1 the interpolation lags one sample.
  CHECK(g_left[0] == 0);
  for (int i = 1; i < 320; ++i) {
    CHECK(g_left[i] == (i - 1) * 50 - 10000);
    CHECK(g_right[i] == ((i - 1) * 50 - 10000) / 2);
  }
}

TEST(ax, resamples_linearly) {
  for (int i = 0; i < 200; ++i) {
    pokePcm(0x1000 + i, static_cast<s16>(i * 100));
  }
  startRecording();
  setVolume(play(10, false, 0x1000, 0x100, 0x1000 + 199, 0.5f), 0x8000, 0x8000, 0x8000);
  waitFrames(1);
  for (int i = 4; i < 160; ++i) {
    CHECK(g_left[i] - g_left[i - 1] == 50);
  }
}

// Two ADPCM frames and what they decode to, worked out from the format:
// sample = (nibble * scale * 2048 + 1024 + a1 * yn1 + a2 * yn2) >> 11.
static std::vector<s32> pokeAdpcm(u32 byteAddress, int frames, const s16 (*a)[2]) {
  std::vector<s32> expected;
  s32 yn1 = 0;
  s32 yn2 = 0;
  unsigned random = 1;
  for (int f = 0; f < frames; ++f) {
    const int predictor = f % 8;
    const int shift = 4 + f % 5;
    fakeAram[byteAddress + f * 8] = static_cast<u8>(predictor << 4 | shift);
    for (int n = 0; n < 14; ++n) {
      random = random * 1103515245 + 12345;
      const int nibble = static_cast<int>(random >> 20 & 15) - 8;
      u8& byte = fakeAram[byteAddress + f * 8 + 1 + n / 2];
      byte = n % 2 == 0 ? static_cast<u8>((nibble & 15) << 4) : static_cast<u8>(byte | (nibble & 15));
      const s32 sum = nibble * (1 << shift) * 2048 + 1024 + a[predictor][0] * yn1 + a[predictor][1] * yn2;
      yn2 = yn1;
      yn1 = std::clamp(sum >> 11, -32768, 32767);
      expected.push_back(yn1);
    }
  }
  return expected;
}

static const s16 kCoefficients[8][2] = {{0, 0},       {2048, 0},    {3000, -1200}, {1800, 100},
                                        {3500, -1600}, {1024, 1024}, {-900, 300},   {4000, -2000}};

static void setAdpcm(AXVPB* v, u16 header) {
  AXPBADPCM adpcm{};
  for (int i = 0; i < 8; ++i) {
    adpcm.a[i][0] = static_cast<u16>(kCoefficients[i][0]);
    adpcm.a[i][1] = static_cast<u16>(kCoefficients[i][1]);
  }
  adpcm.pred_scale = header;
  AXSetVoiceAdpcm(v, &adpcm);
}

TEST(ax, plays_adpcm) {
  const auto expected = pokeAdpcm(0x8000, 40, kCoefficients);
  startRecording();
  AXVPB* v = play(0, false, 0x10002, 0x102, 0x10000 + 40 * 16 - 1, 1.0f);
  setAdpcm(v, fakeAram[0x8000]);
  setVolume(v, 0x8000, 0x8000, 0x8000);
  waitFrames(3);
  for (int i = 1; i < 480; ++i) {
    CHECK(g_left[i] == expected[i - 1]);
  }
  CHECK(v->pb.state == 1);
}

TEST(ax, adpcm_loops_with_its_context) {
  const auto expected = pokeAdpcm(0x8000, 10, kCoefficients);  // 140 samples, looping from frame 4
  startRecording();
  AXVPB* v = play(0, true, 0x10002, 0x10000 + 4 * 16 + 2, 0x10000 + 10 * 16 - 1, 1.0f);
  setAdpcm(v, fakeAram[0x8000]);
  AXPBADPCMLOOP loop{};
  loop.loop_pred_scale = fakeAram[0x8000 + 4 * 8];
  loop.loop_yn1 = static_cast<u16>(expected[4 * 14 - 1]);
  loop.loop_yn2 = static_cast<u16>(expected[4 * 14 - 2]);
  AXSetVoiceAdpcmLoop(v, &loop);
  setVolume(v, 0x8000, 0x8000, 0x8000);
  waitFrames(4);
  for (int i = 0; i < 639; ++i) {
    CHECK(g_left[i + 1] == expected[i < 140 ? i : 56 + (i - 140) % 84]);
  }
  CHECK(v->pb.state == 1);
}

static void fillPcm(u32 address, int count, s16 sample) {
  for (int i = 0; i < count; ++i) {
    pokePcm(address + i, sample);
  }
}

TEST(ax, ramps_volume) {
  fillPcm(0x1000, 1600, 16384);
  startRecording();
  AXVPB* v = play(10, true, 0x1000, 0x1000, 0x1000 + 1599, 1.0f);
  setVolume(v, 0x8000, 0, 0x8000);
  v->pb.mix.vDeltaL = 100;
  v->pb.mix.vDeltaR = static_cast<u16>(-200);
  v->pb.mixerCtrl = 8;
  waitFrames(2);
  for (int i = 1; i < 320; ++i) {
    CHECK(g_left[i] == i * 100 / 2);
    CHECK(g_right[i] == std::max(0, 0x8000 - i * 200) / 2);  // stops at 0
  }
}

// The callback gets each frame's send a frame late, and what it leaves is added
// to the next frame (AXAux.c's three buffers): two frames from send to return.
static std::vector<s32> g_sent;
static void addToLeft(void* buses, void*) {
  s32* left = static_cast<s32**>(buses)[0];
  g_sent.push_back(left[100]);
  for (int i = 0; i < 160; ++i) {
    left[i] = 7 * static_cast<s32>(g_sent.size());
  }
  ++g_frames;
  OSWakeupThread(&g_queue);
}

TEST(ax, effect_send_returns_two_frames_late) {
  fillPcm(0x1000, 1600, 4000);
  startRecording();
  AXRegisterAuxACallback(addToLeft, nullptr);
  AXVPB* v = play(10, true, 0x1000, 0x1000, 0x1000 + 1599, 1.0f);
  setVolume(v, 0x8000, 0x8000, 0x8000);
  v->pb.mix.vAuxAL = 0x2000;
  v->pb.mixerCtrl = 1;
  waitFrames(3);
  CHECK((g_sent == std::vector<s32>{0, 1000, 1000}));
  CHECK(g_left[100] == 4000);
  CHECK(g_left[260] == 4007);  // the first callback's
  CHECK(g_left[420] == 4014);
  CHECK(g_right[420] == 4000);
}

// The voice's last level on aux A, as the callback sees it.
static std::vector<s32> g_auxLeft;
static void recordAuxLeft(void* buses, void*) {
  const s32* left = static_cast<s32**>(buses)[0];
  g_auxLeft.insert(g_auxLeft.end(), left, left + 160);
  ++g_frames;
  OSWakeupThread(&g_queue);
}

// On the console the depop fade only reaches the effect buses: the surround fold
// overwrites left and right after it (Mixer::beginFrame).
TEST(ax, cut_off_voice_fades_on_the_effect_buses) {
  fillPcm(0x1000, 1600, 8000);
  startRecording();
  AXRegisterAuxACallback(recordAuxLeft, nullptr);
  AXVPB* v = play(10, true, 0x1000, 0x1000, 0x1000 + 1599, 1.0f);
  setVolume(v, 0x8000, 0x8000, 0x8000);
  v->pb.mix.vAuxAL = 0x8000;
  v->pb.mixerCtrl = 1;
  waitFrames(1);
  AXSetVoiceState(v, 0);
  waitFrames(5);
  CHECK(g_left[159] == 8000);
  CHECK(g_left[160] == 0);
  CHECK(g_auxLeft[319] == 8000);  // the send, a frame late
  CHECK(g_auxLeft[320] == 8000);  // the fade: 20 a sample
  CHECK(g_auxLeft[321] == 7980);
  for (size_t i = 321; i < g_auxLeft.size(); ++i) {
    CHECK(std::abs(g_auxLeft[i] - g_auxLeft[i - 1]) <= 20);
  }
  CHECK(g_auxLeft.back() == 0);  // under 160 left is dropped
}

// The surround comes back on both sides a frame later, at its full level, and
// on the left inverted in Dolby Surround mode (the DSP's commands 7 and 0x11).
TEST(ax, surround_folds_into_the_next_frame) {
  fillPcm(0x1000, 1600, 6000);
  startRecording();
  AXVPB* v = play(10, true, 0x1000, 0x1000, 0x1000 + 1599, 1.0f);
  setVolume(v, 0x8000, 0, 0);
  v->pb.mix.vS = 0x4000;
  v->pb.mixerCtrl = 4;
  waitFrames(2);
  CHECK(g_left[100] == 0);
  CHECK(g_left[260] == 3000);
  CHECK(g_right[260] == 3000);
  AXSetMode(1);
  waitFrames(2);
  CHECK(g_left[580] == -3000);
  CHECK(g_right[580] == 3000);
}

// A device that plays 80 samples whenever it is asked how many are left.
static std::atomic<int> g_queuedSamples;
static std::atomic<int> g_mostQueued;
static int fakeQueued() {
  const int queued = std::max(0, g_queuedSamples.load() - 80);
  g_queuedSamples = queued;
  return queued;
}
static void fakeWrite(const s16*, u32 count) {
  g_queuedSamples += static_cast<int>(count);
  g_mostQueued = std::max(g_mostQueued.load(), g_queuedSamples.load());
}

TEST(ax, device_paces_the_frames) {
  static const pcAXOutput device{fakeQueued, fakeWrite};
  OSDisableInterrupts();
  pcAXSetOutput(&device);
  start();
  AXRegisterAuxACallback(wakeOnly, nullptr);
  const OSTime begin = OSGetTime();
  waitFrames(100);
  CHECK(OSGetTime() - begin < ms(450));  // faster than 5 ms a frame: the device's clock, not ours
  CHECK(g_mostQueued <= 9 * 160);
}

// The sound driver's thread: mixes after each callback, then reports.
static OSThread g_driver;
static u8 g_driverStack[16384];
static int g_mixes;
static bool g_asleep;
static bool g_overrun;
static void wakeDriver(void*, void*) {
  g_overrun = g_overrun || !g_asleep;
  ++g_frames;
  OSWakeupThread(&g_queue);
}
static void* driverThread(void*) {
  for (;;) {
    g_asleep = false;
    ++g_mixes;
    pcOSSafePoint();  // the real one locks mutexes on the way
    const BOOL enabled = OSDisableInterrupts();
    pcAXMixDone();
    g_asleep = true;
    OSSleepThread(&g_queue);
    OSRestoreInterrupts(enabled);
  }
  return nullptr;
}

TEST(ax, late_frames_come_at_one_safe_point) {
  start();
  OSCreateThread(&g_driver, driverThread, nullptr, g_driverStack + sizeof g_driverStack, sizeof g_driverStack, 1, 1);
  OSResumeThread(&g_driver);
  AXRegisterAuxACallback(wakeDriver, nullptr);
  while (g_frames < 3) {
    pcOSSafePoint();
  }
  // A game frame of 40 ms that makes one OS call at its end.
  const OSTime begin = OSGetTime();
  while (OSGetTime() - begin < ms(40)) {
  }
  const int before = g_frames;
  pcOSSafePoint();
  CHECK(g_frames - before >= 7);
  CHECK(g_frames - before <= 9);
  CHECK(!g_overrun);
  CHECK(g_mixes == g_frames + 1);
}
