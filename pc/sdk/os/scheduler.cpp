// Dolphin OS threads and interrupts on PC host threads.
//
// The model
// ---------
// The GameCube has one CPU and a strict priority scheduler: the highest-priority
// ready thread runs until it blocks, yields, or a higher-priority thread becomes
// ready. Interrupt handlers run between instructions of whatever thread is
// running, never alongside it, and only while interrupts are enabled.
//
// Here every OSThread gets a host thread, but a single baton decides which one
// may run game code: System::current. A thread that loses the baton waits on its
// condition variable until it gets it back, so game code never runs on two host
// threads at once, and each handoff orders memory the way a context switch does.
// Scheduling follows the SDK's OSThread.c function by function (SelectThread,
// SetEffectivePriority, __OSPromoteThread and so on).
//
// Interrupts arrive from host threads through post(). A handler runs only when
// nobody is mid-way through game code:
//   - at a safe point of the running thread, if it has interrupts enabled. Every
//     OS call ends with one, and OSRestoreInterrupts(TRUE) is one;
//   - straight away, on whatever host thread notices, when every thread waits.
// After a handler the scheduler runs, so a thread it woke takes over, as after
// __OSDispatchInterrupt. The one thing this can't do is break into game code
// that never calls the OS. A GameCube loop spinning on a flag that a handler
// sets would hang here, which is why PC SDK status calls end with a safe point.
//
// What stays out
// --------------
// The game's stacks: each game thread runs on a fiber of its own (8 MB, startHost). OSContext: there are no
// register files to save. The game's OS objects: see Thread in os_internal.hpp.

#include "os_internal.hpp"

#include <pc/os.h>
#include <pc/reboot.h>
#include <pc/script_ptr.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace pc::os {

