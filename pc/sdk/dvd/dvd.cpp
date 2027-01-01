// Disc reads completing as interrupts, in front of Aurora's DVD layer.
//
// On the GameCube, the disc interface raises an interrupt when a read ends.
// The SDK's handler marks the command block done and calls its callback with
// interrupts off, so game code sees both at once or neither. Frontline's EA
// file layer depends on that: AyncDVDCallback (src/ea/filedev_async.cpp) runs
// a state machine that issues the next read.
//
// Aurora reads on a worker thread, marks the block done, then calls the
// callback on that thread, alongside game code. These wrappers, which game
// code reaches through pc/game_prelude.h, give Aurora a callback of their own.
// When it fires, the game's callback is posted as an interrupt (pc/sdk/os), and until that has run the status calls report the
// command busy, so the game never sees a finished read whose callback hasn't
// run.
//
// In lockstep (pc/os.h) a read is finished before pcDVDReadAsyncPrio returns,
// and its interrupt is already waiting, so it runs at the next safe point: the
// same moment in game code every run. A parity run can hold it longer instead
// (pcDVDSetParityHooks): until the game has made as many updates as it had in
// Dolphin when the read ended there, and the game time it ended at there.

#include <dolphin/dvd.h>
#include <dolphin/os.h>
#include <pc/dvd.h>
#include <pc/game_types.h>
#include <pc/os.h>
#include <pc/reboot.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {

struct Read {
  DVDCallback callback = nullptr;  // the game's
  u64 serial = 0;
  void* addr = nullptr;  // where Aurora's worker writes it
  s32 length = 0;
  s32 offset = 0;      // in the file
  u32 fileLength = 0;
  bool completed = false;  // Aurora is done; the interrupt hasn't run yet
  s32 result = 0;
  std::vector<u8> bytes;  // --check-disc-reads: as Aurora brought them
};

// Shared with Aurora's worker thread.
std::mutex g_lock;
std::unordered_map<DVDFileInfo*, Read>& reads() {
  static auto* r = new std::unordered_map<DVDFileInfo*, Read>;  // never destroyed: the worker outlives main()
  return *r;
}
u64 g_nextSerial = 1;
std::condition_variable g_posted;  // lockstep: a read's interrupt has been posted
// For benchmarks (pcDVDStats), under g_lock: reads, bytes, and the time with any read under way.
u64 g_statReads = 0;
u64 g_statBytes = 0;
int g_statOutstanding = 0;
std::chrono::steady_clock::time_point g_statBusySince;
std::chrono::steady_clock::duration g_statBusy{};
u64 g_lastPosted = 0;              // its serial
bool g_checkReads = false;
u32 g_changedReads = 0;

struct Delivery {
  DVDFileInfo* fileInfo;
  u64 serial;
};

// Parity runs (pcDVDSetParityHooks).
OSTime (*g_parityDue)(u32 read) = nullptr;
void (*g_parityEnded)(void) = nullptr;
void (*g_issued)(u32 offset, u32 length) = nullptr;
void (*g_readFailed)(u32 offset, s32 length, s32 result) = nullptr;
std::deque<Delivery*> g_held;  // finished reads whose interrupt waits for g_parityDue; under g_lock
u32 g_released = 0;            // reads whose interrupt has been posted

void deliver(void* arg);

// A lockstep clock, due when the oldest held read may end.
OSTime heldDue() {
  std::lock_guard lk{g_lock};
  return !g_held.empty() ? g_parityDue(g_released) : -1;
}

void releaseHeld() {
  Delivery* d;
  {
    std::lock_guard lk{g_lock};
    if (g_held.empty()) {
      return;
    }
    d = g_held.front();
    g_held.pop_front();
    ++g_released;
  }
  pcOSPostInterrupt(deliver, d);
}

