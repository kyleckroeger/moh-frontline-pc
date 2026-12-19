// Game memory (MEM1), set up before the game's static constructors.
//
// On the GameCube the start-up code calls OSInit and then runs the constructors,
// and some of those allocate: the first one creates the game's heap from the
// arena. Here constructors run before main(), so a constructor of higher
// priority makes MEM1 and the arena, and Aurora takes them over later.
//
// Aurora's own MEM1 wouldn't do for another reason: it is only 16-byte aligned.
// The game aligns addresses to 32 bytes and more, both as pointers and as 32-bit
// offsets from MEM1's start (pc/game_types.h), and the two agree only if the
// start is aligned itself.
//
// It goes at the same address every run, where the system lets it. Game data
// can look like a pointer into game memory: a 16-bit sample next to one that
// matches the address's upper half. Whether it does then depends on where game
// memory is, and a fingerprint (fingerprint.cpp), which counts such pointers as
// offsets, would tell two runs apart that hold the same bytes.

#include "game_memory.hpp"

#include <aurora/aurora.h>
#include <dolphin/os.h>

#include <cstdint>
#include <cstdlib>
#include <cwchar>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

extern "C" unsigned int pcGameMemorySize;

// Aurora's, from lib/internal.hpp and lib/dolphin/os/internal.hpp.
namespace aurora {
extern AuroraConfig g_config;
}
extern void* MEM1Start;
extern void* MEM1End;
void AuroraInitArena();

namespace {

constexpr uintptr_t kAlignment = 64 * 1024;
static_assert(pc::kGameMemoryAddress % kAlignment == 0);

bool g_fixed = false;
bool g_watched = false;

__attribute__((constructor(102))) void createGameMemory() {
  // Fingerprints hash only what was written since the frame before. The options aren't read yet.
  const wchar_t* line = GetCommandLineW();
  const bool watch = std::wcsstr(line, L"--fingerprint") != nullptr || std::wcsstr(line, L"--dump-memory") != nullptr;
  // Zeroed, like calloc's.
  void* block = VirtualAlloc(reinterpret_cast<void*>(pc::kGameMemoryAddress), pc::kGameMemory,
                             MEM_RESERVE | MEM_COMMIT | (watch ? MEM_WRITE_WATCH : 0), PAGE_READWRITE);
  g_fixed = block != nullptr;
  g_watched = g_fixed && watch;
  if (block == nullptr) {
    block = std::calloc(1, pc::kGameMemory + kAlignment);
  }
  if (block == nullptr) {
    std::abort();
  }
  const uintptr_t start = (reinterpret_cast<uintptr_t>(block) + kAlignment - 1) & ~(kAlignment - 1);
  OSBaseAddress = start;
  MEM1Start = reinterpret_cast<void*>(start);
  MEM1End = reinterpret_cast<void*>(start + pc::kGameMemory);
  pcGameMemorySize = pc::kGameMemory;
  AuroraInitArena();
}

}  // namespace

namespace pc {

bool gameMemoryAtFixedAddress() { return g_fixed; }

bool gameMemoryWriteWatched() { return g_watched; }

void initOS() {
  // A size of 0 makes OSInit keep the MEM1 above; it resets the arena, which the
  // game's heap has been cut from by now.
  void* lo = OSGetArenaLo();
  void* hi = OSGetArenaHi();
  aurora::g_config.mem1Size = 0;
  OSInit();
  aurora::g_config.mem1Size = kGameMemory;
  OSSetArenaLo(lo);
  OSSetArenaHi(hi);
  static_cast<OSBootInfo*>(MEM1Start)->memorySize = kGameMemory;
}

}  // namespace pc
