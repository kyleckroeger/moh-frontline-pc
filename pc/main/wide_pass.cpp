// The wide pass: complete edges on a wider screen without changing the game (pc/widescreen.h).
//
// With aspect = fill, Aurora widens every projection (Hor+), but the game culls for its own 4:3 view, so objects
// beside it are missing at the sides. The game's culling can't simply be widened: drawing poses soldiers' skeletons,
// which game logic reads, takes random numbers for muzzle flashes, and fills fixed-size lists. So each in-game frame,
// before the game's own scene draw (Moh2.cpp's GameLoop):
//
// 1. Game memory's state is taken: every page written since the last pass is copied into a shadow (Windows' write
//    watch says which), and the game's globals are copied whole. The OS stops delivering interrupts and switching
//    threads (pcOSSandboxBegin), and GX state is saved (AuroraGXSandboxBegin).
// 2. The scene is drawn culled for the whole screen, and the render list (what the game queued this frame, the HUD
//    too, and this scene) is drawn: that is the picture shown.
// 3. Aurora finishes processing it, and every page the pass wrote is copied back from the shadow, the globals too,
//    GX state is put back and interrupts the pass posted are dropped. Game memory is again exactly as before it.
// 4. The game then draws its own scene as on the GameCube, and its render list, with Aurora leaving its draws out
//    (AuroraSetDiscardDraws) until the list is done. Its writes to game memory are the GameCube's.
//
// Reads from the disc that are under way write game memory from another thread at any moment: their bytes are left
// as they are, for every read the game hasn't yet seen end (pcDVDReadsUnderWay), noted before the pages are taken,
// in game memory and in the globals alike (EA's file layer reads into a global, gCurRead.temp, and copies from it).
// Putting such bytes back once handed the game stale data (--check-disc-reads catches it).
// Draw tags (pc/draw_tag.h) and the view report follow the pass that is shown.
#include "wide_pass.hpp"

#include "game_memory.hpp"
#include "widescreen.hpp"

#include <dolphin/gx/GXAurora.h>
#include <dolphin/os.h>
#include <pc/game_types.h>
#include <pc/os.h>
#include <pc/widescreen.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

extern "C" BOOL pcDrawTagsOn;  // draw_tags.cpp
extern "C" BOOL pcWideStatsOn;
extern "C" void pcDVDReadsUnderWay(void (*range)(void* context, void* addr, s32 length), void* context);  // sdk/dvd

namespace {

bool g_enabled = false;   // not --wide-pass off; the pass runs only while aspect = fill widens the view
bool g_failed = false;    // game memory isn't write-watched: the pass can't run
unsigned char* g_shadow = nullptr;  // game memory as of the last pass's start, for the pages written since
bool g_shadowFull = false;
std::vector<unsigned char> g_gdata;
std::vector<unsigned char> g_gbss;
std::vector<u32> g_pages;
std::vector<std::pair<uintptr_t, uintptr_t>> g_underWay;  // disc reads' [start, end)
std::unordered_map<const void*, int> g_tags;
BOOL g_tagsOn = FALSE;
int g_violations = 0;

// The frame's statistics (--wide-stats).
pc::WidePassStats g_stats;
std::FILE* g_statsFile = nullptr;
int g_drawn[4] = {};
LARGE_INTEGER g_frequency;

double microseconds(const LARGE_INTEGER& from) {
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  return static_cast<double>(now.QuadPart - from.QuadPart) * 1e6 / static_cast<double>(g_frequency.QuadPart);
}

LARGE_INTEGER g_begin;
LARGE_INTEGER g_drawStart;

unsigned char* memory() { return reinterpret_cast<unsigned char*>(OSBaseAddress); }

void noteUnderWay(void*, void* addr, s32 length) {
  const auto start = reinterpret_cast<uintptr_t>(addr);
  g_underWay.emplace_back(start, start + static_cast<uintptr_t>(length));
}

// Copies the page from `from` to `to`, leaving out the bytes of reads under way (they're the disc's).
void copyPage(u32 page, const unsigned char* from, unsigned char* to) {
  const uintptr_t start = reinterpret_cast<uintptr_t>(memory()) + uintptr_t{page} * pc::kGameMemoryPage;
  const uintptr_t end = start + pc::kGameMemoryPage;
  const size_t offset = size_t{page} * pc::kGameMemoryPage;
  uintptr_t at = start;
  for (const auto& [readStart, readEnd] : g_underWay) {
    if (readEnd <= start || readStart >= end) {
      continue;
    }
    // One read at most overlaps a page in practice; more are handled in address order only if sorted.
    if (readStart > at) {
      std::memcpy(to + offset + (at - start), from + offset + (at - start), readStart - at);
    }
    at = std::max(at, readEnd);
  }
  if (at < end) {
    std::memcpy(to + offset + (at - start), from + offset + (at - start), end - at);
  }
}

// Puts back `size` bytes at `to` from `from`, leaving out the bytes of reads under way: for the game's globals, which
// reads may be into too.
void copyGlobals(unsigned char* to, const unsigned char* from, size_t size) {
  const auto start = reinterpret_cast<uintptr_t>(to);
  const uintptr_t end = start + size;
  uintptr_t at = start;
  for (const auto& [readStart, readEnd] : g_underWay) {
    if (readEnd <= start || readStart >= end) {
      continue;
    }
    if (readStart > at) {
      std::memcpy(to + (at - start), from + (at - start), readStart - at);
    }
    at = std::max(at, readEnd);
  }
  if (at < end) {
    std::memcpy(to + (at - start), from + (at - start), end - at);
  }
}

}  // namespace

