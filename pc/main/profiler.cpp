// --profile FILE: a sampling profiler built into the game, for finding which
// threads use CPU time and where.
//
// A thread of its own wakes about every millisecond. For each other thread of
// the process it reads how many CPU cycles the thread has used since the last
// sample (QueryThreadCycleTime): a thread that waited the whole time used none.
// If it was busy, the profiler suspends it, reads its registers, unwinds a few
// frames with the executable's and the system DLLs' unwind tables, and resumes
// it. A stack is weighted by the cycles its thread used since the last sample,
// so a thread that sleeps doesn't look hot however often it is caught sleeping.
// Waiting threads' stacks are captured too, less often, to show where they wait.
//
// Suspending a thread costs it CPU time: Windows suspends a thread by having it
// run a little kernel code, which also breaks into a wait. So a thread is only
// suspended when it was busy anyway, or now and then, and the cycles counted
// for each thread leave out what the samples themselves cost it (as far as can
// be seen: what it used between before suspending and after resuming).
//
// The file is text; tools/profile_report.py symbolizes and summarises it.
//   module NAME BASE SIZE                 every module loaded at the end
//   thread TID CYCLES CPU_MS SAMPLES BUSY NAME   CYCLES without the samples' cost; CPU_MS with it
//   stack TID CYCLES BUSY IDLE ADDR...   ADDR: module+0xOFFSET, innermost first
//   export MODULE+0xOFFSET NAME+0xOFF     nearest export, for system DLL frames
//
// While a thread is suspended the profiler doesn't allocate or print: the
// thread may hold the heap's lock.

#include "profiler.hpp"

#include <windows.h>
#include <tlhelp32.h>
#include <x86intrin.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace pc {
namespace {

constexpr int kDepth = 20;         // frames kept per stack
constexpr int kIdleEvery = 16;     // a waiting thread's stack is captured every this many samples
constexpr uint64_t kBusyCycles = 50'000;  // used since the last sample, for a thread to count as busy (~15 us)
constexpr int kRefreshEvery = 200;  // samples between looks for new threads

struct Stack {
  DWORD tid = 0;
  int depth = 0;
  uint64_t frames[kDepth]{};
  bool operator==(const Stack& o) const {
    return tid == o.tid && depth == o.depth && std::equal(frames, frames + depth, o.frames);
  }
};

struct StackHash {
  size_t operator()(const Stack& s) const {
    uint64_t h = 1469598103934665603ull ^ s.tid;
    for (int i = 0; i < s.depth; ++i) {
      h = (h ^ s.frames[i]) * 1099511628211ull;
    }
    return static_cast<size_t>(h);
  }
};

struct StackStats {
  uint64_t cycles = 0;
  uint64_t busy = 0;  // samples in which the thread had used CPU
  uint64_t idle = 0;  // captured samples in which it hadn't
};

struct ThreadInfo {
  DWORD tid = 0;
  HANDLE handle = nullptr;
  std::string name;
  uint64_t firstCycles = 0;
  uint64_t lastCycles = 0;
  uint64_t firstCpu100ns = 0;
  uint64_t samples = 0;
  uint64_t busy = 0;
  uint64_t quietCycles = 0;     // used in quiet samples since the last stack
  uint64_t samplingCycles = 0;  // what suspending it cost it
  int idleCountdown = 0;
};

std::atomic_bool g_running = false;
std::atomic_bool g_stop = false;
std::thread g_thread;
std::string g_path;

uint64_t cpuTime100ns(HANDLE thread) {
  FILETIME created, exited, kernel, user;
  if (!GetThreadTimes(thread, &created, &exited, &kernel, &user)) {
    return 0;
  }
  const auto value = [](const FILETIME& f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
  return value(kernel) + value(user);
}

uint64_t cycles(HANDLE thread) {
  ULONG64 c = 0;
  QueryThreadCycleTime(thread, &c);
  return c;
}

std::string threadName(HANDLE thread) {
  PWSTR wide = nullptr;
  std::string name;
  if (SUCCEEDED(GetThreadDescription(thread, &wide)) && wide != nullptr) {
    char buffer[256];
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, buffer, sizeof buffer, nullptr, nullptr);
    if (n > 1) {
      name.assign(buffer, n - 1);
    }
    LocalFree(wide);
  }
  for (char& c : name) {
    if (c == ' ' || c == '\t' || c == '\n') {
      c = '_';
    }
  }
  return name.empty() ? "-" : name;
}

// Unwinds a suspended thread's stack from its registers. No allocation.
int unwind(CONTEXT context, uint64_t* frames) {
  int depth = 0;
  while (depth < kDepth && context.Rip != 0) {
    frames[depth++] = context.Rip;
    DWORD64 imageBase = 0;
    RUNTIME_FUNCTION* function = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr);
    if (function == nullptr) {  // a leaf function: the return address is on top of the stack
      MEMORY_BASIC_INFORMATION info;
      if (VirtualQuery(reinterpret_cast<void*>(context.Rsp), &info, sizeof info) == 0 || info.State != MEM_COMMIT) {
        break;
      }
      context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
      context.Rsp += 8;
      continue;
    }
    void* handlerData = nullptr;
    DWORD64 frame = 0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, function, &context, &handlerData, &frame, nullptr);
  }
  return depth;
}

