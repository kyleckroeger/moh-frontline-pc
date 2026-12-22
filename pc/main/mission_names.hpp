// The campaign's mission and level names in the game's own words, for the Cheats page's level select and the
// --level option's messages: read at start-up from the mission log screen (missionlog.scr in data/shell/shell.viv),
// whose text lists each mission's title, its briefing and its levels, as the game's mission menu shows them.
// If the screen can't be read, the names stay empty and the level codes (6_1) show instead.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace pc {

// Numbered as the game does: missions 1-6 (6 is D-Day, played first), stages 1-4.
struct MissionNames {
  std::string mission[7];
  std::string stage[7][4];
};

// The names from missionlog.scr's bytes (its text in UTF-8). False if they aren't found there.
bool parseMissionLog(const uint8_t* data, size_t size, MissionNames* out);

// After the disc is open. True if the names were read.
bool loadMissionNames();

// A mission's title and a level's name (empty if they weren't read).
const std::string& missionName(int mission);
const std::string& stageName(int mission, int stage);

}  // namespace pc