namespace pc {

void initWidePass(bool enabled) {
  QueryPerformanceFrequency(&g_frequency);
  g_enabled = enabled;
  if (enabled && !gameMemoryWriteWatched()) {
    std::fprintf(stderr, "wide pass: game memory isn't write-watched, so the sides stay as the game culls them\n");
    g_failed = true;
  }
}

void setWidePass(bool enabled) { g_enabled = enabled; }

void rebootWidePass() {
  if (pcWideSceneDraw == 2) {
    // Stopped between a pass and the end of the game's own list: Aurora draws again and tags follow the game.
    AuroraSetDiscardDraws(false);
    pcDrawTagsOn = g_tagsOn;
  }
  pcWideSceneDraw = 0;
  std::memset(pcWidePlanes, 0, sizeof(pcWidePlanes));
  // Game memory was put back wholesale: the shadow is no longer what memory was at any pass's start.
  g_shadowFull = false;
  g_gdata.clear();
  g_gbss.clear();
  g_pages.clear();
  g_underWay.clear();
  g_tags.clear();
  g_tagsOn = FALSE;
  g_violations = 0;
  g_stats = {};
  g_drawn[0] = g_drawn[1] = g_drawn[2] = g_drawn[3] = 0;
}

const WidePassStats& widePassStats() { return g_stats; }

void initWideStats(const std::string& path) {
  if (path.empty()) {
    return;
  }
  g_statsFile = std::fopen(path.c_str(), "w");
  if (g_statsFile == nullptr) {
    std::fprintf(stderr, "--wide-stats: can't write %s\n", path.c_str());
    return;
  }
  pcWideStatsOn = TRUE;
  std::fprintf(g_statsFile,
               "frame,nodes,left_out_world_nodes,left_out_mesh_nodes,passes,pages_taken,pages_restored,"
               "violations,take_us,draw_us,drain_us,restore_us,total_us\n");
}

void endWidePassFrame(int frame) {
  if (g_statsFile != nullptr) {
    std::fprintf(g_statsFile, "%d,%d,%d,%d,%d,%d,%d,%d,%.0f,%.0f,%.0f,%.0f,%.0f\n", frame, g_drawn[0], g_drawn[2],
                 g_drawn[3], g_stats.passes, g_stats.pagesTaken, g_stats.pagesRestored, g_stats.violations,
                 g_stats.takeUs, g_stats.drawUs, g_stats.drainUs, g_stats.restoreUs, g_stats.totalUs);
    std::fflush(g_statsFile);
  }
  g_drawn[0] = g_drawn[1] = g_drawn[2] = g_drawn[3] = 0;
  g_stats = {};
}

}  // namespace pc

using namespace pc;

