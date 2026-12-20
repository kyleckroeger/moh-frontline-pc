// --perf-log FILE: a CSV of events, for tools/bench.py.
//
//   S,ms                                                  at the start: milliseconds since the process started
//   U,frame,t_us,level_updates,main,fifo,process,wide_us,hurried,dvd_reads,dvd_bytes,dvd_busy_us
//                                                         a game update ended (the game thread hands its frame on);
//                                                         hurried: a loading screen frame (pc/vi.h); dvd_*: disc
//                                                         reads so far, their bytes, and the time any was under way
//   P,id,t_us,redraw,worker                               Aurora presented a frame (a new one, or a redraw)
//   G,id,t_us,redraw,gpu_ns                               that frame's GPU time, from timestamp queries, as it
//                                                         arrives; id 0: a new frame drawn but presented only by
//                                                         a redraw (--smooth-motion), whose present is timed apart
//   T,tsc_per_us                                          at the end: the cycle counts' rate
//
// main, fifo, worker and process are CPU cycle counts so far (QueryThreadCycleTime: only cycles the thread ran, not
// time it waited) of the game's main thread, Aurora's FIFO processor (which turns the game's GX commands into draws),
// Aurora's render worker (which encodes and submits them, and redraws between updates) and the whole process. The
// cycles tick at the time-stamp counter's rate, which T gives. Events are kept in memory and written at exit, so
// writing them costs the measured threads nothing while they run.

#include "perf_log.hpp"

#include "start_level.hpp"
#include "wide_pass.hpp"

#include <aurora/aurora.h>
#include <pc/vi.h>

#include <cstdio>
#include <cwchar>
#include <mutex>
#include <string>

#include <intrin.h>

#include <windows.h>
#include <tlhelp32.h>

extern "C" void pcDVDStats(u64* reads, u64* bytes, u64* busyUs);  // pc/sdk/dvd

namespace {

std::FILE* g_file = nullptr;
std::mutex g_mutex;
std::string g_buffer;
HANDLE g_mainThread = nullptr;
HANDLE g_fifoThread = nullptr;
LARGE_INTEGER g_frequency{};
LARGE_INTEGER g_startQpc{};
unsigned long long g_startTsc = 0;

long long nowUs() {
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return (t.QuadPart - g_startQpc.QuadPart) * 1000000 / g_frequency.QuadPart;
}

ULONG64 cycles(HANDLE thread) {
  ULONG64 c = 0;
  if (thread != nullptr) {
    QueryThreadCycleTime(thread, &c);
  }
  return c;
}

// A thread of this process by its name (SetThreadDescription), or null.
HANDLE findThread(const wchar_t* name) {
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    return nullptr;
  }
  HANDLE found = nullptr;
  THREADENTRY32 entry{};
  entry.dwSize = sizeof entry;
  const DWORD self = GetCurrentProcessId();
  for (BOOL more = Thread32First(snapshot, &entry); more && found == nullptr; more = Thread32Next(snapshot, &entry)) {
    if (entry.th32OwnerProcessID != self) {
      continue;
    }
    HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
    if (thread == nullptr) {
      continue;
    }
    PWSTR description = nullptr;
    if (SUCCEEDED(GetThreadDescription(thread, &description)) && description != nullptr &&
        std::wcscmp(description, name) == 0) {
      found = thread;
    } else {
      CloseHandle(thread);
    }
    LocalFree(description);
  }
  CloseHandle(snapshot);
  return found;
}

void append(const char* line, int length) {
  std::lock_guard lock{g_mutex};
  g_buffer.append(line, static_cast<size_t>(length));
}

// Render worker.
void onFrameTiming(uint64_t id, bool redraw, uint64_t gpuNs) {
  char line[128];
  int n;
  if (gpuNs == 0) {
    n = std::snprintf(line, sizeof line, "P,%llu,%lld,%d,%llu\n", static_cast<unsigned long long>(id), nowUs(),
                      redraw ? 1 : 0, static_cast<unsigned long long>(cycles(GetCurrentThread())));
  } else {
    n = std::snprintf(line, sizeof line, "G,%llu,%lld,%d,%llu\n", static_cast<unsigned long long>(id), nowUs(),
                      redraw ? 1 : 0, static_cast<unsigned long long>(gpuNs));
  }
  append(line, n);
}

}  // namespace

namespace pc {

void initPerfLog(const std::string& path) {
  if (path.empty()) {
    return;
  }
  g_file = std::fopen(path.c_str(), "w");
  if (g_file == nullptr) {
    std::fprintf(stderr, "--perf-log: can't write %s\n", path.c_str());
    return;
  }
  QueryPerformanceFrequency(&g_frequency);
  QueryPerformanceCounter(&g_startQpc);
  g_startTsc = __rdtsc();
  DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_mainThread,
                  THREAD_QUERY_LIMITED_INFORMATION, FALSE, 0);
  g_buffer.reserve(16u << 20);
  FILETIME created, exited, kernel, user, now;
  if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
    GetSystemTimePreciseAsFileTime(&now);
    const auto ticks = [](const FILETIME& t) { return (static_cast<long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    char line[64];
    append(line, std::snprintf(line, sizeof line, "S,%.1f\n", (ticks(now) - ticks(created)) / 1e4));
  }
  aurora_set_frame_timing_hook(onFrameTiming);
}

void perfLogUpdate(int frame) {
  if (g_file == nullptr) {
    return;
  }
  if (g_fifoThread == nullptr) {
    g_fifoThread = findThread(L"Aurora FIFO processor");
  }
  ULONG64 process = 0;
  QueryProcessCycleTime(GetCurrentProcess(), &process);
  u64 reads = 0, bytes = 0, busyUs = 0;
  pcDVDStats(&reads, &bytes, &busyUs);
  char line[256];
  const int n = std::snprintf(line, sizeof line, "U,%d,%lld,%d,%llu,%llu,%llu,%.0f,%d,%llu,%llu,%llu\n", frame, nowUs(),
                              levelUpdates(), static_cast<unsigned long long>(cycles(g_mainThread)),
                              static_cast<unsigned long long>(cycles(g_fifoThread)),
                              static_cast<unsigned long long>(process), widePassStats().totalUs,
                              pcVIFrameHurried() ? 1 : 0, static_cast<unsigned long long>(reads),
                              static_cast<unsigned long long>(bytes), static_cast<unsigned long long>(busyUs));
  append(line, n);
}

void finishPerfLog() {
  if (g_file == nullptr) {
    return;
  }
  aurora_set_frame_timing_hook(nullptr);
  const long long us = nowUs();
  const double tscPerUs = us > 0 ? static_cast<double>(__rdtsc() - g_startTsc) / static_cast<double>(us) : 0.0;
  {
    std::lock_guard lock{g_mutex};
    std::fwrite(g_buffer.data(), 1, g_buffer.size(), g_file);
    g_buffer.clear();
  }
  std::fprintf(g_file, "T,%.4f\n", tscPerUs);
  std::fclose(g_file);
  g_file = nullptr;
}

}  // namespace pc
