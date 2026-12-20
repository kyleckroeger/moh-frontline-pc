#pragma once

#include <dolphin/types.h>

#include <cstdint>
#include <vector>

namespace pc {

// The GameCube has 24 MB, developer consoles 48. The game's objects hold 64-bit
// pointers here, so its heap needs more; mallocinit leaves 24 MB of it unused.
constexpr u32 kGameMemory = 64u * 1024 * 1024;

// Where game memory goes, the same every run (game_memory.cpp).
constexpr uintptr_t kGameMemoryAddress = 0x6D6F00000000;

// Whether game memory got that address.
bool gameMemoryAtFixedAddress();

// Whether Windows tracks writes to game memory (GetWriteWatch): for fingerprints, and for the wide pass's roll back
// (wide_pass.cpp).
bool gameMemoryWriteWatched();

// Who asks takeWrittenPages: each keeps its own account of what was written since it last asked.
enum WriteWatcher { kWatchFingerprint, kWatchWidePass, kWriteWatchers };
constexpr u32 kGameMemoryPage = 4096;
constexpr u32 kGameMemoryPages = kGameMemory / kGameMemoryPage;

// The pages of game memory written (by any thread) since `watcher` last asked, by index, in order. False if
// Windows couldn't say: then count every page as written.
bool takeWrittenPages(WriteWatcher watcher, std::vector<u32>& pages);

// OSInit for a process whose game memory is already in use. After
// aurora_initialize.
void initOS();

}  // namespace pc
