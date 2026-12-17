#ifndef PC_CARD_H
#define PC_CARD_H

/* Memory card start-up. The game calls CARDInit() with no arguments, as on the
 * GameCube; Aurora's PC CARDInit needs the game and maker codes, which name the
 * save files. pc/game_prelude.h sends the game's call here, and this passes the
 * codes from the disc header of the player's copy (DVDGetCurrentDiskID), so
 * nothing is hard-coded. */

#ifdef __cplusplus
extern "C" {
#endif

void pcCARDInit(void);

#ifdef __cplusplus
}
#endif

#endif
