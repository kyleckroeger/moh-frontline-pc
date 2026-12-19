// Moving objects between game updates, with --smooth-motion.
//
// The game updates 59.94 times a second and its logic is never blended. Frames between updates redraw the last game
// frame (smooth_view.cpp); here the objects in them are moved partway from where the update before put them to where
// the last one did. The camera isn't: it stays where the last update put it (or, with --extrapolate-motion, ahead of
// it), and turning is shown at once from fresh input as before. So blended objects are drawn between half an update
// and one update behind the camera.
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
// What is blended: props, vehicles and their parts (PC_DRAW_STATIC) and soldiers and the weapon (PC_DRAW_SKINNED).
// Not: the world and decals (they follow the camera, which isn't blended), the sky (it only turns), particles,
// tracers and morphing faces (their vertices are rebuilt by the CPU each update: a later phase). Nor what didn't move.
//
// Whole objects or nothing: blocks are grouped by the node that drew them (the tag's object bits), and an object isn't
// blended at all if one of its matrices moved more than kWorldLimits allow in one update (2 units, 45 degrees: from
// the --block-log distributions on Omaha Beach, where soldiers' bones move at most 1.7 an update and props 1.5, and
// one-off jumps past 100 degrees follow scripted cuts), if a matrix isn't rotation and scale, if one of its blocks has
// no match in the frame before (it appeared, or changed parts), or if a tag's block count changed. Nor is anything in
// a frame after a cut, a camera switch or jump, an update that took more than one step, or the first frame after
// those, when objects the game put somewhere new can still be on their way.
//
// Riding: whatever carries the camera, such as the landing craft, moves with it in the world. Blended while the
// camera isn't, it is drawn up to one update behind the camera, and jumps back by one camera step each time a new
// game frame is shown: a sawtooth against the view, where unblended it stood still in the view. Each frame's
// counts (BlendCounts) measure that for objects moving with the camera, to decide on later.
//
// Cost: each distinct move (a bone is loaded again for every part of a soldier) is taken apart once a game frame and
// blended once a redraw; a redraw writes only the slots that move, in one upload (aurora_replay_write).

#include "object_blend.hpp"

#include "blend_math.hpp"
#include "smooth_view.hpp"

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

constexpr blend::Limits kWorldLimits{2.0, 45.0};
constexpr blend::Limits kWeaponLimits{0.1, 20.0};  // in eye space: the weapon's bob and sway

// Below these a matrix didn't move: drawn as it is.
constexpr double kStillMove = 1e-3;
constexpr double kStillTurnDegrees = 0.01;
constexpr double kStillScale = 1e-4;

// One matrix's move between the two updates. Blocks share many: a soldier's bones are loaded again for each of its
// parts, so each distinct (before, after, normal) is worked out once a frame and once a redraw.
struct Motion {
  Parts from, to;
  blend::SlerpPlan turn;
  double basis[3][3];  // A1^T * N1, for the normal
  bool normal;
  uint8_t status;      // 0 moved, kStill, or a Reject
  float move, turnDegrees;
  // A redraw's result.
  float pos[3][4];
  float nrm[3][4];
};

struct SlotRef {
  uint32_t motion;
  uint8_t slot;
};

struct BlockPlan {
  uint32_t posOffset;
  uint32_t firstSlot, slotCount;
  uint8_t posFirst, posLast, nrmFirst, nrmLast;  // the slots written: pos and normal, inclusive; nrmFirst > nrmLast: none
  const AuroraBlockUniforms* own;  // as the frame drew it: only while planning
};

