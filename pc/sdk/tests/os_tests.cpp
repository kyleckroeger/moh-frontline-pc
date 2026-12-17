// Tests for the PC threading layer (pc/sdk/os). Each test runs in its own
// process, since the OS is global state: pc_sdk_tests <name>. The expected
// orders come from the SDK's scheduling rules (OSThread.c, OSMutex.c,
// OSMessage.c, OSAlarm.c in the decomp).

#include <dolphin/os.h>
#include <pc/os.h>


#include "test.hpp"

#include <chrono>
#include <cstring>
#include <thread>

using test::logIs;
using test::ms;
using test::note;
using test::sleepMs;

// --- Threads ------------------------------------------------------------------

static OSThread g_a, g_b, g_c;
static OSThreadQueue g_q0, g_q1;

TEST(os, resume_higher_priority_preempts) {
  OSCreateThread(&g_a, [](void*) -> void* { note("child"); return nullptr; }, nullptr, test::stack[0] + 4096, 4096, 10, 0);
  note("created");
  CHECK(OSResumeThread(&g_a) == 1);
  note("resumed");
  CHECK(logIs({"created", "child", "resumed"}));
  CHECK(OSIsThreadTerminated(&g_a));
}

TEST(os, resume_lower_priority_waits) {
  OSInitThreadQueue(&g_q0);
  OSCreateThread(&g_a, [](void*) -> void* {
    note("child");
    OSWakeupThread(&g_q0);
    return nullptr;
  }, nullptr, test::stack[0] + 4096, 4096, 20, 0);
  OSResumeThread(&g_a);
  note("resumed");
  OSSleepThread(&g_q0);
  note("woken");
  CHECK(logIs({"resumed", "child", "woken"}));
}

static int g_done;
static void* yielder(void* name) {
  for (int i = 0; i < 3; ++i) {
    note(std::string(static_cast<const char*>(name)) + std::to_string(i));
    OSYieldThread();
  }
  if (++g_done == 2) {
    OSWakeupThread(&g_q0);
  }
  return nullptr;
}

TEST(os, yield_round_robin) {
  OSInitThreadQueue(&g_q0);
  OSCreateThread(&g_a, yielder, (void*)"A", test::stack[0] + 4096, 4096, 16, 0);
  OSCreateThread(&g_b, yielder, (void*)"B", test::stack[1] + 4096, 4096, 16, 0);
  OSResumeThread(&g_a);
  OSResumeThread(&g_b);
  note("main");  // equal priority: no preemption
  OSSleepThread(&g_q0);
  CHECK(logIs({"main", "A0", "B0", "A1", "B1", "A2", "B2"}));
}

TEST(os, suspend_counts) {
  OSCreateThread(&g_a, [](void*) -> void* { note("ran"); return nullptr; }, nullptr, test::stack[0] + 4096, 4096, 20, 0);
  CHECK(OSSuspendThread(&g_a) == 1);
  CHECK(OSResumeThread(&g_a) == 2);
  CHECK(OSResumeThread(&g_a) == 1);
  CHECK(OSResumeThread(&g_a) == 0);  // already running: stays at 0
  CHECK(test::log.empty());              // lower priority than main
}

TEST(os, self_suspend) {
  OSCreateThread(&g_a, [](void*) -> void* {
    note("a");
    OSSuspendThread(OSGetCurrentThread());
    note("b");
    return nullptr;
  }, nullptr, test::stack[0] + 4096, 4096, 10, 0);
  OSResumeThread(&g_a);
  note("main");
  OSResumeThread(&g_a);
  CHECK(logIs({"a", "main", "b"}));
}

TEST(os, thread_return_terminates) {
  OSCreateThread(&g_a, [](void*) -> void* { return (void*)42; }, nullptr, test::stack[0] + 4096, 4096, 10, 0);
  CHECK(!OSIsThreadTerminated(&g_a));
  OSResumeThread(&g_a);
  CHECK(OSIsThreadTerminated(&g_a));
}

