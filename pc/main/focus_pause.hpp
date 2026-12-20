// Pausing the game when its window loses focus (Alt+Tab, another window clicked).
//
// In a level, the game's own pause screen opens, as if the first player had
// pressed START: Pause::PauseUpdate (a PC patch) asks pcTakeFocusPause where it
// reads START, so it opens only where START would. Elsewhere (the menus, movies,
// cutscenes the game doesn't pause in) nothing happens; a pause still owed when
// play starts again while the window is away is taken then. Getting focus back
// cancels it, and the pause screen stays up until the player closes it.
#pragma once

#include <SDL3/SDL_video.h>

namespace pc {

// Watches window for focus loss. Not for --press, --lockstep or --headless runs,
// whose input and timing mustn't depend on the desktop.
void initFocusPause(SDL_Window* window);

// For tests (--focus-loss-at), and the settings overlay: the game is owed a pause as if focus had just been lost.
void owePause();

// Takes back a pause owed and not yet taken (the settings overlay closed before the game paused).
void cancelPause();

// Whether losing focus pauses, from now on (settings: pause_on_focus_loss).
void setFocusPause(bool on);

}  // namespace pc
