// Stand-ins for Aurora's disc ID and memory card start-up: the disc header says
// GMFE/69 and CARDInit records what it was given. Not compiled with the prelude,
// so CARDInit here is Aurora's name.

#include "fake_card.hpp"

#include <dolphin/card.h>
#include <dolphin/dvd.h>

#include <string>

namespace {
DVDDiskID g_id = {{'G', 'M', 'F', 'E'}, {'6', '9'}, 0, 0, 0, 0, {}};
std::string g_game, g_maker;
int g_calls;
}  // namespace

extern "C" DVDDiskID* DVDGetCurrentDiskID(void) { return &g_id; }

extern "C" void CARDInit(const char* game, const char* maker) {
  g_game = game;
  g_maker = maker;
  ++g_calls;
}

// The calls that change the card: each does nothing and succeeds.
extern "C" s32 CARDCreateAsync(s32, const char*, u32, CARDFileInfo*, CARDCallback) { return CARD_RESULT_READY; }
extern "C" s32 CARDDelete(s32, const char*) { return CARD_RESULT_READY; }
extern "C" s32 CARDFormatAsync(s32, CARDCallback) { return CARD_RESULT_READY; }
extern "C" s32 CARDSetAttributes(s32, s32, u8) { return CARD_RESULT_READY; }
extern "C" s32 CARDSetStatus(s32, s32, const CARDStat*) { return CARD_RESULT_READY; }
extern "C" s32 CARDWrite(const CARDFileInfo*, const void*, s32, s32) { return CARD_RESULT_READY; }
extern "C" s32 CARDWriteAsync(const CARDFileInfo*, const void*, s32, s32, CARDCallback) { return CARD_RESULT_READY; }

namespace fake_card {
int initCalls() { return g_calls; }
const std::string& game() { return g_game; }
const std::string& maker() { return g_maker; }
}  // namespace fake_card
