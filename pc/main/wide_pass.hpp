// The wide pass (pc/sdk/include/pc/widescreen.h, wide_pass.cpp): complete sides on a wider screen.
#pragma once

#include <string>

namespace pc {

// enabled: whenever aspect = fill widens the view, draw the whole of it (needs game memory write-watched).
void initWidePass(bool enabled);
// The same, from the settings overlay.
void setWidePass(bool enabled);
// An in-place restart (inplace_restart.hpp): no pass under way, the shadow of game memory taken whole again at the
// next pass, and the frame's statistics and noted anchors gone, as in a new process. Whether the pass is on (the
// setting) and whether game memory is write-watched stay; so do the shadow's memory and --wide-stats' file.
void rebootWidePass();

// What the pass did this frame (--wide-stats).
struct WidePassStats {
  int passes = 0;
  int pagesTaken = 0;     // pages of game memory copied into the shadow at the start
  int pagesRestored = 0;  // and put back at the end
  int violations = 0;     // OS calls that can't be rolled back (pcOSSandboxEnd)
  double takeUs = 0;      // taking game memory's state
  double drawUs = 0;      // the game code of the pass: scene and render list
  double drainUs = 0;     // waiting for Aurora to finish it
  double restoreUs = 0;   // putting game memory back
  double totalUs = 0;
};
const WidePassStats& widePassStats();

// --wide-stats FILE: per game frame, what the shown pass drew and left out, and what the wide pass cost.
void initWideStats(const std::string& path);
void endWidePassFrame(int frame);

}  // namespace pc
