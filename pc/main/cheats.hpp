// The settings overlay's Cheats page: the game's own cheat switches (g_cheats) as toggles, with no codes to type;
// Give ammo and Full health; and a level select that starts any campaign level as --level does.
//
// The page only records what the player picks; the game applies it between updates on the game thread (pc/cheats.h,
// PCApplyCheats in Moh2.cpp). The switches aren't saved in settings.ini: they are all off when the game is started,
// and stay as they are across the restarts at each level's end (restart.cpp carries them over). With every switch
// off the game is left as it is.
#pragma once

namespace pc {

// The switches on (pc/cheats.h's PC_CHEAT_ bits).
unsigned cheatFlags();

// The switches carried over from the process before (restart.cpp), at start-up.
void restoreCheatFlags(unsigned flags);

// The level select's Start, as if clicked (--restart-every): level n (1-19) starts at the game's next safe point.
void requestLevelSelect(int n);

// An in-place restart (inplace_restart.hpp): requests for the game that was (ammo, health, putting values back, a
// level to start) and the page's confirmation and message about it are dropped, as a new process has none. The
// cheats on stay, as the restart block's trailer carries them to a new process; so does the level picked.
void rebootCheats();

// The settings overlay's Cheats page, inside its tab (ImGui, game thread).
void drawCheatsPage();

// The overlay closed: Start's first click is forgotten.
void cheatsPageHidden();

}  // namespace pc
