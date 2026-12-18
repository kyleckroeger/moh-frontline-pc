// Frames between game updates.
//
// The game updates and draws 59.94 times a second, and that stays exactly as on
// the GameCube. To present more often, Aurora keeps the last frame it drew and
// asks here, whenever it is idle, whether to draw it again
// (aurora_set_replay_hook). What changes in a redrawn frame is only the view:
// it is turned by the stick and mouse input that has arrived since the update,
// the same way the next update will turn it. So turning shows on screen within a
// millisecond or two of the stick moving, instead of after the next update, and
// the game itself is untouched: what the next update does doesn't depend on
// anything here.
//
// Everything else in a redrawn frame is as the update left it: objects move 60
// times a second. The gun in hand is drawn view-locked
// (player_weapon_object.cpp), so it stays put while the world turns.
//
// To predict the turn, the player's update reports how it turned
// (CPlayerObject::BeginUpdate, pcReportLook): the scales from the input
// manager's value to radians, and the input manager's settings for the two
// keys. Fresh pad state comes from the main thread, which reads the controllers
// while the game waits (readFreshInput). The conversion from pad to value
// repeats the game's own (CGCDevice::Update, CInputManager::Update), so a held
// stick gives the redrawn frames exactly the turn the next update makes.
//
// Mouse motion (mouse.cpp) is simpler: each update adds the motion that arrived
// since the last one to the yaw and pitch, so a redrawn frame shows all motion
// its update didn't take, at once. The next update takes exactly that, plus
// whatever arrives after the last redrawn frame. Motion can also arrive after
// an update took it and before its frame is presented, and redrawn frames of
// the frame before show it; so a new frame, too, is presented turned by the
// motion its update didn't take (Aurora asks before presenting it), or it
// would jump back by that motion until the next redrawn frame.
//
// --latency also reports the snap check: when a new game frame is presented
// after turned frames, how far its own view is from the last turned frame's.
// The update took exactly the input that frame showed, so the two match unless
// something else turned the view; a large error would be a visible jump.

#include "smooth_view.hpp"

#include "mouse.hpp"

#include <aurora/aurora.h>
#include <aurora/gfx.h>
#include <dolphin/pad.h>
#include <pc/view.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace pc {
namespace {

using Clock = std::chrono::steady_clock;

// One game update: NTSC's 1001/60000 s.
constexpr double kUpdateNs = 1e9 * 1001.0 / 60000.0;

// The player's pitch limit (CPlayerObject::BeginUpdate).
constexpr float kPitchLimit = 1.45f;

int64_t now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }

// What a frame carries (aurora_set_frame_user).
struct FrameView {
  PCLook look;
  f32 view[3][4];
  BOOL hasView;
  s32 lookLeadNs;           // how long before frameNs the update turned the view
  int64_t frameNs;          // when the frame was handed to Aurora
  MouseTotals mouseTaken;   // the mouse motion updates had taken by then
};
static_assert(sizeof(FrameView) <= AURORA_FRAME_USER_SIZE);

// Game thread: what this update has reported so far.
FrameView g_pending{};
int64_t g_pendingLookNs = 0;

// Main thread writes, render worker reads.
std::mutex g_inputLock;
PADStatus g_pads[PAD_CHANMAX]{};
int64_t g_padsNs = 0;

// Set once the game has reported its view: it has long since set up the pads.
std::atomic_bool g_padReady = false;

// Render worker.
int64_t g_intervalNs = 0;
int64_t g_lastPresentNs = 0;
float g_lastYaw = 0.0f;
float g_lastPitch = 0.0f;
// The last turned frame's view rotation, for the snap check.
double g_predicted[3][3]{};
bool g_hasPrediction = false;
uint64_t g_shownMouse = 0;  // how many mouse motions presented frames have shown

