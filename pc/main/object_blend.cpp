// Moving objects between game updates, with --smooth-motion.
//
// The game updates 59.94 times a second and its logic is never blended. Frames between updates redraw the last game
// frame (smooth_view.cpp); here the objects in them are moved partway from where the update before put them to where
// the last one did. The camera's position isn't, on foot: it moves towards where the next update will put it
// (smooth_view.cpp's prediction; with --hold-camera-on-foot it stays where the last update put it, with
// --extrapolate-motion ahead of it), and turning is shown at once from fresh input as before. So blended objects are
// drawn up to one update behind the camera. Riding, the camera's position is blended too (below).
//
// Aurora's block table (aurora_set_block_hook) gives every tagged uniform block of a frame (pc/draw_tag.h) with its
// match in the frame before and both frames' matrices as drawn. Each matrix is model-to-eye, MV = V * W. For an
// object in this frame (N) and the frame before (N-1):
// - its matrix in N-1, moved into N's eye space: X0 = D * MV_{N-1}, D = V_N * V_{N-1}^-1 (the camera's change);
// - its own in N: X1 = MV_N;
// - shown at alpha: Xb = blend(X0, X1, alpha) (blend_math.hpp: lerp the translation and scale, slerp the rotation).
// That is V_N * blend(W_{N-1}, W_N, alpha): the object's place in the world blended, seen from N's camera. Blending in
// N's eye space instead of the world keeps the numbers small. Normals follow as E^-T * N_N, E = Xb * X1^-1.
// The weapon in hand is drawn fixed to the view (AuroraSetViewLocked), so it is blended in eye space as it is: X0 =
// MV_{N-1}. Skinned objects' bones are blended slot by slot: each is a matrix of its own.
//
// What is blended: props, vehicles and their parts (PC_DRAW_STATIC), soldiers and the weapon (PC_DRAW_SKINNED) and
// particle systems' emitters (PC_DRAW_PARTICLES). Not: the world and decals (they follow the camera, which isn't
// blended), the sky (it only turns), tracers (drawn in the world). Nor what didn't move. The vertices that particles,
// tracers and morphing faces rebuild on the CPU each update are moved by vertex_blend.cpp, in the same redraws.
//
// Whole objects: blocks are grouped by the node that drew them (the tag's object bits), and an object isn't blended at
// all if one of its matrices moved more than kWorldLimits allow in one update (2 units: from the --block-log
// distributions on Omaha Beach, where soldiers' bones move at most 1.7 an update and props 1.5), if most of them turned
// more, if a matrix isn't rotation and scale, or if none of its blocks has a match in the frame before. A part that
// turned more than that on its own (a quick hand, a propeller) keeps its new turn and moves with the rest: its matrix's
// origin is its joint, so it stays attached. A part without a match (a muzzle flash, a hat shot off) is drawn where the
// update put it, and the rest still blends: otherwise a soldier stood still for an update at each shot. Nor is anything in
// a frame after a cut, a camera switch or jump, an update that took more than one step, or the first frame after
// those, when objects the game put somewhere new can still be on their way.
//
// Riding: whatever carries the camera, such as the landing craft, moves with it in the world. Blended while the
// camera is held, it would be drawn up to one update behind the camera, and jump back by one camera step each time a
// new game frame is shown: a sawtooth against the view, where unblended it stood still in the view. So while the game
// says the player is carried (pcReportCarried), smooth_view.cpp blends the camera's position as well, and the two move
// together. Each frame's counts (BlendCounts) measure the sawtooth the held camera would give, and --latency the jump
// actually shown.
//
// Cost: moves are found by the hashes Aurora keeps of each matrix (AuroraBlockHashes), so a move seen again (a bone is
// loaded again for every part of a soldier) is found without reading its matrices. Each new move is taken apart once
// a game frame; its matrix before was this frame's matrix now in the plan before, taken apart then, and is only moved
// into the new eye space. A redraw blends each move once and hands the blended matrices, with the copies that put them
// in every slot that uses them, to Aurora (aurora_replay_copy), which scatters them on the GPU.

#include "object_blend.hpp"

#include "blend_math.hpp"
#include "smooth_view.hpp"
#include "vertex_blend.hpp"

#include <pc/draw_tag.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

