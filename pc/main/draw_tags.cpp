// Which object each draw is, for moving objects between game updates (pc/draw_tag.h).
//
// The game thread side keeps a table from render list packets to tags. A bin's
// Render notes the packet it writes for the scene node drawing at the time;
// the bin's Link, later in the frame, looks the packet up and tags the draws
// that follow (AuroraSetDrawTag). A tag is the drawing node's place in game
// memory, what it draws (the mesh and the part, so that a pool address reused
// by another kind of object gets another tag), how many times the node has
// drawn that part this frame, and the kind of draw in the top byte. Tags are
// the same every run (pc::stableAddr32).
//
// Aurora records every uniform block a frame draws with: its tag, where its
// matrices are, which slots were loaded under the tag, and the loaded position
// matrices. When the frame is done, the render worker matches its tagged blocks
// with the frame before's by (tag, ordinal within the tag) and calls the hook
// here, which counts: how many perspective blocks carry a tag (coverage), how
// many match, are new, vanish, and whose tags changed their block count; and
// how far each matched matrix moved in the world since the update before
// (translation, and rotation in degrees), to set the limits that blending will
// use. View-locked blocks (the weapon in hand) are measured in eye space.
//
// --block-log writes a line of counts per frame, the same every run of a
// lockstep script, and the distributions at exit. --latency prints the counts
// every 5 seconds. Without either, the hook returns at once; measuring the
// moves (the log's alone) costs a few tenths of a millisecond a game frame on
// the render worker.

#include "draw_tags.hpp"

#include "object_blend.hpp"
#include "smooth_view.hpp"
#include "vertex_blend.hpp"

#include <aurora/aurora.h>
#include <dolphin/gx/GXAurora.h>
#include <pc/draw_tag.h>
#include <pc/game_types.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

extern "C" BOOL pcDrawTagsOn = FALSE;
extern "C" const void* pcHeldGun = nullptr;
extern "C" BOOL pcDrawingHeldGun = FALSE;

