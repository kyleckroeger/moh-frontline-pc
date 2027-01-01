// Frames between game updates: the last frame drawn again, with the view
// turned by the stick input that has arrived since (pc/view.h).
#pragma once

#include "draw_tags.hpp"

#include <string>
#include <vector>

namespace pc {

// Moving the camera between updates (smooth_view.cpp).
struct SmoothMotion {
  bool blend = false;        // --smooth-motion: show objects partway between the last two updates
  bool extrapolate = false;  // --extrapolate-motion: and the camera ahead of the last update
  bool blendCamera = false;  // --blend-camera: and the camera partway too, always, for comparison
  bool holdCamera = false;   // --hold-camera: the camera held even while riding, for comparison
  bool holdCameraOnFoot = false;  // --hold-camera-on-foot: held on foot, blended riding, for comparison
  std::string cameraLog;     // --camera-log: and each presented frame's camera position to cameraLog.present.csv
  // --blend-test: redraw every game frame at these alphas instead, read each back and compare it with the game's
  // frames, writing testDir/blend_test.csv and, every testEvery frames, the pictures.
  std::vector<float> testAlphas;
  std::string testDir;
  int testEvery = 0;
  int testFrom = 0;  // the first frame tested
  bool testObjects = true;  // what the test redraws move (--blend-test-what): objects, the camera, or both
  bool testCamera = true;
  bool testTurn = true;
};

// fps: how many frames a second to present at most; 0 means as many as the
// GPU can draw. At 60 or fewer, only the game's own frames are shown.
// latency: print input-to-present times every few seconds.
void initSmoothView(int fps, bool latency, const SmoothMotion& motion);

// The settings overlay: a new frame limit (0 none), if it can change without a restart: from one rate above 60 to
// another. False otherwise (to 60 or below, or from there).
bool setPresentRate(int fps);
// Whether the port paces presenting (above 60 frames a second): then VSync is only whether frames may tear.
bool presentPaced();

// With --smooth-motion, headless too: test the predicted camera's moves against the level (pcCameraProbes), and with
// --camera-log write a line per game frame to `log`: the position, the move, the prediction and the probes.
void initCameraPrediction(bool on, const std::string& log);
// At exit: how many frames were predicted, cut short by walls, and shown past one (none, if it works).
void printPredictionSummary();

// --motion-log: write each game frame's camera position, move and cuts to `path`.
void initMotionLog(const std::string& path);

// Game thread, just before the frame is handed to Aurora: attaches what this
// update reported (pcReportLook, pcReportView) to the frame.
void attachFrameView();

// An in-place restart (inplace_restart.hpp), main thread, the game stopped: what the game thread keeps of the frames
// so far (the last view and camera, the frame count, what this update reported, the prediction's last target) goes
// back to what a new process has, and the pads aren't read until the new boot reports its view (its PADInit). The
// render worker may still redraw or finish the old boot's frames: they carry the boot they're from (FrameInfo::boot),
// and from here on they're shown as drawn, never turned or moved, so nothing of the old boot meets the new boot's
// mouse totals (rebootMouse, called after this) or frame numbers. The render worker's own state for the frame on hand
// goes back too, under the lock replay holds. Kept: the configuration (initSmoothView, initCameraPrediction,
// initMotionLog, setPresentRate), their open logs, and the statistics printed every few seconds and at exit.
void rebootSmoothView();

// What a frame carries, for the block statistics (draw_tags.cpp): false if it has nothing.
struct FrameInfo {
  unsigned frame = 0;       // the game frame's number, from 1
  bool hasView = false;
  float view[3][4]{};       // world to eye
  bool continuous = false;  // the camera moved from the frame before's without a cut, a switch or a jump
  unsigned cut = 0;         // PC_VIEW_CUT_*
  float step = 1.0f;        // the update's steps
  DrawTagCounts tags;
  unsigned carried = 0;     // PC_CARRIED_*: something carries the camera
  double weaponFrom = 0.0;  // half the width of the weapon in hand's own view, as an angle, at the redraws' start and end
  double weaponTo = 0.0;    // (the frame is drawn with the last); 0 if not known
  unsigned boot = 0;        // in-place restarts before the frame (rebootSmoothView): frames of two boots don't match
};
bool frameInfo(const void* user, FrameInfo& out);

// How much larger the picture is, across and down, seen with half its width at the angle `shown` than at `drawn`.
struct ZoomScale {
  double x, y;
};
ZoomScale zoomScale(double drawn, double shown);

// Main thread, while the game waits: reads the controllers.
void readFreshInput();

}  // namespace pc
