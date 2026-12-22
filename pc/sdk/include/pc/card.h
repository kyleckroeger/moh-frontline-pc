#ifndef PC_CARD_H
#define PC_CARD_H

/* Memory card start-up. The game calls CARDInit() with no arguments, as on the
 * GameCube; Aurora's PC CARDInit needs the game and maker codes, which name the
 * save files. pc/game_prelude.h sends the game's call here, and this passes the
 * codes from the disc header of the player's copy (DVDGetCurrentDiskID), so
 * nothing is hard-coded.
 *
 * The calls that change the card (create, write, set a file's status or
 * attributes, delete, format) also come here, and go on to Aurora's as they
 * are. Aurora does each at once, so no card operation is ever in flight
 * between game updates; but a save is several of them, over a few of the
 * menus' messages. pcCARDBusy says whether the game changed the card in the
 * last PC_CARD_BUSY_MS, so the settings overlay doesn't restart the game in
 * the middle of one. */

#include <dolphin/card.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PC_CARD_BUSY_MS 2000

void pcCARDInit(void);
BOOL pcCARDBusy(void);

s32 pcCARDCreateAsync(s32 chan, const char* fileName, u32 size, CARDFileInfo* fileInfo, CARDCallback callback);
s32 pcCARDDelete(s32 chan, const char* fileName);
s32 pcCARDFormatAsync(s32 chan, CARDCallback callback);
s32 pcCARDSetAttributes(s32 chan, s32 fileNo, u8 attr);
s32 pcCARDSetStatus(s32 chan, s32 fileNo, const CARDStat* stat);
s32 pcCARDWrite(const CARDFileInfo* fileInfo, const void* addr, s32 length, s32 offset);
s32 pcCARDWriteAsync(const CARDFileInfo* fileInfo, const void* addr, s32 length, s32 offset, CARDCallback callback);

#ifdef __cplusplus
}
#endif

#endif
