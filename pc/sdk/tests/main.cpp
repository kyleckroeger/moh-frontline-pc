#include "test.hpp"

#include <aurora/aurora.h>

#include <atomic>
#include <chrono>
#include <cstring>

namespace {
std::atomic<AuroraTimeSource> g_timeSource{nullptr};
}

// Aurora's, for lockstep.
extern "C" void aurora_set_time_source(AuroraTimeSource source) { g_timeSource = source; }

// The PC SDK takes time from Aurora's OSGetTime; the tests use the host clock, or lockstep's.
extern "C" OSTime OSGetTime(void) {
  if (const AuroraTimeSource source = g_timeSource.load()) {
    return source();
  }
  using namespace std::chrono;
  static const auto start = steady_clock::now();
  const auto ns = duration_cast<nanoseconds>(steady_clock::now() - start).count();
  return static_cast<OSTime>(ns) * (OS_TIMER_CLOCK / 500000) / 2000;  // 40.5 MHz: ns * 81 / 2000
}

namespace test {

std::vector<std::string> log;
u8 stack[4][4096];

std::map<std::string, std::function<void()>>& registry() {
  static std::map<std::string, std::function<void()>> tests;
  return tests;
}

void dumpLog() {
  std::fprintf(stderr, "log:");
  for (const auto& s : log) {
    std::fprintf(stderr, " [%s]", s.c_str());
  }
  std::fprintf(stderr, "\n");
}

namespace {
OSMessageQueue sleepQueue;
OSMessage sleepMsg[1];
void sleepHandler(OSAlarm*, OSContext*) { OSSendMessage(&sleepQueue, nullptr, OS_MESSAGE_NOBLOCK); }
}  // namespace

void sleepMs(s64 n) {
  static bool init = false;
  if (!init) {
    OSInitMessageQueue(&sleepQueue, sleepMsg, 1);
    init = true;
  }
  OSAlarm alarm;
  OSCreateAlarm(&alarm);
  OSSetAlarm(&alarm, ms(n), sleepHandler);
  OSMessage m;
  OSReceiveMessage(&sleepQueue, &m, OS_MESSAGE_BLOCK);
}

}  // namespace test

int main(int argc, char** argv) {
  if (argc != 2 || std::strcmp(argv[1], "--list") == 0) {
    for (const auto& [name, _] : test::registry()) {
      std::printf("%s\n", name.c_str());
    }
    return argc == 2 ? 0 : 2;
  }
  auto it = test::registry().find(argv[1]);
  if (it == test::registry().end()) {
    std::fprintf(stderr, "no test named %s\n", argv[1]);
    return 2;
  }
  it->second();
  std::fflush(stdout);
  std::_Exit(0);  // host threads may still be parked, as on the console
}
