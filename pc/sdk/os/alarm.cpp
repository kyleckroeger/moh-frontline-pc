// OSAlarm, following the SDK's OSAlarm.c.
//
// On the GameCube the decrementer exception fires when the first alarm is due,
// and its handler pops that one alarm and calls it. Here a host timer thread
// plays the decrementer: when the first alarm is due it posts one decrementer
// interrupt, and the queue is read again when that interrupt is delivered. So
// an alarm cancelled while interrupts are disabled never fires, as on the
// GameCube, even if its time had come. Like the SDK's handler, each delivery
// runs one alarm, so a thread it wakes can run before the next.
//
// Time comes from OSGetTime (Aurora's game clock), in OS_TIMER_CLOCK ticks.

#include "os_internal.hpp"

#include <pc/os.h>

#include <algorithm>
#include <chrono>
#include <set>
#include <thread>
#include <tuple>

using namespace pc::os;

namespace {

struct Alarm {
  OSAlarmHandler handler = nullptr;  // null when not queued, as in the SDK
  OSTime fire = 0;
  OSTime period = 0;
  OSTime start = 0;
  u64 order = 0;
};

using Key = std::tuple<OSTime, u64, OSAlarm*>;  // fire time, then insertion order

// Guarded by System::lock.
struct Alarms {
  std::unordered_map<OSAlarm*, Alarm> alarms;
  std::set<Key> queue;
  u64 nextOrder = 0;
  bool decrementerPending = false;
  bool timerStarted = false;
  Wakeup timer;
};

Alarms& state() {
  static auto* a = new Alarms;  // never destroyed: the timer thread outlives main()
  return *a;
}

// How long the timer thread sleeps before looking again. Capped, so a clock
// that jumps (Aurora's game clock can be paused or scaled) is noticed soon.
std::chrono::nanoseconds sleepFor(OSTime ticks) {
  const OSTime capped = std::min<OSTime>(ticks, OS_TIMER_CLOCK / 10);
  return std::chrono::nanoseconds(capped * 1'000'000'000LL / OS_TIMER_CLOCK);
}

void unqueue(Alarms& a, OSAlarm* key, Alarm& alarm) {
  if (alarm.handler != nullptr) {
    a.queue.erase({alarm.fire, alarm.order, key});
    alarm.handler = nullptr;
  }
}

// InsertAlarm: a periodic alarm fires at the first start + n * period after now.
void insert(Alarms& a, OSAlarm* key, Alarm& alarm, OSTime fire, OSAlarmHandler handler) {
  if (alarm.period > 0) {
    const OSTime now = OSGetTime();
    fire = alarm.start;
    // The SDK has <, but there the clock has always moved on by the time this runs. Here it may not have (lockstep
    // stops it while game code runs), and an alarm put back for the moment it just fired would fire forever.
    if (alarm.start <= now) {
      fire += alarm.period * ((now - alarm.start) / alarm.period + 1);
    }
  }
  alarm.handler = handler;
  alarm.fire = fire;
  alarm.order = a.nextOrder++;
  a.queue.insert({fire, alarm.order, key});
  a.timer.notify_all();
}

void decrementer(void*) {
  Alarms& a = state();
  Lock lk(sys().lock);
  if (!a.queue.empty() && std::get<0>(*a.queue.begin()) <= OSGetTime()) {
    OSAlarm* key = std::get<2>(*a.queue.begin());
    Alarm& alarm = a.alarms[key];
    const OSAlarmHandler handler = alarm.handler;
    unqueue(a, key, alarm);
    if (alarm.period > 0) {
      insert(a, key, alarm, 0, handler);
    }
    lk.unlock();
    handler(key, nullptr);
    lk.lock();
  }
  a.decrementerPending = false;
  a.timer.notify_all();
}

void timerThread() {
  pcNameHostThread("alarm timer");
  Alarms& a = state();
  Lock lk(sys().lock);
  for (;;) {
    if (a.queue.empty() || a.decrementerPending) {
      a.timer.wait(lk);
      continue;
    }
    const OSTime wait = std::get<0>(*a.queue.begin()) - OSGetTime();
    if (wait > 0) {
      a.timer.wait_until(lk, std::chrono::steady_clock::now() + sleepFor(wait));
      continue;
    }
    a.decrementerPending = true;
    post(lk, decrementer, nullptr);
  }
}

// Lockstep (pc/os.h): the first alarm's time, unless a decrementer interrupt is already on its way.
OSTime lockstepDue() {
  Alarms& a = state();
  Lock lk(sys().lock);
  return a.queue.empty() || a.decrementerPending ? -1 : std::get<0>(*a.queue.begin());
}

void lockstepFire() {
  Alarms& a = state();
  Lock lk(sys().lock);
  a.decrementerPending = true;
  post(lk, decrementer, nullptr);
}

void startTimer(Alarms& a) {
  if (!a.timerStarted) {
    a.timerStarted = true;
    if (sys().lockstep) {
      addLockstepClock(lockstepDue, lockstepFire);
    } else {
      std::thread(timerThread).detach();
    }
  }
}

}  // namespace

// pcOSReboot: no alarms. The timer thread stays (real time); in lockstep its clock is registered again on first use.
void pc::os::rebootAlarms() {
  Alarms& a = state();
  a.alarms.clear();
  a.queue.clear();
  a.nextOrder = 0;
  a.decrementerPending = false;
  if (sys().lockstep) {
    a.timerStarted = false;
  }
  a.timer.notify_all();
}

extern "C" void OSInitAlarm(void) {
  Lock lk = enter("OSInitAlarm");
  startTimer(state());
  safePoint(lk);
}

extern "C" void OSCreateAlarm(OSAlarm* alarm) {
  Lock lk = enter("OSCreateAlarm");
  Alarms& a = state();
  Alarm& al = a.alarms[alarm];
  unqueue(a, alarm, al);
  al = {};
  safePoint(lk);
}

extern "C" void OSSetAlarm(OSAlarm* alarm, OSTime tick, OSAlarmHandler handler) {
  Lock lk = enter("OSSetAlarm");
  Alarms& a = state();
  startTimer(a);
  Alarm& al = a.alarms[alarm];
  unqueue(a, alarm, al);
  al.period = 0;
  insert(a, alarm, al, OSGetTime() + tick, handler);
  safePoint(lk);
}

extern "C" void OSSetPeriodicAlarm(OSAlarm* alarm, OSTime start, OSTime period, OSAlarmHandler handler) {
  Lock lk = enter("OSSetPeriodicAlarm");
  Alarms& a = state();
  startTimer(a);
  Alarm& al = a.alarms[alarm];
  unqueue(a, alarm, al);
  al.period = period;
  al.start = start;
  insert(a, alarm, al, 0, handler);
  safePoint(lk);
}

extern "C" void OSCancelAlarm(OSAlarm* alarm) {
  Lock lk = enter("OSCancelAlarm");
  Alarms& a = state();
  auto it = a.alarms.find(alarm);
  if (it != a.alarms.end()) {
    unqueue(a, alarm, it->second);
    a.timer.notify_all();
  }
  safePoint(lk);
}
