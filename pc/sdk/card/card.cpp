// CARDInit for game code: see pc/card.h.

#include <dolphin/card.h>
#include <dolphin/dvd.h>
#include <pc/card.h>

#include <cstring>

extern "C" void pcCARDInit(void) {
  // The disc header's codes aren't NUL-terminated: 4 characters of game
  // code, 2 of maker code.
  const DVDDiskID* id = DVDGetCurrentDiskID();
  char game[sizeof id->gameName + 1] = {};
  char maker[sizeof id->company + 1] = {};
  std::memcpy(game, id->gameName, sizeof id->gameName);
  std::memcpy(maker, id->company, sizeof id->company);
  CARDInit(game, maker);
}