namespace pc {
namespace {

constexpr uint64_t kIdentityMask = (uint64_t{1} << 56) - 1;

uint64_t mix(uint64_t x) {  // splitmix64's finalizer
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}

// Below the kind: 24 bits for the node alone, so that blending can treat an object's draws as a whole
// (object_blend.cpp), and 32 for what it draws. Two nodes sharing the 24 bits only means both are left unblended
// together when one is.
uint64_t makeTag(uint32_t kind, uint32_t node, uint32_t mesh, uint32_t part, uint32_t nth) {
  const uint64_t object = mix(node) & 0xFFFFFFu;
  const uint64_t what = static_cast<uint32_t>(mix(mix(mix(node) ^ mesh) ^ (static_cast<uint64_t>(part) << 32 | nth)));
  const uint64_t identity = (object << 32 | what) & kIdentityMask;
  return static_cast<uint64_t>(kind) << 56 | std::max<uint64_t>(identity, 1);
}

// Open addressing for the game thread's per-frame tables: entries from older frames count as empty, so a new frame
// clears nothing.
template <typename Key, typename Value>
class FrameTable {
public:
  void nextFrame() {
    if (++m_generation == 0) {
      std::fill(m_entries.begin(), m_entries.end(), Entry{});
      m_generation = 1;
    }
    m_count = 0;
  }
  // The entry's value, added (value-initialized) if it wasn't there this frame.
  Value& get(const Key& key, bool* added = nullptr) {
    if ((m_count + 1) * 2 > m_entries.size()) {
      grow();
    }
    Entry* entry = slot(key);
    if (entry->generation != m_generation) {
      *entry = {key, Value{}, m_generation};
      ++m_count;
      if (added != nullptr) {
        *added = true;
      }
    } else if (added != nullptr) {
      *added = false;
    }
    return entry->value;
  }
  const Value* find(const Key& key) const {
    if (m_entries.empty()) {
      return nullptr;
    }
    const Entry* entry = const_cast<FrameTable*>(this)->slot(key);
    return entry->generation == m_generation ? &entry->value : nullptr;
  }

private:
  struct Entry {
    Key key{};
    Value value{};
    uint32_t generation = 0;
  };
  Entry* slot(const Key& key) {
    const size_t mask = m_entries.size() - 1;
    for (size_t i = hashKey(key) & mask;; i = (i + 1) & mask) {
      Entry& entry = m_entries[i];
      if (entry.generation != m_generation || entry.key == key) {
        return &entry;
      }
    }
  }
  void grow() {
    std::vector<Entry> old;
    old.swap(m_entries);
    m_entries.assign(std::max<size_t>(old.size() * 2, 1024), Entry{});
    for (const Entry& entry : old) {
      if (entry.generation == m_generation) {
        *slot(entry.key) = entry;
      }
    }
  }
  static size_t hashKey(const Key& key) { return static_cast<size_t>(mix(key.hash())); }
  std::vector<Entry> m_entries;
  size_t m_count = 0;
  uint32_t m_generation = 1;
};

struct PointerKey {
  const void* p = nullptr;
  uint64_t hash() const { return reinterpret_cast<uintptr_t>(p); }
  bool operator==(const PointerKey&) const = default;
};

struct DrawKey {
  uint32_t kind = 0, node = 0, mesh = 0, part = 0;
  uint64_t hash() const { return (static_cast<uint64_t>(node) << 32 | mesh) ^ mix(static_cast<uint64_t>(kind) << 32 | part); }
  bool operator==(const DrawKey&) const = default;
};

struct SkinEntry {
  const void* object = nullptr;
  bool shared = false;
};

// Game thread.
const void* g_node = nullptr;
FrameTable<PointerKey, uint64_t> g_packets;  // packet -> tag
FrameTable<DrawKey, uint32_t> g_draws;       // how many times a node has drawn a part this frame
FrameTable<PointerKey, SkinEntry> g_skins;   // matrix cache entry -> the first skinned object reading it
FrameTable<PointerKey, bool> g_skinObjects;
FrameTable<PointerKey, const void*> g_cacheEntries;  // matrix cache entry -> the object that took it last
FrameTable<PointerKey, bool> g_cacheObjects;
DrawTagCounts g_counts;

// Noted with a packet's tag, never given to Aurora: the mounted gun in the player's hands.
constexpr uint64_t kHeld = uint64_t{1} << 63;
bool g_heldLock = false;

void setTag(uint64_t tag) {
  if (const bool held = (tag & kHeld) != 0; held != g_heldLock) {
    g_heldLock = held;
    AuroraSetViewLockedInWorld(held);
  }
  AuroraSetDrawTag(tag & ~kHeld);
}

// The categories counted, by kind, with the weapon in hand apart.
enum Category { kStatic, kSkinned, kWeapon, kSky, kParticles, kTracer, kWorld, kDecal, kOther, kCategories };
constexpr const char* kCategoryNames[kCategories] = {"static", "skinned", "weapon", "sky", "particles",
                                                     "tracer", "world",   "decal",  "other"};

Category categoryOf(const AuroraDrawBlock& block) {
  if (block.flags & AURORA_BLOCK_VIEW_LOCKED) {
    return kWeapon;
  }
  switch (block.tag >> 56) {
  case PC_DRAW_STATIC: return kStatic;
  case PC_DRAW_SKINNED: return kSkinned;
  case PC_DRAW_SKY: return kSky;
  case PC_DRAW_PARTICLES: return kParticles;
  case PC_DRAW_TRACER: return kTracer;
  case PC_DRAW_WORLD: return kWorld;
  case PC_DRAW_DECAL: return kDecal;
  default: return kOther;
  }
}

bool hasIdentity(const AuroraDrawBlock& block) { return (block.tag & kIdentityMask) != 0; }

// Distances on a log scale: 10 bins a decade from 1e-7 up, below that zero.
class Histogram {
public:
  static constexpr int kDecades = 12;
  static constexpr double kFloor = 1e-7;
  void add(double value) {
    ++m_count;
    m_max = std::max(m_max, value);
    if (!(value >= kFloor)) {
      ++m_zero;
      return;
    }
    const int bin = std::clamp(static_cast<int>(std::floor(std::log10(value / kFloor) * 10.0)), 0, kDecades * 10 - 1);
    ++m_bins[bin];
  }
  [[nodiscard]] uint64_t count() const { return m_count; }
  [[nodiscard]] double max() const { return m_max; }
  // The value below which a fraction q of the values are: the upper edge of the bin it falls in.
  [[nodiscard]] double quantile(double q) const {
    if (m_count == 0) {
      return 0.0;
    }
    const auto target = static_cast<uint64_t>(std::ceil(q * static_cast<double>(m_count)));
    uint64_t seen = m_zero;
    if (seen >= target) {
      return 0.0;
    }
    for (int i = 0; i < kDecades * 10; ++i) {
      seen += m_bins[i];
      if (seen >= target) {
        return std::min(kFloor * std::pow(10.0, (i + 1) / 10.0), m_max);
      }
    }
    return m_max;
  }
  // How many values are above `limit`.
  [[nodiscard]] uint64_t above(double limit) const {
    uint64_t n = 0;
    for (int i = 0; i < kDecades * 10; ++i) {
      if (kFloor * std::pow(10.0, i / 10.0) >= limit) {
        n += m_bins[i];
      }
    }
    return n;
  }

private:
  std::array<uint64_t, kDecades * 10> m_bins{};
  uint64_t m_zero = 0;
  uint64_t m_count = 0;
  double m_max = 0.0;
};

struct Totals {
  uint64_t frames = 0;
  uint64_t blocks[kCategories]{};    // perspective blocks
  uint64_t tagged[kCategories]{};    // with an object's tag
  uint64_t matched[kCategories]{};
  uint64_t fresh[kCategories]{};     // new: no block in the frame before
  uint64_t vanished = 0;             // the frame before's tagged blocks nothing matched
  uint64_t tags = 0, tagsMatched = 0, tagsNew = 0, tagsVanished = 0, tagsChanged = 0;
  uint64_t ortho = 0;
  uint64_t records = 0, links = 0, misses = 0, skinned = 0, shared = 0, sharedFrames = 0;
  uint64_t maxShared = 0;
  uint64_t cached = 0, maxCached = 0, evicted = 0, evictedFrames = 0;
  uint64_t moved = 0;    // matched matrices that moved more than 0.001 in the update
  double maxMove = 0.0;  // the most one moved, but the weapon's
  double maxMoveOf[kCategories]{};
  uint64_t viewChecked[kCategories]{};  // world and decal blocks, checked for which view they're drawn with
  uint64_t viewSame[kCategories]{};     // drawn with the scene's view as their current matrix
  double viewMaxDiff[kCategories]{};
  // Blending (object_blend.cpp).
  uint64_t blendFrames = 0;      // frames with objects blended
  uint64_t cutFrames[5]{};       // frames not blended, by BlendCut
  uint64_t blendBlocks = 0, blendSlots = 0, blendObjects = 0, stillBlocks = 0, candidates = 0, rematched = 0;
  uint64_t rejects[5]{};         // objects not blended: move, turn, shape, new, count
  uint64_t rejectFrames = 0;     // frames with an object rejected by the limits or its shape
  uint64_t carriedFrames = 0;    // frames with objects carried with the camera
  double carriedHold = 0.0, carriedNone = 0.0, judderHold = 0.0, judderNone = 0.0;
  uint64_t movingFrames = 0;
};

struct Distributions {
  Histogram move[kCategories];  // per matched matrix and update: how far it moved in the world
  Histogram turn[kCategories];  // and turned, in degrees
  Histogram cameraMove;         // the camera, for comparison
};

// One matched matrix's move and turn.
struct Delta {
  Category category;
  double move;
  double turn;
  const AuroraDrawBlock* block;
  int slot;
};

// Moves and turns past these are written to the log one by one, to see what they are.
constexpr double kJumpMove = 0.5;
constexpr double kJumpTurn = 30.0;

// Render worker.
std::mutex g_lock;  // the totals, with finishDrawTags
std::atomic<uint32_t> g_lastFrame = 0;  // the last game frame counted
std::FILE* g_log = nullptr;
bool g_latency = false;
Totals g_totals;
Totals g_period;  // since the last --latency summary
Distributions g_distributions;
std::vector<Delta> g_deltas;  // this frame's
int64_t g_periodStartNs = 0;
double g_matchNs = 0.0, g_matchMaxNs = 0.0, g_statsNs = 0.0, g_statsMaxNs = 0.0;
std::vector<uint8_t> g_prevUsed;  // the frame before's blocks that a block matched

using Mat = double[3][4];

void load(Mat& out, const float (*m)[4]) {
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 4; ++c) {
      out[r][c] = m[r][c];
    }
  }
}

