// Moving vertices between game updates, with --smooth-motion.
//
// Objects move between updates by their matrices (object_blend.cpp). Particles, tracers and morphing faces move by
// their vertices instead: the game works their positions out on the CPU every update and writes them into the draw.
// Aurora's block table records every tagged draw whose positions are in its vertices (AuroraVertexDraw), with its
// vertices; here each one's positions an update before are found, and redraws move every vertex from there to where
// the update put it, on the GPU (aurora_replay_vertex_lerp). What has no place an update before appears where it is.
//
// - Particles (PC_DRAW_PARTICLES). A particle system draws all its particles anew each update from its emitter's
//   clock: a particle's place is a formula of its age and random numbers drawn in the same order every time
//   (particlesystem.cpp's RenderSystem). So the game's draw also works out each particle's corners at the time of the
//   update before, with the same numbers, and hands them over after each generation's draw (AuroraSetVertexFrom, keyed
//   by the generation). A generation emitted since then has none and appears where it is. Particles live in their
//   emitter's space; the emitter's matrix is blended as an object's. A system from the pool used again is a new
//   object: its tag has its start time in it.
// - Tracers (PC_DRAW_TRACER). A bullet's tracer is a quad from the segment its bullet drew this update, in the world.
//   It is matched with the same bullet's tracer in the frame before (its tag: the bullet's node), and its corners move
//   from there. Bullets come from a pool, so a tag can be a new bullet in the old one's place: the two are taken for
//   the same bullet only if the new segment runs along the old one's line, the same way, ahead of it and not too far
//   (kTracer*). Otherwise, or in its first update, the tracer appears where it is.
// - Faces (PC_DRAW_SKINNED with 16-bit positions): a talking head close to the camera is drawn from a display list
//   the CPU blends from morph targets every update (dmmorph.cpp). Matched with the frame before's draw of the same
//   part (tag and order), the same vertices but for their positions and normals, its positions and normals move. A face
//   that changed more than kFaceLimit, or starts or stops morphing, is shown as it is.
//
// Nothing moves in a frame the object plan doesn't blend (a cut, a camera jump, a skipped update).

#include "vertex_blend.hpp"

#include "smooth_view.hpp"

#include <dolphin/gx/GXAurora.h>
#include <pc/draw_tag.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

extern "C" BOOL pcVertexFromOn = FALSE;

