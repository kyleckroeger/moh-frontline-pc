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

#include "game_memory.hpp"

#include <aurora/aurora.h>
#include <dolphin/os.h>

#include <cstdint>
#include <cstdlib>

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

__attribute__((constructor(102))) void createGameMemory() {
  void* block = std::calloc(1, pc::kGameMemory + kAlignment);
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