namespace {

thread_local Thread* tlsSelf = nullptr;  // the game thread this host thread runs
thread_local int tlsHandler = 0;         // this host thread is running a handler
// The host thread's own fiber, which each game thread's fiber goes back to when it ends or is abandoned.
thread_local void* tlsHostFiber = nullptr;

constexpr s32 kDefaultPriority = 16;

void initialize(System& s) {
  auto t = std::make_unique<Thread>();
  t->handle = &s.defaultHandle;
  t->state = State::Running;
  t->detached = true;
  t->priority = t->base = kDefaultPriority;
  t->started = true;
  s.current = t.get();
  tlsSelf = t.get();
  t->hostId = hostThreadId();
  s.threads.emplace(t->handle, std::move(t));
  s.initialized = true;
  useFineTimers();
  if (!s.lockstep) {
    raiseGameThreadPriority();
  }
  checkScriptAddresses();
}

void setRun(System& s, Thread* t) {
  t->queue = &s.run[t->priority];
  t->queue->push(t);
}

void unsetRun(Thread* t) {
  t->queue->remove(t);
  t->queue = nullptr;
}

s32 highestReady(const System& s) {
  for (s32 p = OS_PRIORITY_MIN; p <= OS_PRIORITY_MAX; ++p) {
    if (!s.run[p].empty()) {
      return p;
    }
  }
  return OS_PRIORITY_MAX + 1;
}

void trampoline(Thread* t);

// Host threads, kept for the next game thread once theirs has ended, as each thread the process creates costs
// something that its end doesn't give back (the graphics driver keeps a little for each, for one). Each game thread
// runs on a fiber of its own (with the 8 MB stack a host thread has), which the host thread deletes once it is back
// from it: when the game thread ends, or when a restart abandons it, mid-call (checkAbandoned). Then the host thread
// goes back to the pool.
struct HostThread {
  HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  Thread* job = nullptr;
};
std::mutex g_poolLock;
std::vector<HostThread*> g_pool;

constexpr SIZE_T kGameStack = 8 << 20;

void CALLBACK gameThreadFiber(void* t) {
  trampoline(static_cast<Thread*>(t));
  SwitchToFiber(tlsHostFiber);
}

DWORD WINAPI hostThreadMain(void* param) {
  auto* host = static_cast<HostThread*>(param);
  tlsHostFiber = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
  if (tlsHostFiber == nullptr) {
    fatal("ConvertThreadToFiber failed for a host thread (error %lu)", GetLastError());
  }
  for (;;) {
    WaitForSingleObject(host->wake, INFINITE);
    Thread* t = host->job;
    const HANDLE ended = t->ended;
    void* fiber = CreateFiberEx(0, kGameStack, FIBER_FLAG_FLOAT_SWITCH, gameThreadFiber, t);
    if (fiber == nullptr) {
      fatal("can't make a fiber for game thread %p (error %lu)", static_cast<void*>(t->handle), GetLastError());
    }
    SwitchToFiber(fiber);
    DeleteFiber(fiber);
    host->job = nullptr;
    {
      std::lock_guard pool(g_poolLock);
      g_pool.push_back(host);
    }
    SetEvent(ended);  // the last use of t: freeRetired may free it from here on
  }
}

void startHost(Thread* t) {
  t->ended = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  HostThread* host = nullptr;
  {
    std::lock_guard pool(g_poolLock);
    if (!g_pool.empty()) {
      host = g_pool.back();
      g_pool.pop_back();
    }
  }
  if (host == nullptr) {
    host = new HostThread;
    const HANDLE thread = CreateThread(nullptr, 0, hostThreadMain, host, 0, nullptr);
    if (host->wake == nullptr || t->ended == nullptr || thread == nullptr) {
      fatal("can't start a host thread for game thread %p (error %lu)", static_cast<void*>(t->handle),
            GetLastError());
    }
    CloseHandle(thread);
  }
  host->job = t;
  SetEvent(host->wake);
}

// SelectThread: hand the baton to the best ready thread. It doesn't wait; the
// caller does that with waitTurn if it is a game thread that lost the baton.
void select(System& s, bool yield) {
  if (s.inHandler) {
    return;  // the SDK reschedules after the handler, not inside it
  }
  Thread* cur = s.current;
  if (cur != nullptr && cur->state == State::Running) {
    if (!yield && cur->priority <= highestReady(s)) {
      return;
    }
    cur->state = State::Ready;
    setRun(s, cur);
  }
  if (cur != nullptr) {
    cur->irqEnabled = s.irqEnabled;
  }
  const s32 p = highestReady(s);
  Thread* next = nullptr;
  if (p <= OS_PRIORITY_MAX) {
    next = s.run[p].popFront();
    next->queue = nullptr;
    next->state = State::Running;
  }
  s.current = next;
  s.irqEnabled = next != nullptr ? next->irqEnabled : true;  // the idle loop runs with interrupts on
  if (next == nullptr || next == cur) {
    return;
  }
  if (!next->started) {
    next->started = true;
    startHost(next);
  } else {
    next->cv.notify_all();
  }
}

void runHandler(System& s, Lock& lk, const Pending& p) {
  const bool saved = s.irqEnabled;
  s.irqEnabled = false;
  ++s.inHandler;
  ++tlsHandler;
  lk.unlock();
  checkScriptAddresses();  // handlers run game code on whichever host thread delivers them
  p.fn(p.arg);
  lk.lock();
  --tlsHandler;
  --s.inHandler;
  s.irqEnabled = saved;
}

void deliverOne(System& s, Lock& lk) {
  const Pending p = s.pending.front();
  s.pending.pop_front();
  runHandler(s, lk, p);
}

// The idle loop: with no thread to run, take interrupts until one is ready.
void idle(System& s, Lock& lk) {
  while (s.current == nullptr && !s.inHandler && !s.pending.empty()) {
    deliverOne(s, lk);
    select(s, false);
  }
  noteQuiet(s);
}

// A thread the program's restart left behind (pcOSReboot): it stops here, mid-call, without going back into game
// code. Its host thread switches back to its own fiber, deletes this one and goes back to the pool (startHost). The
// frames left on this fiber's stack are game code and OS calls waiting on the lock, which is let go first; none
// holds anything else to free.
void checkAbandoned(Lock& lk, Thread* self) {
  if (self != nullptr && self->abandoned) {
    tlsSelf = nullptr;
    tlsHandler = 0;
    lk.unlock();
    SwitchToFiber(tlsHostFiber);  // never comes back: the fiber is deleted
  }
}

// Block the calling game thread until it holds the baton.
void waitTurn(System& s, Lock& lk) {
  Thread* self = tlsSelf;
  for (;;) {
    checkAbandoned(lk, self);
    if (s.current == self) {
      return;
    }
    if (s.current == nullptr && !s.inHandler && !s.pending.empty()) {
      idle(s, lk);
      continue;
    }
    noteQuiet(s);
    self->cv.wait(lk);
  }
}

// OSExitThread's bookkeeping, for a thread that returned or was cancelled.
void finish(Thread* t, void* val) {
  if (t->detached) {
    t->state = State::None;
  } else {
    t->state = State::Moribund;
    t->val = val;
  }
  unlockAllMutexes(t);
  wakeAll(t->joiners);
}

[[noreturn]] void park(Lock& lk) {
  Thread* self = tlsSelf;
  for (;;) {
    self->cv.wait(lk);  // never current again: it isn't in any queue
    checkAbandoned(lk, self);
  }
}

void trampoline(Thread* t) {
  System& s = sys();
  Lock lk(s.lock);
  tlsSelf = t;
  t->hostId = hostThreadId();
  char name[32];
  std::snprintf(name, sizeof name, "game thread %d", static_cast<int>(t->base));
  pcNameHostThread(name);
  if (!s.lockstep) {
    raiseGameThreadPriority();
  }
  checkScriptAddresses();
  waitTurn(s, lk);
  safePoint(lk);
  void* (*func)(void*) = t->func;
  void* param = t->param;
  lk.unlock();
  void* val = func(param);
  lk.lock();
  finish(t, val);
  select(s, false);
  idle(s, lk);
  tlsSelf = nullptr;  // the host thread goes back to the pool; the Thread stays for OSIsThreadTerminated
}

}  // namespace

