// Tests for lockstep (pc/sdk/os/lockstep.cpp): game time that moves only when
// the game waits, so test runs are reproducible.

#include <dolphin/ai.h>
#include <dolphin/ax.h>
#include <dolphin/os.h>
#include <dolphin/vi.h>
#include <pc/os.h>

#include "test.hpp"

#include <chrono>
#include <string>

using test::logIs;
using test::note;

namespace {

constexpr OSTime kRetrace = static_cast<OSTime>(OS_TIMER_CLOCK) * 1001 / 60000;
// 160 samples of the AI's 32 kHz, which is 54 MHz / 1686 (32028 Hz): a little under 5 ms.
constexpr OSTime kSoundFrame = 202320;

std::chrono::steady_clock::time_point wallNow() { return std::chrono::steady_clock::now(); }

std::vector<OSTime> g_times;
OSThreadQueue g_queue;
OSMutex g_mutex;

}  // namespace

TEST(lockstep, retraces_come_at_exact_game_times_and_fast) {
  pcOSSetLockstep();
  VISetPreRetraceCallback([](u32) { g_times.push_back(OSGetTime()); });
  VIWaitForRetrace();
  const OSTime start = OSGetTime();
  const auto wallStart = wallNow();
  for (int i = 0; i < 600; ++i) {  // 10 seconds of game time
    VIWaitForRetrace();
  }
  CHECK(OSGetTime() - start == 600 * kRetrace);
  for (size_t i = 1; i < g_times.size(); ++i) {
    CHECK(g_times[i] - g_times[i - 1] == kRetrace);
  }
  CHECK(wallNow() - wallStart < std::chrono::seconds(3));
}

TEST(lockstep, time_stands_still_while_game_code_runs) {
  pcOSSetLockstep();
  VIWaitForRetrace();
  const OSTime before = OSGetTime();
  const auto until = wallNow() + std::chrono::milliseconds(30);
  while (wallNow() < until) {
  }
  for (int i = 0; i < 900; ++i) {
    pcOSSafePoint();  // even at safe points, short of the busy limit: nothing is due until the game waits
  }
  CHECK(OSGetTime() == before);
}

TEST(lockstep, a_loop_that_never_waits_still_sees_time_move) {
  // As CShellMenu::FadeTheVolume: polls, with OS calls but no wait, for what interrupts bring.
  pcOSSetLockstep();
  static int retraces = 0;
  OSInitMutex(&g_mutex);
  VISetPreRetraceCallback([](u32) { ++retraces; });
  VIWaitForRetrace();
  const OSTime before = OSGetTime();
  long passes = 0;
  while (retraces < 10) {
    OSLockMutex(&g_mutex);
    OSUnlockMutex(&g_mutex);
    ++passes;
  }
  // Each pass is 2 OS calls, and every kBusyCalls of them the thread waits for the next retrace.
  CHECK(OSGetTime() - before == 9 * kRetrace);
  CHECK(passes >= 9 * 1000 / 2 - 2 && passes <= 9 * 1000 / 2 + 1);
}

TEST(lockstep, alarms_and_retraces_interleave_by_game_time) {
  pcOSSetLockstep();
  OSInitThreadQueue(&g_queue);
  VIWaitForRetrace();
  const OSTime base = OSGetTime();
  VISetPreRetraceCallback([](u32) { note("retrace"); });
  static OSAlarm a, b;
  static OSTime aTime, bTime;
  OSCreateAlarm(&a);
  OSCreateAlarm(&b);
  OSSetAlarm(&a, kRetrace + kRetrace / 2, [](OSAlarm*, OSContext*) {
    aTime = OSGetTime();
    note("alarm a");
  });
  OSSetAlarm(&b, 2 * kRetrace + kRetrace / 2, [](OSAlarm*, OSContext*) {
    bTime = OSGetTime();
    note("alarm b");
    OSWakeupThread(&g_queue);
  });
  OSSleepThread(&g_queue);
  VISetPreRetraceCallback(nullptr);
  CHECK(logIs({"retrace", "alarm a", "retrace", "alarm b"}));
  CHECK(aTime == base + kRetrace + kRetrace / 2);
  CHECK(bTime == base + 2 * kRetrace + kRetrace / 2);
}

TEST(lockstep, sound_frames_every_160_ai_samples_of_game_time) {
  pcOSSetLockstep();
  OSInitThreadQueue(&g_queue);
  AIInit(nullptr);
  AXInit();
  AXRegisterAuxACallback(
      [](void*, void*) {
        g_times.push_back(OSGetTime());
        OSWakeupThread(&g_queue);
      },
      nullptr);
  const BOOL enabled = OSDisableInterrupts();
  while (g_times.size() < 50) {
    OSSleepThread(&g_queue);
  }
  OSRestoreInterrupts(enabled);
  for (size_t i = 1; i < g_times.size(); ++i) {
    CHECK(g_times[i] - g_times[i - 1] == kSoundFrame);
  }
}

TEST(lockstep, uneven_host_work_changes_nothing) {
  // A periodic alarm three times a retrace, and a game thread doing uneven amounts of real work between retraces:
  // what each alarm sees depends only on game time. On a tie the clock registered first (VI) goes first.
  pcOSSetLockstep();
  static int retraces = 0;
  VISetPreRetraceCallback([](u32) { ++retraces; });
  static OSAlarm alarm;
  OSCreateAlarm(&alarm);
  OSSetPeriodicAlarm(&alarm, OSGetTime(), kRetrace / 3, [](OSAlarm*, OSContext*) { note(std::to_string(retraces)); });
  for (int i = 0; i < 30; ++i) {
    const auto until = wallNow() + std::chrono::microseconds(700 * (i % 4));
    while (wallNow() < until) {
    }
    VIWaitForRetrace();
  }
  OSCancelAlarm(&alarm);
  // The first alarm is a period after the start, as on the GameCube, whose clock has moved on by the time the
  // alarm is queued. The 90th ties with the 30th retrace, whose thread cancels it first.
  static_assert(kRetrace % 3 == 0);
  CHECK(test::log.size() == 89);
  for (size_t j = 0; j < test::log.size(); ++j) {
    CHECK(test::log[j] == std::to_string((j + 1) / 3));
  }
}