namespace pc {
namespace {

constexpr uint8_t kCompS16 = 3;  // GXCompType
constexpr uint8_t kCompF32 = 4;

// Tracers: the new segment's direction within about 8 degrees of the old one's, its start no further from the old
// line than a twentieth of the segment (plus a little), and ahead of the old start by at most this many segments.
constexpr double kTracerCos = 0.99;
constexpr double kTracerSide = 0.05;
constexpr double kTracerAhead = 8.0;
// Faces: no vertex moves further than this in one update (model units).
constexpr double kFaceLimit = 0.5;

struct Element {
  uint64_t key;
  double from[3], to[3];
  bool blended;
};

// Render worker.
bool g_on = false;
bool g_measure = false;
unsigned g_planFrame = 0;
std::vector<AuroraVertexLerp> g_lerps;
std::vector<float> g_data;
uint64_t g_id = 0;
VertexBlendCounts g_counts;
VertexBlendTimes g_times;
uint64_t g_timeVertices = 0;
// A frame's tracers and faces, by tag and their order among the draws with that tag.
struct Keyed {
  uint64_t tag;
  uint32_t order;
  uint32_t index;
};
std::vector<Keyed> g_keysNow, g_keysBefore;
unsigned g_keyedFrame = 0;  // the frame g_keysNow is of
unsigned g_keyedBoot = 0;   // and the boot it is of (FrameInfo::boot)
std::vector<uint32_t> g_orderOf, g_matchOf;  // this frame's draws: order among their tag's, the frame before's match
// The judder check: the frame before's elements by key, and this frame's.
std::unordered_map<uint64_t, Element> g_lastElements;
std::vector<Element> g_elements[kVertexKinds];

uint64_t mix(uint64_t x) {
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}

uint64_t keyOf(uint64_t tag, uint64_t a, uint64_t b) { return mix(tag ^ mix(a * 0x9E3779B97F4A7C15ull + b)); }

int kindOf(const AuroraVertexDraw& draw);

// The frame's tracers and faces, sorted by tag and order.
void keyDraws(const AuroraBlockFrame& frame, std::vector<Keyed>& out) {
  out.clear();
  for (uint32_t i = 0; i < frame.vertexDrawCount; ++i) {
    const int kind = kindOf(frame.vertexDraws[i]);
    if (kind == kVertexTracer || kind == kVertexFace) {
      out.push_back({frame.vertexDraws[i].tag, 0, i});
    }
  }
  std::sort(out.begin(), out.end(),
            [](const Keyed& a, const Keyed& b) { return a.tag != b.tag ? a.tag < b.tag : a.index < b.index; });
  for (size_t i = 1; i < out.size(); ++i) {
    if (out[i].tag == out[i - 1].tag) {
      out[i].order = out[i - 1].order + 1;
    }
  }
}

float readF32(const uint8_t* p) {
  const uint32_t u = static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 |
                     static_cast<uint32_t>(p[2]) << 8 | p[3];
  float f;
  std::memcpy(&f, &u, sizeof(f));
  return f;
}

int16_t readS16(const uint8_t* p) { return static_cast<int16_t>(static_cast<uint16_t>(p[0] << 8 | p[1])); }

int kindOf(const AuroraVertexDraw& draw) {
  switch (draw.tag >> 56) {
  case PC_DRAW_PARTICLES:
    return draw.posType == kCompF32 && draw.posCount == 3 ? kVertexParticles : -1;
  case PC_DRAW_TRACER:
    return draw.posType == kCompF32 && draw.posCount == 3 && draw.vtxCount == 4 ? kVertexTracer : -1;
  case PC_DRAW_SKINNED:
    return draw.posType == kCompS16 && draw.posCount == 3 ? kVertexFace : -1;
  default:
    return -1;
  }
}

// A draw's float positions, 3 a vertex.
void positionsF32(const AuroraBlockFrame& frame, const AuroraVertexDraw& draw, std::vector<float>& out) {
  out.resize(static_cast<size_t>(draw.vtxCount) * 3);
  const uint8_t* v = frame.vertexBytes + draw.bytes + draw.posOffset;
  for (uint32_t i = 0; i < draw.vtxCount; ++i, v += draw.stride) {
    for (int c = 0; c < 3; ++c) {
      out[i * 3 + c] = readF32(v + 4 * c);
    }
  }
}

// A draw's 16-bit values at `offset` in each vertex, 3 a vertex.
void valuesS16(const AuroraBlockFrame& frame, const AuroraVertexDraw& draw, uint32_t offset, float* out) {
  const uint8_t* v = frame.vertexBytes + draw.bytes + offset;
  for (uint32_t i = 0; i < draw.vtxCount; ++i, v += draw.stride) {
    for (int c = 0; c < 3; ++c) {
      out[i * 3 + c] = readS16(v + 2 * c);
    }
  }
}

double distance3(const float* a, const float* b) {
  const double d[3] = {static_cast<double>(a[0]) - b[0], static_cast<double>(a[1]) - b[1],
                       static_cast<double>(a[2]) - b[2]};
  return std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
}

// A lerp of 3 values a vertex for the draw's vertices from `offset` in each, with room in g_data for its from values
// (where to is read from the vertices on the GPU): returns where they start.
float* addLerp(const AuroraVertexDraw& draw, uint32_t offset, uint8_t type) {
  const uint32_t src = static_cast<uint32_t>(g_data.size());
  g_lerps.push_back({draw.offset + offset, src, draw.vtxCount, draw.stride, 3, type});
  g_data.resize(g_data.size() + static_cast<size_t>(draw.vtxCount) * 3);
  return g_data.data() + src;
}

// --- the judder check ---
struct JudderTotals {
  // Judder (largest step over the mean) in bins of 0.05 from 1, the last for 4 and over: blended, and as it would be
  // unblended.
  static constexpr int kBins = 61;
  uint64_t blended[kBins]{}, unblended[kBins]{};
  uint64_t count = 0;
  double sumBlended = 0.0, sumUnblended = 0.0;
  // The step as the next frame is first shown, over the mean of the steps within the frame, where they move.
  uint64_t seams = 0;
  double seamSum = 0.0;
  uint64_t seamOver2 = 0;  // seams more than twice the steps within
  uint64_t elements = 0, matched = 0;
  // Tracers: how their segments lined up (before the checks): side offset and how far ahead, in segments.
  std::vector<float> tracerSide, tracerAhead, tracerCos;
  std::vector<float> moves;  // per update, how far elements moved (units of their space), a sample
  double blendedMoveMax = 0.0;  // the furthest a blended element's vertices moved in one update: how far a redraw
                                // can stretch it
};
JudderTotals g_judder[kVertexKinds];
constexpr const char* kKindNames[kVertexKinds] = {"particles", "tracers", "faces"};

int judderBin(double ratio) { return std::clamp(static_cast<int>(std::floor((ratio - 1.0) / 0.05 + 0.5)), 0, 60); }

void addElement(int kind, uint64_t key, const double from[3], const double to[3], bool blended) {
  if (!g_measure) {
    return;
  }
  Element e{key, {from[0], from[1], from[2]}, {to[0], to[1], to[2]}, blended};
  g_elements[kind].push_back(e);
}

// Each element of this frame against its place in the frame before's redraws.
void measureJudder() {
  const double alphas[4] = {0.0, 0.25, 0.5, 0.75};
  for (int kind = 0; kind < kVertexKinds; ++kind) {
    JudderTotals& t = g_judder[kind];
    for (const Element& now : g_elements[kind]) {
      ++t.elements;
      if (now.blended) {
        const double d[3] = {now.to[0] - now.from[0], now.to[1] - now.from[1], now.to[2] - now.from[2]};
        t.blendedMoveMax = std::max(t.blendedMoveMax, std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]));
      }
      const auto found = g_lastElements.find(now.key);
      if (found == g_lastElements.end()) {
        continue;
      }
      ++t.matched;
      const Element& was = found->second;
      double p[5][3], q[5][3];  // blended and unblended
      for (int k = 0; k < 4; ++k) {
        for (int c = 0; c < 3; ++c) {
          p[k][c] = was.from[c] + (was.to[c] - was.from[c]) * alphas[k];
          q[k][c] = was.to[c];
        }
      }
      for (int c = 0; c < 3; ++c) {
        p[4][c] = now.from[c];
        q[4][c] = now.to[c];
      }
      double steps[4], unsteps[4], sum = 0.0, unsum = 0.0, top = 0.0, untop = 0.0;
      for (int k = 0; k < 4; ++k) {
        const double d[3] = {p[k + 1][0] - p[k][0], p[k + 1][1] - p[k][1], p[k + 1][2] - p[k][2]};
        const double u[3] = {q[k + 1][0] - q[k][0], q[k + 1][1] - q[k][1], q[k + 1][2] - q[k][2]};
        steps[k] = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        unsteps[k] = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
        sum += steps[k];
        unsum += unsteps[k];
        top = std::max(top, steps[k]);
        untop = std::max(untop, unsteps[k]);
      }
      if (unsum < 1e-4 && sum < 1e-4) {
        continue;  // still
      }
      if (t.moves.size() < 200000) {
        t.moves.push_back(static_cast<float>(unsum));
      }
      const double ratio = sum > 0.0 ? top / (sum / 4.0) : 1.0;
      const double unratio = unsum > 0.0 ? untop / (unsum / 4.0) : 1.0;
      ++t.count;
      t.sumBlended += ratio;
      t.sumUnblended += unratio;
      ++t.blended[judderBin(ratio)];
      ++t.unblended[judderBin(unratio)];
      const double within = (steps[0] + steps[1] + steps[2]) / 3.0;
      if (within > 1e-6) {
        ++t.seams;
        t.seamSum += steps[3] / within;
        t.seamOver2 += steps[3] > 2.0 * within;
      }
    }
  }
  g_lastElements.clear();
  for (auto& elements : g_elements) {
    for (const Element& e : elements) {
      g_lastElements.emplace(e.key, e);
    }
    elements.clear();
  }
}