struct Profile {
  std::vector<std::unique_ptr<ThreadInfo>> threads;
  std::set<DWORD> known;
  std::unordered_map<Stack, StackStats, StackHash> stacks;

  void refresh() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
      return;
    }
    const DWORD pid = GetCurrentProcessId();
    const DWORD self = GetCurrentThreadId();
    THREADENTRY32 entry{};
    entry.dwSize = sizeof entry;
    for (BOOL ok = Thread32First(snapshot, &entry); ok; ok = Thread32Next(snapshot, &entry)) {
      if (entry.th32OwnerProcessID != pid || entry.th32ThreadID == self || known.contains(entry.th32ThreadID)) {
        continue;
      }
      HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE,
                            entry.th32ThreadID);
      if (h == nullptr) {
        continue;
      }
      known.insert(entry.th32ThreadID);
      auto t = std::make_unique<ThreadInfo>();
      t->tid = entry.th32ThreadID;
      t->handle = h;
      t->firstCycles = t->lastCycles = cycles(h);
      t->firstCpu100ns = cpuTime100ns(h);
      t->idleCountdown = static_cast<int>(threads.size() % kIdleEvery);  // spread the idle captures
      threads.push_back(std::move(t));
    }
    CloseHandle(snapshot);
    for (auto& t : threads) {
      t->name = threadName(t->handle);  // names may be set after a thread starts
    }
  }

  void sample(ThreadInfo& t) {
    const uint64_t now = cycles(t.handle);
    const uint64_t used = now - t.lastCycles;
    t.lastCycles = now;
    ++t.samples;
    const bool busy = used >= kBusyCycles;
    uint64_t weight = used;
    if (busy) {
      ++t.busy;
    } else if (--t.idleCountdown > 0) {
      t.quietCycles += used;
      return;
    } else {
      t.idleCountdown = kIdleEvery;
      weight += t.quietCycles;
      t.quietCycles = 0;
    }
    Stack stack;
    stack.tid = t.tid;
    if (SuspendThread(t.handle) == static_cast<DWORD>(-1)) {
      return;  // it has exited
    }
    CONTEXT context{};
    context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (GetThreadContext(t.handle, &context)) {
      stack.depth = unwind(context, stack.frames);
    }
    ResumeThread(t.handle);
    t.lastCycles = cycles(t.handle);
    t.samplingCycles += t.lastCycles - now;
    if (stack.depth == 0) {
      return;
    }
    StackStats& s = stacks[stack];
    s.cycles += weight;
    (busy ? s.busy : s.idle) += 1;
  }
};

// The exports of a loaded module, by address, to name frames in system DLLs.
struct Exports {
  std::map<uint32_t, std::string> byRva;

  explicit Exports(const uint8_t* base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) {
      return;
    }
    const auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
    const auto* functions = reinterpret_cast<const DWORD*>(base + exports->AddressOfFunctions);
    const auto* names = reinterpret_cast<const DWORD*>(base + exports->AddressOfNames);
    const auto* ordinals = reinterpret_cast<const WORD*>(base + exports->AddressOfNameOrdinals);
    for (DWORD i = 0; i < exports->NumberOfNames; ++i) {
      const DWORD rva = functions[ordinals[i]];
      if (rva >= dir.VirtualAddress && rva < dir.VirtualAddress + dir.Size) {
        continue;  // forwarded to another DLL
      }
      byRva.emplace(rva, reinterpret_cast<const char*>(base + names[i]));
    }
  }

  std::string name(uint32_t rva) const {
    auto it = byRva.upper_bound(rva);
    if (it == byRva.begin()) {
      return {};
    }
    --it;
    char text[300];
    std::snprintf(text, sizeof text, "%s+0x%x", it->second.c_str(), rva - it->first);
    return text;
  }
};

struct Module {
  std::string name;
  uint64_t base;
  uint64_t size;
};

