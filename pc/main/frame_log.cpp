#include "frame_log.hpp"

#include "process_usage.hpp"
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
double g_wallBase = 0.0;  // where this process's times start: the last process's, after a level's end
double g_cpuBase = 0.0;
double g_lastWall = 0.0;
double g_lastCpu = 0.0;
pc::ProcessUsage g_usage;  // the last sample of what a frame doesn't take each time

}  // namespace

namespace pc {

void initFrameLog(const std::string& path, bool append, double wallMs, double cpuMs) {
  if (path.empty()) {
    return;
  }
  g_file = std::fopen(path.c_str(), append ? "a" : "w");
  if (g_file == nullptr) {
    std::fprintf(stderr, "--frame-log: can't write %s\n", path.c_str());
    return;
  }
  g_start = std::chrono::steady_clock::now();
  g_startTsc = __rdtsc();
  if (append) {
    g_wallBase = g_lastWall = wallMs;
    g_cpuBase = g_lastCpu = cpuMs;
    return;
  }
  std::fputs("frame,wall_ms,cpu_ms,working_set_mb,private_mb,level_updates,pipelines_compiled,pipeline_misses,"
             "skipped_draws,compile_ms,max_compile_ms,wait_ms,max_wait_ms,pipelines_pending,handles,gdi_objects,heap_mb,"
             "heap_blocks,heap_committed_mb,graphics_mb\n",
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
  g_lastWall = g_wallBase + wall;
  g_lastCpu = g_cpuBase + cpu;
  PROCESS_MEMORY_COUNTERS_EX memory{};
  GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof memory);
  // Pipeline compiles, all counted since start (aurora/gfx.h).
  const AuroraPipelineStats pipes = aurora_get_pipeline_stats();
  // Kernel handles and GDI objects: a leak shows as a count that keeps growing (tools/monkey.py's soak).
  DWORD handles = 0;
  GetProcessHandleCount(GetCurrentProcess(), &handles);
  const DWORD gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
  // The heaps and graphics memory every 300 frames (walking the heaps takes a millisecond or two): private memory
  // also holds pools that grow in steps and stay, and the heaps' bytes in use tell those from a leak (tools/monkey.py).
  if (frame % 300 == 0 || g_usage.privateBytes == 0) {
    g_usage = pc::processUsage();
  }
  std::fprintf(g_file, "%d,%.3f,%.3f,%.1f,%.1f,%d,%llu,%llu,%llu,%.1f,%.1f,%.1f,%.1f,%u,%lu,%lu,%.2f,%llu,%.1f,%.1f\n",
               frame, g_lastWall,
               g_lastCpu,
               memory.WorkingSetSize / 1048576.0, memory.PrivateUsage / 1048576.0, levelUpdates(),
               static_cast<unsigned long long>(pipes.compiled), static_cast<unsigned long long>(pipes.misses),
               static_cast<unsigned long long>(pipes.skippedDraws), pipes.compileUs / 1000.0,
               pipes.maxCompileUs / 1000.0, pipes.waitUs / 1000.0, pipes.maxWaitUs / 1000.0, pipes.pending,
               static_cast<unsigned long>(handles), static_cast<unsigned long>(gdi), g_usage.heapBytes / 1048576.0,
               g_usage.heapBlocks, g_usage.heapCommitted / 1048576.0, g_usage.graphicsBytes / 1048576.0);
  if (frame % 60 == 0) {
    std::fflush(g_file);
  }
}

void lastFrameLogTimes(double* wallMs, double* cpuMs) {
  *wallMs = g_lastWall;
  *cpuMs = g_lastCpu;
}

}  // namespace pc
