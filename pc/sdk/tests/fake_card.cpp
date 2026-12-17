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

namespace fake_card {
int initCalls() { return g_calls; }
const std::string& game() { return g_game; }
const std::string& maker() { return g_maker; }
}  // namespace fake_card
