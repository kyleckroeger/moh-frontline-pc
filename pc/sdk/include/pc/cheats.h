#ifndef PC_CHEATS_H
#define PC_CHEATS_H

/* The settings overlay's Cheats page (pc/main/cheats.cpp): switches for the
 * game's own cheat flags (g_cheats, game/Cheats.h), and one-off requests (give
 * ammo, full health, start a level).
 *
 * The overlay only records what the player picks. The game acts on it in
 * PCApplyCheats (Moh2.cpp), on the game thread between updates: in the menus'
 * loop, after a level's load sets g_cheats (mainloop.cpp), and after each game
 * update in a level. With every switch off and nothing asked for, it changes
 * nothing. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One bit per g_cheats flag. */
enum {
  PC_CHEAT_INVINCIBLE = 1 << 0,
  PC_CHEAT_INFINITE_AMMO = 1 << 1,
  PC_CHEAT_ZOOM = 1 << 2,
  PC_CHEAT_SLOWMO_ON_JUMP = 1 << 3,
  PC_CHEAT_BULLET_SHIELD = 1 << 4,
  PC_CHEAT_RANDOM_STATIC_MESHES = 1 << 5,
  PC_CHEAT_KEEP_GRENADE_SPEED = 1 << 6,
  PC_CHEAT_NO_MUZZLE_FLASH = 1 << 7,
  PC_CHEAT_BIG_DAMAGE = 1 << 8,
  PC_CHEAT_HEAD_SHOTS_ONLY = 1 << 9,
  PC_CHEAT_ONE_HIT_KILLS = 1 << 10,
  PC_CHEAT_INVISIBLE_SOLDIERS = 1 << 11,
};

/* pcTakeCheatRequests's bits. */
enum {
  PC_CHEAT_GIVE_AMMO = 1 << 0,   /* fill every carried weapon's reserve and clip */
  PC_CHEAT_FULL_HEALTH = 1 << 1, /* the player's health to its maximum */
  PC_CHEAT_RESTORE = 1 << 2,     /* a switch was turned off: g_cheats back to the game's own
                                    (CShellMenu::SetGlobalCheatStructure), then the switches still on */
};

/* The switches on now: g_cheats's flags to set. */
unsigned int pcCheatFlags(void);

/* The requests since the last call, cleared. inLevel: a level is being played and its player
 * can be given ammo and health; elsewhere those requests are dropped. A level the level select
 * asked for starts here: the game starts again with it, as --level does (doesn't return). */
unsigned int pcTakeCheatRequests(BOOL inLevel);

#ifdef __cplusplus
}
#endif

#endif
