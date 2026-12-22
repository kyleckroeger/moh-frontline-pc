#ifndef PC_LEVEL_H
#define PC_LEVEL_H

/* PC-only test options for starting and ending campaign levels
 * (pc/main/start_level.cpp; --level, --end-level, --retry-level, --kill-player).
 *
 * The campaign is six missions of 4, 3, 3, 3, 4 and 2 stages, numbered as the
 * game does (CShellMenu::GetNextLevel): play starts at mission 6 (D-Day), then
 * 1 to 5. The mission menu starts a level with GM_LOAD_MISSION (mission and
 * stage) and GM_KILL_SHELL; a level script ends it with EndLevel(1), or
 * EndLevel(0) to play it again. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The place a level's opening line names, in the game's own text (its
 * landmark line: "St. Mathieu, France"; blank for D-Day), or 0. */
typedef const char* (*PCLevelNameFn)(int mission, int stage);

/* After the shell has loaded its text: whether --level asked for a level, and
 * which. With --level list it prints the campaign's levels and exits. False in
 * a process the game restarted itself (a level ended). */
BOOL pcStartLevel(PCLevelNameFn landmark, int* mission, int* stage);

/* Called once per game update in a level: 1 to end the level as completed, 0
 * to play it again, 2 to kill the player (--kill-player), -1 to go on. */
int pcEndLevel(void);

#ifdef __cplusplus
}
#endif

#endif