double binQuantile(const uint64_t* bins, uint64_t count, double q) {
  if (count == 0) {
    return 0.0;
  }
  const auto target = static_cast<uint64_t>(std::ceil(q * static_cast<double>(count)));
  uint64_t seen = 0;
  for (int i = 0; i < JudderTotals::kBins; ++i) {
    seen += bins[i];
    if (seen >= target) {
      return 1.0 + 0.05 * i;
    }
  }
  return 4.0;
}

float quantile(std::vector<float> values, double q) {
  if (values.empty()) {
    return 0.0f;
  }
  const size_t i = std::min(values.size() - 1, static_cast<size_t>(q * static_cast<double>(values.size())));
  std::nth_element(values.begin(), values.begin() + static_cast<ptrdiff_t>(i), values.end());
  return values[i];
}

int64_t nowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// Game thread: the particle corners of the draw being made.
std::vector<float> g_fromQuads;
float g_particleStep = 0.0f;

// Game thread, --block-log: the lights the world was lit by, this frame and the one before, and how they changed.
struct LightSeen {
  float pos[3];
  float color[4];
};
std::unordered_map<const void*, LightSeen> g_lightsNow, g_lightsBefore;
struct LightTotals {
  uint64_t frames = 0, seen = 0, followed = 0, fresh = 0, moved = 0, recoloured = 0;
  std::vector<float> moves, colourSteps;  // of those that changed
} g_lights;

}  // namespace