namespace pc {
namespace {

using blend::Parts;

constexpr blend::Limits kWorldLimits{2.0, 105.0};
// In eye space: the weapon's bob and sway, and the hands' quickest moves as it is reloaded or hits (0.2 and 90 degrees
// an update measured). Another weapon has no match in the frame before, whatever this is.
constexpr blend::Limits kWeaponLimits{0.6, 120.0};

// Below these a matrix didn't move: drawn as it is.
constexpr double kStillMove = 1e-3;
constexpr double kStillTurnDegrees = 0.01;
constexpr double kStillScale = 1e-4;

// The limits with turns as the cosine of half the angle, which the quaternions' dot product gives.
struct Thresholds {
  double move;
  double turnHalfCos;
};
const Thresholds kWorldThresholds{kWorldLimits.move, std::cos(kWorldLimits.turnDegrees * M_PI / 360.0)};
const Thresholds kWeaponThresholds{kWeaponLimits.move, std::cos(kWeaponLimits.turnDegrees * M_PI / 360.0)};
const double kStillTurnHalfCos = std::cos(kStillTurnDegrees * M_PI / 360.0);

// One matrix's move between the two updates. Blocks share many: a soldier's bones are loaded again for each of its
// parts, so each distinct (before, after, normal) is worked out once a frame and once a redraw.
struct Motion {
  Parts from, to;
  blend::SlerpPlan turn;
  double basis[3][3];  // A1^T * N1, for the normal
  bool normal;
  bool locked;         // fixed to the view
  bool quick;          // turned past the limit: keeps its new turn
  uint8_t status;      // 0 moved, kStill, or a Reject
  float move, turnDegrees;
  int32_t used;        // its place among the moves the plan uses (g_used), or -1
};

struct SlotRef {
  uint32_t motion;
  uint8_t slot;
};

struct BlockPlan {
  uint32_t posOffset;
  uint32_t firstSlot, slotCount;
};

// What a redraw uploads: the position matrix of each move the plan uses, in order, then their normal matrices (3x3 in
// 3x4, the padding column the frame's own). Consecutive slots of a block often take consecutive moves (a soldier's
// bones, the first time they are loaded), and are then copied in one piece.
constexpr uint32_t kMatrixFloats = 12;

// Render worker.
bool g_on = false;
bool g_verify = false;
unsigned g_planFrame = 0;
std::vector<BlockPlan> g_blocks;
std::vector<SlotRef> g_slots;
std::vector<Motion> g_motions;
// Motion lookup by the matrices that decide it, by their hashes (AuroraBlockHashes): before, now, and the normal now.
struct MotionKey {
  uint64_t x0, x1, n1;
  uint32_t flags;  // 1 locked, 2 normal
};
std::vector<MotionKey> g_motionKeys;
// Where each motion's own matrices are in the frame, while planning.
struct MotionOwn {
  const float (*x1)[4];
  const float (*n1)[4];
};
std::vector<MotionOwn> g_motionOwn;
// Open addressing: each entry's hash and index + 1, or 0.
struct TableEntry {
  uint64_t hash;
  uint32_t index;
};
std::vector<TableEntry> g_motionTable;
size_t g_lastMotions = 0;

// A table for `size` entries, half full: small enough to stay in the cache.
void startTable(std::vector<TableEntry>& table, size_t size) {
  size_t capacity = 1024;
  while (capacity < 2 * size) {
    capacity *= 2;
  }
  table.assign(capacity, TableEntry{});
}

// Matrices taken apart, by their hashes: this plan's, and the plan before's. A matrix now is, in the next frame, a
// matrix before (as the frame before drew it), which is then taken apart already: moved into the next frame's eye
// space, it needs no decomposition of its own.
struct Decomposed {
  Parts parts;
  bool ok;
};
struct DecomposedTable {
  std::vector<Decomposed> items;
  std::vector<TableEntry> table;
  void start(size_t count) {
    items.clear();
    startTable(table, count);
  }
  const Decomposed* find(uint64_t hash) const {
    if (table.empty()) {
      return nullptr;
    }
    const size_t mask = table.size() - 1;
    for (size_t i = hash & mask;; i = (i + 1) & mask) {
      const TableEntry& entry = table[i];
      if (entry.index == 0) {
        return nullptr;
      }
      if (entry.hash == hash) {
        return &items[entry.index - 1];
      }
    }
  }
  // A new entry for the hash, which find didn't find; null if the table is full.
  Decomposed* add(uint64_t hash) {
    if (2 * (items.size() + 1) > table.size()) {
      return nullptr;
    }
    const size_t mask = table.size() - 1;
    size_t i = hash & mask;
    while (table[i].index != 0) {
      i = (i + 1) & mask;
    }
    items.emplace_back();
    table[i] = {hash, static_cast<uint32_t>(items.size())};
    return &items.back();
  }
};
DecomposedTable g_decomposed, g_decomposedBefore;

// The moves the plan uses (indices into g_motions), the copies that put them in place (aurora_replay_copy), and their
// matrices as the frame drew them and as the last redraw blended them.
std::vector<uint32_t> g_used;
std::vector<AuroraReplayCopy> g_copies;
uint64_t g_copiesId = 0;
std::vector<float> g_own, g_blended;
BlendCounts g_counts;
// The weapon in hand's own view narrows or widens in this frame (FrameInfo::weaponFrom): its matrices are scaled across
// it, even where the weapon stands still.
double g_weaponFrom = 0.0, g_weaponTo = 0.0;
bool g_weaponZooms = false;

// --blend-test checks.
struct Checks {
  uint64_t slots = 0;
  double maxOffSegment = 0.0;  // the translation's distance from the segment between the two updates
  double maxOffAlpha = 0.0;    // how far along it is from alpha, as a fraction of the segment
  double maxUnit = 0.0;        // the rotation's distance from orthonormal
  double maxNormal = 0.0;      // the normal matrix's distance from the inverse transpose, relative
} g_checks;

// The candidates of a frame, before whole objects are rejected.
struct Candidate {
  uint32_t block;
  uint32_t object;  // index into g_objects
  bool locked;
};
std::vector<Candidate> g_candidates;
struct ObjectState {
  uint8_t reject = 0;  // 0, or the first reason
  uint8_t kind = 0;
  uint64_t tag = 0;
  float move = 0.0f, turn = 0.0f;
  bool moved = false;
  bool counted = false;
  uint32_t good = 0, quick = 0;  // its slots within the turn limit, and past it
  float quickTurn = 0.0f;
};
// This frame's objects, in the order of their object hash; g_blockObject gives each block's.
std::vector<ObjectState> g_objects;
std::vector<uint32_t> g_objectIds;
std::vector<uint32_t> g_blockObject;
// (object hash, block) of the candidate blocks in this frame and the one before, sorted: each object's blocks in order.
std::vector<std::pair<uint32_t, uint32_t>> g_now, g_before;
std::vector<int32_t> g_matches;  // each block's match in the frame before, or -1

enum Reject : uint8_t { kMove = 1, kTurn, kShape, kNew, kCount, kStill = 255 };

uint64_t mix(uint64_t h) {
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDull;
  h ^= h >> 33;
  return h;
}

uint64_t hashKey(const MotionKey& key) {
  return mix(key.x0 ^ mix(key.x1 + 0x9E3779B97F4A7C15ull) ^ mix(key.n1 * 3 + key.flags));
}

// The motion with this key, or a new one (its index past the end).
uint32_t findMotion(const MotionKey& key, bool& found) {
  if (2 * (g_motionKeys.size() + 1) > g_motionTable.size()) {
    std::vector<TableEntry> old(2 * g_motionTable.size(), TableEntry{});
    old.swap(g_motionTable);
    const size_t mask = g_motionTable.size() - 1;
    for (const TableEntry& entry : old) {
      if (entry.index != 0) {
        size_t i = entry.hash & mask;
        while (g_motionTable[i].index != 0) {
          i = (i + 1) & mask;
        }
        g_motionTable[i] = entry;
      }
    }
  }
  const uint64_t hash = hashKey(key);
  const size_t mask = g_motionTable.size() - 1;
  for (size_t i = hash & mask;; i = (i + 1) & mask) {
    TableEntry& entry = g_motionTable[i];
    if (entry.index == 0) {
      const uint32_t index = static_cast<uint32_t>(g_motionKeys.size());
      entry = {hash, index + 1};
      found = false;
      return index;
    }
    if (entry.hash == hash) {
      const MotionKey& other = g_motionKeys[entry.index - 1];
      if (other.x0 == key.x0 && other.x1 == key.x1 && other.n1 == key.n1 && other.flags == key.flags) {
        found = true;
        return entry.index - 1;
      }
    }
  }
}

void load(const float (*m)[4], double out[3][4]) {
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 4; ++c) {
      out[r][c] = m[r][c];
    }
  }
}

