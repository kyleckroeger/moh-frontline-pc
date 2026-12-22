// Tests for memory card start-up (pc/sdk/card). Compiled the way game code
// will be: pc/game_prelude.h comes first, so CARDInit() reaches pcCARDInit.
// Aurora is replaced by fake_card.cpp.

#include <pc/game_prelude.h>

#include <dolphin/card.h>
#include <pc/card.h>

#include <chrono>
#include <thread>

#include "fake_card.hpp"
#include "test.hpp"

TEST(card, init_takes_codes_from_disc) {
  CARDInit();  // the game's call, as MemoryCardGC.cpp makes it
  CHECK(fake_card::initCalls() == 1);
  CHECK(fake_card::game() == "GMFE");
  CHECK(fake_card::maker() == "69");
}

TEST(card, a_change_marks_the_card_busy_for_a_while) {
  CHECK(!pcCARDBusy());  // nothing changed it yet
  CARDFileInfo file{};
  CHECK(CARDWrite(&file, nullptr, 0, 0) == CARD_RESULT_READY);  // the game's call: through pcCARDWrite
  CHECK(pcCARDBusy());
  std::this_thread::sleep_for(std::chrono::milliseconds(PC_CARD_BUSY_MS + 100));
  CHECK(!pcCARDBusy());
}
