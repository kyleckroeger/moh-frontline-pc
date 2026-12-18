// Frames between game updates: the last frame drawn again, with the view
// turned by the stick input that has arrived since (pc/view.h).
#pragma once

#include <string>
#include <vector>

namespace pc {

// Moving the camera between updates (smooth_view.cpp).
struct SmoothMotion {
  bool blend = false;        // --smooth-motion: show the camera partway between the last two updates
  bool extrapolate = false;  // --extrapolate-motion: show it ahead of the last update instead, for comparison
  // --blend-test: redraw every game frame at these alphas instead, read each back and compare it with the game's
  // frames, writing testDir/blend_test.csv and, every testEvery frames, the pictures.
  std::vector<float> testAlphas;
  std::string testDir;
  int testEvery = 0;
  int testFrom = 0;  // the first frame tested
};

// fps: how many frames a second to present at most; 0 means as many as the
// GPU can draw. At 60 or fewer, only the game's own frames are shown.
// latency: print input-to-present times every few seconds.
void initSmoothView(int fps, bool latency, const SmoothMotion& motion);

// --motion-log: write each game frame's camera position, move and cuts to `path`.
void initMotionLog(const std::string& path);

// Game thread, just before the frame is handed to Aurora: attaches what this
// update reported (pcReportLook, pcReportView) to the frame.
void attachFrameView();

// Main thread, while the game waits: reads the controllers.
void readFreshInput();

}  // namespace pc
