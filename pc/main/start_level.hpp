// Test options that start a campaign level directly and end it (pc/level.h).
#pragma once

#include "options.hpp"

#include <string>

namespace pc {

// --level's value: "list" (mission 0), a number from 1 to 19 in the order the campaign
// is played, or MISSION_STAGE (6_1 is the first level). False if it's none of them.
bool parseLevel(const std::string& text, int* mission, int* stage);

void initStartLevel(const Options& options);

// Game updates so far in levels (for --frame-log), counted on across a level's end in test runs; 0 before
// the first level starts.
int levelUpdates();

}  // namespace pc
