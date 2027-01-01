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
  PC_GAME_SUBTITLES,      /* 0 or 1 */
  /* Read only here, and kept (pcKeepGameOptions): */
  PC_GAME_CROSSHAIR,      /* 0 or 1: shown when not aiming; choosing a difficulty sets it too */
  PC_GAME_VIBRATION,      /* 0 or 1 */
  PC_GAME_COOK_GRENADES,  /* 0 or 1 */
  PC_GAME_LAYOUT,         /* 1 to 5, or 6 to 9: the custom ones */
  PC_GAME_OPTION_COUNT
};

/* The option's value now, or -1. */
int pcGameOption(int option);

/* Changes it as the game's Options screens do (CShellMenu::SetupAudioSettings,
 * and GameMessage 65 for the subtitles). The Subtitles screen, while open, has
 * a copy of its own (pc::setMenuSubtitles in menu_mouse.hpp).
 * FALSE for a value out of range or an option that can't be changed here. */
BOOL pcSetGameOption(int option, int value);

/* The rule for the player: an option stays as last set until the player changes
 * it. The game keeps its options in its save, so loading another save, or the
 * program starting again for the level select, would change them. So
 * settings.ini keeps the last choice of each (all of the above, and the custom
 * controller layouts), and it wins. The difficulty isn't one: it is the save's.
 * pcKeepGameOptions: after the player may have changed them (here, or in the
 * game's Options: GameMessage.cpp), writes the ones that changed.
 * pcRestoreGameOptions: at the program's start, after a save is loaded and
 * after a difficulty is chosen, sets the ones the player ever chose; the others
 * stay as the game has them. */
void pcKeepGameOptions(void);
/* Whether a multiplayer game is being played. */
int pcGameMultiplayer(void);
void pcRestoreGameOptions(void);

/* The options of the game being played, all that its Options screens set (and a
 * save keeps): the level select's restart carries them (pc/main/restart.cpp),
 * so the level starts with them. */
typedef struct {
  s8 valid;
  s8 difficulty, difficultyChosen;
  s8 controllerLayout;
  s8 buttons[4][13]; /* the custom layouts */
  s8 controller[4];  /* invert look, crosshair, vibration, the fourth */
  s8 sound[3];
  s8 subtitles;
} PCGameOptions;

void pcGetGameOptions(PCGameOptions* options);
/* Sets the ones the level select carried, if this start is one of its. */
void pcApplyCarriedGameOptions(void);
/* What it carried (restart.cpp), or NULL. */
const PCGameOptions* pcCarriedGameOptions(void);

/* settings.ini's value of an option (pc/main/game_fixes.cpp), or -1. */
int pcStoredGameOption(int option);
void pcStoreGameOption(int option, int value);
/* The custom layouts; FALSE if settings.ini has none. */
#define PC_GAME_BUTTONS 52
BOOL pcStoredGameButtons(s8* buttons);
void pcStoreGameButtons(const s8* buttons);

#ifdef __cplusplus
}
#endif

#endif
