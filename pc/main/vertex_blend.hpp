// Moving vertices between game updates (vertex_blend.cpp), with --smooth-motion: particles, tracers and morphing
// faces, whose positions the CPU writes into their vertices every update.
#pragma once

#include <aurora/aurora.h>

#include <cstdint>
#include <cstdio>

namespace pc {

// What vertex blending did to one game frame, by kind: particles, tracers, faces.
enum VertexKind { kVertexParticles, kVertexTracer, kVertexFace, kVertexKinds };
struct VertexBlendCounts {
  uint32_t draws[kVertexKinds]{};     // tagged draws with their positions in their vertices
  uint32_t blended[kVertexKinds]{};   // of which moved between updates
  uint32_t vertices[kVertexKinds]{};  // vertices moved
  uint32_t fresh[kVertexKinds]{};     // shown where they are: new this update (no place before, no match)
  uint32_t rejected[kVertexKinds]{};  // matched, but not the same thing (a reused bullet, another shape) or too far
};

// Turns vertex blending on. measure: work out the judder numbers (judder below) every frame.
void initVertexBlend(bool measure);
// An in-place restart (inplace_restart.hpp), the game stopped: the game thread's particle corners, particle step and
// lights seen (by their game addresses) go back to none, as in a new process. The render worker's matching state is
// dropped by the render worker itself at the new boot's first frame (FrameInfo::boot); its ids keep counting, as
// Aurora knows them.
void rebootVertexBlend();

// Render worker, from the block hook after planObjectBlend: works out how to move the frame's vertices from the frame
// before's, or from the places the game gave them (AuroraSetVertexFrom). cut: the object plan's BlendCut; nothing is
// moved then.
void planVertexBlend(const AuroraBlockFrame* frame, const AuroraBlockFrame* prev, unsigned cut);
const VertexBlendCounts& lastVertexBlendCounts();
// Whether game frame `frame` has vertices to move.
bool vertexBlendPending(unsigned frame);
// Render worker, as a redraw of game frame `frame` at alpha is asked for (aurora_replay_vertex_lerp).
void writeVertexBlend(unsigned frame, double alpha);

// --latency: planning time per game frame, microseconds, on average and at most, since the last call.
struct VertexBlendTimes {
  double planUs = 0.0, planMaxUs = 0.0;
  uint64_t plans = 0;
  double verticesPerPlan = 0.0;
};
VertexBlendTimes takeVertexBlendTimes();

// The judder check (with measure): each element (a particle, a tracer, a vertex of a face) followed from one
// game frame to the next, as four redraws an update would show it (alpha 0, 1/4, 1/2, 3/4, then the next frame's
// alpha 0): its four steps on screen should be even. Judder is the largest step over the mean, 1 when even, 4 when
// all the motion is in one redraw, as without blending. Writes the distributions by kind.
void printVertexJudder(std::FILE* out, const char* prefix);
// --block-log's light check: game thread, as the scene starts drawing a frame (pcDrawBegin), compares the lights the
// world was lit by in the frame before with the one before that; at exit, how far they moved and changed colour.
void lightFrame();
void printLightSteps(std::FILE* out, const char* prefix);
// A line for the block log: this frame's counts.
void printVertexBlendLine(std::FILE* out, unsigned frame);

}  // namespace pc