// world = V^-1 * eye, for a rigid view V (rotation and translation).
void toWorld(Mat& out, const Mat& view, const Mat& eye) {
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 4; ++c) {
      double v = 0.0;
      for (int k = 0; k < 3; ++k) {
        v += view[k][r] * (c < 3 ? eye[k][c] : eye[k][3] - view[k][3]);
      }
      out[r][c] = v;
    }
  }
}

// The matrix's rotation, its columns' scale removed.
void rotationOf(double out[3][3], const Mat& m) {
  for (int c = 0; c < 3; ++c) {
    const double length = std::sqrt(m[0][c] * m[0][c] + m[1][c] * m[1][c] + m[2][c] * m[2][c]);
    for (int r = 0; r < 3; ++r) {
      out[r][c] = length > 1e-12 ? m[r][c] / length : 0.0;
    }
  }
}

void addDelta(Category category, const AuroraDrawBlock& block, int slot, const Mat& now, const Mat& before) {
  const double d[3] = {now[0][3] - before[0][3], now[1][3] - before[1][3], now[2][3] - before[2][3]};
  const double move = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  double a[3][3], b[3][3];
  rotationOf(a, now);
  rotationOf(b, before);
  double trace = 0.0;
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      trace += a[r][c] * b[r][c];
    }
  }
  g_deltas.push_back(
      {category, move, std::acos(std::clamp((trace - 1.0) / 2.0, -1.0, 1.0)) * (180.0 / M_PI), &block, slot});
}

// The kept matrix of a block's slot.
const float (*slotMatrix(const AuroraBlockFrame& frame, const AuroraDrawBlock& block, int slot))[4] {
  const uint32_t index = block.matrices + std::popcount(static_cast<unsigned>(block.posMatrices & ((1u << slot) - 1)));
  return frame.matrices[index];
}

