// Tests for disc reads completing as interrupts (pc/sdk/dvd). This file is
// compiled the way game code will be: pc/game_prelude.h comes first, so its
// DVD calls reach the wrappers. Aurora is replaced by fake_dvd.cpp.

#include <pc/game_prelude.h>

#include <dolphin/dvd.h>
#include <dolphin/os.h>
#include <pc/dvd.h>
#include <pc/os.h>

#include "fake_dvd.hpp"
#include "test.hpp"

#include <chrono>
#include <cstring>
#include <thread>
#include <utility>
#include <vector>

using test::logIs;
using test::note;

static DVDFileInfo g_file, g_file2;
static OSThreadQueue g_wait;
alignas(32) static u8 g_buf[64], g_buf2[64];
static BOOL g_irqInCallback = TRUE;
static s32 g_result;

static bool filled(const u8* buf, s32 offset, s32 length) {
  for (s32 i = 0; i < length; ++i) {
    if (buf[i] != static_cast<u8>(offset + i)) {
      return false;
    }
  }
  return true;
}

static void wakeCallback(s32 result, DVDFileInfo*) {
  g_irqInCallback = OSDisableInterrupts();
  OSRestoreInterrupts(g_irqInCallback);
  g_result = result;
  note("callback");
  OSWakeupThread(&g_wait);
}

TEST(dvd, callback_runs_as_interrupt) {
  OSInitThreadQueue(&g_wait);
  note("read");
  CHECK(DVDReadAsync(&g_file, g_buf, 64, 32, wakeCallback));  // the SDK macro, at priority 2
  OSSleepThread(&g_wait);
  note("woken");
  CHECK(logIs({"read", "callback", "woken"}));
  CHECK(!g_irqInCallback);
  CHECK(g_result == 64);
  CHECK(filled(g_buf, 32, 64));
  CHECK(DVDGetCommandBlockStatus(&g_file.cb) == DVD_STATE_END);
}

