// Front-end screens a keyboard and mouse player goes straight past (pc/screen_skip.h).
//
// The new game's "Choose Controller Configuration" (ConfigPick_NewGame.SCR, the shell's screen 39) picks a
// GameCube controller layout, which doesn't change what the keys do. While the keyboard and mouse prompts show,
// the port presses A for the player twice, as the player would (the first picks the highlighted layout, MOH
// Sharpshooter, the second confirms it): the screen's own script sends the layout's message (40, which sets and
// keeps the layout) and goes on to the next screen. With a controller, the screen waits for the player as before.
#pragma once

namespace pc {

// Real play only: runs with scripted input (--press) see the screen as the GameCube does.
void setScreenSkip(bool on);
// Whether that screen is the current one.
bool newGamePickShown();
// An in-place restart (inplace_restart.hpp): no screen loaded or current, nothing held, as in a new process. Whether
// the skip is on (setScreenSkip) stays.
void rebootScreenSkip();

// Each frame shown: true while the screen being gone past would be on screen, from the update it became current until
// another screen does (its own transition out included), so the frame isn't presented and the one before it stays.
// Only while its presses go on: if the screen hasn't moved on by then, it shows.
bool screenSkipHolding();

// Once per input update, in the front end: the game key to press for the player now (the menus' A), or -1.
int screenSkipKey(int context);

}  // namespace pc