// Render worker.
bool g_on = false;
bool g_verify = false;
unsigned g_planFrame = 0;
std::vector<BlockPlan> g_blocks;
std::vector<SlotRef> g_slots;
std::vector<Motion> g_motions;
// Motion lookup by the raw floats that decide it.
struct MotionKey {
  float x0[3][4], x1[3][4], n1[3][4];
  uint32_t flags;  // 1 locked, 2 normal
  bool operator==(const MotionKey& o) const { return std::memcmp(this, &o, sizeof(*this)) == 0; }
};
std::vector<MotionKey> g_motionKeys;
std::vector<uint64_t> g_motionHashes;
std::vector<uint32_t> g_motionTable;  // open addressing: motion index + 1, or 0
std::vector<AuroraBlockUniforms> g_shown;  // what the last redraw wrote, one per block
BlendCounts g_counts;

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
};
// This frame's objects, in the order of their object hash; g_blockObject gives each block's.
std::vector<ObjectState> g_objects;
std::vector<uint32_t> g_objectIds;
std::vector<uint32_t> g_blockObject;
// (object hash, block) of the candidate blocks in this frame and the one before, sorted: each object's blocks in order.
std::vector<std::pair<uint32_t, uint32_t>> g_now, g_before;
std::vector<int32_t> g_matches;  // each block's match in the frame before, or -1

enum Reject : uint8_t { kMove = 1, kTurn, kShape, kNew, kCount, kStill = 255 };

uint64_t hashKey(const MotionKey& key) {
  // The matrix now and the translation before tell nearly all moves apart; equality checks the rest.
  uint32_t words[16];
  std::memcpy(words, key.x1, sizeof(key.x1));
  std::memcpy(&words[12], &key.x0[0][3], 4);
  std::memcpy(&words[13], &key.x0[1][3], 4);
  std::memcpy(&words[14], &key.x0[2][3], 4);
  words[15] = key.flags;
  uint64_t a = 0x9E3779B97F4A7C15ull, b = 0xC2B2AE3D27D4EB4Full;
  for (int i = 0; i < 16; i += 2) {
    a = (a ^ words[i]) * 0xFF51AFD7ED558CCDull;
    b = (b ^ words[i + 1]) * 0xC4CEB9FE1A85EC53ull;
  }
  a ^= a >> 33;
  b ^= b >> 29;
  return a ^ (b * 0x9E3779B97F4A7C15ull);
}

