#include "frame_log.hpp"

#include "start_level.hpp"

#include <chrono>
#include <cstdio>

#include <intrin.h>

#include <windows.h>
#include <psapi.h>

namespace {

std::FILE* g_file = nullptr;
std::chrono::steady_clock::time_point g_start;
unsigned long long g_startTsc = 0;

}  // namespace

namespace pc {

void initFrameLog(const std::string& path) {
  if (path.empty()) {
    return;
  }
  g_file = std::fopen(path.c_str(), "w");
  if (g_file == nullptr) {
    std::fprintf(stderr, "--frame-log: can't write %s\n", path.c_str());
    return;
  }
  g_start = std::chrono::steady_clock::now();
  g_startTsc = __rdtsc();
  std::fputs("frame,wall_ms,cpu_ms,working_set_mb,private_mb,level_updates\n", g_file);
}

void logFrame(int frame) {
  if (g_file == nullptr) {
    return;
  }
  const double wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_start).count();
  // GetProcessTimes counts in 15.6 ms ticks; the threads' cycle counts are exact, in the processor's time-stamp
  // counter's cycles, whose rate the wall clock gives.
  ULONG64 cycles = 0;
  double cpu = 0.0;
  const double tscPerMs = wall > 0.0 ? static_cast<double>(__rdtsc() - g_startTsc) / wall : 0.0;
  if (QueryProcessCycleTime(GetCurrentProcess(), &cycles) && tscPerMs > 0.0) {
    cpu = static_cast<double>(cycles) / tscPerMs;
  }
  PROCESS_MEMORY_COUNTERS_EX memory{};
  GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof memory);
  std::fprintf(g_file, "%d,%.3f,%.3f,%.1f,%.1f,%d\n", frame, wall, cpu, memory.WorkingSetSize / 1048576.0,
               memory.PrivateUsage / 1048576.0, levelUpdates());
  if (frame % 60 == 0) {
    std::fflush(g_file);
  }
}

}  // namespace pc