// --- Shared helpers ---------------------------------------------------------

System& sys() {
  static System* s = new System;  // never destroyed: parked host threads outlive main()
  return *s;
}

void fatal(const char* fmt, ...) {
  std::fputs("pc/os: ", stderr);
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(stderr, fmt, ap);
  va_end(ap);
  std::fputc('\n', stderr);
  std::fflush(stderr);
  std::abort();
}

void sandboxCall(System& s, const char* function);

Lock enter(const char* function) {
  System& s = sys();
  Lock lk(s.lock);
  if (!s.initialized) {
    initialize(s);
  }
  if (tlsHandler == 0 && (tlsSelf == nullptr || s.current != tlsSelf)) {
    fatal("%s called from a host thread that isn't running game code; use pcOSPostInterrupt", function);
  }
  if (s.sandbox && tlsSelf == s.sandboxThread) {
    sandboxCall(s, function);
  }
  return lk;
}

// pcOSSandboxBegin: the OS calls a throw-away pass may make, since they change nothing the OS keeps.
void sandboxCall(System& s, const char* function) {
  static const char* const kHarmless[] = {
      "OSDisableInterrupts", "OSEnableInterrupts", "OSRestoreInterrupts", "OSGetTime", "OSGetTick",
      "OSGetCurrentThread", "OSIsThreadTerminated", "pcOSSafePoint", "OSGetSystemTime",
  };
  for (const char* name : kHarmless) {
    if (std::strcmp(function, name) == 0) {
      return;
    }
  }
  ++s.sandboxViolations;
  static std::vector<std::string> told;
  if (std::find(told.begin(), told.end(), function) == told.end()) {
    told.emplace_back(function);
    std::fprintf(stderr, "wide pass: game code called %s, which can't be rolled back\n", function);
  }
}

void WaitQueue::pushByPriority(Thread* t) {
  auto it = std::find_if(threads.begin(), threads.end(), [&](Thread* o) { return o->priority > t->priority; });
  threads.insert(it, t);
}

void WaitQueue::remove(Thread* t) {
  threads.erase(std::find(threads.begin(), threads.end(), t));
}

Thread* WaitQueue::popFront() {
  Thread* t = threads.front();
  threads.erase(threads.begin());
  return t;
}

Thread& threadFor(OSThread* handle, const char* function) {
  System& s = sys();
  auto it = s.threads.find(handle);
  if (it == s.threads.end()) {
    fatal("%s: %p was never passed to OSCreateThread", function, static_cast<void*>(handle));
  }
  return *it->second;
}

s32 effectivePriority(const Thread* t) {
  s32 priority = t->base;
  for (const Mutex* m : t->owned) {
    if (!m->waiters.empty() && m->waiters.front()->priority < priority) {
      priority = m->waiters.front()->priority;
    }
  }
  return priority;
}