TEST(os, cancel_waiting_thread) {
  OSInitThreadQueue(&g_q0);
  OSCreateThread(&g_a, [](void*) -> void* {
    note("sleeping");
    OSSleepThread(&g_q0);
    note("must not run");
    return nullptr;
  }, nullptr, test::stack[0] + 4096, 4096, 10, 0);
  OSResumeThread(&g_a);
  OSCancelThread(&g_a);
  CHECK(OSIsThreadTerminated(&g_a));
  OSWakeupThread(&g_q0);
  sleepMs(10);
  CHECK(logIs({"sleeping"}));
}

TEST(os, current_thread) {
  OSThread* main = OSGetCurrentThread();
  CHECK(main != nullptr);
  static OSThread* seen;
  OSCreateThread(&g_a, [](void*) -> void* { seen = OSGetCurrentThread(); return nullptr; }, nullptr,
                 test::stack[0] + 4096, 4096, 10, 0);
  OSResumeThread(&g_a);
  CHECK(seen == &g_a);
  CHECK(OSGetCurrentThread() == main);
}

// --- Mutexes ------------------------------------------------------------------

static OSMutex g_mutex;

TEST(os, mutex_priority_inheritance) {
  // L (20) holds the mutex and sleeps. H (10) blocks on it, lending L its
  // priority, so when main (16) wakes L, L preempts main. Without inheritance
  // main would carry on first.
  OSInitMutex(&g_mutex);
  OSInitThreadQueue(&g_q0);
  OSInitThreadQueue(&g_q1);
  OSCreateThread(&g_a, [](void*) -> void* {
    OSLockMutex(&g_mutex);
    note("L locked");
    OSWakeupThread(&g_q0);
    OSSleepThread(&g_q1);
    note("L woke");
    OSUnlockMutex(&g_mutex);
    return nullptr;
  }, nullptr, test::stack[0] + 4096, 4096, 20, 0);
  OSCreateThread(&g_b, [](void*) -> void* {
    note("H wants");
    OSLockMutex(&g_mutex);
    note("H locked");
    OSUnlockMutex(&g_mutex);
    return nullptr;
  }, nullptr, test::stack[1] + 4096, 4096, 10, 0);
  OSResumeThread(&g_a);
  OSSleepThread(&g_q0);
  OSResumeThread(&g_b);
  OSWakeupThread(&g_q1);
  note("main");
  CHECK(logIs({"L locked", "H wants", "L woke", "H locked", "main"}));
}

TEST(os, mutex_recursive) {
  OSInitMutex(&g_mutex);
  OSLockMutex(&g_mutex);
  OSLockMutex(&g_mutex);
  OSCreateThread(&g_a, [](void*) -> void* {
    OSLockMutex(&g_mutex);
    note("other");
    return nullptr;  // returning releases it
  }, nullptr, test::stack[0] + 4096, 4096, 10, 0);
  OSResumeThread(&g_a);
  OSUnlockMutex(&g_mutex);
  note("still mine");
  OSUnlockMutex(&g_mutex);
  OSLockMutex(&g_mutex);
  note("mine again");
  CHECK(logIs({"still mine", "other", "mine again"}));
}

// --- Message queues -------------------------------------------------------------

static OSMessageQueue g_mq;
static OSMessage g_mqBuf[2];