extern "C" {

s32 pcWideSceneDraw = 0;
BOOL pcWideStatsOn = FALSE;
alignas(16) f32 pcWidePlanes[10 * 8];

void pcWideCountDrawn(s32 kind) {
  if (pcWideSceneDraw != 2) {
    ++g_drawn[kind >= 0 && kind < 4 ? kind : 0];
  }
}

void pcWideCullScales(f32* x, f32* y) {
  // The window's shape against the game's 640x448: wider sees more to the sides, narrower more above and below.
  const float ratio = AuroraGetWideScale();
  *x = std::max(ratio, 1.f);
  *y = std::max(1.f / ratio, 1.f);
}

BOOL pcWidePassBegin(void) {
  if (!g_enabled || g_failed) {
    return FALSE;
  }
  f32 sx = 1.f;
  f32 sy = 1.f;
  pcWideCullScales(&sx, &sy);
  if (sx <= 1.0001f && sy <= 1.0001f) {
    return FALSE;  // the window has the game's shape: nothing more to see
  }
  QueryPerformanceCounter(&g_begin);
  // 1. Game memory as it is now: the shadow takes the pages written since the last pass.
  unsigned char* mem = memory();
  if (g_shadow == nullptr) {
    g_shadow = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, kGameMemory, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (g_shadow == nullptr) {
      g_failed = true;
      return FALSE;
    }
  }
  // The disc reads first: one that ends while the pages are taken has written some of its bytes after its page was
  // taken, and those must not be put back to what was there before (CCompartment::Init once found a streamed
  // compartment's chunk table half old that way). Until the pass ends, no new read can start.
  g_underWay.clear();
  pcDVDReadsUnderWay(noteUnderWay, nullptr);
  std::sort(g_underWay.begin(), g_underWay.end());
  if (!takeWrittenPages(kWatchWidePass, g_pages) || !g_shadowFull) {
    std::memcpy(g_shadow, mem, kGameMemory);
    g_shadowFull = true;
    g_stats.pagesTaken += kGameMemoryPages;
  } else {
    for (const u32 page : g_pages) {
      std::memcpy(g_shadow + size_t{page} * kGameMemoryPage, mem + size_t{page} * kGameMemoryPage, kGameMemoryPage);
    }
    g_stats.pagesTaken += static_cast<int>(g_pages.size());
  }
  const GameGlobals& globals = gameGlobals();
  g_gdata.assign(globals.data, globals.data + globals.dataSize);
  g_gbss.assign(globals.bss, globals.bss + globals.bssSize);
  g_tags = wideTags();
  g_stats.takeUs += microseconds(g_begin);
  // The OS and GX.
  pcOSSandboxBegin();
  AuroraGXSandboxBegin();
  pcWideSceneDraw = 1;
  QueryPerformanceCounter(&g_drawStart);
  return TRUE;
}

void pcWidePassEnd(void) {
  g_stats.drawUs += microseconds(g_drawStart);
  pcWideSceneDraw = 2;
  // 3. Aurora finishes the pass (it reads game memory as it goes), then everything is put back.
  LARGE_INTEGER drain;
  QueryPerformanceCounter(&drain);
  AuroraGXSandboxEnd();
  AuroraSetDiscardDraws(true);  // until the game's own list is drawn (pcWideListDrawn)
  g_stats.drainUs += microseconds(drain);
  LARGE_INTEGER restore;
  QueryPerformanceCounter(&restore);
  unsigned char* mem = memory();
  if (!takeWrittenPages(kWatchWidePass, g_pages)) {
    // Windows couldn't say what was written: put all of it back.
    g_pages.resize(kGameMemoryPages);
    for (u32 i = 0; i < kGameMemoryPages; ++i) {
      g_pages[i] = i;
    }
  }
  for (const u32 page : g_pages) {
    copyPage(page, g_shadow, mem);
  }
  // The disc's bytes in those pages are now in memory only: the shadow takes them too.
  if (!g_underWay.empty()) {
    for (const u32 page : g_pages) {
      const uintptr_t start = reinterpret_cast<uintptr_t>(mem) + uintptr_t{page} * kGameMemoryPage;
      for (const auto& [readStart, readEnd] : g_underWay) {
        const uintptr_t from = std::max(start, readStart);
        const uintptr_t to = std::min(start + kGameMemoryPage, readEnd);
        if (from < to) {
          std::memcpy(g_shadow + (from - reinterpret_cast<uintptr_t>(mem)), reinterpret_cast<void*>(from), to - from);
        }
      }
    }
  }
  g_stats.pagesRestored += static_cast<int>(g_pages.size());
  const GameGlobals& globals = gameGlobals();
  copyGlobals(static_cast<unsigned char*>(globals.data), g_gdata.data(), globals.dataSize);
  copyGlobals(static_cast<unsigned char*>(globals.bss), g_gbss.data(), globals.bssSize);
  setWideTags(g_tags);
  const int violations = pcOSSandboxEnd();
  g_violations += violations;
  g_stats.violations += violations;
  // 4. The game's own draw: nothing it draws is shown, and draw tags follow the pass that was.
  g_tagsOn = pcDrawTagsOn;
  pcDrawTagsOn = FALSE;
  g_stats.restoreUs += microseconds(restore);
  g_stats.totalUs += microseconds(g_begin);
  ++g_stats.passes;
}

void pcWideListDrawn(void) {
  if (pcWideSceneDraw == 2) {
    AuroraSetDiscardDraws(false);
    pcDrawTagsOn = g_tagsOn;
  }
  pcWideSceneDraw = 0;
}

BOOL pcWideGuard(void) { return pcWideSceneDraw == 1; }

}  // extern "C"