namespace {
// SetEffectivePriority. Returns the next thread whose priority depends on this one.
Thread* setEffectivePriority(System& s, Thread* t, s32 priority) {
  switch (t->state) {
  case State::Ready:
    unsetRun(t);
    t->priority = priority;
    setRun(s, t);
    break;
  case State::Waiting:
    t->queue->remove(t);
    t->priority = priority;
    t->queue->pushByPriority(t);
    if (t->waitingFor != nullptr) {
      return t->waitingFor->owner;
    }
    break;
  case State::Running:
    t->priority = priority;
    break;
  default:
    break;
  }
  return nullptr;
}
}  // namespace

void updatePriority(Thread* t) {
  System& s = sys();
  while (t != nullptr && t->suspend <= 0) {
    const s32 priority = effectivePriority(t);
    if (t->priority == priority) {
      break;
    }
    t = setEffectivePriority(s, t, priority);
  }
}

void promote(Thread* t, s32 priority) {
  System& s = sys();
  while (t != nullptr && t->suspend <= 0 && t->priority > priority) {
    t = setEffectivePriority(s, t, priority);
  }
}

void sleepOn(Lock& lk, WaitQueue& q) {
  Thread* self = sys().current;
  if (sys().inHandler) {
    fatal("an interrupt handler tried to sleep");
  }
  self->state = State::Waiting;
  self->queue = &q;
  q.pushByPriority(self);
  reschedule(lk);
}

void wakeAll(WaitQueue& q) {
  System& s = sys();
  while (!q.empty()) {
    Thread* t = q.popFront();
    t->queue = nullptr;
    t->state = State::Ready;
    if (t->suspend <= 0) {
      setRun(s, t);
    }
  }
}

void reschedule(Lock& lk) {
  System& s = sys();
  if (s.inHandler || s.sandbox) {
    return;
  }
  select(s, false);
  if (tlsSelf != nullptr && tlsHandler == 0) {
    waitTurn(s, lk);
  }
}

namespace {
// pcOSSetHostIdle: host work for one host thread while its game thread waits.
std::atomic<void (*)()> g_hostIdle = nullptr;
std::atomic<std::thread::id> g_hostIdleThread;

// Waits on `self` until `done`, or `until` passes. On the host idle thread, runs the host idle work about every
// millisecond meanwhile, without the lock: it never touches game state.
template <typename Done>
void waitIdle(Lock& lk, Thread* self, Done done, std::chrono::steady_clock::time_point until) {
  const auto idle = g_hostIdle.load();
  const bool hostIdle = idle != nullptr && std::this_thread::get_id() == g_hostIdleThread.load();
  while (!done() && std::chrono::steady_clock::now() < until) {
    checkAbandoned(lk, self);
    noteQuiet(sys());
    const auto woken = [&] { return done() || self->abandoned; };
    if (!hostIdle) {
      if (until == std::chrono::steady_clock::time_point::max()) {
        self->cv.wait(lk, woken);  // a deadline this far off overflows inside wait_until
      } else {
        self->cv.wait_until(lk, until, woken);
      }
      continue;
    }
    const auto next = std::min(until, std::chrono::steady_clock::now() + std::chrono::milliseconds(1));
    if (!self->cv.wait_until(lk, next, woken)) {
      lk.unlock();
      idle();
      lk.lock();
    }
  }
  checkAbandoned(lk, self);  // woken by the restart, whether or not `done` came too
}
}  // namespace

void safePoint(Lock& lk) {
  System& s = sys();
  if (s.inHandler || tlsSelf == nullptr || s.current != tlsSelf || s.sandbox) {
    return;
  }
  // Lockstep: game code that keeps running without waiting would never see time move, and a loop that polls for
  // what an interrupt brings (CShellMenu::FadeTheVolume waits on the sound frames) would spin forever. So after
  // kBusyCalls OS calls without a wait, the thread waits here for the next interrupt, as if that much CPU time had
  // passed. The count depends only on game code, so this happens at the same point every run.
  if (s.lockstep && s.irqEnabled && s.pending.empty() && s.spinner == nullptr && ++s.busyCalls >= kBusyCalls) {
    s.spinner = s.current;
    waitIdle(lk, s.current, [&] { return !s.pending.empty(); }, std::chrono::steady_clock::time_point::max());
    s.spinner = nullptr;
  }
  while (s.irqEnabled && !s.pending.empty()) {
    deliverOne(s, lk);
    select(s, false);
    waitTurn(s, lk);
  }
}

