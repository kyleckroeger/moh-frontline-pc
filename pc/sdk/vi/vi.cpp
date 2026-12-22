// The video interface's timing side, following the SDK's vi.c.
//
// On the GameCube, VI raises an interrupt once per field (59.94 Hz on NTSC).
// Its handler counts the retrace, calls the pre-retrace callback and wakes
// threads in VIWaitForRetrace. Frontline paces itself on this: CScreen's
// pre-retrace callback swaps buffers and counts g_FrameNum, and the game
// advances its logic by the retraces since the last frame.
//
// Here a host thread keeps the retrace clock and posts each retrace as an
// interrupt (pc/sdk/os), so the same handler runs at the same point relative to
// game code. Like the hardware's interrupt line, a retrace that comes while the
// last one is still waiting to be taken (game code had interrupts off) merges
// with it rather than queueing.
//
// Aurora owns VIInit, VIConfigure and VIFlush: they size its window and frame
// buffer. Presenting is pc/main's job, through pcVISetFrameHook.

#include <dolphin/os.h>
#include <dolphin/vi.h>
#include <pc/os.h>
#include <pc/vi.h>
#include <pc/reboot.h>

#include "../internal.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <utility>

namespace {

// Game-side state. Game code and the retrace handler never run at once, and
// every handoff between them goes through the OS lock, so plain fields do.
u32 retraceCount;
OSThreadQueue retraceQueue;
VIRetraceCallback preCB;
void* frameBuffer;
bool black = true;  // VIInit starts the picture black

// Shared with the clock thread.
std::atomic<bool> retracePending;
std::atomic<bool> resync;  // a hurried retrace was posted: the clock's next one is a period from now
bool hurry = false;        // game thread: post a retrace as the next frame is handed over (pcVIHurryNextRetrace)
bool hurried = false;      // the last frame handed over was
bool hurryAllowed = true;
std::atomic<PCVIFrameHook> frameHook;

OSTime retraceAt;  // when the last retrace's handler ran, for pcVIRetraceStamp

bool clockStarted = false;  // game thread: the clock runs for this start of the program
bool clockThread = false;   // the real-time clock's host thread exists (it stays across pcVIReboot)

void retraceHandler(void*) {
  retracePending = false;
  if (!clockStarted) {
    return;  // after pcVIReboot, until the program's first VI call: as in a new process, no retraces yet
  }
  ++retraceCount;
  retraceAt = OSGetTime();
  if (preCB != nullptr) {
    preCB(retraceCount);
  }
  OSWakeupThread(&retraceQueue);
  pc::si::retrace();
}

bool owed = false;  // a hurried frame was handed over: its retrace comes as the game starts waiting for it

// pcOSSetWaitHook: the game thread starts waiting (CScreen::Wait, for the retrace that shows its frame).
void onWait() {
  if (!owed) {
    return;
  }
  owed = false;
  resync = true;
  if (!retracePending.exchange(true)) {
    pcOSPostInterrupt(retraceHandler, nullptr);
  }
}

// NTSC: 60000/1001 fields a second.
constexpr OSTime kPeriod = static_cast<OSTime>(OS_TIMER_CLOCK) * 1001 / 60000;

void clock() {
  pcNameHostThread("VI retrace clock");
  OSTime next = OSGetTime() + kPeriod;
  for (;;) {
    const OSTime now = OSGetTime();
    if (resync.exchange(false)) {
      next = now + kPeriod;
    }
    if (now < next) {
      // Capped, so a paused game clock is noticed soon.
      const OSTime wait = std::min<OSTime>(next - now, OS_TIMER_CLOCK / 100);
      pc::os::sleepPrecise(std::chrono::nanoseconds(wait * 1'000'000'000LL / OS_TIMER_CLOCK));
      continue;
    }
    if (!retracePending.exchange(true)) {
      pcOSPostInterrupt(retraceHandler, nullptr);
    }
    next += kPeriod;
    if (now - next > 4 * kPeriod) {
      next = now + kPeriod;  // the clock stalled (paused, or the host was busy): don't race to catch up
    }
  }
}

// Lockstep (pc/os.h): the next retrace, in game time.
std::atomic<OSTime> lockstepNext;

OSTime lockstepDue() { return lockstepNext.load(); }

void lockstepFire() {
  lockstepNext.fetch_add(kPeriod);
  if (!retracePending.exchange(true)) {
    pcOSPostInterrupt(retraceHandler, nullptr);
  }
}

void startClock() {
  if (clockStarted) {
    return;
  }
  clockStarted = true;
  if (pcOSIsLockstep()) {
    lockstepNext = OSGetTime() + kPeriod;
    pcOSAddLockstepClock(lockstepDue, lockstepFire);
  } else if (!clockThread) {
    clockThread = true;
    pcOSSetWaitHook(onWait);
    std::thread(clock).detach();
  }
}

}  // namespace

extern "C" {

void VIWaitForRetrace(void) {
  startClock();
  const BOOL enabled = OSDisableInterrupts();
  const u32 count = retraceCount;
  do {
    OSSleepThread(&retraceQueue);
  } while (count == retraceCount);
  OSRestoreInterrupts(enabled);
}

VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback cb) {
  startClock();
  const BOOL enabled = OSDisableInterrupts();
  const VIRetraceCallback old = std::exchange(preCB, cb);
  OSRestoreInterrupts(enabled);
  return old;
}

void VISetNextFrameBuffer(void* fb) {
  startClock();
  frameBuffer = fb;
  hurried = std::exchange(hurry, false);
  owed = hurried;
  if (PCVIFrameHook hook = frameHook.load()) {
    hook(fb, black);
  }
}

void pcVIHurryNextRetrace(void) { hurry = hurryAllowed && !pcOSIsLockstep(); }

void pcVIAllowHurry(BOOL allow) { hurryAllowed = allow != FALSE; }

BOOL pcVIFrameHurried(void) { return hurried ? TRUE : FALSE; }

void VISetBlack(BOOL value) {
  startClock();
  black = value != FALSE;
  if (PCVIFrameHook hook = frameHook.load()) {
    hook(frameBuffer, black);
  }
}

// The field the next retrace shows, for field rendering's half-line jitter.
// PC output is progressive, so this always answers 1, the field that needs no
// jitter. Frontline's NTSC mode doesn't field-render, so it only asks.
u32 VIGetNextField(void) { return 1; }

PCVIFrameHook pcVISetFrameHook(PCVIFrameHook hook) { return frameHook.exchange(hook); }

// pc/reboot.h: as before the program's first VI call. The real-time clock goes on posting retraces, which only count
// until the program sets its callback again.
void pcVIReboot(void) {
  retraceCount = 0;
  retraceQueue = {};
  preCB = nullptr;
  frameBuffer = nullptr;
  black = true;
  retracePending = false;
  resync = false;
  hurry = false;
  hurried = false;
  owed = false;
  retraceAt = 0;
  lockstepNext = 0;
  clockStarted = false;
}

void pcVIRetraceStamp(u32* count, s64* at) {
  *count = retraceCount;
  *at = retraceAt;
}

}  // extern "C"
