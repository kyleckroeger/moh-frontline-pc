#ifndef PC_GAME_FIXES_H
#define PC_GAME_FIXES_H

/* PC-only: fixes for the original game's own bugs, and the subtitles' language. All are the player's choice in the
 * settings (pc/main/user_settings.cpp). Off, or English, nothing in the game changes. */

#ifdef __cplusplus
extern "C" {
#endif

/* The Bug fixes setting (bug_fixes): 1 on.
 * - Leaving one ladder's trigger doesn't drop a player who is still inside another's (proxtrig.cpp).
 * - 6_1: the captain who misses his stop at the first bunker, or gets there after its objectives are done, goes on
 *   (proxtrig.cpp, bsmessage.cpp).
 * - A soldier behind a door or wall that his gun's barrel pokes through: his bullet starts on his side of it
 *   (CSoldierObject::FireWeapon). */
int pcBugFixes(void);
/* The Subtitle language setting (subtitle_language) as the game's subtitle index: 0 English, 1 Spanish, 2 Italian,
 * 3 French. */
int pcSubtitleLanguage(void);
/* Logs that one of the fixes above did something. */
void pcNoteFix(const char* what);
/* Logs that the search for a contact between the player and something else failed, after which the game ignores the
 * pair's collisions for a moment (CCollision::Test): where the player was, and whether the other is the level. */
void pcNoteContactFailure(int world, float x, float y, float z);

#ifdef __cplusplus
}
#endif

#endif
