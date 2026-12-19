// The parity test mode: the decomp's route scripts, its probes' fixed frame time,
// seed and level, and its parity trace (pc/parity.h).
#pragma once

#include "options.hpp"

#include <string>

namespace pc {

// Reads --input-script and opens --trace. Prints a message and returns false if it can't.
// `restarted`: the game started this process again (a level ended), so the trace goes on.
bool initParity(const Options& options, bool restarted);

// Whether --input-script gave the pad's input.
bool parityInput();

// --route-level's value: MISSION_STAGE, or 1_3_carry. False if it's neither.
bool parseRouteLevel(const std::string& text, int* kind, int* mission, int* stage);

}  // namespace pc
