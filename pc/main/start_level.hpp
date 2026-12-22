// Test options that start a campaign level directly and end it (pc/level.h).
#pragma once

#include "options.hpp"

#include <string>

namespace pc {

// --level's value: "list" (mission 0), a number from 1 to 19 in the order the campaign
// is played, or MISSION_STAGE (6_1 is the first level). False if it's none of them.
bool parseLevel(const std::string& text, int* mission, int* stage);

// restarted: the program started again at a level's end (a new process, or in place: inplace_restart.hpp); the
// level events of a test run go on only with --repeat-every.
void initStartLevel(const Options& options, bool restarted);

// The campaign's levels, numbered 1 to 19 as --level numbers them; the label is the number, MISSION_STAGE and the
// game's name for the level (when the game had its text loaded at start-up).
constexpr int kCampaignLevels = 19;
std::string campaignLevelLabel(int n);

// Game updates so far in levels (for --frame-log), counted on across a level's end in test runs; 0 before
// the first level starts.
int levelUpdates();

}  // namespace pc