// Latency statistics, render worker.
bool g_latency = false;
int64_t g_statsNs = 0;
int64_t g_replays = 0;
int64_t g_stickReplays = 0;
double g_inputAgeMs = 0.0;
double g_inputAgeMaxMs = 0.0;
int64_t g_frames = 0;
int64_t g_lookFrames = 0;  // frames in which the player's own view could turn
int64_t g_freshTurns = 0;   // new game frames presented turned by mouse motion their update didn't take
int64_t g_mouseShows = 0;   // turned frames that showed mouse motion for the first time
double g_mouseAgeMs = 0.0;
double g_mouseAgeMaxMs = 0.0;
int64_t g_snaps = 0;  // new game frames checked against the last turned frame
double g_snapDeg = 0.0;
double g_snapMaxDeg = 0.0;

// CGCDevice::Update: the device's analog byte for one of the sticks' axes.
u8 analogByte(const PADStatus& pad, unsigned input) {
  float x = 1.76 * pad.stickX;
  float y = 1.76 * -pad.stickY;
  float sx = 2.15 * pad.substickX;
  float sy = 2.15 * -pad.substickY;
  const auto round = [](float& a, float& b) {
    float ratio;
    if (std::fabs(a) > std::fabs(b)) {
      ratio = std::fabs(b) / std::fabs(a);
    } else if (b != 0.0f) {
      ratio = std::fabs(a) / std::fabs(b);
    } else {
      ratio = 1.0f;
    }
    const double scale = 0.8 * ratio + 1.0;
    a *= scale;
    b *= scale;
  };
  round(x, y);
  round(sx, sy);
  const float bytes[4] = {128.0f + x, 128.0f + y, 128.0f + sx, 128.0f + sy};
  // As the game's float-to-byte store does: through an int, keeping the low byte.
  return static_cast<u8>(static_cast<int>(bytes[input]));
}

// CInputManager::Update: a key's value from its analog byte.
int keyValue(const PADStatus& pad, const PCLookKey& key) {
  if (pad.err != PAD_ERR_NONE || key.input > 3) {
    return 0;
  }
  int value = analogByte(pad, key.input);
  const bool sign = (key.flags & 4) != 0;
  if (sign) {
    value -= 128;
  }
  const int deadZone = key.deadZone;
  const int range = sign ? 128 : 255;
  if (value > 0) {
    value = range * (value - deadZone) / (range - deadZone);
    value = std::max(value, 0);
  } else {
    value = range * (value + deadZone) / (range - deadZone);
    value = std::min(value, 0);
  }
  value = sign ? std::clamp(value, -128, 127) : std::clamp(value, 0, 255);
  if (key.flags & 8) {
    int direction = 1;
    if (value < 0) {
      direction = -1;
      value = -value;
    }
    value = value * (value * (direction * value)) / 16129;
  }
  return value;
}

struct Vec3 {
  double x, y, z;
};

Vec3 cross(const Vec3& a, const Vec3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

Vec3 normalized(const Vec3& v) {
  const double length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
  return length > 1e-9 ? Vec3{v.x / length, v.y / length, v.z / length} : Vec3{0.0, 0.0, 0.0};
}

using Mat3 = double[3][3];

// Rotation by `angle` about the unit `axis`, right-handed.
void rotation(Mat3& out, const Vec3& axis, double angle) {
  const double c = std::cos(angle);
  const double s = std::sin(angle);
  const double t = 1.0 - c;
  out[0][0] = t * axis.x * axis.x + c;
  out[0][1] = t * axis.x * axis.y - s * axis.z;
  out[0][2] = t * axis.x * axis.z + s * axis.y;
  out[1][0] = t * axis.x * axis.y + s * axis.z;
  out[1][1] = t * axis.y * axis.y + c;
  out[1][2] = t * axis.y * axis.z - s * axis.x;
  out[2][0] = t * axis.x * axis.z - s * axis.y;
  out[2][1] = t * axis.y * axis.z + s * axis.x;
  out[2][2] = t * axis.z * axis.z + c;
}

void multiply(Mat3& out, const Mat3& a, const Mat3& b) {
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      out[r][c] = a[r][0] * b[0][c] + a[r][1] * b[1][c] + a[r][2] * b[2][c];
    }
  }
}