// The motion with this key, or a new one (its index past the end).
uint32_t findMotion(const MotionKey& key, uint64_t hash, bool& found) {
  const size_t mask = g_motionTable.size() - 1;
  for (size_t i = hash & mask;; i = (i + 1) & mask) {
    const uint32_t entry = g_motionTable[i];
    if (entry == 0) {
      const uint32_t index = static_cast<uint32_t>(g_motionKeys.size());
      g_motionTable[i] = index + 1;
      found = false;
      return index;
    }
    if (g_motionHashes[entry - 1] == hash && g_motionKeys[entry - 1] == key) {
      found = true;
      return entry - 1;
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
  return (kind == PC_DRAW_STATIC || kind == PC_DRAW_SKINNED) && (block.tag & ((uint64_t{1} << 56) - 1)) != 0 &&
         (block.flags & AURORA_BLOCK_PERSPECTIVE) && !(block.flags & AURORA_BLOCK_ROTATION_ONLY) &&
         block.uniforms >= 0 && block.posLoaded != 0;
}

uint32_t objectOf(const AuroraDrawBlock& block) { return static_cast<uint32_t>(block.tag >> 32) & 0xFFFFFFu; }

std::vector<BlendReject> g_rejects;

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
  g_counts = {};
  g_rejects.clear();
  g_planFrame = 0;
  FrameInfo info, before;
  if (!frameInfo(frame->user, info)) {
    return;
  }
  g_planFrame = info.frame;
  if (prev == nullptr || !frameInfo(prev->user, before) || before.frame + 1 != info.frame || !info.hasView ||
      !before.hasView) {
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
    } else if (n1 - n0 != b1 - b0) {
      reject(state, kNew, frame->blocks[g_now[n0].second]);
    } else {
      for (size_t k = 0; k < n1 - n0 && state.reject == 0; ++k) {
        const AuroraDrawBlock& a = frame->blocks[g_now[n0 + k].second];
        const AuroraDrawBlock& b = prev->blocks[g_before[b0 + k].second];
        if ((a.tag >> 56) != (b.tag >> 56) || a.flags != b.flags || a.posLoaded != b.posLoaded) {
          reject(state, kNew, a);
        }
        g_matches[g_now[n0 + k].second] = static_cast<int32_t>(g_before[b0 + k].second);
      }
      g_counts.rematched += state.reject == 0;
    }
    n0 = n1;
    b0 = b1;
  }

  // Every candidate block, its slots' moves worked out; objects rejected as a whole.
  g_motions.clear();
  g_motionKeys.clear();
  g_motionHashes.clear();
  size_t tableSize = 1024;
  while (tableSize < 2 * g_now.size() * 10) {
    tableSize *= 2;
  }
  g_motionTable.assign(tableSize, 0);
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
    const AuroraBlockUniforms& own = frame->uniforms[block.uniforms];
    const AuroraBlockUniforms& was = prev->uniforms[old.uniforms];
    const uint32_t first = static_cast<uint32_t>(g_slots.size());
    BlockPlan plan{block.posOffset, first, 0, 255, 0, 255, 0, &own};
    for (int slot = 0; slot < 10 && state.reject == 0; ++slot) {
      if (!(slots & (1u << slot))) {
        continue;
      }
      const bool normal = (block.nrmLoaded & (1u << slot)) != 0;
      MotionKey key{};
      std::memcpy(key.x0, was.pos[slot], sizeof(key.x0));
      std::memcpy(key.x1, own.pos[slot], sizeof(key.x1));
      if (normal) {
        std::memcpy(key.n1, own.nrm[slot], sizeof(key.n1));
      }
      key.flags = static_cast<uint32_t>((locked ? 1 : 0) | (normal ? 2 : 0));
      const uint64_t hash = hashKey(key);
      bool found;
      const uint32_t index = findMotion(key, hash, found);
      if (!found) {
        g_motionKeys.push_back(key);
        g_motionHashes.push_back(hash);
        Motion& m = g_motions.emplace_back();
        m.normal = normal;
        double x0[3][4], x1[3][4];
        load(was.pos[slot], x0);
        load(own.pos[slot], x1);
        if (!locked) {
          blend::multiply(change, x0, x0);
        }
        if (!blend::decompose(x0, m.from) || !blend::decompose(x1, m.to)) {
          m.status = kShape;
        } else {
          const blend::Step step = blend::stepBetween(m.from, m.to);
          const blend::Limits& limits = locked ? kWeaponLimits : kWorldLimits;
          m.move = static_cast<float>(step.move);
          m.turnDegrees = static_cast<float>(step.turnDegrees);
          m.status = step.flip                               ? kShape
                     : step.move > limits.move               ? kMove
                     : step.turnDegrees > limits.turnDegrees ? kTurn
                                                             : 0;
          const bool still = step.move < kStillMove && step.turnDegrees < kStillTurnDegrees &&
                             std::fabs(m.from.s[0] - m.to.s[0]) < kStillScale &&
                             std::fabs(m.from.s[1] - m.to.s[1]) < kStillScale &&
                             std::fabs(m.from.s[2] - m.to.s[2]) < kStillScale;
          if (m.status == 0 && still) {
            m.status = kStill;
          }
          if (m.status == 0) {
            m.turn = blend::prepareSlerp(m.from.q, m.to.q);
            if (normal) {
              double n1[3][3];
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
      if (m.status == kStill) {
        continue;
      }
      if (m.status != 0) {
        reject(state, static_cast<Reject>(m.status), block, m.move, m.turnDegrees);
        break;
      }
      g_slots.push_back({index, static_cast<uint8_t>(slot)});
      plan.posFirst = std::min<uint8_t>(plan.posFirst, static_cast<uint8_t>(slot));
      plan.posLast = std::max<uint8_t>(plan.posLast == 255 ? 0 : plan.posLast, static_cast<uint8_t>(slot));
      if (normal) {
        plan.nrmFirst = std::min<uint8_t>(plan.nrmFirst, static_cast<uint8_t>(slot));
        plan.nrmLast = std::max<uint8_t>(plan.nrmLast == 255 ? 0 : plan.nrmLast, static_cast<uint8_t>(slot));
      }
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

  // Drop the blocks of rejected objects.
  size_t kept = 0;
  std::vector<SlotRef> slots;
  slots.reserve(g_slots.size());
  for (size_t b = 0; b < g_blocks.size(); ++b) {
    const Candidate& candidate = g_candidates[b];
    ObjectState& state = g_objects[candidate.object];
    if (state.reject != 0) {
      continue;
    }
    BlockPlan block = g_blocks[b];
    const uint32_t first = static_cast<uint32_t>(slots.size());
    slots.insert(slots.end(), g_slots.begin() + block.firstSlot, g_slots.begin() + block.firstSlot + block.slotCount);
    block.firstSlot = first;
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
        g_counts.carriedHold += hold;
        g_counts.carriedNone += none;
      }
    }
    g_blocks[kept++] = block;
  }
  g_blocks.resize(kept);
  g_slots.swap(slots);
  g_counts.blocks = static_cast<uint32_t>(g_blocks.size());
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
  // What redraws write starts as the frame's own: slots between the moving ones, and the normals' padding, keep their
  // bytes. Only the ranges written are kept.
  g_shown.resize(g_blocks.size());
  for (size_t b = 0; b < g_blocks.size(); ++b) {
    const BlockPlan& block = g_blocks[b];
    AuroraBlockUniforms& shown = g_shown[b];
    std::memcpy(shown.pos[block.posFirst], block.own->pos[block.posFirst],
                (block.posLast - block.posFirst + 1) * sizeof(shown.pos[0]));
    if (block.nrmFirst <= block.nrmLast) {
      std::memcpy(shown.nrm[block.nrmFirst], block.own->nrm[block.nrmFirst],
                  (block.nrmLast - block.nrmFirst + 1) * sizeof(shown.nrm[0]));
    }
    g_blocks[b].own = nullptr;
  }
}

bool objectBlendPending(unsigned frame) { return g_on && frame == g_planFrame && !g_blocks.empty(); }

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
  g_writtenBlocks += g_blocks.size();
  if (alpha < 1.0) {
    // Each move once; the ones of rejected objects too, which is cheaper than finding them.
    for (Motion& m : g_motions) {
      if (m.status != 0) {
        continue;
      }
      Parts parts;
      for (int i = 0; i < 3; ++i) {
        parts.t[i] = m.from.t[i] + (m.to.t[i] - m.from.t[i]) * alpha;
        parts.s[i] = m.from.s[i] + (m.to.s[i] - m.from.s[i]) * alpha;
      }
      parts.q = blend::slerpAt(m.turn, alpha);
      blend::composeWithNormal(parts, m.basis, m.pos, m.nrm);
      if (g_verify) {
        check(m, m.pos, m.nrm, alpha);
      }
    }
  }
  constexpr uint32_t kMatrix = sizeof(float[3][4]);
  constexpr uint32_t kNormals = offsetof(AuroraBlockUniforms, nrm);
  const bool own = alpha >= 1.0;
  for (size_t b = 0; b < g_blocks.size(); ++b) {
    const BlockPlan& block = g_blocks[b];
    AuroraBlockUniforms& shown = g_shown[b];
    for (uint32_t i = 0; i < block.slotCount; ++i) {
      // At alpha 1 the frame's own floats, as they were: the picture is the game's.
      const SlotRef& ref = g_slots[block.firstSlot + i];
      const Motion& m = g_motions[ref.motion];
      const MotionKey& key = g_motionKeys[ref.motion];
      std::memcpy(shown.pos[ref.slot], own ? key.x1 : m.pos, kMatrix);
      if (m.normal) {
        // The normal's padding column stays as the frame had it.
        for (int r = 0; r < 3; ++r) {
          std::memcpy(shown.nrm[ref.slot][r], own ? key.n1[r] : m.nrm[r], sizeof(float[3]));
        }
      }
    }
    // Only the slots that move: their position matrices, and their normal matrices.
    aurora_replay_write(block.posOffset + block.posFirst * kMatrix, shown.pos[block.posFirst],
                        (block.posLast - block.posFirst + 1) * kMatrix);
    if (block.nrmFirst <= block.nrmLast) {
      aurora_replay_write(block.posOffset + kNormals + block.nrmFirst * kMatrix, shown.nrm[block.nrmFirst],
                          (block.nrmLast - block.nrmFirst + 1) * kMatrix);
    }
  }
  return static_cast<uint32_t>(g_blocks.size());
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
