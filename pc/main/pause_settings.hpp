// The pause screen's SETTINGS item, between CONTINUE and QUIT: it opens the settings overlay (pc/pause_settings.h
// for what the game calls).
#pragma once

namespace pc {

// scripted: --press or --input-script drive the game; the item stays off then (PC_PAUSE_SETTINGS=1 turns it on), so
// test runs play and draw as before.
void initPauseSettings(bool scripted);

// Whether the pause screen shows the item now (the overlay's "F1 Settings" hint makes way for it there).
bool pauseSettingsShown();

}  // namespace pc