void initVertexBlend(bool measure) {
  g_on = true;
  g_measure = measure;
  aurora_keep_vertex_from_bytes(measure);  // the particles' corners now, for the judder check
  aurora_record_vertex_draws(1u << PC_DRAW_PARTICLES | 1u << PC_DRAW_TRACER | 1u << PC_DRAW_SKINNED);
  pcVertexFromOn = TRUE;
}

void rebootVertexBlend() {
  g_fromQuads.clear();
  g_particleStep = 0.0f;
  g_lightsNow.clear();
  g_lightsBefore.clear();
}

const VertexBlendCounts& lastVertexBlendCounts() { return g_counts; }

bool vertexBlendPending(unsigned frame) { return g_on && frame == g_planFrame && !g_lerps.empty(); }

void planVertexBlend(const AuroraBlockFrame* frame, const AuroraBlockFrame* prev, unsigned cut) {
  if (!g_on) {
    return;
  }
  const int64_t start = nowNs();
  g_lerps.clear();
  g_data.clear();
  ++g_id;
  g_counts = {};
  g_planFrame = 0;
  FrameInfo info;
  if (!frameInfo(frame->user, info)) {
    return;
  }
  g_planFrame = info.frame;
  if (info.boot != g_keyedBoot) {
    // The first frame after an in-place restart: nothing of the old boot's frames is matched or measured against.
    g_keysNow.clear();
    g_keysBefore.clear();
    g_keyedFrame = 0;
    g_lastElements.clear();
    g_keyedBoot = info.boot;
  }
  const bool blend = cut == 0 && prev != nullptr;
  // This frame's tracers and faces matched to the frame before's by (tag, order): both sorted, merged. The frame
  // before's are the last plan's if it planned that frame.
  FrameInfo before;
  const bool reuse = blend && g_keyedFrame != 0 && frameInfo(prev->user, before) && before.frame == g_keyedFrame;
  std::swap(g_keysNow, g_keysBefore);
  if (blend && !reuse) {
    keyDraws(*prev, g_keysBefore);
  } else if (!blend) {
    g_keysBefore.clear();
  }
  keyDraws(*frame, g_keysNow);
  g_keyedFrame = info.frame;
  g_orderOf.assign(frame->vertexDrawCount, 0);
  g_matchOf.assign(frame->vertexDrawCount, UINT32_MAX);
  for (size_t i = 0, j = 0; i < g_keysNow.size(); ++i) {
    const Keyed& now = g_keysNow[i];
    g_orderOf[now.index] = now.order;
    while (j < g_keysBefore.size() && (g_keysBefore[j].tag < now.tag ||
                                       (g_keysBefore[j].tag == now.tag && g_keysBefore[j].order < now.order))) {
      ++j;
    }
    if (j < g_keysBefore.size() && g_keysBefore[j].tag == now.tag && g_keysBefore[j].order == now.order) {
      g_matchOf[now.index] = g_keysBefore[j].index;
    }
  }
  static std::vector<float> to, from;
  uint64_t vertices = 0;
  for (uint32_t i = 0; i < frame->vertexDrawCount; ++i) {
    const AuroraVertexDraw& draw = frame->vertexDraws[i];
    const int kind = kindOf(draw);
    if (kind < 0) {
      continue;
    }
    ++g_counts.draws[kind];
    if (kind == kVertexParticles) {
      const float* given = draw.from >= 0 ? frame->vertexFrom + 3 * static_cast<size_t>(draw.from) : nullptr;
      // Where the game says the corners were is worked out as the corners are, so it isn't checked: the place before
      // and the place now are the same particle's by construction. Nor are the corners now read: the GPU reads them.
      const bool ok = given != nullptr && blend;
      g_counts.fresh[kind] += given == nullptr;
      if (ok) {
        g_lerps.push_back({draw.offset + draw.posOffset, static_cast<uint32_t>(g_data.size()), draw.vtxCount,
                           draw.stride, 3, AURORA_LERP_F32});
        g_data.insert(g_data.end(), given, given + 3 * static_cast<size_t>(draw.vtxCount));
        ++g_counts.blended[kind];
        g_counts.vertices[kind] += draw.vtxCount;
        vertices += draw.vtxCount;
      }
      if (g_measure && given != nullptr && draw.bytes != UINT32_MAX) {
        positionsF32(*frame, draw, to);
        // Each particle, by its quad's centre.
        for (uint32_t q = 0; q + 4 <= draw.vtxCount; q += 4) {
          double f[3]{}, t[3]{};
          for (uint32_t v = q; v < q + 4; ++v) {
            for (int c = 0; c < 3; ++c) {
              f[c] += 0.25 * given[3 * v + c];
              t[c] += 0.25 * to[3 * v + c];
            }
          }
          addElement(kind, keyOf(draw.tag, draw.fromKey, q), ok ? f : t, t, ok);
        }
      }
      continue;
    }
    const uint32_t order = g_orderOf[i];
    const AuroraVertexDraw* old = g_matchOf[i] != UINT32_MAX ? &prev->vertexDraws[g_matchOf[i]] : nullptr;
    if (kind == kVertexTracer) {
      positionsF32(*frame, draw, to);
      bool ok = old != nullptr && kindOf(*old) == kVertexTracer;
      if (ok) {
        positionsF32(*prev, *old, from);
        // Each segment by its middle line: start (corners 0, 1) to end (2, 3).
        double s0[3], e0[3], s1[3], e1[3];
        for (int c = 0; c < 3; ++c) {
          s0[c] = 0.5 * (from[c] + from[3 + c]);
          e0[c] = 0.5 * (from[6 + c] + from[9 + c]);
          s1[c] = 0.5 * (to[c] + to[3 + c]);
          e1[c] = 0.5 * (to[6 + c] + to[9 + c]);
        }
        const double d0[3] = {e0[0] - s0[0], e0[1] - s0[1], e0[2] - s0[2]};
        const double d1[3] = {e1[0] - s1[0], e1[1] - s1[1], e1[2] - s1[2]};
        const double l0 = std::sqrt(d0[0] * d0[0] + d0[1] * d0[1] + d0[2] * d0[2]);
        const double l1 = std::sqrt(d1[0] * d1[0] + d1[1] * d1[1] + d1[2] * d1[2]);
        if (l0 > 1e-6 && l1 > 1e-6) {
          const double cosine = (d0[0] * d1[0] + d0[1] * d1[1] + d0[2] * d1[2]) / (l0 * l1);
          const double m[3] = {s1[0] - s0[0], s1[1] - s0[1], s1[2] - s0[2]};
          const double ahead = (m[0] * d0[0] + m[1] * d0[1] + m[2] * d0[2]) / l0;
          const double side[3] = {m[0] - ahead * d0[0] / l0, m[1] - ahead * d0[1] / l0, m[2] - ahead * d0[2] / l0};
          const double off = std::sqrt(side[0] * side[0] + side[1] * side[1] + side[2] * side[2]);
          ok = cosine > kTracerCos && off <= kTracerSide * l0 + 0.01 && ahead >= -0.01 * l0 &&
               ahead <= kTracerAhead * l0;
          if (g_measure && g_judder[kind].tracerSide.size() < 100000) {
            g_judder[kind].tracerCos.push_back(static_cast<float>(cosine));
            g_judder[kind].tracerSide.push_back(static_cast<float>(off / l0));
            g_judder[kind].tracerAhead.push_back(static_cast<float>(ahead / l0));
          }
        } else {
          ok = false;
        }
        g_counts.rejected[kind] += !ok;
      } else {
        ++g_counts.fresh[kind];
      }
      if (ok) {
        float* out = addLerp(draw, draw.posOffset, AURORA_LERP_F32);
        std::memcpy(out, from.data(), sizeof(float) * 12);
        ++g_counts.blended[kind];
        g_counts.vertices[kind] += 4;
        vertices += 4;
      }
      if (g_measure) {
        double f[3]{}, t[3]{};
        for (int v = 0; v < 4; ++v) {
          for (int c = 0; c < 3; ++c) {
            f[c] += 0.25 * (ok ? from[3 * v + c] : to[3 * v + c]);
            t[c] += 0.25 * to[3 * v + c];
          }
        }
        addElement(kind, keyOf(draw.tag, order, 1), f, t, ok);
      }
      continue;
    }
    // A face.
    const bool normals = draw.nrmOffset != 0xFF && draw.nrmType == kCompS16;
    bool ok = old != nullptr && kindOf(*old) == kVertexFace && old->vtxCount == draw.vtxCount &&
              old->stride == draw.stride && old->posOffset == draw.posOffset && old->posFrac == draw.posFrac &&
              old->nrmOffset == draw.nrmOffset && old->nrmType == draw.nrmType && old->prim == draw.prim;
    if (old == nullptr) {
      ++g_counts.fresh[kind];
    } else if (ok) {
      const uint8_t* a = frame->vertexBytes + draw.bytes;
      const uint8_t* b = prev->vertexBytes + old->bytes;
      if (std::memcmp(a, b, static_cast<size_t>(draw.vtxCount) * draw.stride) == 0) {
        continue;  // most faces, most of the time: nothing moved
      }
      // The same vertices but for their positions and normals: the byte ranges around them.
      uint32_t ranges[3][2];
      int rangeCount = 0;
      uint32_t at = 0;
      const uint32_t nrm = normals ? draw.nrmOffset : draw.stride;
      const uint32_t skips[2][2] = {{draw.posOffset, draw.posOffset + 6u}, {nrm, normals ? nrm + 6u : nrm}};
      const bool posFirst = skips[0][0] <= skips[1][0];
      for (int k = 0; k < 2; ++k) {
        const uint32_t* skip = skips[posFirst ? k : 1 - k];
        if (skip[0] > at) {
          ranges[rangeCount][0] = at;
          ranges[rangeCount++][1] = skip[0] - at;
        }
        at = std::max(at, skip[1]);
      }
      if (at < draw.stride) {
        ranges[rangeCount][0] = at;
        ranges[rangeCount++][1] = draw.stride - at;
      }
      for (uint32_t v = 0; v < draw.vtxCount && ok; ++v, a += draw.stride, b += draw.stride) {
        for (int r = 0; r < rangeCount && ok; ++r) {
          ok = std::memcmp(a + ranges[r][0], b + ranges[r][0], ranges[r][1]) == 0;
        }
      }
    }
    std::vector<float>& posNow = to;
    std::vector<float>& posWas = from;
    if (ok) {
      posNow.resize(static_cast<size_t>(draw.vtxCount) * 3);
      posWas.resize(posNow.size());
      valuesS16(*frame, draw, draw.posOffset, posNow.data());
      valuesS16(*prev, *old, old->posOffset, posWas.data());
      const double unit = std::ldexp(1.0, -draw.posFrac);
      double most = 0.0;
      for (uint32_t v = 0; v < draw.vtxCount; ++v) {
        most = std::max(most, distance3(posNow.data() + 3 * v, posWas.data() + 3 * v) * unit);
      }
      ok = most <= kFaceLimit;
      if (ok && most > 0.0) {
        float* out = addLerp(draw, draw.posOffset, AURORA_LERP_S16);
        std::memcpy(out, posWas.data(), sizeof(float) * posWas.size());
        if (normals) {
          valuesS16(*prev, *old, old->nrmOffset, addLerp(draw, draw.nrmOffset, AURORA_LERP_S16));
        }
        ++g_counts.blended[kind];
        g_counts.vertices[kind] += draw.vtxCount;
        vertices += draw.vtxCount;
      }
      if (g_measure) {
        // Every vertex that moved.
        for (uint32_t v = 0; v < draw.vtxCount; ++v) {
          if (distance3(posNow.data() + 3 * v, posWas.data() + 3 * v) == 0.0) {
            continue;
          }
          const double f[3] = {posWas[3 * v] * unit, posWas[3 * v + 1] * unit, posWas[3 * v + 2] * unit};
          const double t[3] = {posNow[3 * v] * unit, posNow[3 * v + 1] * unit, posNow[3 * v + 2] * unit};
          addElement(kind, keyOf(draw.tag, order, 2 + v), ok ? f : t, t, ok);
        }
      }
    }
    if (old != nullptr && !ok) {
      ++g_counts.rejected[kind];
    }
  }
  if (g_measure) {
    measureJudder();
  }
  const double us = static_cast<double>(nowNs() - start) / 1e3;
  g_times.planUs += us;
  g_times.planMaxUs = std::max(g_times.planMaxUs, us);
  ++g_times.plans;
  g_timeVertices += vertices;
}