TEST(os, message_queue) {
  OSInitMessageQueue(&g_mq, g_mqBuf, 2);
  OSCreateThread(&g_a, [](void*) -> void* {
    for (int i = 0; i < 3; ++i) {
      OSMessage m;
      OSReceiveMessage(&g_mq, &m, OS_MESSAGE_BLOCK);
      note("got " + std::to_string(reinterpret_cast<uintptr_t>(m)));
    }
    return nullptr;
  }, nullptr, test::stack[0] + 4096, 4096, 10, 0);
  OSResumeThread(&g_a);  // runs, then waits for a message
  for (uintptr_t i = 1; i <= 3; ++i) {
    note("send " + std::to_string(i));
    CHECK(OSSendMessage(&g_mq, reinterpret_cast<OSMessage>(i), OS_MESSAGE_BLOCK));
  }
  CHECK(logIs({"send 1", "got 1", "send 2", "got 2", "send 3", "got 3"}));

  OSMessage m;
  CHECK(!OSReceiveMessage(&g_mq, &m, OS_MESSAGE_NOBLOCK));
  int a = 0, b = 0, c = 0;
  CHECK(OSSendMessage(&g_mq, &a, OS_MESSAGE_NOBLOCK));
  CHECK(OSSendMessage(&g_mq, &b, OS_MESSAGE_NOBLOCK));
  CHECK(!OSSendMessage(&g_mq, &c, OS_MESSAGE_NOBLOCK));  // full
  CHECK(OSReceiveMessage(&g_mq, &m, OS_MESSAGE_NOBLOCK) && m == &a);
  CHECK(OSReceiveMessage(&g_mq, &m, OS_MESSAGE_NOBLOCK) && m == &b);  // full 64-bit pointers survive

  OSMessageQueue never;  // never initialized: no room, nothing to receive
  CHECK(!OSSendMessage(&never, &a, OS_MESSAGE_NOBLOCK));
  CHECK(!OSReceiveMessage(&never, &m, OS_MESSAGE_NOBLOCK));
}

// --- Interrupts ---------------------------------------------------------------

static void irqNote(void* text) { note(static_cast<const char*>(text)); }

TEST(os, interrupts_deferred_while_disabled) {
  OSGetCurrentThread();  // main becomes the default thread
  BOOL enabled = OSDisableInterrupts();
  CHECK(enabled);
  std::thread([] { pcOSPostInterrupt(irqNote, (void*)"irq"); }).join();
  pcOSSafePoint();
  CHECK(test::log.empty());
  note("restore");
  OSRestoreInterrupts(enabled);
  CHECK(logIs({"restore", "irq"}));

  // Enabled, but main is busy in game code: it waits for main's next safe point.
  std::thread([] { pcOSPostInterrupt(irqNote, (void*)"irq2"); }).join();
  note("busy");
  pcOSSafePoint();
  CHECK(logIs({"restore", "irq", "busy", "irq2"}));
}

TEST(os, handler_runs_with_interrupts_disabled) {
  OSGetCurrentThread();
  static BOOL inside = TRUE;
  std::thread([] {
    pcOSPostInterrupt([](void*) {
      inside = OSDisableInterrupts();
      OSRestoreInterrupts(inside);
    }, nullptr);
  }).join();
  pcOSSafePoint();
  CHECK(!inside);
  CHECK(OSDisableInterrupts());  // and main's flag is back as it was
  OSEnableInterrupts();
}

TEST(os, interrupt_wakes_idle_thread) {
  OSInitThreadQueue(&g_q0);
  static OSThread* during = (OSThread*)1;
  std::thread poster([] {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    pcOSPostInterrupt([](void*) {
      during = OSGetCurrentThread();
      note("irq");
      OSWakeupThread(&g_q0);
    }, nullptr);
  });
  note("sleep");
  OSSleepThread(&g_q0);
  note("woken");
  poster.join();
  CHECK(logIs({"sleep", "irq", "woken"}));
  CHECK(during == nullptr);  // nothing was running: the idle loop took it
}

TEST(os, interrupt_preempts_at_safe_point) {
  // A handler wakes a higher-priority thread: it runs as soon as the handler
  // is done, before main gets back to its own code.
  OSInitThreadQueue(&g_q0);
  OSCreateThread(&g_a, [](void*) -> void* {
    OSSleepThread(&g_q0);
    note("high");
    return nullptr;
  }, nullptr, test::stack[0] + 4096, 4096, 10, 0);
  OSResumeThread(&g_a);
  std::thread([] {
    pcOSPostInterrupt([](void*) { note("irq"); OSWakeupThread(&g_q0); }, nullptr);
  }).join();
  note("main");
  pcOSSafePoint();
  note("main again");
  CHECK(logIs({"main", "irq", "high", "main again"}));
}