// The eye-space change that turns `view` (world to eye) by `yaw` about the
// world's up axis (z) and `pitch` about the camera's horizontal axis.
//
// The camera turns by Q = Rz(yaw) * R(right, pitch) in world space, so the
// new view is V * Q^-1 and eye coordinates change by V * Q^-1 * V^T: V's
// rotation is orthogonal, so its inverse is its transpose. The game's yaw
// turns left as it grows and its pitch looks down as it grows
// (CPlayerObject::BeginUpdate, CPlayerObject::AttemptUpdate).
void turnFix(float fix[4][4], double turned[3][3], const f32 view[3][4], double yaw, double pitch) {
  const Mat3 v = {{view[0][0], view[0][1], view[0][2]},
                  {view[1][0], view[1][1], view[1][2]},
                  {view[2][0], view[2][1], view[2][2]}};
  // The camera looks down eye -z; its forward direction in the world is V^T * (0, 0, -1).
  const Vec3 forward = {-v[2][0], -v[2][1], -v[2][2]};
  const Vec3 up = {0.0, 0.0, 1.0};
  // Lifting the forward direction is a right-handed turn about forward x up.
  const Vec3 right = normalized(cross(forward, up));
  Mat3 yawTurn, pitchTurn, q;
  rotation(yawTurn, up, yaw);
  rotation(pitchTurn, right, -pitch);
  multiply(q, yawTurn, pitchTurn);
  // fix = V * Q^T * V^T
  Mat3 qt, vqt, out;
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      qt[r][c] = q[c][r];
    }
  }
  multiply(vqt, v, qt);
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      out[r][c] = vqt[r][0] * v[c][0] + vqt[r][1] * v[c][1] + vqt[r][2] * v[c][2];
    }
  }
  std::memset(fix, 0, sizeof(float[4][4]));
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      fix[r][c] = static_cast<float>(out[r][c]);
    }
  }
  // The turned view's rotation: fix * V = V * Q^T.
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      turned[r][c] = fix[r][0] * v[0][c] + fix[r][1] * v[1][c] + fix[r][2] * v[2][c];
    }
  }
  fix[3][3] = 1.0f;
}

void printLatency(int64_t t) {
  if (!g_latency || t - g_statsNs < 5'000'000'000) {
    return;
  }
  const double seconds = (t - g_statsNs) / 1e9;
  if (g_mouseShows > 0) {
    std::fprintf(stderr,
                 "mouse: motion on screen %.2f ms after it arrived on average, %.2f ms at most; %.0f/s game frames "
                 "turned by motion their update didn't take\n",
                 g_mouseAgeMs / g_mouseShows, g_mouseAgeMaxMs, g_freshTurns / seconds);
  }
  if (g_snaps > 0) {
    std::fprintf(stderr,
                 "snap: game frames' views %.4f degrees from the turned frame before them on average, %.4f at most "
                 "(%lld frames)\n",
                 g_snapDeg / g_snaps, g_snapMaxDeg, static_cast<long long>(g_snaps));
  }
  if (g_stickReplays > 0) {
    std::fprintf(stderr,
                 "frames: %.0f/s from the game (%.0f%% with the player's view), %.0f/s redrawn; turning input %.2f ms "
                 "old on average, %.2f ms at most\n",
                 g_frames / seconds, 100.0 * g_lookFrames / std::max<int64_t>(g_frames, 1), g_replays / seconds,
                 g_inputAgeMs / g_stickReplays, g_inputAgeMaxMs);
  } else {
    std::fprintf(stderr, "frames: %.0f/s from the game (%.0f%% with the player's view), %.0f/s redrawn\n",
                 g_frames / seconds, 100.0 * g_lookFrames / std::max<int64_t>(g_frames, 1), g_replays / seconds);
  }
  g_statsNs = t;
  g_replays = 0;
  g_stickReplays = 0;
  g_frames = 0;
  g_lookFrames = 0;
  g_inputAgeMs = 0.0;
  g_inputAgeMaxMs = 0.0;
  g_freshTurns = 0;
  g_mouseShows = 0;
  g_mouseAgeMs = 0.0;
  g_mouseAgeMaxMs = 0.0;
  g_snaps = 0;
  g_snapDeg = 0.0;
  g_snapMaxDeg = 0.0;
}