void post(Lock& lk, void (*fn)(void*), void* arg) {
  System& s = sys();
  if (s.sandbox && tlsSelf == s.sandboxThread && tlsHandler == 0) {
    s.sandboxPosts.push_back({fn, arg});  // the pass's own: dropped with it
    return;
  }
  s.pending.push_back({fn, arg});
  if (!s.initialized) {
    return;  // nothing runs game code yet; the first OS call starts the clock
  }
  if (s.current == nullptr) {
    idle(s, lk);  // every thread waits: run it here
  } else if (s.current == tlsSelf && tlsHandler == 0) {
    safePoint(lk);
  } else if (s.spinner != nullptr) {
    s.spinner->cv.notify_all();
  }
  // Otherwise the running thread takes it at its next safe point.
}

}  // namespace pc::os

using namespace pc::os;

// --- PC additions -----------------------------------------------------------

bool pc::os::quiet(const System& s) {
  return s.initialized && s.inHandler == 0 && s.pending.empty() &&
         (s.current == nullptr || (s.spinner != nullptr && s.current == s.spinner));
}

extern "C" void pcOSSandboxBegin(void) {
  Lock lk = enter("pcOSSandboxBegin");
  System& s = sys();
  s.sandbox = true;
  s.sandboxThread = tlsSelf;
  s.sandboxIrq = s.irqEnabled;
  s.sandboxBusy = s.busyCalls;
  s.sandboxViolations = 0;
}

extern "C" int pcOSSandboxEnd(void) {
  System& s = sys();
  Lock lk(s.lock);
  s.sandbox = false;
  s.sandboxThread = nullptr;
  s.irqEnabled = s.sandboxIrq;
  s.busyCalls = s.sandboxBusy;
  s.sandboxPosts.clear();
  return s.sandboxViolations;
}

extern "C" void pcOSSandboxViolation(const char* what) {
  System& s = sys();
  Lock lk(s.lock);
  if (s.sandbox) {
    sandboxCall(s, what);
  }
}

extern "C" void pcOSPostInterrupt(void (*fn)(void*), void* arg) {
  Lock lk(sys().lock);
  post(lk, fn, arg);
}

extern "C" void pcOSSafePoint(void) {
  Lock lk = enter("pcOSSafePoint");
  safePoint(lk);
}


namespace {

// Frees the retired threads whose host threads are done with them, or never started, waiting up to `wait` ms for
// each that isn't (with the lock let go meanwhile). One still running after that is logged and kept for next time.
void freeRetired(System& s, Lock& lk, DWORD wait) {
  std::vector<std::unique_ptr<Thread>> retired = std::move(s.retired);
  s.retired.clear();
  if (wait != 0) {
    lk.unlock();
  }
  std::vector<std::unique_ptr<Thread>> running;
  for (auto& t : retired) {
    if (t->ended == nullptr) {
      continue;
    }
    if (WaitForSingleObject(t->ended, wait) != WAIT_OBJECT_0) {
      if (wait != 0) {
        std::fprintf(stderr, "os: the host thread of game thread %p (priority %d) is still running it after %lu ms\n",
                     static_cast<void*>(t->handle), static_cast<int>(t->base), static_cast<unsigned long>(wait));
      }
      running.push_back(std::move(t));
      continue;
    }
    CloseHandle(t->ended);
    t->ended = nullptr;
  }
  if (wait != 0) {
    lk.lock();
  }
  retired.clear();  // with the lock: a Thread's destructor doesn't take it, but its queues name others
  for (auto& t : running) {
    s.retired.push_back(std::move(t));
  }
}

}  // namespace

extern "C" BOOL pcOSRebootReady(void) {
  System& s = sys();
  Lock lk(s.lock);
  Thread* self = tlsSelf;
  return self != nullptr && self->handle == &s.defaultHandle && s.current == self && s.inHandler == 0 &&
                 tlsHandler == 0 && !s.sandbox
             ? TRUE
             : FALSE;
}

