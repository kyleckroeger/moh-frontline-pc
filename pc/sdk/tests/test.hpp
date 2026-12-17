// A small harness for the PC SDK tests. Every test runs in its own process,
// since the SDK's state is global, as on the console: pc_sdk_tests <name>.
#pragma once

#include <dolphin/os.h>

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace test {

std::map<std::string, std::function<void()>>& registry();

struct Register {
  Register(const char* name, std::function<void()> fn) { registry().emplace(name, std::move(fn)); }
};

// An order of events. Written only by whoever holds the CPU.
extern std::vector<std::string> log;
inline void note(const std::string& s) { log.push_back(s); }
inline bool logIs(const std::vector<std::string>& expected) { return log == expected; }
void dumpLog();

inline OSTime ms(s64 n) { return OSMillisecondsToTicks(n); }
void sleepMs(s64 n);  // the calling game thread waits on an alarm

extern u8 stack[4][4096];

}  // namespace test

#define TEST(group, name)                                              \
  static void group##_##name();                                        \
  static test::Register reg_##group##_##name(#group "." #name, group##_##name); \
  static void group##_##name()

#define CHECK(cond)                                                                   \
  do {                                                                                \
    if (!(cond)) {                                                                    \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      test::dumpLog();                                                                \
      std::exit(1);                                                                   \
    }                                                                                 \
  } while (0)