// The disc interrupt: the game's callback, with the command now finished.
void deliver(void* arg) {
  const Delivery d = *static_cast<Delivery*>(arg);
  delete static_cast<Delivery*>(arg);
  DVDCallback callback;
  s32 result;
  {
    std::lock_guard lk{g_lock};
    auto it = reads().find(d.fileInfo);
    if (it == reads().end() || it->second.serial != d.serial) {
      return;  // superseded by a newer read on the same file info
    }
    callback = it->second.callback;
    result = it->second.result;
    const Read& r = it->second;
    if (g_checkReads && !r.bytes.empty() && std::memcmp(r.addr, r.bytes.data(), r.bytes.size()) != 0) {
      size_t at = 0;
      while (static_cast<const u8*>(r.addr)[at] == r.bytes[at]) {
        ++at;
      }
      size_t to = r.bytes.size();
      while (static_cast<const u8*>(r.addr)[to - 1] == r.bytes[to - 1]) {
        --to;
      }
      ++g_changedReads;
      // Where: game memory, or a game global (by its offset in .gdata or .gbss, for the map file).
      const auto where = reinterpret_cast<uintptr_t>(r.addr);
      const pc::GameGlobals& globals = pc::gameGlobals();
      char place[64];
      if (where - reinterpret_cast<uintptr_t>(globals.bss) < globals.bssSize) {
        std::snprintf(place, sizeof place, ".gbss+0x%zx", static_cast<size_t>(where - reinterpret_cast<uintptr_t>(globals.bss)));
      } else if (where - reinterpret_cast<uintptr_t>(globals.data) < globals.dataSize) {
        std::snprintf(place, sizeof place, ".gdata+0x%zx", static_cast<size_t>(where - reinterpret_cast<uintptr_t>(globals.data)));
      } else {
        std::snprintf(place, sizeof place, "game memory+0x%zx", static_cast<size_t>(where - OSBaseAddress));
      }
      std::fprintf(stderr,
                   "dvd: a read's bytes changed before the game saw it end: %zu bytes at %s, from file offset %d; "
                   "they differ from +%zu to +%zu\n",
                   r.bytes.size(), place, static_cast<int>(r.offset), at, to);
    }
    reads().erase(it);
  }
  if (g_parityEnded != nullptr) {
    g_parityEnded();
  }
  if (callback != nullptr) {
    callback(result, d.fileInfo);
  }
}

// Aurora's callback: runs on its worker thread, or on a game thread when
// DVDCancel retires a queued read.
void completed(s32 result, DVDFileInfo* fileInfo) {
  u64 serial;
  bool failed = false;
  s32 offset = 0;
  s32 length = 0;
  {
    std::lock_guard lk{g_lock};
    auto it = reads().find(fileInfo);
    if (it == reads().end()) {
      return;
    }
    // A disc never fails to read: only a disc image cut short or damaged does, and the game, which has nothing for
    // it, would go on with data that isn't there. A read that runs past the file's end comes back short (the game
    // rounds lengths up to 32 bytes); one that brings less than the file has there, or an error, has failed.
    const Read& r = it->second;
    const s64 there = std::min<s64>(r.length, static_cast<s64>(r.fileLength) - r.offset);
    failed = result != DVD_RESULT_CANCELED && (result < 0 || result < there);
    offset = r.offset;
    length = r.length;
    if (!it->second.completed && --g_statOutstanding == 0) {
      g_statBusy += std::chrono::steady_clock::now() - g_statBusySince;
    }
    it->second.completed = true;
    it->second.result = result;
    if (g_checkReads && it->second.addr != nullptr && result > 0) {
      const auto* from = static_cast<const u8*>(it->second.addr);
      it->second.bytes.assign(from, from + result);
    }
    serial = it->second.serial;
    if (g_parityDue != nullptr && pcOSIsLockstep()) {
      g_held.push_back(new Delivery{fileInfo, serial});
      g_lastPosted = serial;
    }
  }
  if (failed && g_readFailed != nullptr) {
    g_readFailed(static_cast<u32>(offset), length, result);
  }
  if (g_parityDue != nullptr && pcOSIsLockstep()) {
    g_posted.notify_all();
    return;
  }
  pcOSPostInterrupt(deliver, new Delivery{fileInfo, serial});
  {
    std::lock_guard lk{g_lock};
    g_lastPosted = serial;
  }
  g_posted.notify_all();
}

// A read stays busy to the game until its interrupt has run. That includes
// the moment after Aurora marks the block done but before it calls completed().
bool tracked(const DVDCommandBlock* block) {
  std::lock_guard lk{g_lock};
  for (const auto& [fileInfo, read] : reads()) {
    if (&fileInfo->cb == block) {
      return true;
    }
  }
  return false;
}

}  // namespace

