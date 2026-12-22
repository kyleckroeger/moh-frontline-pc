// Motion blur (Video, off by default): the 3D view blurred along the camera's motion, as a film camera's shutter
// would. Only the picture changes; the game never sees it. Aurora blurs the world before the weapon in hand and the
// HUD are drawn (aurora_set_motion_blur); this file tells it how far the camera moved since the last presentation and
// how long the shutter is open.
#pragma once

#include <string>

namespace pc {

// "off", "low" or "high" (anything else is off). Headless runs have no display to time presentations by: there each
// frame counts as a 60th of a second.
void setMotionBlur(const std::string& value, bool headless);

}  // namespace pc