void writeVertexBlend(unsigned frame, double alpha) {
  if (!vertexBlendPending(frame)) {
    return;
  }
  aurora_replay_vertex_lerp(g_lerps.data(), static_cast<uint32_t>(g_lerps.size()), g_id, g_data.data(),
                            static_cast<uint32_t>(g_data.size()), static_cast<float>(std::clamp(alpha, 0.0, 1.0)));
}

VertexBlendTimes takeVertexBlendTimes() {
  VertexBlendTimes t = g_times;
  if (t.plans != 0) {
    t.planUs /= static_cast<double>(t.plans);
    t.verticesPerPlan = static_cast<double>(g_timeVertices) / static_cast<double>(t.plans);
  }
  g_times = {};
  g_timeVertices = 0;
  return t;
}

void printVertexJudder(std::FILE* out, const char* prefix) {
  if (!g_measure) {
    return;
  }
  for (int kind = 0; kind < kVertexKinds; ++kind) {
    const JudderTotals& t = g_judder[kind];
    if (t.elements == 0) {
      continue;
    }
    const double n = std::max<double>(static_cast<double>(t.count), 1.0);
    std::fprintf(out,
                 "%sjudder %-9s: %llu elements, %llu followed from the frame before, %llu moving; largest of 4 steps "
                 "an update over their mean (1 even, 4 all at once): blended mean %.2f, median %.2f, 90%% %.2f, 99%% "
                 "%.2f; unblended mean %.2f, median %.2f; seam step over the steps within: mean %.2f, %llu of %llu "
                 "over 2; move per update median %.3g, 99%% %.3g, blended max %.3g\n",
                 prefix, kKindNames[kind], static_cast<unsigned long long>(t.elements),
                 static_cast<unsigned long long>(t.matched), static_cast<unsigned long long>(t.count),
                 t.sumBlended / n, binQuantile(t.blended, t.count, 0.5), binQuantile(t.blended, t.count, 0.9),
                 binQuantile(t.blended, t.count, 0.99), t.sumUnblended / n, binQuantile(t.unblended, t.count, 0.5),
                 t.seams != 0 ? t.seamSum / static_cast<double>(t.seams) : 0.0,
                 static_cast<unsigned long long>(t.seamOver2), static_cast<unsigned long long>(t.seams),
                 quantile(t.moves, 0.5), quantile(t.moves, 0.99), t.blendedMoveMax);
    if (kind == kVertexTracer && !t.tracerCos.empty()) {
      std::fprintf(out,
                   "%s  tracers against the frame before's, %zu: direction cosine 1%% %.5f, median %.5f; side offset "
                   "(segments) median %.3g, 99%% %.3g, max %.3g; ahead (segments) 1%% %.3g, median %.3g, 99%% %.3g\n",
                   prefix, t.tracerCos.size(), quantile(t.tracerCos, 0.01), quantile(t.tracerCos, 0.5),
                   quantile(t.tracerSide, 0.5), quantile(t.tracerSide, 0.99), quantile(t.tracerSide, 1.0),
                   quantile(t.tracerAhead, 0.01), quantile(t.tracerAhead, 0.5), quantile(t.tracerAhead, 0.99));
    }
  }
}

