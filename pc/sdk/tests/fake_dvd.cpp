// A stand-in for Aurora's DVD layer, behaving as lib/dolphin/dvd/dvd.cpp does
// where the wrappers care: reads finish on a worker thread, which marks the
// block done and then calls the callback there; DVDCancel on a queued read
// calls its callback with DVD_RESULT_CANCELED on the caller's thread; the drive
// status is always "idle". Each read fills the buffer with (offset + i) & 0xFF.

#include "fake_dvd.hpp"

#include <dolphin/dvd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace {

struct Command {
  DVDFileInfo* fileInfo;
  u8* addr;
  s32 length;
  s32 offset;
};

std::mutex g_lock;
std::condition_variable g_cv;
std::deque<Command> g_queue;
std::atomic<int> g_delayMs{5};
std::atomic<int> g_completed{0};
bool g_started;

void worker() {
  std::unique_lock lk{g_lock};
  for (;;) {
    g_cv.wait(lk, [] { return !g_queue.empty(); });
    const Command c = g_queue.front();
    g_queue.pop_front();
    lk.unlock();
    std::this_thread::sleep_for(std::chrono::milliseconds(g_delayMs.load()));
    for (s32 i = 0; i < c.length; ++i) {
      c.addr[i] = static_cast<u8>(c.offset + i);
    }
    __atomic_store_n(&c.fileInfo->cb.state, DVD_STATE_END, __ATOMIC_RELEASE);
    if (c.fileInfo->callback != nullptr) {
      c.fileInfo->callback(c.length, c.fileInfo);
    }
    ++g_completed;  // after the callback: Aurora is entirely done with the read
    lk.lock();
  }
}

}  // namespace

namespace fake_dvd {
void setDelayMs(int ms) { g_delayMs = ms; }
int completed() { return g_completed; }
}  // namespace fake_dvd

extern "C" {

BOOL DVDReadAsyncPrio(DVDFileInfo* fileInfo, void* addr, s32 length, s32 offset, DVDCallback callback, s32) {
  std::lock_guard lk{g_lock};
  if (!g_started) {
    g_started = true;
    std::thread(worker).detach();
  }
  fileInfo->callback = callback;
  __atomic_store_n(&fileInfo->cb.state, DVD_STATE_BUSY, __ATOMIC_RELEASE);
  g_queue.push_back({fileInfo, static_cast<u8*>(addr), length, offset});
  g_cv.notify_all();
  return TRUE;
}

s32 DVDGetCommandBlockStatus(const DVDCommandBlock* block) {
  return block == nullptr ? DVD_STATE_END : __atomic_load_n(&block->state, __ATOMIC_ACQUIRE);
}

s32 DVDGetDriveStatus(void) { return DVD_STATE_END; }

s32 DVDCancel(volatile DVDCommandBlock* block) {
  DVDFileInfo* cancelled = nullptr;
  {
    std::lock_guard lk{g_lock};
    for (auto it = g_queue.begin(); it != g_queue.end(); ++it) {
      if (&it->fileInfo->cb == block) {
        cancelled = it->fileInfo;
        g_queue.erase(it);
        break;
      }
    }
  }
  if (cancelled != nullptr) {
    __atomic_store_n(&cancelled->cb.state, DVD_STATE_CANCELED, __ATOMIC_RELEASE);
    if (cancelled->callback != nullptr) {
      cancelled->callback(DVD_RESULT_CANCELED, cancelled);
    }
  }
  return DVD_RESULT_GOOD;
}

}  // extern "C"