// --- Alarms -------------------------------------------------------------------

static OSAlarm g_alarm;
static OSMessageQueue g_alarmQ;
static OSMessage g_alarmBuf[8];
static int g_fires;

TEST(os, alarm_wakes_thread) {
  OSInitMessageQueue(&g_alarmQ, g_alarmBuf, 8);
  OSCreateAlarm(&g_alarm);
  const OSTime start = OSGetTime();
  OSSetAlarm(&g_alarm, ms(20), [](OSAlarm* a, OSContext*) {
    CHECK(a == &g_alarm);
    OSSendMessage(&g_alarmQ, nullptr, OS_MESSAGE_NOBLOCK);
  });
  OSMessage m;
  OSReceiveMessage(&g_alarmQ, &m, OS_MESSAGE_BLOCK);
  const OSTime took = OSGetTime() - start;
  CHECK(took >= ms(20));
  CHECK(took < ms(1000));
}

TEST(os, periodic_alarm) {
  OSInitMessageQueue(&g_alarmQ, g_alarmBuf, 8);
  OSCreateAlarm(&g_alarm);
  OSSetPeriodicAlarm(&g_alarm, OSGetTime(), ms(5), [](OSAlarm*, OSContext*) {
    ++g_fires;
    OSSendMessage(&g_alarmQ, nullptr, OS_MESSAGE_NOBLOCK);
  });
  OSMessage m;
  for (int i = 0; i < 5; ++i) {
    OSReceiveMessage(&g_alarmQ, &m, OS_MESSAGE_BLOCK);
  }
  OSCancelAlarm(&g_alarm);
  const int fired = g_fires;
  sleepMs(30);
  CHECK(fired >= 5);
  CHECK(g_fires == fired);
}

TEST(os, cancelled_alarm_never_fires) {
  // The alarm comes due while interrupts are off, then is cancelled: on the
  // GameCube its handler never runs, because the decrementer interrupt that
  // would run it is only taken after OSRestoreInterrupts.
  OSCreateAlarm(&g_alarm);
  OSSetAlarm(&g_alarm, ms(1), [](OSAlarm*, OSContext*) { note("fired"); });
  const BOOL enabled = OSDisableInterrupts();
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  OSCancelAlarm(&g_alarm);
  OSRestoreInterrupts(enabled);
  sleepMs(20);
  CHECK(test::log.empty());
}

TEST(os, alarms_fire_in_order) {
  static OSAlarm alarms[3];
  for (int i = 0; i < 3; ++i) {
    OSCreateAlarm(&alarms[i]);
  }
  auto handler = [](OSAlarm* a, OSContext*) { note(std::to_string(a - alarms)); };
  OSSetAlarm(&alarms[0], ms(15), handler);
  OSSetAlarm(&alarms[1], ms(5), handler);
  OSSetAlarm(&alarms[2], ms(15), handler);
  sleepMs(40);
  CHECK(logIs({"1", "0", "2"}));
}

// --- Contracts ------------------------------------------------------------------