bool blendable(const AuroraDrawBlock& block) {
  const uint32_t kind = static_cast<uint32_t>(block.tag >> 56);
  return (kind == PC_DRAW_STATIC || kind == PC_DRAW_SKINNED || kind == PC_DRAW_PARTICLES) &&
         (block.tag & ((uint64_t{1} << 56) - 1)) != 0 &&
         (block.flags & AURORA_BLOCK_PERSPECTIVE) && !(block.flags & AURORA_BLOCK_ROTATION_ONLY) &&
         block.uniforms >= 0 && block.posLoaded != 0;
}

uint32_t objectOf(const AuroraDrawBlock& block) { return static_cast<uint32_t>(block.tag >> 32) & 0xFFFFFFu; }

std::vector<BlendReject> g_rejects;

// The riding check's objects: each one's first blended slot, as (object, motion).
std::vector<std::pair<uint32_t, uint32_t>> g_carriedRefs;
std::vector<CarriedSample> g_carriedSamples;

// --latency timing.
BlendTimes g_times;
uint64_t g_writtenBlocks = 0;
int64_t nowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
struct Timer {
  double& total;
  double& max;
  uint64_t& count;
  int64_t start = nowNs();
  ~Timer() {
    const double us = static_cast<double>(nowNs() - start) / 1e3;
    total += us;
    max = std::max(max, us);
    ++count;
  }
};

void reject(ObjectState& object, Reject why, const AuroraDrawBlock& block, double move = 0.0, double turn = 0.0) {
  if (object.reject == 0) {
    object.reject = why;
    object.kind = static_cast<uint8_t>(block.tag >> 56);
    object.tag = block.tag;
    object.move = static_cast<float>(move);
    object.turn = static_cast<float>(turn);
  }
}

double norm3(const double v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

}  // namespace

void initObjectBlend(bool verify) {
  g_on = true;
  g_verify = verify;
}

bool objectBlendOn() { return g_on; }

const BlendCounts& lastBlendCounts() { return g_counts; }
const std::vector<BlendReject>& lastBlendRejects() { return g_rejects; }