extern "C" {

void pcDVDReleaseHeld(void) {
  for (;;) {
    const OSTime due = heldDue();
    if (due < 0 || due > OSGetTime()) {
      return;
    }
    releaseHeld();
  }
}

void pcDVDSetIssueHook(void (*issued)(u32 offset, u32 length)) { g_issued = issued; }

void pcDVDSetCheckReads(BOOL on) {
  std::lock_guard lk{g_lock};
  g_checkReads = on != FALSE;
}

u32 pcDVDChangedReads(void) {
  std::lock_guard lk{g_lock};
  return g_changedReads;
}

// pc/reboot.h: no reads. One still under way in Aurora's worker is waited for first, so that it doesn't write into
// game memory once that has been put back; its interrupt was dropped with the rest.
void pcDVDReboot(void) {
  std::unique_lock lk{g_lock};
  g_posted.wait(lk, [] {
    for (const auto& [fileInfo, read] : reads()) {
      if (!read.completed) {
        return false;
      }
    }
    return true;
  });
  reads().clear();
  for (Delivery* d : g_held) {
    delete d;
  }
  g_held.clear();
  g_released = 0;
  g_statOutstanding = 0;
}

void pcDVDSetReadFailedHook(void (*failed)(u32 offset, s32 length, s32 result)) { g_readFailed = failed; }

void pcDVDSetParityHooks(OSTime (*due)(u32 read), void (*ended)(void)) {
  g_parityDue = due;
  g_parityEnded = ended;
  if (due != nullptr) {
    pcOSAddLockstepClock(heldDue, releaseHeld);
  }
}

BOOL pcDVDReadAsyncPrio(DVDFileInfo* fileInfo, void* addr, s32 length, s32 offset, DVDCallback callback, s32 prio) {
  pcOSSandboxViolation("DVDReadAsyncPrio");
  if (g_issued != nullptr) {
    g_issued(fileInfo->startAddr + static_cast<u32>(offset), static_cast<u32>(length));
  }
  u64 serial;
  {
    std::lock_guard lk{g_lock};
    serial = g_nextSerial++;
    auto it = reads().find(fileInfo);
    if (it != reads().end() && !it->second.completed) {
      --g_statOutstanding;  // superseded
    }
    reads()[fileInfo] = Read{callback, serial, addr, length, offset, fileInfo->length};
    if (g_statOutstanding++ == 0) {
      g_statBusySince = std::chrono::steady_clock::now();
    }
    ++g_statReads;
    g_statBytes += static_cast<u64>(length > 0 ? length : 0);
  }
  const BOOL ok = DVDReadAsyncPrio(fileInfo, addr, length, offset, completed, prio);
  if (!ok) {
    std::lock_guard lk{g_lock};
    auto it = reads().find(fileInfo);
    if (it != reads().end() && !it->second.completed && --g_statOutstanding == 0) {
      g_statBusy += std::chrono::steady_clock::now() - g_statBusySince;
    }
    reads().erase(fileInfo);
  } else if (pcOSIsLockstep()) {
    std::unique_lock lk{g_lock};
    g_posted.wait(lk, [&] { return g_lastPosted >= serial; });
  }
  return ok;
}

// Polled in loops (loadelf.cpp's load waits on it), so each call is a safe
// point: a finished read's interrupt can run here.
s32 pcDVDGetCommandBlockStatus(const DVDCommandBlock* block) {
  pcOSSafePoint();
  const s32 state = DVDGetCommandBlockStatus(block);
  if (block != nullptr && state != DVD_STATE_BUSY && state != DVD_STATE_WAITING && tracked(block)) {
    return DVD_STATE_BUSY;
  }
  return state;
}

s32 pcDVDGetFileInfoStatus(const DVDFileInfo* fileInfo) {
  return pcDVDGetCommandBlockStatus(fileInfo != nullptr ? &fileInfo->cb : nullptr);
}

// Aurora answers "idle" even mid-read. The GameCube answers with the running
// command's state, so this reports busy while any read is outstanding.
s32 pcDVDGetDriveStatus(void) {
  pcOSSafePoint();
  {
    std::lock_guard lk{g_lock};
    if (!reads().empty()) {
      return DVD_STATE_BUSY;
    }
  }
  return DVDGetDriveStatus();
}

s32 pcDVDCancel(volatile DVDCommandBlock* block) {
  const s32 result = DVDCancel(block);
  pcOSSafePoint();  // a read cancelled while queued reports CANCELED as an interrupt
  return result;
}

}  // extern "C"

// The wide pass (pc/main/wide_pass.cpp): the memory reads still under way may write at any moment, from Aurora's
// worker, so it must not be rolled back. That includes reads Aurora has finished whose interrupt hasn't run: one
// may have finished just after the pass took the pages it wrote, and the game hasn't seen it yet, so its bytes are
// the disc's either way.
extern "C" void pcDVDReadsUnderWay(void (*range)(void* context, void* addr, s32 length), void* context) {
  std::lock_guard lk{g_lock};
  for (const auto& [fileInfo, read] : reads()) {
    if (read.addr != nullptr && read.length > 0) {
      range(context, read.addr, read.length);
    }
  }
}

// For benchmarks (pc/main/perf_log.cpp): disc reads so far, their bytes, and the microseconds with any under way.
extern "C" void pcDVDStats(u64* reads, u64* bytes, u64* busyUs) {
  std::lock_guard lk{g_lock};
  auto busy = g_statBusy;
  if (g_statOutstanding > 0) {
    busy += std::chrono::steady_clock::now() - g_statBusySince;
  }
  *reads = g_statReads;
  *bytes = g_statBytes;
  *busyUs = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(busy).count());
}
