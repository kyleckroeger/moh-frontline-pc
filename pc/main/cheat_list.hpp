// The settings overlay's cheat switches (cheats.cpp): each g_cheats flag, named as the GameCube game's Bonus screen
// names it, with what it does. A header of its own so the tests can check the texts.
//
// The nine with a password are the GameCube's secrets (CShellMenu::CheckIfValidPassword: each password's CRC-32
// sets its secret, the Bonus screen turns it on, SetGlobalCheatStructure sets the flag at a level's load). The order
// is the Bonus screen's: secrets 1 to 8, then 10. Slow motion on jump is secret 9, which has no password and which
// the Bonus screen leaves out (it clears it on leaving), so the original never turns it on. Invincible and Infinite
// ammunition aren't secrets: the pause screen's code turns on the first (Pause.cpp), nothing the second.
#pragma once

#include <pc/cheats.h>

namespace pc {

struct CheatSwitch {
  unsigned bit;       // pc/cheats.h's PC_CHEAT_*
  const char* label;  // the Bonus screen's name, or what it does where the original has no name
  const char* help;   // what it does, and how the original turns it on
};

// Help: at most 130 characters and two sentences, as the settings' help (main_tests.cpp checks both).
constexpr CheatSwitch kCheatSwitches[] = {
    {PC_CHEAT_NO_MUZZLE_FLASH, "MOHton Torpedo",
     "Bullets fly slowly as glowing torpedoes with no muzzle flash, and grenades blow up differently. Password: "
     "BIGBOOMER."},
    {PC_CHEAT_BIG_DAMAGE, "Silver Bullet", "Any hit kills an enemy soldier. Password: SILVERSHOT."},
    {PC_CHEAT_BULLET_SHIELD, "Bullet Shield",
     "Bullets glance off in sparks before they reach you, unless fired from close by; explosions still hurt. Password: "
     "REFLECTOR."},
    {PC_CHEAT_ONE_HIT_KILLS, "Perfectionist",
     "Any bullet or explosion that hits you kills you (Invincible wins over it). Password: FLAWLESS."},
    {PC_CHEAT_INVISIBLE_SOLDIERS, "Invisible Enemy",
     "Soldiers, allies too, can't be seen: only their helmets and weapons show. Password: HIDENSEEK."},
    {PC_CHEAT_HEAD_SHOTS_ONLY, "Achilles Head",
     "Soldiers are hurt only by hits to the head or neck. Password: HEADSUP."},
    {PC_CHEAT_KEEP_GRENADE_SPEED, "Rubber Grenades",
     "Grenades bounce off everything without slowing down. Password: BOUNCE."},
    {PC_CHEAT_RANDOM_STATIC_MESHES, "Men With Hats",
     "Soldiers wear random objects from the level in place of helmets, from the next level that loads. Password: "
     "MADHATTER."},
    {PC_CHEAT_ZOOM, "Snipe-o-Rama",
     "Aiming any weapon zooms like a sniper rifle, and Zoom in and Zoom out change it. Password: SUPERSHOT."},
    {PC_CHEAT_SLOWMO_ON_JUMP, "Slow motion on jump",
     "Each jump slows the game to a tenth of its speed for about seven seconds. In the original's code, but it has no "
     "way to turn it on."},
    {PC_CHEAT_INVINCIBLE, "Invincible",
     "Bullets, explosions and falls can't hurt you. The original's pause screen takes Backspace Q Backspace E Y Q X "
     "Down."},
    {PC_CHEAT_INFINITE_AMMO, "Infinite ammunition",
     "Your clip never empties and your spare ammunition never runs out. In the original's code, but nothing turns it "
     "on."},
};

}  // namespace pc