void planObjectBlend(const AuroraBlockFrame* frame, const AuroraBlockFrame* prev) {
  if (!g_on) {
    return;
  }
  const Timer timer{g_times.planUs, g_times.planMaxUs, g_times.plans};
  g_blocks.clear();
  g_slots.clear();
  g_used.clear();
  g_copies.clear();
  ++g_copiesId;
  g_counts = {};
  g_rejects.clear();
  g_carriedRefs.clear();
  g_carriedSamples.clear();
  g_planFrame = 0;
  FrameInfo info, before;
  if (!frameInfo(frame->user, info)) {
    return;
  }
  g_planFrame = info.frame;
  // Frames of two boots (an in-place restart between them) never blend: the new boot's numbers start again.
  if (prev == nullptr || !frameInfo(prev->user, before) || before.boot != info.boot || before.frame + 1 != info.frame ||
      !info.hasView || !before.hasView) {
    g_counts.cut = kBlendNoView;
    return;
  }
  if (!info.continuous) {
    g_counts.cut = kBlendCut;
    return;
  }
  if (!before.continuous) {
    g_counts.cut = kBlendAfterCut;
    return;
  }
  if (info.step != 1.0f) {
    g_counts.cut = kBlendSkipped;
    return;
  }
  g_weaponFrom = info.weaponFrom;
  g_weaponTo = info.weaponTo;
  g_weaponZooms = g_weaponFrom > 0.0 && g_weaponTo > 0.0 && std::fabs(g_weaponFrom - g_weaponTo) > 1e-5;
  double viewNow[3][4], viewBefore[3][4], change[3][4];
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 4; ++c) {
      viewNow[r][c] = info.view[r][c];
      viewBefore[r][c] = before.view[r][c];
    }
  }
  blend::eyeChange(viewNow, viewBefore, change);
  // The camera's step in N's eye space: N-1's eye origin is at D's translation.
  const double cameraStepEye[3] = {-change[0][3], -change[1][3], -change[2][3]};
  g_counts.cameraStep = norm3(cameraStepEye);

  // Each block's match: Aurora's, by tag and ordinal. An object some of whose blocks have none is matched as a whole
  // instead, its blocks in order with the frame before's, if it has as many of the same kinds: some objects draw
  // another mesh from one update to the next (double-buffered vertices, it seems: the mesh address alternates), which
  // changes their tags but not what their matrices mean.
  g_candidates.clear();
  g_objects.clear();
  g_objectIds.clear();
  g_now.clear();
  g_before.clear();
  for (uint32_t i = 0; i < frame->count; ++i) {
    if (blendable(frame->blocks[i])) {
      g_now.emplace_back(objectOf(frame->blocks[i]), i);
    }
  }
  for (uint32_t i = 0; i < prev->count; ++i) {
    if (blendable(prev->blocks[i])) {
      g_before.emplace_back(objectOf(prev->blocks[i]), i);
    }
  }
  std::sort(g_now.begin(), g_now.end());
  std::sort(g_before.begin(), g_before.end());
  g_matches.assign(frame->count, -1);
  g_blockObject.assign(frame->count, 0);
  size_t b0 = 0;
  for (size_t n0 = 0; n0 < g_now.size();) {
    const uint32_t object = g_now[n0].first;
    size_t n1 = n0;
    bool direct = true;
    for (; n1 < g_now.size() && g_now[n1].first == object; ++n1) {
      const AuroraDrawBlock& block = frame->blocks[g_now[n1].second];
      const AuroraDrawBlock* old = block.prev >= 0 ? &prev->blocks[block.prev] : nullptr;
      direct = direct && old != nullptr && blendable(*old) && old->tagCount == block.tagCount;
    }
    while (b0 < g_before.size() && g_before[b0].first < object) {
      ++b0;
    }
    size_t b1 = b0;
    while (b1 < g_before.size() && g_before[b1].first == object) {
      ++b1;
    }
    const uint32_t index = static_cast<uint32_t>(g_objects.size());
    ObjectState& state = g_objects.emplace_back();
    g_objectIds.push_back(object);
    for (size_t k = n0; k < n1; ++k) {
      g_blockObject[g_now[k].second] = index;
    }
    if (direct) {
      for (size_t k = n0; k < n1; ++k) {
        g_matches[g_now[k].second] = frame->blocks[g_now[k].second].prev;
      }
    } else {
      bool whole = n1 - n0 == b1 - b0;
      for (size_t k = 0; k < n1 - n0 && whole; ++k) {
        const AuroraDrawBlock& a = frame->blocks[g_now[n0 + k].second];
        const AuroraDrawBlock& b = prev->blocks[g_before[b0 + k].second];
        whole = (a.tag >> 56) == (b.tag >> 56) && a.flags == b.flags && a.posLoaded == b.posLoaded;
      }
      bool any = whole;
      for (size_t k = n0; k < n1; ++k) {
        const uint32_t i = g_now[k].second;
        if (whole) {
          g_matches[i] = static_cast<int32_t>(g_before[b0 + (k - n0)].second);
          continue;
        }
        // Parts came or went: those with a match of their own still blend.
        const AuroraDrawBlock& block = frame->blocks[i];
        const AuroraDrawBlock* old = block.prev >= 0 ? &prev->blocks[block.prev] : nullptr;
        if (old != nullptr && blendable(*old) && old->tagCount == block.tagCount && old->flags == block.flags) {
          g_matches[i] = block.prev;
          any = true;
        }
      }
      if (!any) {
        reject(state, kNew, frame->blocks[g_now[n0].second]);
      }
      g_counts.rematched += whole;
    }
    n0 = n1;
    b0 = b1;
  }

  // Every candidate block, its slots' moves worked out; objects rejected as a whole.
  g_motions.clear();
  g_motionKeys.clear();
  g_motionOwn.clear();
  startTable(g_motionTable, g_lastMotions);
  std::swap(g_decomposed, g_decomposedBefore);
  g_decomposed.start(g_lastMotions + 64);
  // The camera's change as a rotation, for moving the frame before's decompositions into this frame's eye space.
  double changeRotation[3][3];
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      changeRotation[r][c] = change[r][c];
    }
  }
  const blend::Quat changeTurn = blend::quatFromRotation(changeRotation);
  for (uint32_t i = 0; i < frame->count; ++i) {
    const AuroraDrawBlock& block = frame->blocks[i];
    if (!blendable(block)) {
      continue;
    }
    ++g_counts.candidates;
    const uint32_t object = g_blockObject[i];
    ObjectState& state = g_objects[object];
    if (state.reject != 0 || g_matches[i] < 0) {
      continue;
    }
    const AuroraDrawBlock& old = prev->blocks[g_matches[i]];
    const bool locked = (block.flags & AURORA_BLOCK_VIEW_LOCKED) != 0;
    const unsigned slots = block.posLoaded & old.posLoaded;
    const AuroraBlockHashes& ownHashes = frame->hashes[block.uniforms];
    const AuroraBlockHashes& wasHashes = prev->hashes[old.uniforms];
    const uint32_t first = static_cast<uint32_t>(g_slots.size());
    BlockPlan plan{block.posOffset, first, 0};
    for (int slot = 0; slot < 10 && state.reject == 0; ++slot) {
      if (!(slots & (1u << slot))) {
        continue;
      }
      const bool normal = (block.nrmLoaded & (1u << slot)) != 0;
      const MotionKey key{wasHashes.pos[slot], ownHashes.pos[slot], normal ? ownHashes.nrm[slot] : 0,
                          static_cast<uint32_t>((locked ? 1 : 0) | (normal ? 2 : 0))};
      bool found;
      const uint32_t index = findMotion(key, found);
      if (!found) {
        // A new move: only now are its matrices read.
        g_motionKeys.push_back(key);
        const AuroraBlockUniforms& own = frame->uniforms[block.uniforms];
        const AuroraBlockUniforms& was = prev->uniforms[old.uniforms];
        g_motionOwn.push_back({own.pos[slot], normal ? own.nrm[slot] : nullptr});
        Motion& m = g_motions.emplace_back();
        m.normal = normal;
        m.locked = locked;
        m.quick = false;
        m.used = -1;
        // The matrix now, taken apart once a frame however many moves share it.
        const Decomposed* to = g_decomposed.find(key.x1);
        Decomposed fresh;
        if (to == nullptr) {
          double x1[3][4];
          load(own.pos[slot], x1);
          fresh.ok = blend::decompose(x1, fresh.parts);
          if (Decomposed* added = g_decomposed.add(key.x1); added != nullptr) {
            *added = fresh;
          }
          to = &fresh;
        }
        // The matrix before, as the plan before took it apart if it did, moved into this frame's eye space.
        const Decomposed* before = g_decomposedBefore.find(key.x0);
        bool fromOk;
        if (before != nullptr) {
          fromOk = before->ok;
          m.from = before->parts;
          if (!locked && fromOk) {
            blend::moveParts(change, changeTurn, m.from);
          }
        } else {
          double x0[3][4];
          load(was.pos[slot], x0);
          if (!locked) {
            blend::multiply(change, x0, x0);
          }
          fromOk = blend::decompose(x0, m.from);
        }
        m.to = to->parts;
        if (!fromOk || !to->ok) {
          m.status = kShape;
        } else {
          // As blend::stepBetween, but turns compared by the cosine of half the angle: no acos for most moves.
          const double d[3] = {m.to.t[0] - m.from.t[0], m.to.t[1] - m.from.t[1], m.to.t[2] - m.from.t[2]};
          const double move = norm3(d);
          const double turnCos = blend::halfAngleCos(m.from.q, m.to.q);
          const Thresholds& limits = locked ? kWeaponThresholds : kWorldThresholds;
          const bool flip = (m.from.s[0] < 0.0) != (m.to.s[0] < 0.0);
          m.move = static_cast<float>(move);
          m.status = flip                           ? kShape
                     : move > limits.move           ? kMove
                     : turnCos < limits.turnHalfCos ? kTurn
                                                    : 0;
          if (m.status == kTurn) {
            m.turnDegrees = static_cast<float>(blend::angleDegrees(m.from.q, m.to.q));
            m.from.q = m.to.q;
            m.quick = true;
            m.status = 0;
          }
          const bool still = !m.quick && !(locked && g_weaponZooms) && move < kStillMove && turnCos > kStillTurnHalfCos &&
                             std::fabs(m.from.s[0] - m.to.s[0]) < kStillScale &&
                             std::fabs(m.from.s[1] - m.to.s[1]) < kStillScale &&
                             std::fabs(m.from.s[2] - m.to.s[2]) < kStillScale;
          if (m.status == 0 && still) {
            m.status = kStill;
          }
          if (m.status == 0) {
            m.turn = blend::prepareSlerp(m.from.q, m.to.q);
            if (normal) {
              double x1[3][4], n1[3][3];
              load(own.pos[slot], x1);
              for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                  n1[r][c] = own.nrm[slot][r][c];
                }
              }
              blend::normalBasis(x1, n1, m.basis);
            }
          }
        }
      }
      const Motion& m = g_motions[index];
      if (m.quick) {
        ++state.quick;
        if (state.quick == 1) {
          state.kind = static_cast<uint8_t>(block.tag >> 56);
          state.tag = block.tag;
          state.quickTurn = m.turnDegrees;
        }
      } else {
        ++state.good;
      }
      if (m.status == kStill) {
        continue;
      }
      if (m.status != 0) {
        reject(state, static_cast<Reject>(m.status), block, m.move, m.turnDegrees);
        break;
      }
      g_slots.push_back({index, static_cast<uint8_t>(slot)});
    }
    if (state.reject != 0 || g_slots.size() == first) {
      g_slots.resize(first);
      g_counts.still += state.reject == 0;
      continue;
    }
    state.moved = true;
    plan.slotCount = static_cast<uint32_t>(g_slots.size() - first);
    g_blocks.push_back(plan);
    g_candidates.push_back({i, object, locked});
  }

  // Most of an object turned too far: it was put there, rather than swung round.
  for (ObjectState& state : g_objects) {
    if (state.reject == 0 && state.quick > state.good) {
      state.reject = kTurn;
      state.turn = state.quickTurn;
    }
  }

  // Drop the blocks of rejected objects; the rest's slots become copies of the moves they use.
  constexpr uint32_t kMatrix = sizeof(float[3][4]);
  constexpr uint32_t kNormals = offsetof(AuroraBlockUniforms, nrm);
  for (size_t b = 0; b < g_blocks.size(); ++b) {
    if (g_objects[g_candidates[b].object].reject != 0) {
      continue;
    }
    const BlockPlan& block = g_blocks[b];
    for (uint32_t i = block.firstSlot; i < block.firstSlot + block.slotCount; ++i) {
      Motion& m = g_motions[g_slots[i].motion];
      if (m.used < 0) {
        m.used = static_cast<int32_t>(g_used.size());
        g_used.push_back(g_slots[i].motion);
      }
    }
  }
  const uint32_t normals = static_cast<uint32_t>(g_used.size()) * kMatrix;
  const auto copy = [](uint32_t dst, uint32_t src) {
    if (!g_copies.empty()) {
      AuroraReplayCopy& last = g_copies.back();
      if (last.dst + last.size == dst && last.src + last.size == src) {
        last.size += kMatrix;
        return;
      }
    }
    g_copies.push_back({dst, src, kMatrix});
  };
  size_t kept = 0;
  for (size_t b = 0; b < g_blocks.size(); ++b) {
    const Candidate& candidate = g_candidates[b];
    ObjectState& state = g_objects[candidate.object];
    if (state.reject != 0) {
      continue;
    }
    const BlockPlan& block = g_blocks[b];
    for (uint32_t i = block.firstSlot; i < block.firstSlot + block.slotCount; ++i) {
      const SlotRef& ref = g_slots[i];
      const Motion& m = g_motions[ref.motion];
      copy(block.posOffset + ref.slot * kMatrix, static_cast<uint32_t>(m.used) * kMatrix);
    }
    for (uint32_t i = block.firstSlot; i < block.firstSlot + block.slotCount; ++i) {
      const SlotRef& ref = g_slots[i];
      const Motion& m = g_motions[ref.motion];
      if (m.normal) {
        copy(block.posOffset + kNormals + ref.slot * kMatrix, normals + static_cast<uint32_t>(m.used) * kMatrix);
      }
    }
    g_counts.slots += block.slotCount;
  // Riding: an object's jump on screen as a new game frame is first shown, by its first blended matrix. Its step in
    // the world is to.t - from.t; the camera's is cameraStepEye. Blended with the camera held, it jumps back by the
    // camera's step; unblended, by its own step less the camera's.
    if (!candidate.locked && !state.counted) {
      state.counted = true;
      const Motion& s = g_motions[g_slots[g_blocks[b].firstSlot].motion];
      const double distance = std::max(norm3(s.to.t), 0.1);
      const double own[3] = {s.to.t[0] - s.from.t[0], s.to.t[1] - s.from.t[1], s.to.t[2] - s.from.t[2]};
      const double relative[3] = {own[0] - cameraStepEye[0], own[1] - cameraStepEye[1], own[2] - cameraStepEye[2]};
      const double hold = 1000.0 * g_counts.cameraStep / distance;
      const double none = 1000.0 * norm3(relative) / distance;
      ++g_counts.moving;
      g_counts.judderHold += hold;
      g_counts.judderNone += none;
      if (g_counts.cameraStep > 1e-3 && norm3(relative) < 0.25 * g_counts.cameraStep) {
        ++g_counts.carried;
        g_carriedRefs.emplace_back(g_objectIds[candidate.object], g_slots[g_blocks[b].firstSlot].motion);
        g_counts.carriedHold += hold;
        g_counts.carriedNone += none;
      }
    }
    ++kept;
  }
  g_counts.blocks = static_cast<uint32_t>(kept);
  g_counts.copies = static_cast<uint32_t>(g_copies.size());
  for (size_t o = 0; o < g_objects.size(); ++o) {
    const ObjectState& state = g_objects[o];
    if (state.reject != 0) {
      g_rejects.push_back({state.tag, g_objectIds[o], state.reject, state.kind, state.move, state.turn});
    }
    switch (state.reject) {
    case kMove: ++g_counts.rejectMove; break;
    case kTurn: ++g_counts.rejectTurn; break;
    case kShape: ++g_counts.rejectShape; break;
    case kNew: ++g_counts.rejectNew; break;
    case kCount: ++g_counts.rejectCount; break;
    default: g_counts.objects += state.moved; break;
    }
  }
  if (g_counts.moving != 0) {
    g_counts.judderHold /= g_counts.moving;
    g_counts.judderNone /= g_counts.moving;
  }
  if (g_counts.carried != 0) {
    g_counts.carriedHold /= g_counts.carried;
    g_counts.carriedNone /= g_counts.carried;
  }
  g_lastMotions = g_motions.size();
  // The moves as the frame drew them, for alpha 1; the normals' padding column is the frame's in every redraw.
  const size_t floats = g_used.size() * kMatrixFloats;
  g_own.resize(2 * floats);
  g_blended.resize(2 * floats);
  for (size_t u = 0; u < g_used.size(); ++u) {
    const MotionOwn& own = g_motionOwn[g_used[u]];
    std::memcpy(&g_own[u * kMatrixFloats], own.x1, sizeof(float[3][4]));
    if (own.n1 != nullptr) {
      std::memcpy(&g_own[floats + u * kMatrixFloats], own.n1, sizeof(float[3][4]));
    }
  }
}