extern "C" void pcOSReboot(void) {
  System& s = sys();
  Lock lk(s.lock);
  Thread* self = tlsSelf;
  if (self == nullptr || self->handle != &s.defaultHandle || s.inHandler != 0 || s.sandbox) {
    fatal("pcOSReboot: called from %s", self == nullptr ? "a host thread" : "a game thread other than main()'s");
  }
  // The other threads: a new process has none. Each wakes, sees it is abandoned and ends its host thread.
  for (auto it = s.threads.begin(); it != s.threads.end();) {
    Thread* t = it->second.get();
    if (t == self) {
      ++it;
      continue;
    }
    s.retired.push_back(std::move(it->second));
    it = s.threads.erase(it);
  }
  for (auto& t : s.retired) {  // with those replaced earlier, which may be parked
    t->abandoned = true;
    t->cv.notify_all();
  }
  // Each ends its host thread before anything else changes. Until then none runs game code: main() holds the baton.
  const size_t left = s.retired.size();
  freeRetired(s, lk, 5000);
  std::fprintf(stderr, "os: %zu threads of the program before freed, %zu still running\n", left - s.retired.size(),
               s.retired.size());
  for (WaitQueue& q : s.run) {
    q.threads.clear();
  }
  s.queues.clear();
  s.mutexes.clear();
  s.pending.clear();
  s.spinner = nullptr;
  s.busyCalls = 0;
  s.irqEnabled = true;
  s.current = self;
  self->state = State::Running;
  self->detached = true;
  self->suspend = 0;
  self->priority = self->base = kDefaultPriority;
  self->val = nullptr;
  self->queue = nullptr;
  self->waitingFor = nullptr;
  self->owned.clear();
  self->joiners.threads.clear();
  self->irqEnabled = true;
  s.defaultHandle = {};
  rebootAlarms();
  rebootLockstep();
  rebootSystem();
  rebootScriptHandles();
}

extern "C" void pcOSSetHostIdle(void (*idle)(void)) {
  g_hostIdleThread = std::this_thread::get_id();
  g_hostIdle = idle;
}

namespace {
std::atomic<void (*)(void)> g_waitHook{nullptr};
}

extern "C" void pcOSSetWaitHook(void (*hook)(void)) { g_waitHook.store(hook); }

extern "C" void pcOSWaitForInterrupt(void) {
  if (const auto hook = g_waitHook.load(std::memory_order_relaxed)) {
    hook();
  }
  Lock lk = enter("pcOSWaitForInterrupt");
  System& s = sys();
  if (s.inHandler) {
    fatal("pcOSWaitForInterrupt called from an interrupt handler");
  }
  if (!s.irqEnabled) {
    fatal("pcOSWaitForInterrupt with interrupts disabled: nothing can arrive");
  }
  Thread* self = s.current;
  s.spinner = self;
  waitIdle(lk, self, [&] { return !s.pending.empty(); }, std::chrono::steady_clock::time_point::max());
  s.spinner = nullptr;
  safePoint(lk);
}

extern "C" void pcOSIdle(void) {
  Lock lk = enter("pcOSIdle");
  System& s = sys();
  if (s.inHandler || !s.irqEnabled || highestReady(s) <= s.current->priority) {
    return;
  }
  Thread* self = s.current;
  s.spinner = self;
  // In lockstep nothing arrives until the game waits, so it waits for as long as that takes.
  waitIdle(lk, self, [&] { return !s.pending.empty(); },
           s.lockstep ? std::chrono::steady_clock::time_point::max()
                      : std::chrono::steady_clock::now() + std::chrono::milliseconds(5));
  s.spinner = nullptr;
  safePoint(lk);
}

// --- Interrupts -------------------------------------------------------------

extern "C" BOOL OSDisableInterrupts(void) {
  Lock lk = enter("OSDisableInterrupts");
  const bool old = sys().irqEnabled;
  sys().irqEnabled = false;
  return old;
}

extern "C" BOOL OSEnableInterrupts(void) {
  Lock lk = enter("OSEnableInterrupts");
  const bool old = sys().irqEnabled;
  sys().irqEnabled = true;
  safePoint(lk);
  return old;
}

extern "C" BOOL OSRestoreInterrupts(BOOL level) {
  Lock lk = enter("OSRestoreInterrupts");
  const bool old = sys().irqEnabled;
  sys().irqEnabled = level != FALSE;
  safePoint(lk);
  return old;
}

// --- Threads ----------------------------------------------------------------

extern "C" OSThread* OSGetCurrentThread(void) {
  Lock lk = enter("OSGetCurrentThread");
  return sys().current != nullptr ? sys().current->handle : nullptr;
}

extern "C" void OSInitThreadQueue(OSThreadQueue* queue) {
  Lock lk = enter("OSInitThreadQueue");
  sys().queues[queue] = {};
}