void lightFrame() {
  if (!g_measure) {
    return;
  }
  if (!g_lightsNow.empty() || !g_lightsBefore.empty()) {
    ++g_lights.frames;
  }
  for (const auto& [light, now] : g_lightsNow) {
    ++g_lights.seen;
    const auto found = g_lightsBefore.find(light);
    if (found == g_lightsBefore.end()) {
      ++g_lights.fresh;
      continue;
    }
    ++g_lights.followed;
    const double move = distance3(now.pos, found->second.pos);
    double colour = 0.0;
    for (int c = 0; c < 4; ++c) {
      colour = std::max(colour, std::fabs(static_cast<double>(now.color[c]) - found->second.color[c]));
    }
    if (move > 1e-4) {
      ++g_lights.moved;
      if (g_lights.moves.size() < 200000) {
        g_lights.moves.push_back(static_cast<float>(move));
      }
    }
    if (colour > 0.0) {
      ++g_lights.recoloured;
      if (g_lights.colourSteps.size() < 200000) {
        g_lights.colourSteps.push_back(static_cast<float>(colour));
      }
    }
  }
  std::swap(g_lightsNow, g_lightsBefore);
  g_lightsNow.clear();
}

void printLightSteps(std::FILE* out, const char* prefix) {
  if (!g_measure || g_lights.frames == 0) {
    return;
  }
  const LightTotals& t = g_lights;
  std::fprintf(out,
               "%slights lighting the world: %llu frames, %.1f a frame; %llu followed from the frame before, %llu new; "
               "%llu moved (per update median %.3g, 99%% %.3g, max %.3g), %llu changed colour (largest channel step "
               "of 255: median %.3g, 90%% %.3g, 99%% %.3g, max %.3g)\n",
               prefix, static_cast<unsigned long long>(t.frames),
               static_cast<double>(t.seen) / static_cast<double>(t.frames),
               static_cast<unsigned long long>(t.followed), static_cast<unsigned long long>(t.fresh),
               static_cast<unsigned long long>(t.moved), quantile(t.moves, 0.5), quantile(t.moves, 0.99),
               quantile(t.moves, 1.0), static_cast<unsigned long long>(t.recoloured), quantile(t.colourSteps, 0.5),
               quantile(t.colourSteps, 0.9), quantile(t.colourSteps, 0.99), quantile(t.colourSteps, 1.0));
}