int64_t nowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void addTotals(Totals& to, const Totals& frame) {
  to.frames += frame.frames;
  for (int c = 0; c < kCategories; ++c) {
    to.blocks[c] += frame.blocks[c];
    to.tagged[c] += frame.tagged[c];
    to.matched[c] += frame.matched[c];
    to.fresh[c] += frame.fresh[c];
  }
  to.vanished += frame.vanished;
  to.tags += frame.tags;
  to.tagsMatched += frame.tagsMatched;
  to.tagsNew += frame.tagsNew;
  to.tagsVanished += frame.tagsVanished;
  to.tagsChanged += frame.tagsChanged;
  to.ortho += frame.ortho;
  to.records += frame.records;
  to.links += frame.links;
  to.misses += frame.misses;
  to.skinned += frame.skinned;
  to.shared += frame.shared;
  to.sharedFrames += frame.shared != 0;
  to.maxShared = std::max(to.maxShared, frame.shared);
  to.cached += frame.cached;
  to.maxCached = std::max(to.maxCached, frame.cached);
  to.evicted += frame.evicted;
  to.evictedFrames += frame.evicted != 0;
  to.moved += frame.moved;
  to.maxMove = std::max(to.maxMove, frame.maxMove);
  for (int c = 0; c < kCategories; ++c) {
    to.viewChecked[c] += frame.viewChecked[c];
    to.viewSame[c] += frame.viewSame[c];
    to.viewMaxDiff[c] = std::max(to.viewMaxDiff[c], frame.viewMaxDiff[c]);
  }
  to.blendFrames += frame.blendFrames;
  for (int i = 0; i < 5; ++i) {
    to.cutFrames[i] += frame.cutFrames[i];
    to.rejects[i] += frame.rejects[i];
  }
  to.blendBlocks += frame.blendBlocks;
  to.blendSlots += frame.blendSlots;
  to.blendObjects += frame.blendObjects;
  to.rematched += frame.rematched;
  to.stillBlocks += frame.stillBlocks;
  to.candidates += frame.candidates;
  to.rejectFrames += frame.rejectFrames;
  to.carriedFrames += frame.carriedFrames;
  to.carriedHold += frame.carriedHold;
  to.carriedNone += frame.carriedNone;
  to.movingFrames += frame.movingFrames;
  to.judderHold += frame.judderHold;
  to.judderNone += frame.judderNone;
}

void printSummary(std::FILE* out, const Totals& t, const char* prefix) {
  uint64_t covered = 0, coverable = 0, matched = 0, tagged = 0;
  for (int c = 0; c < kCategories; ++c) {
    if (c != kWorld && c != kDecal) {
      coverable += t.blocks[c];
      covered += t.tagged[c];
    }
    matched += t.matched[c];
    tagged += t.tagged[c];
  }
  std::fprintf(out,
               "%stags: %.2f%% of %llu perspective blocks outside the world and decals tagged; %.2f%% of tagged "
               "blocks matched, %llu new, %llu vanished; tags %llu: %llu matched, %llu new, %llu vanished, %llu "
               "changed their block count; %llu Link lookups missed; %llu frames with skinned objects sharing a "
               "matrix cache entry (at most %llu); up to %llu objects a frame took cache entries, %llu frames took "
               "one from an object drawn before in the frame\n",
               prefix, coverable != 0 ? 100.0 * covered / coverable : 100.0, static_cast<unsigned long long>(coverable),
               tagged != 0 ? 100.0 * matched / tagged : 0.0, static_cast<unsigned long long>(tagged - matched),
               static_cast<unsigned long long>(t.vanished), static_cast<unsigned long long>(t.tags),
               static_cast<unsigned long long>(t.tagsMatched), static_cast<unsigned long long>(t.tagsNew),
               static_cast<unsigned long long>(t.tagsVanished), static_cast<unsigned long long>(t.tagsChanged),
               static_cast<unsigned long long>(t.misses), static_cast<unsigned long long>(t.sharedFrames),
               static_cast<unsigned long long>(t.maxShared), static_cast<unsigned long long>(t.maxCached),
               static_cast<unsigned long long>(t.evictedFrames));
  if (objectBlendOn()) {
    const double frames = std::max<double>(static_cast<double>(t.frames), 1.0);
    std::fprintf(out,
                 "%sblend: %llu of %llu frames blended; not: %llu without views, %llu cuts, %llu after cuts, %llu "
                 "skipped updates; per frame %.1f objects, %.1f blocks, %.1f matrices blended, %.1f still of %.1f "
                 "candidate blocks; %llu objects matched as a whole; objects rejected: %llu moved too far, %llu turned "
                 "too far, %llu shape, %llu new block, %llu block count (%llu frames with a limit or shape reject)\n",
                 prefix, static_cast<unsigned long long>(t.blendFrames), static_cast<unsigned long long>(t.frames),
                 static_cast<unsigned long long>(t.cutFrames[kBlendNoView]),
                 static_cast<unsigned long long>(t.cutFrames[kBlendCut]),
                 static_cast<unsigned long long>(t.cutFrames[kBlendAfterCut]),
                 static_cast<unsigned long long>(t.cutFrames[kBlendSkipped]), t.blendObjects / frames,
                 t.blendBlocks / frames, t.blendSlots / frames, t.stillBlocks / frames, t.candidates / frames,
                 static_cast<unsigned long long>(t.rematched), static_cast<unsigned long long>(t.rejects[0]), static_cast<unsigned long long>(t.rejects[1]),
                 static_cast<unsigned long long>(t.rejects[2]), static_cast<unsigned long long>(t.rejects[3]),
                 static_cast<unsigned long long>(t.rejects[4]), static_cast<unsigned long long>(t.rejectFrames));
    if (t.movingFrames != 0) {
      std::fprintf(out,
                   "%sblend: moving objects' jump as a new game frame is shown, mrad: %.3f blended with the camera "
                   "held, %.3f unblended; carried with the camera (%llu frames): %.3f blended, %.3f unblended\n",
                   prefix, t.judderHold / t.movingFrames, t.judderNone / t.movingFrames,
                   static_cast<unsigned long long>(t.carriedFrames),
                   t.carriedFrames != 0 ? t.carriedHold / t.carriedFrames : 0.0,
                   t.carriedFrames != 0 ? t.carriedNone / t.carriedFrames : 0.0);
    }
  }
  std::fprintf(out, "%sblocks per frame by kind (tagged/all):", prefix);
  const double frames = std::max<double>(static_cast<double>(t.frames), 1.0);
  for (int c = 0; c < kCategories; ++c) {
    std::fprintf(out, " %s %.1f/%.1f", kCategoryNames[c], t.tagged[c] / frames, t.blocks[c] / frames);
  }
  std::fprintf(out, "\n");
}