bool objectBlendPending(unsigned frame) {
  return g_on && frame == g_planFrame && (!g_copies.empty() || vertexBlendPending(frame));
}

const std::vector<CarriedSample>& carriedSamples() { return g_carriedSamples; }

namespace {

// --blend-test: that a written matrix lies between the two updates.
void check(const Motion& plan, const float (*m)[4], const float (*n)[4], double alpha) {
  double x[3][4];
  load(m, x);
  const double seg[3] = {plan.to.t[0] - plan.from.t[0], plan.to.t[1] - plan.from.t[1], plan.to.t[2] - plan.from.t[2]};
  const double rel[3] = {x[0][3] - plan.from.t[0], x[1][3] - plan.from.t[1], x[2][3] - plan.from.t[2]};
  const double length2 = seg[0] * seg[0] + seg[1] * seg[1] + seg[2] * seg[2];
  double along = 0.0;
  if (length2 > 0.0) {
    along = std::clamp((rel[0] * seg[0] + rel[1] * seg[1] + rel[2] * seg[2]) / length2, 0.0, 1.0);
    g_checks.maxOffAlpha = std::max(g_checks.maxOffAlpha, std::fabs(along - alpha) * std::sqrt(length2));
  }
  const double off[3] = {rel[0] - along * seg[0], rel[1] - along * seg[1], rel[2] - along * seg[2]};
  g_checks.maxOffSegment = std::max(g_checks.maxOffSegment, norm3(off));
  // The rotation: columns divided by the blended scale, R^T R = I.
  const Parts parts = blend::blendParts(plan.from, plan.to, alpha);
  double r[3][3];
  for (int row = 0; row < 3; ++row) {
    for (int c = 0; c < 3; ++c) {
      r[row][c] = x[row][c] / parts.s[c];
    }
  }
  for (int a = 0; a < 3; ++a) {
    for (int b = 0; b < 3; ++b) {
      const double dot = r[0][a] * r[0][b] + r[1][a] * r[1][b] + r[2][a] * r[2][b];
      g_checks.maxUnit = std::max(g_checks.maxUnit, std::fabs(dot - (a == b ? 1.0 : 0.0)));
    }
  }
  if (plan.normal) {
    // Against E^-T * N1 worked out the long way: E = Ab * A1^-1.
    double a1[3][3], ab[3][3], a1it[3][3], abit[3][3];
    double x1[3][4];
    blend::compose(plan.to, x1);
    for (int row = 0; row < 3; ++row) {
      for (int c = 0; c < 3; ++c) {
        a1[row][c] = x1[row][c];
        ab[row][c] = x[row][c];
      }
    }
    if (blend::inverseTranspose(a1, a1it) && blend::inverseTranspose(ab, abit)) {
      // N1 = A1^-T * (A1^T * N1); expected = Ab^-T * A1^T * N1 = Ab^-T * basis.
      double scale = 0.0, diff = 0.0;
      for (int row = 0; row < 3; ++row) {
        for (int c = 0; c < 3; ++c) {
          double e = 0.0;
          for (int k = 0; k < 3; ++k) {
            e += abit[row][k] * plan.basis[k][c];
          }
          scale = std::max(scale, std::fabs(e));
          diff = std::max(diff, std::fabs(e - n[row][c]));
        }
      }
      if (scale > 0.0) {
        g_checks.maxNormal = std::max(g_checks.maxNormal, diff / scale);
      }
    }
  }
  ++g_checks.slots;
}

}  // namespace