TEST(dvd, finished_read_hidden_until_callback) {
  // With interrupts off, Aurora finishes the read but the callback can't run.
  // The game must see the command busy until it has.
  OSGetCurrentThread();
  const BOOL enabled = OSDisableInterrupts();
  DVDReadAsync(&g_file, g_buf, 16, 0, [](s32, DVDFileInfo* fi) {
    note("callback");
    CHECK(DVDGetCommandBlockStatus(&fi->cb) == DVD_STATE_END);  // done by the time it runs, as in the SDK
  });
  CHECK(DVDGetDriveStatus() == DVD_STATE_BUSY);
  while (fake_dvd::completed() == 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK(DVDGetCommandBlockStatus(&g_file.cb) == DVD_STATE_BUSY);
  CHECK(DVDGetFileInfoStatus(&g_file) == DVD_STATE_BUSY);
  CHECK(DVDGetDriveStatus() == DVD_STATE_BUSY);
  CHECK(test::log.empty());
  OSRestoreInterrupts(enabled);
  CHECK(logIs({"callback"}));
  CHECK(DVDGetCommandBlockStatus(&g_file.cb) == DVD_STATE_END);
  CHECK(DVDGetDriveStatus() == DVD_STATE_END);
}

TEST(dvd, polling_without_callback) {
  // loadelf.cpp's pattern: no callback, poll the block until it's done.
  DVDReadAsync(&g_file, g_buf, 64, 7, nullptr);
  int polls = 0;
  while (DVDGetCommandBlockStatus(&g_file.cb) != DVD_STATE_END) {
    ++polls;
  }
  CHECK(polls > 0);
  CHECK(filled(g_buf, 7, 64));
  CHECK(DVDGetDriveStatus() == DVD_STATE_END);
}

TEST(dvd, cancel_queued_read) {
  OSInitThreadQueue(&g_wait);
  fake_dvd::setDelayMs(30);
  DVDReadAsync(&g_file, g_buf, 16, 0, wakeCallback);
  DVDReadAsync(&g_file2, g_buf2, 16, 0, [](s32 result, DVDFileInfo*) {
    note(result == DVD_RESULT_CANCELED ? "cancelled" : "read");
  });
  DVDCancel(&g_file2.cb);  // still queued behind the first
  CHECK(logIs({"cancelled"}));
  OSSleepThread(&g_wait);
  CHECK(logIs({"cancelled", "callback"}));
  CHECK(DVDGetDriveStatus() == DVD_STATE_END);
}

static int g_chain;

static void chainCallback(s32, DVDFileInfo* fi) {
  // EA's AyncDVDCallback issues the next read from inside the callback.
  note("part " + std::to_string(g_chain));
  if (++g_chain < 3) {
    DVDReadAsync(fi, g_buf + 16 * g_chain, 16, 16 * g_chain, chainCallback);
  } else {
    OSWakeupThread(&g_wait);
  }
}

TEST(dvd, callback_issues_next_read) {
  OSInitThreadQueue(&g_wait);
  DVDReadAsync(&g_file, g_buf, 16, 0, chainCallback);
  OSSleepThread(&g_wait);
  CHECK(logIs({"part 0", "part 1", "part 2"}));
  CHECK(filled(g_buf, 0, 48));
}

extern "C" void pcDVDReadsUnderWay(void (*range)(void* context, void* addr, s32 length), void* context);

static std::vector<std::pair<void*, s32>> readsUnderWay() {
  std::vector<std::pair<void*, s32>> out;
  pcDVDReadsUnderWay([](void* context, void* addr, s32 length) {
    static_cast<std::vector<std::pair<void*, s32>>*>(context)->emplace_back(addr, length);
  }, &out);
  return out;
}

TEST(dvd, finished_read_still_under_way_until_callback) {
  // The wide pass leaves these bytes alone. A read Aurora has finished but whose interrupt hasn't run is one of
  // them: it may have ended while the pass took the pages it wrote (a streamed compartment came out half old).
  const BOOL enabled = OSDisableInterrupts();
  const int before = fake_dvd::completed();
  DVDReadAsync(&g_file, g_buf, 32, 0, [](s32, DVDFileInfo*) { note("callback"); });
  CHECK(readsUnderWay() == (std::vector<std::pair<void*, s32>>{{g_buf, 32}}));
  while (fake_dvd::completed() == before) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK(readsUnderWay() == (std::vector<std::pair<void*, s32>>{{g_buf, 32}}));
  OSRestoreInterrupts(enabled);
  CHECK(logIs({"callback"}));
  CHECK(readsUnderWay().empty());
}

TEST(dvd, check_finds_bytes_changed_before_the_callback) {
  // --check-disc-reads: what changes a read's bytes between Aurora's end and the game's callback is caught.
  pcDVDSetCheckReads(TRUE);
  const u32 before = pcDVDChangedReads();
  for (const bool change : {false, true}) {
    const BOOL enabled = OSDisableInterrupts();
    const int done = fake_dvd::completed();
    DVDReadAsync(&g_file, g_buf, 32, 0, [](s32, DVDFileInfo*) { note("callback"); });
    while (fake_dvd::completed() == done) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (change) {
      g_buf[20] ^= 0xff;  // as the wide pass once put back a page taken before the read's last bytes came
    }
    OSRestoreInterrupts(enabled);
    CHECK(test::log.back() == "callback");
    CHECK(pcDVDChangedReads() == before + (change ? 1 : 0));
  }
  pcDVDSetCheckReads(FALSE);
}

TEST(dvd, lockstep_read_is_done_on_return) {
  // In lockstep the read has finished when the call returns, and its callback runs at the next safe point.
  pcOSSetLockstep();
  OSInitThreadQueue(&g_wait);
  CHECK(DVDReadAsync(&g_file, g_buf, 64, 32, wakeCallback));
  note("returned");
  CHECK(filled(g_buf, 32, 64));
  pcOSSafePoint();
  note("safe point");
  CHECK(logIs({"returned", "callback", "safe point"}));
}