TEST(os, game_objects_untouched) {
  // Game code declares OS objects at their GameCube sizes (EA's OSThread is
  // 784 bytes). The PC layer must never write into them.
  alignas(16) static u8 thread[784], queue[32], alarm[40], mutex[24], tq[8];
  std::memset(thread, 0xAB, sizeof thread);
  std::memset(queue, 0xAB, sizeof queue);
  std::memset(alarm, 0xAB, sizeof alarm);
  std::memset(mutex, 0xAB, sizeof mutex);
  std::memset(tq, 0xAB, sizeof tq);
  auto* t = reinterpret_cast<OSThread*>(thread);
  auto* q = reinterpret_cast<OSMessageQueue*>(queue);
  auto* a = reinterpret_cast<OSAlarm*>(alarm);
  auto* m = reinterpret_cast<OSMutex*>(mutex);
  auto* w = reinterpret_cast<OSThreadQueue*>(tq);
  static OSMessage buf[1];
  OSInitMessageQueue(q, buf, 1);
  OSInitMutex(m);
  OSInitThreadQueue(w);
  OSCreateAlarm(a);
  OSCreateThread(t, [](void* p) -> void* {
    auto** objs = static_cast<void**>(p);
    OSLockMutex(static_cast<OSMutex*>(objs[0]));
    OSSendMessage(static_cast<OSMessageQueue*>(objs[1]), (void*)7, OS_MESSAGE_BLOCK);
    OSSleepThread(static_cast<OSThreadQueue*>(objs[2]));
    OSUnlockMutex(static_cast<OSMutex*>(objs[0]));
    return nullptr;
  }, (void*)(new void*[3]{m, q, w}), test::stack[0] + 4096, 4096, 10, 0);
  OSResumeThread(t);
  OSSetAlarm(a, ms(1), [](OSAlarm*, OSContext*) {});
  OSMessage msg;
  OSReceiveMessage(q, &msg, OS_MESSAGE_BLOCK);
  OSWakeupThread(w);
  sleepMs(10);
  CHECK(OSIsThreadTerminated(t));
  for (auto [p, n] : {std::pair{thread, sizeof thread}, {queue, sizeof queue}, {alarm, sizeof alarm},
                      {mutex, sizeof mutex}, {tq, sizeof tq}}) {
    for (size_t i = 0; i < n; ++i) {
      CHECK(p[i] == 0xAB);
    }
  }
}

TEST(os, foreign_call_aborts) {
  OSGetCurrentThread();
  std::thread([] { OSGetCurrentThread(); }).join();  // a host thread that isn't game code
}

// --- Waiting for an interrupt ---------------------------------------------------

static volatile bool g_flag;

TEST(os, wait_for_interrupt_keeps_cpu) {
  // The CScreen::Wait pattern: spin until a handler clears a flag. The spinner
  // keeps the CPU, so a ready lower-priority thread doesn't run meanwhile.
  OSCreateThread(&g_a, [](void*) -> void* { note("low"); return nullptr; }, nullptr, test::stack[0] + 4096, 4096,
                 20, 0);
  OSResumeThread(&g_a);
  g_flag = true;
  std::thread poster([] {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    pcOSPostInterrupt([](void*) { note("irq"); g_flag = false; }, nullptr);
  });
  while (g_flag) {
    pcOSWaitForInterrupt();
  }
  note("done");
  poster.join();
  CHECK(logIs({"irq", "done"}));
}

TEST(os, idle_lets_woken_thread_run) {
  // The FILESYS_waitop pattern: the main thread polls while a file thread waits
  // for the read's interrupt. With nothing to come, pcOSIdle returns by itself.
  OSInitThreadQueue(&g_q0);
  g_flag = true;
  OSCreateThread(&g_a, [](void*) -> void* {
    OSSleepThread(&g_q0);
    note("file");
    g_flag = false;
    return nullptr;
  }, nullptr, test::stack[0] + 4096, 4096, 10, 0);
  OSResumeThread(&g_a);
  pcOSIdle();
  std::thread poster([] {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    pcOSPostInterrupt([](void*) { OSWakeupThread(&g_q0); }, nullptr);
  });
  while (g_flag) {
    pcOSIdle();
  }
  note("done");
  poster.join();
  CHECK(logIs({"file", "done"}));
}

TEST(os, wait_for_interrupt_disabled_aborts) {
  OSDisableInterrupts();
  pcOSWaitForInterrupt();
}
