// Windows rounds sleeps and timed waits up to its timer period, about 15.6 ms by
// default. The retrace, alarm and 5 ms sound clocks need 1 ms.
//
// Timed waits that must be precise use a high-resolution waitable timer
// (Windows 10 1803 and later) instead of polling the clock for the last
// millisecond, as std::condition_variable does. The timer fires on the first
// tick of the system clock after its due time, and the clock ticks every 0.5 ms
// while such a timer is set. So it is set up to one tick early: it then fires
// between a tick before the deadline and the deadline, not up to a tick after.

#define _WIN32_WINNT 0x0A00  // SetProcessInformation
#include <windows.h>

#include <algorithm>

#include <timeapi.h>

#include "../internal.hpp"
#include "os_internal.hpp"

#include <pc/os.h>

namespace pc::os {

namespace {

// This thread's timer for timed waits, closed when the thread ends.
HANDLE threadTimer() {
  struct Timer {
    HANDLE handle = [] {
      HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
      if (t == nullptr) {  // before Windows 10 1803: as precise as the timer period
        t = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
      }
      return t;
    }();
    ~Timer() { CloseHandle(handle); }
  };
  thread_local Timer timer;
  return timer.handle;
}

constexpr std::chrono::nanoseconds kTick = std::chrono::microseconds(500);

// Arms this thread's timer to fire in `d`, or up to a clock tick sooner; false if `d` has already passed.
bool armTimer(std::chrono::nanoseconds d) {
  if (d <= std::chrono::nanoseconds::zero()) {
    return false;
  }
  d -= std::min(d / 2, kTick);
  LARGE_INTEGER due;
  due.QuadPart = -std::max<long long>(1, d.count() / 100);  // relative, in 100 ns units
  return SetWaitableTimerEx(threadTimer(), &due, 0, nullptr, nullptr, nullptr, 0) != 0;
}

}  // namespace

Wakeup::Wakeup() : event_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}

Wakeup::~Wakeup() { CloseHandle(event_); }

void Wakeup::notify_all() { SetEvent(event_); }

void Wakeup::wait(Lock& lk) {
  lk.unlock();
  WaitForSingleObject(event_, INFINITE);
  lk.lock();
}

bool Wakeup::wait_until(Lock& lk, std::chrono::steady_clock::time_point until) {
  if (!armTimer(until - std::chrono::steady_clock::now())) {
    return false;
  }
  const HANDLE handles[2] = {event_, threadTimer()};
  lk.unlock();
  const DWORD which = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
  lk.lock();
  if (which == WAIT_OBJECT_0) {
    CancelWaitableTimer(handles[1]);
    return true;
  }
  return false;
}

void sleepPrecise(std::chrono::nanoseconds d) {
  if (armTimer(d)) {
    WaitForSingleObject(threadTimer(), INFINITE);
  }
}

void raiseGameThreadPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); }

void raiseTimingThreadPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); }

unsigned long hostThreadId() { return GetCurrentThreadId(); }

void useFineTimers() {
  timeBeginPeriod(1);
  // Windows 11 drops the request while the window is minimised or covered,
  // unless the process says not to.
  PROCESS_POWER_THROTTLING_STATE state{};
  state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof state);
}

}  // namespace pc::os

extern "C" void pcNameHostThread(const char* name) {
  wchar_t wide[64];
  if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 64) > 0) {
    SetThreadDescription(GetCurrentThread(), wide);
  }
}