void printDistributions(std::FILE* out, const Totals& counts, const Distributions& t, const char* prefix) {
  std::fprintf(out, "%smoves per update of matched matrices, in the world (weapon: eye space); quantiles 50 90 99 "
                    "99.9 max\n", prefix);
  for (int c = 0; c < kCategories; ++c) {
    const Histogram& m = t.move[c];
    const Histogram& r = t.turn[c];
    if (m.count() == 0) {
      continue;
    }
    std::fprintf(out,
                 "%s  %-9s %9llu: move %.2g %.2g %.2g %.2g %.3g, >0.5: %llu, >1: %llu; turn (deg) %.2g %.2g %.2g %.2g "
                 "%.3g, >10: %llu, >30: %llu\n",
                 prefix, kCategoryNames[c], static_cast<unsigned long long>(m.count()), m.quantile(0.5),
                 m.quantile(0.9), m.quantile(0.99), m.quantile(0.999), m.max(),
                 static_cast<unsigned long long>(m.above(0.5)), static_cast<unsigned long long>(m.above(1.0)),
                 r.quantile(0.5), r.quantile(0.9), r.quantile(0.99), r.quantile(0.999), r.max(),
                 static_cast<unsigned long long>(r.above(10.0)), static_cast<unsigned long long>(r.above(30.0)));
  }
  const Histogram& cam = t.cameraMove;
  std::fprintf(out, "%s  camera    %9llu: move %.2g %.2g %.2g %.2g %.3g\n", prefix,
               static_cast<unsigned long long>(cam.count()), cam.quantile(0.5), cam.quantile(0.9), cam.quantile(0.99),
               cam.quantile(0.999), cam.max());
  for (int c : {kWorld, kDecal}) {
    if (counts.viewChecked[c] != 0) {
      std::fprintf(out, "%s  %s blocks drawn with the scene's view as their current matrix: %llu of %llu (largest "
                        "difference %.3g)\n",
                   prefix, kCategoryNames[c], static_cast<unsigned long long>(counts.viewSame[c]),
                   static_cast<unsigned long long>(counts.viewChecked[c]), counts.viewMaxDiff[c]);
    }
  }
}

