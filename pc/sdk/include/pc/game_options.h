#ifndef PC_GAME_OPTIONS_H
#define PC_GAME_OPTIONS_H

/* PC-only: the game's own options, as its Options screens set them, for the
 * settings overlay (pc/main/settings_overlay.cpp), which shows them and changes
 * them the way those screens do (pc/game/game_options.cpp). Both read and write
 * the same values, so each shows the other's changes. Only the game thread
 * calls these. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  PC_GAME_EFFECTS_VOLUME, /* 1 (silent) to 7 (full), as the game keeps it */
  PC_GAME_MUSIC_VOLUME,   /* 1 to 7 */
  PC_GAME_SOUND_MODE,     /* 0 stereo, 1 surround, 2 mono */
  PC_GAME_INVERT_LOOK,    /* 0 or 1; read only here */
};

/* The option's value now, or -1. */
int pcGameOption(int option);

/* Changes it as the game's Options screen does (CShellMenu::SetupAudioSettings):
 * FALSE for a value out of range or an option that can't be changed here. */
BOOL pcSetGameOption(int option, int value);

#ifdef __cplusplus
}
#endif

#endif
