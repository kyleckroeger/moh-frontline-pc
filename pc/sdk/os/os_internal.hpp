// Shared state of the PC threading layer. See scheduler.cpp for the model.
#pragma once

#include <dolphin/os.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace pc::os {

// OS_THREAD_STATE_*, plus 0 for a thread that is gone.
enum class State : u16 { None = 0, Ready = 1, Running = 2, Waiting = 4, Moribund = 8 };

struct Thread;
struct Mutex;

using Lock = std::unique_lock<std::mutex>;

// A condition variable for one waiting host thread, whose timed waits sleep until the deadline (host_timers.cpp).
// std::condition_variable can't do that on Windows: libc++ rounds the time left down to whole milliseconds, so the
// last millisecond of every timed wait is spent polling the clock, and a wait of a millisecond or less spins.
class Wakeup {
 public:
  Wakeup();
  ~Wakeup();
  Wakeup(const Wakeup&) = delete;
  Wakeup& operator=(const Wakeup&) = delete;

  void notify_all();  // a notify with nobody waiting makes the next wait return at once
  void wait(Lock& lk);
  // Returns true when notified (or spuriously, as condition variables may), false when `until` has come: then the
  // time may still be up to half a millisecond short of it, the host timer's tick.
  bool wait_until(Lock& lk, std::chrono::steady_clock::time_point until);

  template <typename Done>
  void wait(Lock& lk, Done done) {
    while (!done()) {
      wait(lk);
    }
  }
  template <typename Done>
  bool wait_until(Lock& lk, std::chrono::steady_clock::time_point until, Done done) {
    while (!done()) {
      if (!wait_until(lk, until)) {
        return done();
      }
    }
    return true;
  }

 private:
  void* event_;
};

// An OSThreadQueue: threads in wake order.
struct WaitQueue {
  std::vector<Thread*> threads;

  bool empty() const { return threads.empty(); }
  Thread* front() const { return threads.front(); }
  void push(Thread* t) { threads.push_back(t); }  // ENQUEUE_THREAD
  void pushByPriority(Thread* t);                  // ENQUEUE_THREAD_PRIO: after equal priorities
  void remove(Thread* t);
  Thread* popFront();
};

// The PC side of one OSThread. The game's OSThread is only an address here:
// game code declares OS objects at their GameCube sizes, so nothing is ever
// written into them.
struct Thread {
  OSThread* handle = nullptr;
  void* (*func)(void*) = nullptr;
  void* param = nullptr;
  State state = State::None;
  bool detached = false;
  s32 suspend = 0;
  s32 priority = 0;  // effective, after mutex priority inheritance
  s32 base = 0;
  void* val = nullptr;
  WaitQueue* queue = nullptr;  // the run or wait queue it is in
  Mutex* waitingFor = nullptr;
  std::vector<Mutex*> owned;
  WaitQueue joiners;
  bool irqEnabled = true;  // its interrupt-enable flag (MSR[EE]) while switched out
  bool started = false;    // host thread created
  void* ended = nullptr;     // an event, set once its host thread is done with it (freeRetired waits for it)
  unsigned long hostId = 0;  // the host thread's id, once it runs (lockstep's stall report)
  bool abandoned = false;    // the program started again (pcOSReboot): its host thread ends when it wakes
  Wakeup cv;
};

struct Mutex {
  Thread* owner = nullptr;
  s32 count = 0;
  WaitQueue waiters;
};

struct Pending {
  void (*fn)(void*);
  void* arg;
};

struct System {
  std::mutex lock;
  bool initialized = false;
  Thread* current = nullptr;  // holds the CPU; null while idle
  bool irqEnabled = true;     // the running context's interrupt-enable flag
  int inHandler = 0;          // an interrupt handler is running
  WaitQueue run[OS_PRIORITY_MAX + 1];
  std::unordered_map<OSThread*, std::unique_ptr<Thread>> threads;
  // Replaced or left behind by a restart, until its host thread has ended (freeRetired).
  std::vector<std::unique_ptr<Thread>> retired;
  std::unordered_map<OSThreadQueue*, WaitQueue> queues;
  std::unordered_map<OSMutex*, Mutex> mutexes;
  std::deque<Pending> pending;
  Thread* spinner = nullptr;  // in pcOSWaitForInterrupt: wake it when one is posted
  bool lockstep = false;       // pcOSSetLockstep
  int busyCalls = 0;           // lockstep: OS calls since the game last waited
  bool sandbox = false;        // pcOSSandboxBegin
  Thread* sandboxThread = nullptr;
  bool sandboxIrq = true;      // irqEnabled when it began
  int sandboxBusy = 0;         // busyCalls when it began
  size_t sandboxPending = 0;   // the pending interrupts when it began (it posts after them)
  std::deque<Pending> sandboxPosts;  // posted by it: dropped
  int sandboxViolations = 0;
  std::condition_variable quiet;  // lockstep: told when the game may have stopped to wait
  OSThread defaultHandle{};
};

System& sys();

// Locks the OS, sets it up on first use (the caller becomes the default
// thread) and checks that the caller may call the OS at all.
Lock enter(const char* function);
[[noreturn]] void fatal(const char* fmt, ...);

Thread& threadFor(OSThread* handle, const char* function);
s32 effectivePriority(const Thread* t);
void promote(Thread* t, s32 priority);
void updatePriority(Thread* t);

void sleepOn(Lock& lk, WaitQueue& q);  // OSSleepThread without the safe point
void wakeAll(WaitQueue& q);            // OSWakeupThread without the reschedule
void reschedule(Lock& lk);             // __OSReschedule
void safePoint(Lock& lk);

void post(Lock& lk, void (*fn)(void*), void* arg);
// Lockstep: whether every game thread waits for an interrupt and none is on its way.
bool quiet(const System& s);
constexpr int kBusyCalls = 1000;  // lockstep: see safePoint
void addLockstepClock(OSTime (*due)(), void (*fire)());  // pcOSAddLockstepClock with System::lock held
inline void noteQuiet(System& s) {
  if (s.lockstep) {
    s.quiet.notify_all();
  }
}
void unlockAllMutexes(Thread* t);  // mutex.cpp
// pcOSReboot's parts in the other files, with System::lock held.
void rebootAlarms();    // alarm.cpp
void rebootLockstep();  // lockstep.cpp
void rebootSystem();    // system.cpp
void rebootScriptHandles();  // script_ptr.cpp
// Real time: game threads run before the PC's normal-priority threads (host_timers.cpp). AX's frames and the sound
// driver run on them, and one held up by other programs for a few milliseconds is a gap in the sound. Only one runs
// game code at a time, and it sleeps between updates.
void raiseGameThreadPriority();
void useFineTimers();              // host_timers.cpp
unsigned long hostThreadId();      // host_timers.cpp

constexpr bool blocks(s32 flags) { return (flags & 1) != 0; }  // OS_MESSAGE_BLOCK

}  // namespace pc::os