// Render worker: a finished frame's blocks, matched with the frame before's.
void blockHook(const AuroraBlockFrame* frame, const AuroraBlockFrame* prev) {
  planObjectBlend(frame, prev);
  planVertexBlend(frame, prev, lastBlendCounts().cut);
  if (g_log == nullptr && !g_latency) {
    return;  // nothing to count for
  }
  const int64_t start = nowNs();
  FrameInfo info, prevInfo;
  const bool known = frameInfo(frame->user, info);
  const bool prevKnown = prev != nullptr && frameInfo(prev->user, prevInfo);
  // Moves are measured only for the log, between consecutive frames with a view and no cut between them.
  const bool measure = g_log != nullptr && known && prevKnown && prevInfo.boot == info.boot &&
                       prevInfo.frame + 1 == info.frame && info.continuous && info.hasView && prevInfo.hasView;
  Mat view{}, prevView{};
  if (measure) {
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 4; ++c) {
        view[r][c] = info.view[r][c];
        prevView[r][c] = prevInfo.view[r][c];
      }
    }
  }
  Totals t;
  t.frames = 1;
  g_deltas.clear();
  double cameraMove = -1.0;
  if (prev != nullptr) {
    g_prevUsed.assign(prev->count, 0);
  }
  for (uint32_t i = 0; i < frame->count; ++i) {
    const AuroraDrawBlock& block = frame->blocks[i];
    if (!(block.flags & AURORA_BLOCK_PERSPECTIVE)) {
      ++t.ortho;
      continue;
    }
    const Category category = categoryOf(block);
    ++t.blocks[category];
    if (known && info.hasView && (category == kWorld || category == kDecal) && block.posMatrices != 0) {
      // Which view the world and decals are drawn with.
      const float (*m)[4] = slotMatrix(*frame, block, block.currentMtx);
      double diff = 0.0;
      for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
          diff = std::max(diff, std::fabs(static_cast<double>(m[r][c]) - info.view[r][c]));
        }
      }
      ++t.viewChecked[category];
      t.viewSame[category] += diff < 1e-3;
      t.viewMaxDiff[category] = std::max(t.viewMaxDiff[category], diff);
    }
    if (!hasIdentity(block)) {
      continue;
    }
    ++t.tagged[category];
    // A tag is counted at its first block, which matches the tag's first block in the frame before if it had one.
    t.tags += block.ordinal == 0;
    if (block.prev < 0 || prev == nullptr) {
      ++t.fresh[category];
      t.tagsNew += block.ordinal == 0;
      continue;
    }
    ++t.matched[category];
    g_prevUsed[block.prev] = 1;
    const AuroraDrawBlock& before = prev->blocks[block.prev];
    if (block.ordinal == 0) {
      ++(before.tagCount == block.tagCount ? t.tagsMatched : t.tagsChanged);
    }
    if (!measure || (block.flags & AURORA_BLOCK_ROTATION_ONLY)) {
      continue;
    }
    const unsigned slots = block.posLoaded & before.posLoaded & block.posMatrices & before.posMatrices;
    for (int slot = 0; slot < 10; ++slot) {
      if (!(slots & (1u << slot))) {
        continue;
      }
      Mat now, then;
      load(now, slotMatrix(*frame, block, slot));
      load(then, slotMatrix(*prev, before, slot));
      if (block.flags & AURORA_BLOCK_VIEW_LOCKED) {
        addDelta(category, block, slot, now, then);  // eye space
      } else {
        Mat worldNow, worldThen;
        toWorld(worldNow, view, now);
        toWorld(worldThen, prevView, then);
        addDelta(category, block, slot, worldNow, worldThen);
      }
    }
  }
  if (measure) {
    const double zero[3][4]{};
    Mat camNow, camThen;
    toWorld(camNow, view, zero);
    toWorld(camThen, prevView, zero);
    const double d[3] = {camNow[0][3] - camThen[0][3], camNow[1][3] - camThen[1][3], camNow[2][3] - camThen[2][3]};
    cameraMove = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  }
  if (prev != nullptr) {
    for (uint32_t i = 0; i < prev->count; ++i) {
      const AuroraDrawBlock& block = prev->blocks[i];
      const bool vanished = hasIdentity(block) && (block.flags & AURORA_BLOCK_PERSPECTIVE) && !g_prevUsed[i];
      t.vanished += vanished;
      t.tagsVanished += vanished && block.ordinal == 0;
    }
  }
  if (objectBlendOn() && known) {
    const BlendCounts& b = lastBlendCounts();
    t.blendFrames += b.cut == 0 && b.blocks != 0;
    if (b.cut != 0) {
      ++t.cutFrames[b.cut];
    }
    t.blendBlocks = b.blocks;
    t.blendSlots = b.slots;
    t.blendObjects = b.objects;
    t.rematched = b.rematched;
    t.stillBlocks = b.still;
    t.candidates = b.candidates;
    t.rejects[0] = b.rejectMove;
    t.rejects[1] = b.rejectTurn;
    t.rejects[2] = b.rejectShape;
    t.rejects[3] = b.rejectNew;
    t.rejects[4] = b.rejectCount;
    t.rejectFrames = b.rejectMove + b.rejectTurn + b.rejectShape != 0;
    if (b.moving != 0) {
      ++t.movingFrames;
      t.judderHold = b.judderHold;
      t.judderNone = b.judderNone;
    }
    if (b.carried != 0) {
      ++t.carriedFrames;
      t.carriedHold = b.carriedHold;
      t.carriedNone = b.carriedNone;
    }
  }
  if (known) {
    t.records = info.tags.records;
    t.links = info.tags.links;
    t.misses = info.tags.misses;
    t.skinned = info.tags.skinned;
    t.shared = info.tags.shared;
    t.cached = info.tags.cached;
    t.evicted = info.tags.evicted;
  }
  for (const Delta& delta : g_deltas) {
    t.moved += delta.move > 1e-3;
    if (delta.category != kWeapon) {
      t.maxMove = std::max(t.maxMove, delta.move);
    }
    t.maxMoveOf[delta.category] = std::max(t.maxMoveOf[delta.category], delta.move);
  }

  std::lock_guard lock{g_lock};
  if (g_log != nullptr) {
    std::fprintf(g_log, "%u,%u,%d,%llu", known ? info.frame : 0u, frame->count, measure ? 1 : 0,
                 static_cast<unsigned long long>(t.ortho));
    for (int c = 0; c < kCategories; ++c) {
      std::fprintf(g_log, ",%llu,%llu,%llu", static_cast<unsigned long long>(t.blocks[c]),
                   static_cast<unsigned long long>(t.tagged[c]), static_cast<unsigned long long>(t.matched[c]));
    }
    std::fprintf(g_log, ",%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.4g,%.4g,%.4g\n",
                 static_cast<unsigned long long>(t.vanished), static_cast<unsigned long long>(t.tags),
                 static_cast<unsigned long long>(t.tagsMatched), static_cast<unsigned long long>(t.tagsNew),
                 static_cast<unsigned long long>(t.tagsVanished), static_cast<unsigned long long>(t.tagsChanged),
                 static_cast<unsigned long long>(t.records), static_cast<unsigned long long>(t.links),
                 static_cast<unsigned long long>(t.misses), static_cast<unsigned long long>(t.skinned),
                 static_cast<unsigned long long>(t.shared), static_cast<unsigned long long>(t.cached),
                 static_cast<unsigned long long>(t.evicted), static_cast<unsigned long long>(t.moved), t.maxMove,
                 t.maxMoveOf[kStatic], t.maxMoveOf[kSkinned]);
    if (objectBlendOn()) {
      const BlendCounts& b = lastBlendCounts();
      std::fprintf(g_log, "#blend,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%.4f,%.4f,%.4f,%.4f,%.5f\n",
                   known ? info.frame : 0u, b.cut, b.candidates, b.blocks, b.slots, b.still, b.objects, b.rematched,
                   b.rejectMove,
                   b.rejectTurn, b.rejectShape, b.rejectNew, b.rejectCount, b.moving, b.carried, b.judderHold,
                   b.judderNone, b.carriedHold, b.carriedNone, b.cameraStep);
      // In tag order, the same every run (the table's own order isn't).
      std::vector<BlendReject> rejects = lastBlendRejects();
      std::sort(rejects.begin(), rejects.end(),
                [](const BlendReject& a, const BlendReject& b) { return a.object < b.object; });
      for (const BlendReject& r : rejects) {
        std::fprintf(g_log, "#reject,%u,%06x,%u,%u,%.4g,%.4g,%016llx\n", known ? info.frame : 0u, r.object, r.reason,
                     r.kind, r.move, r.turn, static_cast<unsigned long long>(r.tag));
      }
      printVertexBlendLine(g_log, known ? info.frame : 0u);
    }
    for (const Delta& delta : g_deltas) {
      if (delta.category != kWeapon && (delta.move > kJumpMove || delta.turn > kJumpTurn)) {
        std::fprintf(g_log, "#jump,%u,%s,%016llx,%u,%d,%.4g,%.4g\n", info.frame, kCategoryNames[delta.category],
                     static_cast<unsigned long long>(delta.block->tag), delta.block->ordinal, delta.slot, delta.move,
                     delta.turn);
      }
    }
  }
  if (known) {
    g_lastFrame.store(info.frame, std::memory_order_release);
  }
  addTotals(g_totals, t);
  addTotals(g_period, t);
  for (const Delta& delta : g_deltas) {
    g_distributions.move[delta.category].add(delta.move);
    g_distributions.turn[delta.category].add(delta.turn);
  }
  if (cameraMove >= 0.0) {
    g_distributions.cameraMove.add(cameraMove);
  }
  const int64_t end = nowNs();
  g_matchNs += frame->matchNs;
  g_matchMaxNs = std::max<double>(g_matchMaxNs, frame->matchNs);
  g_statsNs += static_cast<double>(end - start);
  g_statsMaxNs = std::max<double>(g_statsMaxNs, static_cast<double>(end - start));
  if (g_latency && end - g_periodStartNs >= 5'000'000'000) {
    printSummary(stderr, g_period, "");
    const double frames = std::max<double>(static_cast<double>(g_period.frames), 1.0);
    std::fprintf(stderr,
                 "tags: matching %.1f us a frame on the render worker (%.1f at most), counting %.1f us (%.1f); %.0f "
                 "blocks a frame\n",
                 g_matchNs / frames / 1e3, g_matchMaxNs / 1e3, g_statsNs / frames / 1e3, g_statsMaxNs / 1e3,
                 (g_period.ortho + [&] {
                   uint64_t n = 0;
                   for (uint64_t b : g_period.blocks) {
                     n += b;
                   }
                   return n;
                 }()) / frames);
    g_period = {};
    g_periodStartNs = end;
    g_matchNs = g_matchMaxNs = g_statsNs = g_statsMaxNs = 0.0;
  }
}

}  // namespace

