// Tests for the silent AX (pc/sdk/ax), used the way Frontline's sound driver
// (src/ea/snddrv.c) uses it.

#include <dolphin/ai.h>
#include <dolphin/ax.h>
#include <dolphin/os.h>
#include <pc/os.h>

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
