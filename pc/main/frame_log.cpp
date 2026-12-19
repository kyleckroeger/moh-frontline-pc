#include "frame_log.hpp"

#include "start_level.hpp"

#include <chrono>

#include <aurora/gfx.h>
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
  std::fputs("frame,wall_ms,cpu_ms,working_set_mb,private_mb,level_updates,pipelines_compiled,pipeline_misses,"
             "skipped_draws,compile_ms,max_compile_ms,wait_ms,max_wait_ms,pipelines_pending\n",
             g_file);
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
  // Pipeline compiles, all counted since start (aurora/gfx.h).
  const AuroraPipelineStats pipes = aurora_get_pipeline_stats();
  std::fprintf(g_file, "%d,%.3f,%.3f,%.1f,%.1f,%d,%llu,%llu,%llu,%.1f,%.1f,%.1f,%.1f,%u\n", frame, wall, cpu,
               memory.WorkingSetSize / 1048576.0, memory.PrivateUsage / 1048576.0, levelUpdates(),
               static_cast<unsigned long long>(pipes.compiled), static_cast<unsigned long long>(pipes.misses),
               static_cast<unsigned long long>(pipes.skippedDraws), pipes.compileUs / 1000.0,
               pipes.maxCompileUs / 1000.0, pipes.waitUs / 1000.0, pipes.maxWaitUs / 1000.0, pipes.pending);
  if (frame % 60 == 0) {
    std::fflush(g_file);
  }
}

}  // namespace pc