extern "C" BOOL OSCreateThread(OSThread* thread, void* (*func)(void*), void* param, void* /*stack*/,
                               u32 /*stackSize*/, OSPriority priority, u16 attr) {
  if (priority < OS_PRIORITY_MIN || priority > OS_PRIORITY_MAX) {
    return FALSE;
  }
  Lock lk = enter("OSCreateThread");
  System& s = sys();
  auto t = std::make_unique<Thread>();
  t->handle = thread;
  t->func = func;
  t->param = param;
  t->state = State::Ready;
  t->detached = (attr & OS_THREAD_ATTR_DETACH) != 0;
  t->suspend = 1;
  t->priority = t->base = priority;
  t->val = reinterpret_cast<void*>(-1);
  auto it = s.threads.find(thread);
  if (it != s.threads.end()) {
    const State old = it->second->state;
    if (old == State::Ready || old == State::Running || old == State::Waiting) {
      fatal("OSCreateThread: thread %p is still active", static_cast<void*>(thread));
    }
    s.retired.push_back(std::move(it->second));
    it->second = std::move(t);
    freeRetired(s, lk, 0);
  } else {
    s.threads.emplace(thread, std::move(t));
  }
  safePoint(lk);
  return TRUE;
}

extern "C" void OSCancelThread(OSThread* thread) {
  Lock lk = enter("OSCancelThread");
  System& s = sys();
  Thread& t = threadFor(thread, "OSCancelThread");
  switch (t.state) {
  case State::Ready:
    if (t.suspend <= 0) {
      unsetRun(&t);
    }
    break;
  case State::Running:
    break;
  case State::Waiting:
    t.queue->remove(&t);
    t.queue = nullptr;
    if (t.suspend <= 0 && t.waitingFor != nullptr) {
      updatePriority(t.waitingFor->owner);
    }
    break;
  default:
    safePoint(lk);
    return;
  }
  const bool self = &t == s.current;
  finish(&t, t.val);
  if (self) {
    select(s, false);
    idle(s, lk);
    park(lk);
  }
  reschedule(lk);
  safePoint(lk);
}

extern "C" s32 OSResumeThread(OSThread* thread) {
  Lock lk = enter("OSResumeThread");
  System& s = sys();
  Thread& t = threadFor(thread, "OSResumeThread");
  const s32 count = t.suspend--;
  if (t.suspend < 0) {
    t.suspend = 0;
  } else if (t.suspend == 0) {
    switch (t.state) {
    case State::Ready:
      t.priority = effectivePriority(&t);
      setRun(s, &t);
      break;
    case State::Waiting:
      t.queue->remove(&t);
      t.priority = effectivePriority(&t);
      t.queue->pushByPriority(&t);
      if (t.waitingFor != nullptr) {
        updatePriority(t.waitingFor->owner);
      }
      break;
    default:
      break;
    }
    reschedule(lk);
  }
  safePoint(lk);
  return count;
}

extern "C" s32 OSSuspendThread(OSThread* thread) {
  Lock lk = enter("OSSuspendThread");
  Thread& t = threadFor(thread, "OSSuspendThread");
  const s32 count = t.suspend++;
  if (count == 0) {
    switch (t.state) {
    case State::Running:
      t.state = State::Ready;
      break;
    case State::Ready:
      unsetRun(&t);
      break;
    case State::Waiting:
      t.queue->remove(&t);
      t.priority = OS_PRIORITY_MAX + 1;  // to the back of the queue while suspended
      t.queue->push(&t);
      if (t.waitingFor != nullptr) {
        updatePriority(t.waitingFor->owner);
      }
      break;
    default:
      break;
    }
    reschedule(lk);
  }
  safePoint(lk);
  return count;
}

extern "C" void OSSleepThread(OSThreadQueue* queue) {
  Lock lk = enter("OSSleepThread");
  sleepOn(lk, sys().queues[queue]);
  safePoint(lk);
}

extern "C" void OSWakeupThread(OSThreadQueue* queue) {
  Lock lk = enter("OSWakeupThread");
  wakeAll(sys().queues[queue]);
  reschedule(lk);
  safePoint(lk);
}

extern "C" void OSYieldThread(void) {
  Lock lk = enter("OSYieldThread");
  System& s = sys();
  select(s, true);
  if (tlsHandler == 0) {
    waitTurn(s, lk);
  }
  safePoint(lk);
}

extern "C" BOOL OSIsThreadTerminated(OSThread* thread) {
  Lock lk = enter("OSIsThreadTerminated");
  const State st = threadFor(thread, "OSIsThreadTerminated").state;
  return st == State::Moribund || st == State::None;
}
