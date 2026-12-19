#pragma once

#include <dolphin/types.h>

#include <cstdint>

namespace pc {

// The GameCube has 24 MB, developer consoles 48. The game's objects hold 64-bit
// pointers here, so its heap needs more; mallocinit leaves 24 MB of it unused.
constexpr u32 kGameMemory = 64u * 1024 * 1024;

// Where game memory goes, the same every run (game_memory.cpp).
constexpr uintptr_t kGameMemoryAddress = 0x6D6F00000000;

// Whether game memory got that address.
bool gameMemoryAtFixedAddress();

// Whether Windows tracks writes to game memory (GetWriteWatch), for fingerprints: only in runs that ask for
// them (--fingerprint, --dump-memory).
bool gameMemoryWriteWatched();

// OSInit for a process whose game memory is already in use. After
// aurora_initialize.
void initOS();

}  // namespace pc