// The angle between two views' rotations: trace(A * B^T) = 1 + 2 cos(angle).
double angleDegrees(const double a[3][3], const double b[3][3]) {
  double trace = 0.0;
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      trace += a[r][c] * b[r][c];
    }
  }
  return std::acos(std::clamp((trace - 1.0) / 2.0, -1.0, 1.0)) * (180.0 / M_PI);
}

// The snap check, as a new game frame is first presented after turned frames: how far its own view is from the
// last turned frame's. The update took the motion that frame showed, so the two match unless something else turned
// the view.
void checkSnap(const FrameView& frame) {
  double own[3][3];
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      own[r][c] = frame.view[r][c];
    }
  }
  const double degrees = angleDegrees(g_predicted, own);
  ++g_snaps;
  g_snapDeg += degrees;
  g_snapMaxDeg = std::max(g_snapMaxDeg, degrees);
}

// Whether the frame was drawn from the player's own view: the camera looks where the player's pitch says. A
// scripted camera doesn't, and isn't turned.
bool followsLook(const FrameView& frame) {
  const double forwardZ = -frame.view[2][2];
  const double elevation = std::asin(std::clamp(forwardZ, -1.0, 1.0));
  return std::fabs(elevation + frame.look.pitch) < 0.05;
}

// Render worker: whether to draw the last frame again now, and turned how. With waitMicros null, a new frame is
// about to be presented for the first time: it is turned by mouse motion its update didn't take, if there is any,
// and by nothing else.
bool replay(const void* user, float fix[4][4], uint32_t* waitMicros) {
  FrameView frame;
  std::memcpy(&frame, user, sizeof(frame));
  const int64_t t = now();
  const bool fresh = waitMicros == nullptr;
  const bool stick = !fresh && frame.look.active && frame.look.port >= 0 && frame.look.port < PAD_CHANMAX;
  const bool mouse = frame.look.mouseYawScale != 0.0f || frame.look.mousePitchScale != 0.0f;
  const bool turns = (frame.look.active || mouse) && frame.hasView && followsLook(frame);
  if (fresh) {
    ++g_frames;
    g_lookFrames += frame.look.active && frame.hasView && followsLook(frame);
    // The game's frame itself shows no turn, and all the mouse motion its update took.
    g_lastYaw = 0.0f;
    g_lastPitch = 0.0f;
    g_shownMouse = std::max(g_shownMouse, frame.mouseTaken.count);
  } else {
    printLatency(t);
    *waitMicros = 1000;
  }
  if (!turns) {
    g_hasPrediction = g_hasPrediction && !fresh;
    return false;
  }
  if (fresh && g_hasPrediction) {
    checkSnap(frame);
    g_hasPrediction = false;
  }
  if (!(stick || mouse)) {
    return false;
  }
  if (!fresh) {
    const int64_t since = t - std::max(g_lastPresentNs, frame.frameNs);
    if (since < g_intervalNs) {
      *waitMicros = static_cast<uint32_t>((g_intervalNs - since) / 1000);
      return false;
    }
  }

  float yaw = 0.0f;
  float pitchTarget = frame.look.pitch;
  int64_t padNs = 0;
  if (stick) {
    PADStatus pad;
    {
      std::lock_guard lock{g_inputLock};
      pad = g_pads[frame.look.port];
      padNs = g_padsNs;
    }
    // How far into the next update we are. The next update turns by one update's worth.
    const double progress = std::clamp((t - (frame.frameNs - frame.lookLeadNs)) / kUpdateNs, 0.0, 1.0);
    yaw = static_cast<float>(frame.look.yawScale * keyValue(pad, frame.look.yawKey) * progress);
    pitchTarget = static_cast<float>(frame.look.pitch + frame.look.pitchScale * keyValue(pad, frame.look.pitchKey) * progress);
  }
  // The mouse motion the frame's update didn't take, all of it: the next update takes it whole.
  MouseTotals motion{};
  if (mouse) {
    motion = mouseMotion();
    float mouseYaw, mousePitch;
    mouseLookRadians(motion.x - frame.mouseTaken.x, motion.y - frame.mouseTaken.y, &mouseYaw, &mousePitch);
    if (mouseYaw != 0.0f) {
      yaw += mouseYaw * frame.look.mouseYawScale;
    }
    if (mousePitch != 0.0f) {
      pitchTarget += mousePitch * frame.look.mousePitchScale;
    }
  }
  pitchTarget = std::clamp(pitchTarget, -kPitchLimit, kPitchLimit);
  const float pitch = pitchTarget - frame.look.pitch;

  if (yaw == g_lastYaw && pitch == g_lastPitch) {
    return false;  // it would look the same as what is on screen
  }
  turnFix(fix, g_predicted, frame.view, yaw, pitch);
  g_hasPrediction = true;
  g_lastYaw = yaw;
  g_lastPitch = pitch;
  g_lastPresentNs = t;

  if (fresh) {
    ++g_freshTurns;
  } else {
    ++g_replays;
  }
  if (stick) {
    ++g_stickReplays;
    const double ageMs = (t - padNs) / 1e6;
    g_inputAgeMs += ageMs;
    g_inputAgeMaxMs = std::max(g_inputAgeMaxMs, ageMs);
  }
  if (mouse && motion.count > g_shownMouse) {
    // The oldest motion no frame has shown yet.
    if (const int64_t arrivedNs = mouseArrivalNs(g_shownMouse + 1); arrivedNs != 0) {
      const double ageMs = (t - arrivedNs) / 1e6;
      ++g_mouseShows;
      g_mouseAgeMs += ageMs;
      g_mouseAgeMaxMs = std::max(g_mouseAgeMaxMs, ageMs);
    }
    g_shownMouse = motion.count;
  }
  return true;
}

}  // namespace