void initDrawTags(const std::string& log, bool latency) {
  g_latency = latency;
  g_periodStartNs = nowNs();
  if (!log.empty()) {
    g_log = std::fopen(log.c_str(), "w");
    if (g_log == nullptr) {
      std::fprintf(stderr, "can't write %s\n", log.c_str());
    } else {
      std::fprintf(g_log, "frame,blocks,measured,ortho");
      for (const char* name : kCategoryNames) {
        std::fprintf(g_log, ",%s,%s_tagged,%s_matched", name, name, name);
      }
      std::fprintf(g_log, ",vanished,tags,tags_matched,tags_new,tags_vanished,tags_changed,records,links,misses,"
                          "skinned_objects,shared_matrices,cache_users,cache_evicted,moved,max_move,max_move_static,"
                          "max_move_skinned\n");
    }
  }
  pcDrawTagsOn = TRUE;
  aurora_set_block_hook(blockHook);
}

void rebootDrawTags() {
  g_node = nullptr;
  pcHeldGun = nullptr;
  pcDrawingHeldGun = FALSE;
  g_heldLock = false;
  g_packets.nextFrame();
  g_draws.nextFrame();
  g_skins.nextFrame();
  g_skinObjects.nextFrame();
  g_cacheEntries.nextFrame();
  g_cacheObjects.nextFrame();
  g_counts = {};
}

