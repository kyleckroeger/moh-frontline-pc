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
#include <algorithm>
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
  // Fingerprints hash only what was written since the frame before, and the wide pass (wide_pass.cpp) puts back
  // what it wrote. The options and settings aren't read yet, so it's always on.
  const bool watch = true;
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

bool takeWrittenPages(WriteWatcher watcher, std::vector<u32>& pages) {
  // Every watcher's pages written since it last asked, a bit each. Windows has one account, reset on each read.
  constexpr size_t kWords = kGameMemoryPages / 64;
  static std::vector<uint64_t> written[kWriteWatchers];
  static std::vector<void*> addresses(kGameMemoryPages);
  static bool failed[kWriteWatchers];
  pages.clear();
  if (!g_watched) {
    return false;
  }
  if (written[0].empty()) {
    for (auto& w : written) {
      w.assign(kWords, 0);
    }
  }
  ULONG_PTR count = addresses.size();
  DWORD pageSize = 0;
  auto* memory = reinterpret_cast<unsigned char*>(OSBaseAddress);
  if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, memory, kGameMemory, addresses.data(), &count, &pageSize) != 0) {
    for (bool& f : failed) {
      f = true;
    }
  } else {
    for (ULONG_PTR i = 0; i < count; ++i) {
      const auto page = static_cast<u32>((static_cast<unsigned char*>(addresses[i]) - memory) / kGameMemoryPage);
      for (auto& w : written) {
        w[page / 64] |= uint64_t{1} << (page % 64);
      }
    }
  }
  if (failed[watcher]) {
    failed[watcher] = false;
    std::fill(written[watcher].begin(), written[watcher].end(), 0);
    return false;
  }
  auto& mine = written[watcher];
  for (size_t i = 0; i < kWords; ++i) {
    for (uint64_t bits = mine[i]; bits != 0; bits &= bits - 1) {
      pages.push_back(static_cast<u32>(i * 64 + static_cast<size_t>(__builtin_ctzll(bits))));
    }
    mine[i] = 0;
  }
  return true;
}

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
