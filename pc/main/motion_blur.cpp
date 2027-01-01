// Camera motion blur (motion_blur.hpp).
//
// Aurora reconstructs each pixel's place from the depth buffer and asks, through the hook below, where the eye that
// showed the last presented picture was: from that, each pixel's motion on screen since then. The blur covers that
// motion times the shutter's time over the time since that presentation, so it is as long at 500 frames a second as at
// 60: on High (8 ms), a presentation 2 ms after the last is blurred over 4 times its own motion, one 16.7 ms after
// over half of it. Only the camera's motion blurs: soldiers walking aren't, and the weapon in hand and the HUD never
// are (Aurora blurs before they're drawn).
#include "motion_blur.hpp"

#include "smooth_view.hpp"

#include <aurora/aurora.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>

namespace pc {
namespace {

using M4 = double[4][4];

// How long the shutter is open, in seconds. A turn at 130 degrees a second (a brisk mouse turn) blurs about 15 pixels
// of a 1080p picture on Low and 30 on High; a film camera's 180 degrees at 24 frames a second would be 21 ms, which
// smears a shooter's view too much.
constexpr double kShutterLow = 0.004;
constexpr double kShutterHigh = 0.008;
// The longest blur, as a share of the picture's width (58 pixels at 1080p): fast flicks blur no further.
constexpr float kMaxLength = 0.03f;
// A presentation that turned the view further than this from the last is a cut (a respawn, a camera switch).
constexpr double kMaxTurnDegrees = 30.0;
// A view moved further than this since the last presentation (in the game's units, as smooth_view.cpp's
// kMaxCameraStep, which already marks a frame not continuous past 1): a cut too.
constexpr double kMaxMove = 1.0;
constexpr double kHeadlessFrame = 1.0 / 60.0;

std::atomic<double> g_shutter = 0.0;  // 0 off
std::atomic<bool> g_headless = false;

// The render worker's: the eye the last presentation showed.
struct Last {
  bool valid = false;
  double eye[4][4]{};  // world to the eye presented
  unsigned frame = 0;
  unsigned boot = 0;
  std::chrono::steady_clock::time_point time;
};
Last g_last;

void multiply(M4 out, const M4 a, const M4 b) {
  double r[4][4]{};
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) {
      for (int k = 0; k < 4; ++k) {
        r[i][j] += a[i][k] * b[k][j];
      }
    }
  }
  std::memcpy(out, r, sizeof(r));
}

// Inverts an affine matrix (a rotation, perhaps scaled, and a translation; the last row 0 0 0 1).
bool invertAffine(M4 out, const M4 m) {
  const double a = m[0][0], b = m[0][1], c = m[0][2];
  const double d = m[1][0], e = m[1][1], f = m[1][2];
  const double g = m[2][0], h = m[2][1], i = m[2][2];
  const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
  if (std::abs(det) < 1e-12) {
    return false;
  }
  const double s = 1.0 / det;
  double r[4][4]{};
  r[0][0] = (e * i - f * h) * s;
  r[0][1] = (c * h - b * i) * s;
  r[0][2] = (b * f - c * e) * s;
  r[1][0] = (f * g - d * i) * s;
  r[1][1] = (a * i - c * g) * s;
  r[1][2] = (c * d - a * f) * s;
  r[2][0] = (d * h - e * g) * s;
  r[2][1] = (b * g - a * h) * s;
  r[2][2] = (a * e - b * d) * s;
  for (int row = 0; row < 3; ++row) {
    r[row][3] = -(r[row][0] * m[0][3] + r[row][1] * m[1][3] + r[row][2] * m[2][3]);
  }
  r[3][3] = 1.0;
  std::memcpy(out, r, sizeof(r));
  return true;
}

bool blurHook(const void* user, const float fix[4][4], float eyeToPrev[4][4], float* scale) {
  const auto time = std::chrono::steady_clock::now();
  FrameInfo info;
  if (!frameInfo(user, info) || !info.hasView || g_shutter <= 0.0) {
    g_last.valid = false;
    return false;
  }
  // The eye this presentation shows: the frame's view, redrawn with fix.
  double view[4][4]{};
  double fixed[4][4];
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 4; ++c) {
      view[r][c] = info.view[r][c];
    }
  }
  view[3][3] = 1.0;
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      fixed[r][c] = fix[r][c];
    }
  }
  double eye[4][4];
  multiply(eye, fixed, view);
  const Last last = g_last;
  g_last = {.valid = true, .frame = info.frame, .boot = info.boot, .time = time};
  std::memcpy(g_last.eye, eye, sizeof(eye));
  // From the frame the last presentation showed (the same, or a next one the camera moved to without a cut).
  const bool same = last.frame == info.frame;
  const bool next = info.frame > last.frame && info.frame - last.frame <= 2 && info.continuous && info.cut == 0;
  if (!last.valid || last.boot != info.boot || !(same || next)) {
    return false;
  }
  double inverse[4][4];
  if (!invertAffine(inverse, eye)) {
    return false;
  }
  double toPrev[4][4];
  multiply(toPrev, last.eye, inverse);
  // A cut the game didn't report: the view turned or moved too far for one presentation.
  const double trace = toPrev[0][0] + toPrev[1][1] + toPrev[2][2];
  const double turn = std::acos(std::clamp((trace - 1.0) / 2.0, -1.0, 1.0)) * 180.0 / 3.14159265358979;
  const double move = std::sqrt(toPrev[0][3] * toPrev[0][3] + toPrev[1][3] * toPrev[1][3] + toPrev[2][3] * toPrev[2][3]);
  if (turn > kMaxTurnDegrees || move > kMaxMove) {
    return false;
  }
  double seconds = g_headless ? kHeadlessFrame * (info.frame - last.frame)
                              : std::chrono::duration<double>(time - last.time).count();
  if (seconds <= 0.0) {
    return false;  // the same frame, presented again unmoved (headless)
  }
  seconds = std::clamp(seconds, 0.0005, 0.1);
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      eyeToPrev[r][c] = static_cast<float>(toPrev[r][c]);
    }
  }
  *scale = static_cast<float>(g_shutter.load() / seconds);
  return true;
}

}  // namespace

void setMotionBlur(const std::string& value, bool headless) {
  g_headless = headless;
  g_shutter = value == "low" ? kShutterLow : value == "high" ? kShutterHigh : 0.0;
  aurora_set_motion_blur(g_shutter > 0.0 ? blurHook : nullptr, kMaxLength);
}

}  // namespace pc
