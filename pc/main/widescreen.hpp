// The picture's shape (aspect = original | fill): see pc/sdk/include/pc/widescreen.h.
#pragma once

#include <unordered_map>

namespace pc {

// fill: the picture takes the window's shape and Aurora keeps the game's shape inside it (Hor+, Vert+ on narrower
// windows); else the game's shape with black bars.
void setAspect(bool fill);

// With aspect = fill: the HUD at the screen's edges (the default), or where it was in the game's shape.
void setHudEdges(bool edges);

// An in-place restart (inplace_restart.hpp): forgets the render list's anchored entries (keyed by game addresses the
// new boot uses again) and the queued anchor, as a new process has them. Aspect and HUD edges are settings: they stay.
void rebootWidescreen();

// The anchors noted for this frame's render-list entries, to put back after a pass that is rolled back.
std::unordered_map<const void*, int> wideTags();
void setWideTags(const std::unordered_map<const void*, int>& tags);

}  // namespace pc