DrawTagCounts takeDrawTagCounts() {
  const DrawTagCounts counts = g_counts;
  g_counts = {};
  return counts;
}

void finishDrawTags(unsigned lastFrame) {
  if (!pcDrawTagsOn) {
    return;
  }
  // The render worker counts frames after they're handed over: wait a little for the last, so that the summary covers
  // the same frames every run.
  for (int i = 0; i < 2000 && g_lastFrame.load(std::memory_order_acquire) < lastFrame; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  std::lock_guard lock{g_lock};
  printSummary(stderr, g_totals, "");
  printDistributions(stderr, g_totals, g_distributions, "");
  printBlendChecks(stderr);
  printVertexJudder(stderr, "");
  printLightSteps(stderr, "");
  if (g_log != nullptr) {
    printSummary(g_log, g_totals, "# ");
    printDistributions(g_log, g_totals, g_distributions, "# ");
    printVertexJudder(g_log, "# ");
    printLightSteps(g_log, "# ");
    std::fclose(g_log);
    g_log = nullptr;
  }
}

}  // namespace pc

extern "C" void pcDrawBeginImpl(void) {
  using namespace pc;
  lightFrame();
  g_node = nullptr;
  g_packets.nextFrame();
  g_draws.nextFrame();
  g_skins.nextFrame();
  g_skinObjects.nextFrame();
  g_cacheEntries.nextFrame();
  g_cacheObjects.nextFrame();
}

extern "C" void pcDrawNodeImpl(const void* node) { pc::g_node = node; }

extern "C" void pcDrawRecordImpl(const void* packet, u32 kind, u32 meshAddress, u32 part) {
  using namespace pc;
  const bool held = pcDrawingHeldGun != FALSE;
  const uint32_t node = (g_node != nullptr ? stableAddr32(g_node) : 0) ^ (held ? 1 : 0);  // apart from its vehicle
  uint32_t& nth = g_draws.get(DrawKey{kind, node, meshAddress, part});
  g_packets.get(PointerKey{packet}) = makeTag(kind, node, meshAddress, part, nth++) | (held ? kHeld : 0);
  ++g_counts.records;
}

extern "C" void pcDrawSkinImpl(const void* object, const void* matrices) {
  using namespace pc;
  bool added;
  g_skinObjects.get(PointerKey{object}, &added);
  g_counts.skinned += added;
  SkinEntry& entry = g_skins.get(PointerKey{matrices}, &added);
  if (added) {
    entry.object = object;
  } else if (entry.object != object && !entry.shared) {
    entry.shared = true;
    ++g_counts.shared;
  }
}

extern "C" void pcDrawSkinCacheImpl(const void* object, const void* matrices) {
  using namespace pc;
  bool added;
  g_cacheObjects.get(PointerKey{object}, &added);
  g_counts.cached += added;
  const void*& owner = g_cacheEntries.get(PointerKey{matrices}, &added);
  if (!added && owner != object) {
    ++g_counts.evicted;
  }
  owner = object;
}

extern "C" void pcDrawLinkImpl(const void* packet) {
  using namespace pc;
  ++g_counts.links;
  const uint64_t* tag = g_packets.find(PointerKey{packet});
  g_counts.misses += tag == nullptr;
  setTag(tag != nullptr ? *tag : 0);
}

extern "C" void pcDrawObjectImpl(const void* object, u32 kind, u32 meshAddress) {
  pc::setTag(pc::makeTag(kind, pc::stableAddr32(object), meshAddress, 0, 0));
}

extern "C" void pcDrawKindImpl(u32 kind) { pc::setTag(static_cast<uint64_t>(kind) << 56); }
