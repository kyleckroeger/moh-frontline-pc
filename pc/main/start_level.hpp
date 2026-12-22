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

// The campaign's levels, numbered 1 to 19 as --level numbers them, named in the game's words (mission_names.hpp):
// level n's mission in the order they're played, 1 (D-Day) to 6; its heading, "Mission 1: D-Day"; the level in its
// mission, "1. Your Finest Hour"; and the two together. Without the game's names, the level's code (6_1) shows.
constexpr int kCampaignLevels = 19;
int campaignMission(int n);
std::string campaignMissionLabel(int n);
std::string campaignStageLabel(int n);
std::string campaignLevelLabel(int n);

// Game updates so far in levels (for --frame-log), counted on across a level's end in test runs; 0 before
// the first level starts.
int levelUpdates();

}  // namespace pc
