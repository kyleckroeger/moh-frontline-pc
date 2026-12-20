// The picture's shape (aspect = original | fill): see pc/sdk/include/pc/widescreen.h.
#pragma once

#include <unordered_map>

namespace pc {

// fill: the picture takes the window's shape and Aurora keeps the game's shape inside it (Hor+, Vert+ on narrower
// windows); else the game's shape with black bars.
void setAspect(bool fill);

}  // namespace pc
