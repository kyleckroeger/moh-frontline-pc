// How the picture is presented, after the game has drawn it: the deflicker filter, sharpening, brightness and the
// looks (Newsreel, 1940s print...). Only the picture changes; the game never sees any of it. Aurora applies them in
// the pass that scales the game's frame to the window (aurora_set_present_filter).
#pragma once

#include <string>

namespace pc {

class SettingsModel;

// Whether the setting is one of this file's.
bool isPresentSetting(const std::string& key);
// Applies the settings' present filter to Aurora.
void applyPresentFilter(const SettingsModel& settings);

}  // namespace pc