void printVertexBlendLine(std::FILE* out, unsigned frame) {
  if (!g_on) {
    return;
  }
  const VertexBlendCounts& c = g_counts;
  std::fprintf(out, "#vertex,%u", frame);
  for (int kind = 0; kind < kVertexKinds; ++kind) {
    std::fprintf(out, ",%u,%u,%u,%u,%u", c.draws[kind], c.blended[kind], c.vertices[kind], c.fresh[kind],
                 c.rejected[kind]);
  }
  std::fprintf(out, "\n");
}

}  // namespace pc

// Game thread (pc/draw_tag.h).
extern "C" void pcParticleUpdate(float dt) { pc::g_particleStep = dt; }

extern "C" float pcParticleStep(float) { return pc::g_particleStep > 0.0f ? pc::g_particleStep : 0.0f; }

extern "C" void pcLightSeenImpl(const void* light, const float* position, const float* color) {
  if (!pc::g_measure) {
    return;
  }
  pc::LightSeen& seen = pc::g_lightsNow[light];
  std::memcpy(seen.pos, position, sizeof(seen.pos));
  std::memcpy(seen.color, color, sizeof(seen.color));
}

extern "C" void pcVertexFromQuad(const float* corners) {
  pc::g_fromQuads.insert(pc::g_fromQuads.end(), corners, corners + 12);
}

extern "C" void pcVertexFromFlush(u32 count, u32 key) {
  if (count != 0 && pc::g_fromQuads.size() == static_cast<size_t>(count) * 3) {
    AuroraSetVertexFrom(pc::g_fromQuads.data(), count, key);
  }
  pc::g_fromQuads.clear();
}
