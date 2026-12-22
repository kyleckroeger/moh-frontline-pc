// Lockstep: game time that moves only when the game waits, for reproducible test runs (pc/os.h).
//
// Normally host timer threads post the retrace, sound frame and alarm interrupts
// as real time passes, so where they land in game code differs a little from run
// to run. In lockstep those clocks register here instead. One host thread waits
// until every game thread waits for an interrupt and none is on its way, then
// moves game time to the earliest moment a clock is due and fires that clock.
// It fires one clock at a time and waits for the game to settle again in
// between, so the order of events depends only on game time.

#include "os_internal.hpp"

#include <aurora/aurora.h>
#include <pc/os.h>

#include <atomic>
#include <cstdio>
#include <chrono>
#include <thread>
#include <vector>

using namespace pc::os;

namespace {

struct Clock {
  OSTime (*due)();
  void (*fire)();
};

// Game time, in OS_TIMER_CLOCK ticks. A fixed start: 2001-11-01 00:00 in the
// GameCube's epoch, so even the date the game sees is the same each run.
constexpr OSTime kStart = static_cast<OSTime>(OS_TIMER_CLOCK) * (670 * 24 * 60 * 60LL);
std::atomic<OSTime> g_now{kStart};

std::vector<Clock> g_clocks;  // guarded by System::lock
std::atomic<bool> g_on{false};  // System::lockstep, readable without the lock
std::atomic<void (*)(unsigned long)> g_stallHook{nullptr};
std::atomic<bool> g_stallReports{true};

OSTime now() { return g_now.load(std::memory_order_relaxed); }

// For a test run that stops making progress: what the scheduler looks like.
void report(const System& s, const char* why) {
  std::fprintf(stderr, "lockstep: %s. Game time %.3f s. Running: %p (priority %d, interrupts %s)%s, %zu pending, %d in handler\n",
               why, static_cast<double>(now() - kStart) / OS_TIMER_CLOCK,
               s.current != nullptr ? static_cast<void*>(s.current->handle) : nullptr,
               s.current != nullptr ? s.current->priority : -1, s.irqEnabled ? "on" : "off",
               s.spinner != nullptr ? " spinning" : "", s.pending.size(), s.inHandler);
  for (const auto& [handle, t] : s.threads) {
    std::fprintf(stderr, "  thread %p: state %d, priority %d, suspended %d%s\n", static_cast<void*>(handle),
                 static_cast<int>(t->state), t->priority, t->suspend, t->waitingFor != nullptr ? ", waiting for a mutex" : "");
  }
  std::fflush(stderr);
}

void run() {
  pcNameHostThread("lockstep");
  System& s = sys();
  std::vector<Clock> clocks;
  for (;;) {
    {
      Lock lk(s.lock);
      // The timeout is only a safety net for a missed notification.
      const auto since = std::chrono::steady_clock::now();
      bool reported = false;
      while (!quiet(s)) {
        s.quiet.wait_for(lk, std::chrono::milliseconds(2));
        if (!reported && g_stallReports && std::chrono::steady_clock::now() - since > std::chrono::seconds(5)) {
          report(s, "the game hasn't waited for 5 s");
          reported = true;
          const auto hook = g_stallHook.load();
          if (hook != nullptr && s.current != nullptr) {
            const unsigned long id = s.current->hostId;
            lk.unlock();
            hook(id);
            lk.lock();
          }
        }
      }
      clocks = g_clocks;
      s.busyCalls = 0;  // the game waits: whatever runs next starts a new count
    }
    // While the game waits, nothing else changes its state, so the clocks can be read without the lock.
    const Clock* next = nullptr;
    OSTime when = 0;
    for (const Clock& c : clocks) {
      const OSTime due = c.due();
      if (due >= 0 && (next == nullptr || due < when)) {
        next = &c;
        when = due;
      }
    }
    if (next == nullptr) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));  // no clock yet: the game is starting
      continue;
    }
    if (when > now()) {
      g_now.store(when, std::memory_order_relaxed);
    }
    next->fire();
  }
}

}  // namespace

extern "C" void pcOSSetLockstep(void) {
  System& s = sys();
  {
    Lock lk(s.lock);
    if (s.lockstep) {
      return;
    }
    s.lockstep = true;
    g_on = true;
  }
  aurora_set_time_source(now);
  std::thread(run).detach();
}

extern "C" void pcOSSetStallHook(void (*hook)(unsigned long)) { g_stallHook = hook; }

extern "C" void pcOSStopStallReports(void) { g_stallReports = false; }

extern "C" BOOL pcOSIsLockstep(void) { return g_on.load(); }

// pcOSReboot: game time from its start again, and no clocks until the program's first uses register them.
void pc::os::rebootLockstep() {
  g_now.store(kStart, std::memory_order_relaxed);
  g_clocks.clear();
}

void pc::os::addLockstepClock(OSTime (*due)(), void (*fire)()) { g_clocks.push_back({due, fire}); }

extern "C" void pcOSAddLockstepClock(OSTime (*due)(void), void (*fire)(void)) {
  Lock lk(sys().lock);
  addLockstepClock(due, fire);
}
