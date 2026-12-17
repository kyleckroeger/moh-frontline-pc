#pragma once

#include <dolphin/types.h>

namespace pc {

// The GameCube has 24 MB, developer consoles 48. The game's objects hold 64-bit
// pointers here, so its heap needs more; mallocinit leaves 24 MB of it unused.
constexpr u32 kGameMemory = 64u * 1024 * 1024;

// OSInit for a process whose game memory is already in use. After
// aurora_initialize.
void initOS();

}  // namespace pc