void initSmoothView(int fps, bool latency) {
  g_latency = latency;
  g_statsNs = now();
  if (fps > 0 && fps <= 60) {
    return;  // the game's own frames only
  }
  g_intervalNs = fps > 0 ? 1'000'000'000LL / fps : 0;
  // The port paces presenting itself. Without vsync Aurora presents in mailbox mode, which doesn't tear; on D3D12 it
  // still presents no faster than the display refreshes. Past that takes --no-vsync, which lets frames tear.
  aurora_enable_vsync(false);
  aurora_set_replay_hook(replay);
}

void attachFrameView() {
  g_pending.frameNs = now();
  g_pending.lookLeadNs = static_cast<s32>(std::clamp<int64_t>(g_pending.frameNs - g_pendingLookNs, 0, INT32_MAX));
  g_pending.mouseTaken = mouseTaken();
  aurora_set_frame_user(&g_pending, sizeof(g_pending));
  g_pending = {};
}

void readFreshInput() {
  if (!g_padReady.load(std::memory_order_acquire)) {
    return;  // PADRead before the game's PADInit would abort
  }
  PADStatus pads[PAD_CHANMAX];
  PADRead(pads);
  PADClamp(pads);  // as the game does after every read (ipad.cpp)
  std::lock_guard lock{g_inputLock};
  std::memcpy(g_pads, pads, sizeof(pads));
  g_padsNs = now();
}

}  // namespace pc

extern "C" void pcReportLook(const PCLook* look) {
  pc::g_pending.look = *look;
  pc::g_pendingLookNs = pc::now();
  pc::g_padReady.store(true, std::memory_order_release);
}

extern "C" void pcReportView(const f32 view[3][4]) {
  std::memcpy(pc::g_pending.view, view, sizeof(pc::g_pending.view));
  pc::g_pending.hasView = TRUE;
}
