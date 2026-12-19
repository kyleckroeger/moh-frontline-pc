// Tests for the small SDK pieces: sound mode, ARAM base, controller
// sampling after each retrace.

#include <dolphin/ar.h>
#include <dolphin/arq.h>
#include <dolphin/os.h>
#include <dolphin/vi.h>
#include <pc/os.h>
#include <pc/si.h>

#include "test.hpp"

#include <cstdio>
#include <cstdlib>

using test::logIs;
using test::note;

TEST(sys, sound_mode) {
  CHECK(OSGetSoundMode() == OS_SOUND_MODE_STEREO);
  OSSetSoundMode(OS_SOUND_MODE_MONO);
  CHECK(OSGetSoundMode() == OS_SOUND_MODE_MONO);
  OSSetSoundMode(7);  // anything else is stereo
  CHECK(OSGetSoundMode() == OS_SOUND_MODE_STEREO);
}

TEST(sys, font_aborts) { OSInitFont(nullptr); }

// The host's hook starts the game again; it never returns. Here it ends the test with a message.
TEST(sys, reset_runs_the_hook) {
  pcOSSetResetHook([] {
    std::fputs("reset hook ran\n", stderr);
    std::abort();
  });
  OSResetSystem(OS_RESET_HOTRESET, 0, FALSE);
}

TEST(sys, aram_base) { CHECK(ARGetBaseAddress() == 0x4000); }

// Aurora's: copies, then calls back if it is given a callback.
extern "C" void ARQPostRequest(ARQRequest*, u32, u32, u32, uintptr_t, uintptr_t, u32, ARQCallback callback) {
  CHECK(callback == nullptr);
  note("copy");
}
extern "C" void pcARQPostRequest(ARQRequest*, u32, u32, u32, uintptr_t, uintptr_t, u32, ARQCallback);

TEST(sys, aram_request_completes_as_an_interrupt) {
  const auto callback = [](uintptr_t request) {
    note(reinterpret_cast<ARQRequest*>(request)->owner == 7 ? "done 7" : "done other");
  };
  ARQRequest first{};
  ARQRequest removed{};
  const BOOL level = OSDisableInterrupts();
  pcARQPostRequest(&first, 7, ARQ_TYPE_MRAM_TO_ARAM, ARQ_PRIORITY_HIGH, 0, 0x4000, 32, callback);
  pcARQPostRequest(&removed, 8, ARQ_TYPE_MRAM_TO_ARAM, ARQ_PRIORITY_HIGH, 0, 0x4000, 32, callback);
  ARQRemoveRequest(&removed);
  note("posted");
  OSRestoreInterrupts(level);
  CHECK(logIs({"copy", "copy", "posted", "done 7"}));
}

static BOOL g_pollIrq = TRUE;

TEST(si, sampling_follows_each_retrace) {
  SISetSamplingRate(0);
  VISetPreRetraceCallback([](u32) { note("retrace"); });
  CHECK(PADSetSamplingCallback([] {
    g_pollIrq = OSDisableInterrupts();
    OSRestoreInterrupts(g_pollIrq);
    note("poll");
  }) == nullptr);
  VIWaitForRetrace();
  VIWaitForRetrace();
  note("woken");
  CHECK(logIs({"retrace", "poll", "retrace", "poll", "woken"}));
  CHECK(!g_pollIrq);
  PADSetSamplingCallback(nullptr);
  test::log.clear();
  VIWaitForRetrace();
  CHECK(logIs({"retrace"}));
}
