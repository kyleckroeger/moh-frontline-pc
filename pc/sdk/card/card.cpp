// CARDInit for game code, and the calls that change the card: see pc/card.h.

#include <dolphin/card.h>
#include <dolphin/dvd.h>
#include <pc/card.h>

#include <atomic>
#include <chrono>
#include <cstring>

// Aurora's, which its header doesn't declare.
extern "C" s32 CARDFormatAsync(s32 chan, CARDCallback callback);

namespace {

using Clock = std::chrono::steady_clock;

// When the game last changed the card (Clock's ticks), or 0 if it hasn't.
std::atomic<Clock::rep> g_lastChange{0};

template <class Result>
Result changed(Result result) {
  const Clock::rep now = Clock::now().time_since_epoch().count();
  g_lastChange = now != 0 ? now : 1;
  return result;
}

}  // namespace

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

extern "C" BOOL pcCARDBusy(void) {
  const Clock::rep last = g_lastChange.load();
  if (last == 0) {
    return FALSE;
  }
  const Clock::duration since = Clock::now().time_since_epoch() - Clock::duration(last);
  return since < std::chrono::milliseconds(PC_CARD_BUSY_MS) ? TRUE : FALSE;
}

extern "C" s32 pcCARDCreateAsync(s32 chan, const char* fileName, u32 size, CARDFileInfo* fileInfo,
                                 CARDCallback callback) {
  return changed(CARDCreateAsync(chan, fileName, size, fileInfo, callback));
}

extern "C" s32 pcCARDDelete(s32 chan, const char* fileName) { return changed(CARDDelete(chan, fileName)); }

extern "C" s32 pcCARDFormatAsync(s32 chan, CARDCallback callback) {
  return changed(CARDFormatAsync(chan, callback));
}

extern "C" s32 pcCARDSetAttributes(s32 chan, s32 fileNo, u8 attr) {
  return changed(CARDSetAttributes(chan, fileNo, attr));
}

extern "C" s32 pcCARDSetStatus(s32 chan, s32 fileNo, const CARDStat* stat) {
  return changed(CARDSetStatus(chan, fileNo, stat));
}

extern "C" s32 pcCARDWrite(const CARDFileInfo* fileInfo, const void* addr, s32 length, s32 offset) {
  return changed(CARDWrite(fileInfo, addr, length, offset));
}

extern "C" s32 pcCARDWriteAsync(const CARDFileInfo* fileInfo, const void* addr, s32 length, s32 offset,
                                CARDCallback callback) {
  return changed(CARDWriteAsync(fileInfo, addr, length, offset, callback));
}