uint32_t writeObjectBlend(unsigned frame, double alpha) {
  if (!objectBlendPending(frame)) {
    return 0;
  }
  alpha = std::clamp(alpha, 0.0, 1.0);
  const Timer timer{g_times.writeUs, g_times.writeMaxUs, g_times.writes};
  writeVertexBlend(frame, alpha);  // particles, tracers and faces
  g_writtenBlocks += g_counts.blocks;
  // At alpha 1 the frame's own floats, as they were: the picture is the game's.
  const bool own = alpha >= 1.0;
  const ZoomScale weaponZoom =
      g_weaponZooms ? zoomScale(g_weaponTo, g_weaponFrom + (g_weaponTo - g_weaponFrom) * alpha) : ZoomScale{1.0, 1.0};
  if (!own) {
    const size_t normals = g_used.size() * kMatrixFloats;
    for (size_t u = 0; u < g_used.size(); ++u) {
      const Motion& m = g_motions[g_used[u]];
      Parts parts;
      for (int i = 0; i < 3; ++i) {
        parts.t[i] = m.from.t[i] + (m.to.t[i] - m.from.t[i]) * alpha;
        parts.s[i] = m.from.s[i] + (m.to.s[i] - m.from.s[i]) * alpha;
      }
      parts.q = blend::slerpAt(m.turn, alpha);
      float(*pos)[4] = reinterpret_cast<float(*)[4]>(&g_blended[u * kMatrixFloats]);
      float(*nrm)[4] = reinterpret_cast<float(*)[4]>(&g_blended[normals + u * kMatrixFloats]);
      blend::composeWithNormal(parts, m.basis, pos, nrm);
      // The normal's padding column stays the frame's own.
      for (int r = 0; r < 3; ++r) {
        nrm[r][3] = g_own[normals + u * kMatrixFloats + r * 4 + 3];
      }
      if (g_verify) {
        check(m, pos, nrm, alpha);
      }
      if (m.locked && g_weaponZooms) {
        for (int c = 0; c < 4; ++c) {
          pos[0][c] *= static_cast<float>(weaponZoom.x);
          pos[1][c] *= static_cast<float>(weaponZoom.y);
        }
      }
    }
  }
  const std::vector<float>& data = own ? g_own : g_blended;
  aurora_replay_copy(g_copies.data(), static_cast<uint32_t>(g_copies.size()), g_copiesId, data.data(),
                     static_cast<uint32_t>(data.size() * sizeof(float)));
  g_carriedSamples.resize(g_carriedRefs.size());
  for (size_t i = 0; i < g_carriedRefs.size(); ++i) {
    const auto [object, motion] = g_carriedRefs[i];
    const float* m = &data[static_cast<size_t>(g_motions[motion].used) * kMatrixFloats];
    g_carriedSamples[i] = {object, {m[3], m[7], m[11]}};
  }
  return g_counts.blocks;
}

BlendTimes takeBlendTimes() {
  BlendTimes t = g_times;
  if (t.plans != 0) {
    t.planUs /= static_cast<double>(t.plans);
  }
  if (t.writes != 0) {
    t.writeUs /= static_cast<double>(t.writes);
    t.blocksPerWrite = static_cast<double>(g_writtenBlocks) / static_cast<double>(t.writes);
  }
  g_times = {};
  g_writtenBlocks = 0;
  return t;
}

void printBlendChecks(std::FILE* out) {
  if (!g_verify) {
    return;
  }
  std::fprintf(out,
               "blend checks: %llu blended matrices; translation off the segment between updates by %.3g at most, "
               "along it off alpha by %.3g; rotation off orthonormal by %.3g; normal matrix off E^-T N by %.3g "
               "(relative)\n",
               static_cast<unsigned long long>(g_checks.slots), g_checks.maxOffSegment, g_checks.maxOffAlpha,
               g_checks.maxUnit, g_checks.maxNormal);
}

}  // namespace pc
