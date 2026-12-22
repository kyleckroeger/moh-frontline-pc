// The parity test mode: the decomp's route scripts, its probes' fixed frame time,
// seed and level, and its parity trace (pc/parity.h).
#pragma once

#include "options.hpp"

#include <string>

namespace pc {

// Reads --input-script and opens --trace. Prints a message and returns false if it can't.
// `restarted`: the game started this process again (a level ended), so the trace goes on.
bool initParity(const Options& options, bool restarted);
// The in-place restart (inplace_restart.hpp): back to how a new process has it after initParity(options, true).
bool rebootParity(const Options& options);

// Whether --input-script gave the pad's input.
bool parityInput();

// Whether --bot's bot has ended (the route is written): code 0 the level is complete, 1 it gave up.
bool botEnded(int* code);

// --route-level's value: MISSION_STAGE, or 1_3_carry. False if it's neither.
bool parseRouteLevel(const std::string& text, int* kind, int* mission, int* stage);

}  // namespace pc
