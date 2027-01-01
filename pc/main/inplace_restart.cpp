#include "inplace_restart.hpp"

#include "game_memory.hpp"
#include "process_usage.hpp"

#include <dolphin/os.h>
#include <pc/game_types.h>
#include <pc/os.h>
#include <pc/reboot.h>

#include "boot_count.hpp"
#include <pc/script_ptr.h>

#include <cfenv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

extern "C" IMAGE_DOS_HEADER __ImageBase;  // the linker's: the program's first byte

// Aurora's halves of aurora_reboot_state (pc/aurora/aurora.patch).
extern "C" void aurora_reboot_os_init(bool capture);
extern "C" void aurora_reboot_os_arena(bool capture);
extern "C" void aurora_reboot_os_alloc(bool capture);
extern "C" void aurora_reboot_ar(bool capture);
extern "C" void aurora_reboot_card(bool capture);
extern "C" void aurora_reboot_gx(bool capture);
extern "C" void aurora_reboot_dvd(bool capture);

namespace {

// The game's main() runs on a fiber of its own, with a stack as big as the main thread's (CMakeLists.txt).
constexpr SIZE_T kGameStack = 8u * 1024 * 1024;

bool g_inPlace = true;
void* g_mainFiber = nullptr;
void* g_gameFiber = nullptr;
int (*g_gameMain)() = nullptr;
bool g_returned = false;
int g_result = 0;
void (*g_rebootFirst)() = nullptr;
void (*g_rebootHost)() = nullptr;
int g_restarts = 0;

// Memory as the program found it: game memory, and the sections of the .exe that hold the game's statics.
struct Region {
  const char* name;
  unsigned char* at = nullptr;
  size_t size = 0;
  std::vector<unsigned char> boot;
};
Region g_regions[] = {{".gdata"}, {".gbss"}, {".pchost"}, {".pchostz"}};
std::vector<unsigned char> g_memory;
std::fenv_t g_fenv;

void findSections() {
  auto* image = reinterpret_cast<unsigned char*>(&__ImageBase);
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + __ImageBase.e_lfanew);
  const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
  for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
    char name[9] = {};
    std::memcpy(name, section->Name, 8);
    for (Region& r : g_regions) {
      if (std::strcmp(name, r.name) == 0) {
        r.at = image + section->VirtualAddress;
        r.size = section->Misc.VirtualSize;
      }
    }
  }
}

// As the game's main() is first called, before any game code has run but its static constructors.
void capture() {
  findSections();
  for (Region& r : g_regions) {
    r.boot.assign(r.at, r.at + r.size);
  }
  const auto* memory = reinterpret_cast<const unsigned char*>(OSBaseAddress);
  g_memory.assign(memory, memory + pc::kGameMemory);
  aurora_reboot_os_init(true);
  aurora_reboot_os_arena(true);
  aurora_reboot_os_alloc(true);
  aurora_reboot_ar(true);
  aurora_reboot_card(true);
  aurora_reboot_gx(true);
  aurora_reboot_dvd(true);
  std::fegetenv(&g_fenv);
}

// What the process holds, for the log: tools/restart_soak.py checks it stays flat across restarts.
void logUsage(int restarts) {
  const pc::ProcessUsage u = pc::processUsage();
  std::fprintf(stderr,
               "restart in place %d: private %llu bytes, %lu handles, graphics memory %llu bytes; heaps: %llu bytes in "
               "%llu blocks, %llu committed\n",
               restarts, u.privateBytes, u.handles, u.graphicsBytes, u.heapBytes, u.heapBlocks, u.heapCommitted);
}

void reboot() {
  const auto start = std::chrono::steady_clock::now();
  if (g_rebootFirst != nullptr) {
    g_rebootFirst();
  }
  // What the program sent the GPU is finished first, while the game memory it reads is still there; and disc reads,
  // as one still under way would write into game memory once it has been put back.
  aurora_reboot_gx(false);
  pcDVDReboot();
  aurora_reboot_dvd(false);  // after the reads: closes the files the program before left open
  pcOSReboot();
  pcVIReboot();
  pcAXReboot();
  pcARQReboot();
  pcSIReboot();
  pcGXReboot();
  aurora_reboot_os_init(false);
  aurora_reboot_os_arena(false);
  aurora_reboot_os_alloc(false);
  aurora_reboot_ar(false);
  aurora_reboot_card(false);
  for (Region& r : g_regions) {
    std::memcpy(r.at, r.boot.data(), r.size);
  }
  std::memcpy(reinterpret_cast<void*>(OSBaseAddress), g_memory.data(), g_memory.size());
  if (g_rebootHost != nullptr) {
    g_rebootHost();
  }
  ++g_restarts;
  pc::g_bootCount.fetch_add(1);  // before the new program makes anything (boot_count.hpp)
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  std::fprintf(stderr, "restart in place %d: the game's program starts again (%.1f ms)\n", g_restarts, ms);
  logUsage(g_restarts);
}

void CALLBACK gameFiber(void*) {
  std::fesetenv(&g_fenv);  // the floating-point settings a new process starts with
  pc::checkScriptAddresses();  // this stack, too, must be above 4 GB (pc/script_ptr.h)
  g_result = g_gameMain();
  g_returned = true;
  SwitchToFiber(g_mainFiber);
}

}  // namespace

namespace pc {

void setRestartInPlace(bool inPlace) { g_inPlace = inPlace; }

bool restartInPlace() { return g_inPlace && g_gameFiber != nullptr && GetCurrentFiber() == g_gameFiber; }

void setRebootHost(void (*first)(), void (*rebootHost)()) {
  g_rebootFirst = first;
  g_rebootHost = rebootHost;
}

int runGame(int (*gameMain)()) {
  g_gameMain = gameMain;
  g_mainFiber = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
  if (g_mainFiber == nullptr) {
    std::fprintf(stderr, "ConvertThreadToFiber failed (error %lu): a level's end starts a new process\n",
                 GetLastError());
    return gameMain();
  }
  capture();
  for (;;) {
    g_returned = false;
    g_gameFiber = CreateFiberEx(0, kGameStack, FIBER_FLAG_FLOAT_SWITCH, gameFiber, nullptr);
    if (g_gameFiber == nullptr) {
      std::fprintf(stderr, "CreateFiber failed (error %lu)\n", GetLastError());
      std::fflush(nullptr);
      std::_Exit(1);
    }
    SwitchToFiber(g_gameFiber);
    // Back here when main() returned, or the program starts again (restartProgramInPlace). Nothing on the game
    // fiber's stack is unwound, as nothing is when a process ends.
    DeleteFiber(g_gameFiber);
    g_gameFiber = nullptr;
    if (g_returned) {
      return g_result;
    }
    reboot();
  }
}

bool canRestartInPlace() { return restartInPlace() && pcOSRebootReady(); }

void restartProgramInPlace() {
  SwitchToFiber(g_mainFiber);
  std::abort();  // never: the fiber was deleted
}

}  // namespace pc
