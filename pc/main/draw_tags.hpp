// Which object each draw is (pc/draw_tag.h), and the statistics of matching
// them between frames (Aurora's block table), with --smooth-motion.
#pragma once

#include <cstdint>
#include <string>

namespace pc {

// What the game's hooks saw in one frame, carried with it to the render worker.
struct DrawTagCounts {
  uint16_t records = 0;  // packets noted by Render sites
  uint16_t links = 0;    // packets looked up by Link sites
  uint16_t misses = 0;   // of which not found
  uint16_t skinned = 0;  // skinned objects drawn
  uint16_t shared = 0;   // matrix cache entries more than one skinned object's packets read
  uint16_t cached = 0;   // skinned objects that took a matrix cache entry (CAnimSkinned::Draw)
  uint16_t evicted = 0;  // entries taken from an object drawn earlier in the frame
};

// Turns the hooks and Aurora's block table on. log: write each frame's block statistics there, and at exit
// their distributions (empty: none). latency: print a summary every 5 seconds.
void initDrawTags(const std::string& log, bool latency);
// An in-place restart (inplace_restart.hpp), the game stopped: the game thread's tables (packets, draws and matrix
// caches by their game addresses, which the new boot uses again) and the counts for the next frame are emptied, as in
// a new process. The render worker's statistics and --block-log go on: frames of the two boots are never measured
// against each other (FrameInfo::boot).
void rebootDrawTags();

// Game thread, as the frame is handed to Aurora: this frame's counts, which start again from zero.
DrawTagCounts takeDrawTagCounts();

// At exit, after game frame lastFrame: writes the distributions to the log.
void finishDrawTags(unsigned lastFrame);

}  // namespace pc