void write(Profile& p, double seconds, double tscHz) {
  std::FILE* f = std::fopen(g_path.c_str(), "w");
  if (f == nullptr) {
    std::fprintf(stderr, "--profile: can't write %s\n", g_path.c_str());
    return;
  }
  std::vector<Module> modules;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
  if (snapshot != INVALID_HANDLE_VALUE) {
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof entry;
    for (BOOL ok = Module32FirstW(snapshot, &entry); ok; ok = Module32NextW(snapshot, &entry)) {
      char name[MAX_PATH * 3];
      WideCharToMultiByte(CP_UTF8, 0, entry.szModule, -1, name, sizeof name, nullptr, nullptr);
      std::string n = name;
      std::replace(n.begin(), n.end(), ' ', '_');
      modules.push_back({n, reinterpret_cast<uint64_t>(entry.modBaseAddr), entry.modBaseSize});
    }
    CloseHandle(snapshot);
  }
  std::fprintf(f, "profile seconds %.3f tsc_hz %.0f\n", seconds, tscHz);
  for (const Module& m : modules) {
    std::fprintf(f, "module %s 0x%llx 0x%llx\n", m.name.c_str(), static_cast<unsigned long long>(m.base),
                 static_cast<unsigned long long>(m.size));
  }
  for (const auto& t : p.threads) {
    const double cpuMs = (cpuTime100ns(t->handle) - t->firstCpu100ns) / 1e4;
    std::fprintf(f, "thread %lu %llu %.1f %llu %llu %s\n", t->tid,
                 static_cast<unsigned long long>(cycles(t->handle) - t->firstCycles - t->samplingCycles), cpuMs,
                 static_cast<unsigned long long>(t->samples), static_cast<unsigned long long>(t->busy),
                 t->name.c_str());
  }

  const HMODULE exe = GetModuleHandleW(nullptr);
  std::unordered_map<uint64_t, std::string> exportNames;
  std::map<uint64_t, std::unique_ptr<Exports>> exportTables;
  const auto frameText = [&](uint64_t address) -> std::string {
    for (const Module& m : modules) {
      if (address >= m.base && address < m.base + m.size) {
        char text[400];
        std::snprintf(text, sizeof text, "%s+0x%llx", m.name.c_str(),
                      static_cast<unsigned long long>(address - m.base));
        if (m.base != reinterpret_cast<uint64_t>(exe) && !exportNames.contains(address)) {
          auto& table = exportTables[m.base];
          if (!table) {
            table = std::make_unique<Exports>(reinterpret_cast<const uint8_t*>(m.base));
          }
          exportNames[address] = table->name(static_cast<uint32_t>(address - m.base));
          if (!exportNames[address].empty()) {
            std::fprintf(f, "export %s %s\n", text, exportNames[address].c_str());
          }
        }
        return text;
      }
    }
    char text[40];
    std::snprintf(text, sizeof text, "?+0x%llx", static_cast<unsigned long long>(address));
    return text;
  };
  std::vector<std::pair<const Stack*, const StackStats*>> sorted;
  for (const auto& [stack, stats] : p.stacks) {
    sorted.emplace_back(&stack, &stats);
  }
  std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second->cycles > b.second->cycles; });
  for (const auto& [stack, stats] : sorted) {
    std::string line;
    for (int i = 0; i < stack->depth; ++i) {
      line += ' ';
      line += frameText(stack->frames[i]);
    }
    std::fprintf(f, "stack %lu %llu %llu %llu%s\n", stack->tid, static_cast<unsigned long long>(stats->cycles),
                 static_cast<unsigned long long>(stats->busy), static_cast<unsigned long long>(stats->idle),
                 line.c_str());
  }
  std::fclose(f);
  std::fprintf(stderr, "profile written to %s\n", g_path.c_str());
}

void run() {
  SetThreadDescription(GetCurrentThread(), L"profiler");
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  if (timer == nullptr) {
    timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
  }
  auto profile = std::make_unique<Profile>();
  LARGE_INTEGER frequency, start, end;
  QueryPerformanceFrequency(&frequency);
  QueryPerformanceCounter(&start);
  const uint64_t tscStart = __rdtsc();
  profile->refresh();
  for (int n = 0; !g_stop.load(std::memory_order_relaxed); ++n) {
    LARGE_INTEGER due;
    due.QuadPart = -10'000;  // 1 ms, relative
    SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
    WaitForSingleObject(timer, INFINITE);
    if (n % kRefreshEvery == kRefreshEvery - 1) {
      profile->refresh();
    }
    for (auto& t : profile->threads) {
      profile->sample(*t);
    }
  }
  QueryPerformanceCounter(&end);
  const double seconds = static_cast<double>(end.QuadPart - start.QuadPart) / frequency.QuadPart;
  const double tscHz = (__rdtsc() - tscStart) / seconds;
  profile->refresh();  // names set late
  write(*profile, seconds, tscHz);
  CloseHandle(timer);
}

}  // namespace

void startProfiler(const std::string& path) {
  if (path.empty() || g_running.exchange(true)) {
    return;
  }
  g_path = path;
  g_thread = std::thread(run);
}

void stopProfiler() {
  if (!g_running.exchange(false)) {
    return;
  }
  g_stop = true;
  g_thread.join();
}

}  // namespace pc
