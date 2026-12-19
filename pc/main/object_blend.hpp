// Moving objects between game updates (object_blend.cpp), with --smooth-motion.
#pragma once

#include <aurora/aurora.h>

#include <cstdint>
#include <cstdio>
#include <vector>

namespace pc {

// What blending did to one game frame, for --block-log and --latency.
struct BlendCounts {
  uint8_t cut = 0;          // BlendCut: why nothing in the frame was blended, 0 if it could be
  uint32_t candidates = 0;  // tagged blocks of props, soldiers and the weapon
  uint32_t blocks = 0;      // blocks blended: their objects moved
  uint32_t slots = 0;       // matrices blended
  uint32_t copies = 0;      // the copies that put them in place, a redraw (aurora_replay_copy)
  uint32_t still = 0;       // candidate blocks that didn't move
  uint32_t objects = 0;     // objects with a blended block
  uint32_t rematched = 0;   // objects matched as a whole, their tags having changed
  // Objects not blended, by the first reason found: moved or turned too far, a matrix that isn't rotation and scale,
  // a block without a match in the frame before, or a tag whose block count changed.
  uint32_t rejectMove = 0, rejectTurn = 0, rejectShape = 0, rejectNew = 0, rejectCount = 0;
  // Riding (see object_blend.cpp): moving objects' mean jump on screen when a new game frame is first shown, in
  // milliradians, if they are blended and the camera held (judderHold), and if neither is blended (judderNone). The
  // same over objects carried with the camera.
  uint32_t moving = 0, carried = 0;
  double judderHold = 0.0, judderNone = 0.0, carriedHold = 0.0, carriedNone = 0.0;
  double cameraStep = 0.0;  // how far the camera moved in the update
};

enum BlendCut : uint8_t {
  kBlendNoView = 1,     // the frame or the one before has no view, or isn't the one before
  kBlendCut = 2,        // a cut, a camera switch or a jump (smooth_view.cpp's cameraMove)
  kBlendAfterCut = 3,   // the first frame after one
  kBlendSkipped = 4,    // the update took more than one step (g_frameDel)
};

// Turns blending on: the block hook plans each frame's blend, the replay hooks apply it.
void initObjectBlend(bool verify);
bool objectBlendOn();

// Render worker, from the block hook: works out how to blend the frame's objects from the frame before's.
void planObjectBlend(const AuroraBlockFrame* frame, const AuroraBlockFrame* prev);
const BlendCounts& lastBlendCounts();
// The objects the last plan didn't blend, for --block-log: the object's bits of the tag, the reason (1 move, 2 turn,
// 3 shape, 4 new block or no match as a whole, 5 block count), the kind of the block that decided it and how far it moved and turned.
struct BlendReject {
  uint64_t tag;  // the block's
  uint32_t object;
  uint8_t reason;
  uint8_t kind;
  float move, turn;
};
const std::vector<BlendReject>& lastBlendRejects();

// Render worker, from a replay hook about to return true for game frame `frame`: writes its objects' matrices at
// alpha (aurora_replay_copy). Alpha 1 writes the frame's own bytes. Returns how many blocks were written: 0 if the
// frame has nothing to blend.
uint32_t writeObjectBlend(unsigned frame, double alpha);
// Whether the frame has objects to blend.
bool objectBlendPending(unsigned frame);

// --latency's riding check: the objects that move with the camera (its step less theirs under a quarter of it), each
// by its first blended matrix's eye-space translation as the last writeObjectBlend drew it.
struct CarriedSample {
  uint32_t object;  // the tag's object bits
  float pos[3];
};
const std::vector<CarriedSample>& carriedSamples();

// --latency: how long planning took per game frame and writing per redraw, on average and at most, in microseconds,
// since the last call; and how many blocks a redraw wrote on average.
struct BlendTimes {
  double planUs = 0.0, planMaxUs = 0.0, writeUs = 0.0, writeMaxUs = 0.0, blocksPerWrite = 0.0;
  uint64_t plans = 0, writes = 0;
};
BlendTimes takeBlendTimes();

// At exit: the --blend-test check that every blended matrix lies between its two updates.
void printBlendChecks(std::FILE* out);

}  // namespace pc
