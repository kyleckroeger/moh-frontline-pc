// How many times the game's program has started in this process: 0 at first, one more for each in-place restart
// (inplace_restart.cpp). What the port makes for one program (GX texture objects, whose ids Aurora starts again at a
// restart) can carry it, so a leftover from a program before is caught instead of used.
#pragma once

#include <atomic>

namespace pc {

inline std::atomic_int g_bootCount{0};

inline int bootCount() { return g_bootCount.load(std::memory_order_relaxed); }

}  // namespace pc
