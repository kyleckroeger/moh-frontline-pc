// The pause screen's F1 SETTINGS: whether it is on, and the room made for it (pc/pause_settings.h); drawn and clicked
// as the menus' (settings_legend.hpp).
#pragma once

namespace pc {

// scripted: --press or --input-script drive the game; it stays off then (PC_PAUSE_SETTINGS=1 turns it on), so test
// runs draw as before.
void initPauseSettings(bool scripted);
// An in-place restart (inplace_restart.hpp): forgets a sound still to play; whether it is on stays.
void rebootPauseSettings();

// Plays a sound as the menus play theirs (message 530, its number), at the next input update (pcPauseSettingsSound).
void playPauseScreenSound(int sound);

}  // namespace pc
