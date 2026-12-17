// Tests for the video interface's timing (pc/sdk/vi), against the SDK's vi.c
// and the way Frontline's CScreen uses it.

#include <dolphin/os.h>
#include <dolphin/vi.h>
#include <pc/os.h>
#include <pc/vi.h>

#include "test.hpp"

#include <algorithm>
#include <thread>

using test::logIs;
using test::ms;
using test::note;

static u32 g_count;
static void countRetrace(u32 count) { g_count = count; }

TEST(vi, wait_for_retrace_paces_at_ntsc_rate) {
  VISetPreRetraceCallback(countRetrace);
  VIWaitForRetrace();  // line up with the clock
  const u32 first = g_count;
  const OSTime start = OSGetTime();
  OSTime longest = 0;
  for (int i = 0; i < 60; ++i) {
    const OSTime before = OSGetTime();
    VIWaitForRetrace();
    longest = std::max(longest, OSGetTime() - before);
  }
  const OSTime took = OSGetTime() - start;
  CHECK(g_count - first == 60);
  CHECK(took > ms(990) && took < ms(1015));  // 60 fields are 1001 ms
  CHECK(longest < ms(25));                   // a 15.6 ms timer step would make some 31 ms
}

static BOOL g_preIrq = TRUE;

TEST(vi, callbacks_run_as_interrupts_in_order) {
  VISetPreRetraceCallback([](u32) {
    g_preIrq = OSDisableInterrupts();  // handlers run with interrupts off
    OSRestoreInterrupts(g_preIrq);
    note("pre");
  });
  VIWaitForRetrace();
  note("woken");
  CHECK(logIs({"pre", "woken"}));
  CHECK(!g_preIrq);
  CHECK(VISetPreRetraceCallback(nullptr) != nullptr);
}

static void* g_hookFb;
static BOOL g_hookBlack;
static int g_hookCalls;

TEST(vi, frame_hook_gets_every_frame) {
  alignas(32) static u8 fb0[64], fb1[64];
  pcVISetFrameHook([](void* fb, BOOL black) {
    g_hookFb = fb;
    g_hookBlack = black;
    ++g_hookCalls;
  });
  VISetNextFrameBuffer(fb0);
  CHECK(g_hookCalls == 1 && g_hookFb == fb0 && g_hookBlack);  // black until the game turns it off
  VISetBlack(FALSE);
  CHECK(g_hookCalls == 2 && g_hookFb == fb0 && !g_hookBlack);
  VISetNextFrameBuffer(fb1);
  CHECK(g_hookCalls == 3 && g_hookFb == fb1 && !g_hookBlack);
}

TEST(vi, retraces_merge_while_interrupts_off) {
  // The VI interrupt is a line, not a queue: the six or so fields that pass
  // with interrupts off count once. One that ends just as interrupts come back
  // can add one more, on the console too.
  VISetPreRetraceCallback(countRetrace);
  VIWaitForRetrace();
  const u32 before = g_count;
  const BOOL enabled = OSDisableInterrupts();
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  OSRestoreInterrupts(enabled);
  const u32 counted = g_count - before;
  CHECK(counted >= 1 && counted <= 2);
}

// CScreen's buffer swap (src/game/Screen.cpp): Flip hands VI a frame and sets
// g_bSwap; the pre-retrace callback shows it and clears g_bSwap; Wait spins
// until then and returns the retraces since the last frame.
static volatile bool g_bSwap;
static u32 g_FrameNum, g_WaitFrameNum;

static void VBlankHandler(u32) {
  ++g_FrameNum;
  if (g_bSwap) {
    g_bSwap = false;
  }
}

static u32 Wait() {
  while (g_bSwap == 1) {
    pcOSWaitForInterrupt();  // the port's hook in CScreen::Wait
  }
  const u32 frames = g_FrameNum - g_WaitFrameNum;
  g_WaitFrameNum = g_FrameNum;
  return frames;
}

TEST(vi, screen_swap_loop) {
  alignas(32) static u8 fb[2][64];
  VISetPreRetraceCallback(VBlankHandler);
  VIWaitForRetrace();
  Wait();
  const OSTime start = OSGetTime();
  u32 frames = 0;
  for (int i = 0; i < 30; ++i) {
    VISetNextFrameBuffer(fb[i & 1]);  // Flip
    g_bSwap = true;
    frames += Wait();
  }
  const OSTime took = OSGetTime() - start;
  CHECK(frames >= 30 && frames <= 31);  // one retrace per frame when the game keeps up
  CHECK(took > ms(470));               // 30 fields at 59.94 Hz is 500.5 ms
  CHECK(took < ms(600));
}

TEST(vi, slow_frames_count_every_retrace) {
  alignas(32) static u8 fb[64];
  VISetPreRetraceCallback(VBlankHandler);
  VIWaitForRetrace();
  Wait();
  VISetNextFrameBuffer(fb);
  g_bSwap = true;
  test::sleepMs(40);  // a frame that takes ~2.4 fields, waiting the whole time
  const u32 frames = Wait();
  CHECK(frames >= 2 && frames <= 3);
}
