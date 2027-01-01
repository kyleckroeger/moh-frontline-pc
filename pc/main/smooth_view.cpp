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
// (the weapon render bin, dmesh.cpp), so it stays put while the world turns.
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
// The frame's own view is an update behind the player: the game sets its camera from him before it turns him
// (Gameloop_Loop, then the scene's update). So the turn starts from where he looks after the update
// (pcReportNextView, FrameView::nextYaw), which has all the motion the update took. Started from the frame's own view,
// each new game frame jumped back by an update's motion whenever the turn's speed changed, and turning showed an
// update late.
//
// The game's shots go along that same camera, which lacks the motion since the last update that redrawn frames have
// shown; pcShownAim turns them to the view on screen. --latency's aim line compares the two.
//
// Movement (--smooth-motion, off by default) is shown differently from turning: the game's logic is never blended,
// and there is no input to predict movement from that the game would follow exactly (collisions, slopes, speed-ups).
// So objects are drawn partway between the last two updates (object_blend.cpp): a new game frame starts with them
// where the update before put them (alpha 0) and reaches the last update's places as the next update is due (alpha
// 1). They show up to one update, 16.7 ms, late. On foot the camera's position moves to where the next update will
// put it (Predict, below): the game sets its camera from the player before it moves him, so that position is already
// known when a frame is drawn, and walking glides without delay, stopping and starting when the game does.
// --hold-camera-on-foot holds it instead, where the last update put it. The game reports cuts (pcReportViewCut) and
// which camera it draws from, and objects aren't blended across a cut, a camera switch, a frame without a view, or a
// camera jump longer than kMaxCameraStep.
// Riding (the game reports it, pcReportCarried: the player attached to a moving object such as the landing craft, or
// on a mounted gun in a moving hierarchy), the camera's position is blended like the objects, so that what carries
// it stays still in the view instead of jumping back a camera step at each new game frame; --hold-camera holds it
// anyway, for comparing. --extrapolate-motion shows the camera ahead instead: where it would be if it kept the last
// update's velocity, overshooting whenever it stops or turns. --blend-camera blends the
// camera's position always, on foot too: the view a frame was drawn from moved back towards the update before. The
// correction is one eye-space translation, C = V_shown * V_N^-1 = translate by
// R_N * (p_N - p_shown), so it goes into the same projection fix as the turn and moves everything drawn from the
// view: the world, objects, decals, lights and fog. The sky is drawn around the eye (AuroraSetViewRotationOnly) and
// only turns.
//
// --latency reports how old the camera position on screen is, averaged over
// time, either way.
//
// --motion-log writes each update's camera position and cuts, to set the
// limits from. --blend-test redraws every game frame at fixed alphas, reads
// each back and compares it with the game's own frames (blend_test.csv).
//
// --latency also reports the snap check: when a new game frame is presented
// after turned frames, how far its own view is from the last turned frame's.
// The update took exactly the input that frame showed, so the two match unless
// something else turned the view; a large error would be a visible jump.

#include "smooth_view.hpp"

#include "bindings.hpp"
#include "blend_math.hpp"
#include "mouse.hpp"
#include "object_blend.hpp"
#include "vertex_blend.hpp"

#include <aurora/aurora.h>
#include <aurora/gfx.h>
#include <dolphin/pad.h>
#include <pc/pad.h>
#include <pc/view.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace pc {
namespace {

using Clock = std::chrono::steady_clock;

// One game update: NTSC's 1001/60000 s.
constexpr double kUpdateNs = 1e9 * 1001.0 / 60000.0;

// The player's pitch limit (CPlayerObject::BeginUpdate).
constexpr float kPitchLimit = 1.45f;

// Predicting the camera's position (FrameView::predictFlags).
constexpr u32 kPredictOn = 1;       // the frame is from the player's camera, on foot, the view his own: predict
constexpr u32 kPredictClamped = 2;  // the predicted move was cut short by a wall
constexpr u32 kPredictTurn = 4;     // nextYaw and nextPitch are known
// How far the predicted eye stays from anything the line test hits, in the game's units: beyond the near plane, with
// room to spare. The player's capsule (radius 0.4) keeps the real eye at least that far from walls.
constexpr double kProbeMargin = 0.2;

// The longest camera move between two updates that is still blended, in the game's units. On Omaha Beach
// (--motion-log) the landing craft moves the camera about 0.04 an update, wading about 0.02 and running up the beach
// about 0.09, 0.12 at most. The scripted camera cuts the game doesn't report (pcReportViewCut), at the level's start
// and around the landing, jump 100-200. A longer move than this is taken for a cut.
constexpr double kMaxCameraStep = 1.0;
// The same for a turn that isn't the player's own, and for a zoom (half the view's width). The game aims in at 2.3
// degrees an update.
constexpr double kMaxExtraDegrees = 30.0;
constexpr double kMaxZoomStep = 6.0 * M_PI / 180.0;

int64_t now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }

// What a frame carries (aurora_set_frame_user).
struct FrameView {
  PCLook look;
  f32 view[3][4];
  BOOL hasView;
  s32 lookLeadNs;           // how long before frameNs the update turned the view
  int64_t frameNs;          // when the frame was handed to Aurora
  int64_t prevFrameNs;      // and the frame before, 0 if none
  MouseTotals mouseTaken;   // the mouse motion updates had taken by then
  // For moving the camera between updates: the view of the frame before, if it had one.
  f32 prevView[3][4];
  BOOL hasPrevView;
  u32 cut;                  // PC_VIEW_CUT_*: the view jumped in this update
  uint64_t camera;          // the camera the frame is drawn from
  uint64_t prevCamera;      // and the frame before
  u32 frame;                // the game frame's number, from 1
  f32 step;                 // the update's steps (pcReportUpdateStep)
  DrawTagCounts tags;       // what the draw tag hooks saw (draw_tags.cpp)
  u32 carried;              // PC_CARRIED_*: something carries the camera (pcReportCarried)
  // On foot: the camera's move to the next update's position, in the world, kept short of walls (pcCameraProbes).
  f32 predict[3];
  u32 predictFlags;         // kPredict*
  f32 nextYaw;              // the turn from `view` to the next update's camera (pcReportNextView), 0 if not known
  f32 nextPitch;
  f32 extraYaw;             // how much of the turn to there, from where the redraws before ended, wasn't the stick's or
  f32 extraPitch;           // the mouse's: recoil, a shake, a vehicle. Redraws show it evenly over the update
  f32 zoomDrawn;            // half the view's width as an angle: the frame's own, and the redraws' first and last
  f32 zoomFrom;             // (pcReportZoom); 0 if not known
  f32 zoomNext;
  f32 weaponZoom;
  u32 boot;                 // in-place restarts before this frame (rebootSmoothView)
};
static_assert(sizeof(FrameView) <= AURORA_FRAME_USER_SIZE);

// Game thread: what this update has reported so far.
FrameView g_pending{};
int64_t g_pendingLookNs = 0;
f32 g_pendingStep = 1.0f;
u32 g_pendingCut = 0;
// Game thread: the last frame's view, camera and number.
f32 g_lastView[3][4]{};
BOOL g_lastHasView = FALSE;
uint64_t g_lastCamera = 0;
u32 g_frameCount = 0;
int64_t g_lastFrameNs = 0;
double g_nextYaw = 0.0;      // the next update's view in the world, as the last frame had it (pcReportNextView)
double g_nextPitch = 0.0;
bool g_nextKnown = false;
FrameView g_lastFrame{};    // all of it, for where the view on screen looks (pcShownAim)
std::FILE* g_motionLog = nullptr;

// What --smooth-motion does with the camera's position: on foot moves it to where the next update will put it, and
// blends it while riding or when the view isn't the player's (the default, Predict); holds it where the last update
// put it (--hold-camera, also riding; --hold-camera-on-foot, blended riding); shows it ahead without regard to input or
// walls (--extrapolate-motion); or blends it always (--blend-camera).
enum class Motion { Off, Hold, Blend, Extrapolate, Predict };
Motion g_motion = Motion::Off;
bool g_holdRiding = false;  // --hold-camera: Hold even while riding

// Main thread writes, render worker reads.
std::mutex g_inputLock;
PADStatus g_pads[PAD_CHANMAX]{};
int64_t g_padsNs = 0;

// Set once the game has reported its view: it has long since set up the pads.
std::atomic_bool g_padReady = false;

// In-place restarts so far (rebootSmoothView): the main thread counts them, frames carry the count, and the render
// worker redraws only frames of the boot that is running. replay holds the lock, so a restart waits for a redraw
// under way and the next sees the new count.
std::atomic<u32> g_boot = 0;
std::mutex g_replayLock;

// Render worker.
std::atomic<int64_t> g_intervalNs = 0;  // render worker reads; setPresentRate writes
bool g_paced = false;  // the port paces presenting (above 60 frames a second)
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
// How old the camera position on screen is: what each presented frame shows, held until the next is presented.
int64_t g_shownAtNs = 0;    // when the frame on screen was presented
int64_t g_shownTimeNs = 0;  // the moment of the game its camera position is from
bool g_shownValid = false;
double g_ageIntegral = 0.0;  // ms * ms
double g_ageTimeMs = 0.0;
double g_ageMaxMs = 0.0;
double g_firstShownMs = 0.0;  // how long after a game frame is handed to Aurora its first picture is presented
int64_t g_firstShown = 0;
int64_t g_moved = 0;         // presented frames whose camera position was moved
int64_t g_presented = 0;
int64_t g_cuts = 0;          // game frames not blended: a cut, a camera switch or a jump
int64_t g_backwards = 0;     // frames whose camera position was from earlier than the frame before's
int64_t g_alphaBins[5]{};    // alpha of moved frames, in fifths
// Predict: the largest move of the shown camera from one presented frame to the next, and the furthest it was shown
// from the camera's real path (the lines between the update before's position, this one's and the next one's).
double g_pathStepMax = 0.0;
double g_pathOffMax = 0.0;
int64_t g_blended = 0;        // presented frames with objects blended
int64_t g_blendBins[5]{};     // their alpha, in fifths
int64_t g_blendBackwards = 0; // redrawn frames whose alpha was lower than the frame before's of the same game frame
// Riding: game frames whose camera something carries, and whose camera position is moved because of it.
int64_t g_carriedFrames = 0;
int64_t g_ridingFrames = 0;
// The riding check: how far objects carried with the camera move on screen, in milliradians, when a new game frame is
// first presented (a jump) and between the redraws of one game frame. Measured as presented: their blended matrices
// through the projection fix.
struct CarriedShown {
  uint32_t object;
  double dir[3];
};
std::vector<CarriedShown> g_carriedShown, g_carriedNow;
double g_carriedJump = 0.0, g_carriedJumpMax = 0.0, g_carriedStep = 0.0, g_carriedStepMax = 0.0;
int64_t g_carriedJumps = 0, g_carriedSteps = 0;
std::vector<double> g_carriedJumpList, g_carriedStepList;

// The q-quantile of `values`, which it sorts.
double quantile(std::vector<double>& values, double q) {
  if (values.empty()) {
    return 0.0;
  }
  std::sort(values.begin(), values.end());
  return values[std::min(values.size() - 1, static_cast<size_t>(q * static_cast<double>(values.size())))];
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

// What the player turns about: straight up, or the axis of the mounted gun he holds.
Vec3 turnAxis(const PCLook& look) {
  double length = std::sqrt(look.axis[0] * look.axis[0] + look.axis[1] * look.axis[1] + look.axis[2] * look.axis[2]);
  if (!look.mounted || !(length > 0.5)) {
    return {0.0, 0.0, 1.0};
  }
  length = look.axis[2] < 0.0f ? -length : length;  // some guns' models stand on their heads
  return {look.axis[0] / length, look.axis[1] / length, look.axis[2] / length};
}

// The eye-space change that turns `view` (world to eye) by `yaw` about the
// world's up axis (z) and `pitch` about the camera's horizontal axis.
//
// The camera turns by Q = Rz(yaw) * R(right, pitch) in world space, so the
// new view is V * Q^-1 and eye coordinates change by V * Q^-1 * V^T: V's
// rotation is orthogonal, so its inverse is its transpose. The game's yaw
// turns left as it grows and its pitch looks down as it grows
// (CPlayerObject::BeginUpdate, CPlayerObject::AttemptUpdate).
void turnFix(float fix[4][4], double turned[3][3], const f32 view[3][4], const Vec3& up, double yaw, double pitch) {
  const Mat3 v = {{view[0][0], view[0][1], view[0][2]},
                  {view[1][0], view[1][1], view[1][2]},
                  {view[2][0], view[2][1], view[2][2]}};
  // The camera looks down eye -z; its forward direction in the world is V^T * (0, 0, -1).
  const Vec3 forward = {-v[2][0], -v[2][1], -v[2][2]};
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

void printAim();

void printLatency(int64_t t) {
  if (!g_latency || t - g_statsNs < 5'000'000'000) {
    return;
  }
  const double seconds = (t - g_statsNs) / 1e9;
  printAim();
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
  if (g_ageTimeMs > 0.0) {
    std::fprintf(stderr,
                 "camera: position on screen %.2f ms old on average, %.2f ms at most; game frames first shown %.2f ms "
                 "after they're handed over; %.0f%% of %lld presented frames moved, %lld game frames cut, %lld went "
                 "back in time; alpha in fifths %lld %lld %lld %lld %lld\n",
                 g_ageIntegral / g_ageTimeMs, g_ageMaxMs, g_firstShownMs / std::max<int64_t>(g_firstShown, 1),
                 100.0 * g_moved / std::max<int64_t>(g_presented, 1), static_cast<long long>(g_presented),
                 static_cast<long long>(g_cuts), static_cast<long long>(g_backwards),
                 static_cast<long long>(g_alphaBins[0]), static_cast<long long>(g_alphaBins[1]),
                 static_cast<long long>(g_alphaBins[2]), static_cast<long long>(g_alphaBins[3]),
                 static_cast<long long>(g_alphaBins[4]));
  }
  if (objectBlendOn()) {
    const BlendTimes times = takeBlendTimes();
    std::fprintf(stderr,
                 "objects: blended in %lld presented frames; alpha in fifths %lld %lld %lld %lld %lld; %lld went "
                 "back; planning %.1f us a game frame (%.1f at most), writing %.1f us a frame (%.1f at most, %.0f "
                 "blocks)\n",
                 static_cast<long long>(g_blended), static_cast<long long>(g_blendBins[0]),
                 static_cast<long long>(g_blendBins[1]), static_cast<long long>(g_blendBins[2]),
                 static_cast<long long>(g_blendBins[3]), static_cast<long long>(g_blendBins[4]),
                 static_cast<long long>(g_blendBackwards), times.planUs, times.planMaxUs, times.writeUs,
                 times.writeMaxUs, times.blocksPerWrite);
    const VertexBlendTimes vertex = takeVertexBlendTimes();
    if (vertex.plans != 0) {
      std::fprintf(stderr, "vertices: planning %.1f us a game frame (%.1f at most), %.0f vertices moved\n",
                   vertex.planUs, vertex.planMaxUs, vertex.verticesPerPlan);
    }
  }
  if (objectBlendOn() && g_carriedFrames > 0) {
    std::fprintf(stderr,
                 "riding: %lld game frames carried the camera, %lld moved it; objects carried with it moved on "
                 "screen, in mrad, when a new game frame was shown: %.3f on average, %.3f median, %.3f 99th "
                 "percentile, %.3f at most (%lld); between redraws: %.3f, %.3f, %.3f, %.3f\n",
                 static_cast<long long>(g_carriedFrames), static_cast<long long>(g_ridingFrames),
                 g_carriedJumps > 0 ? g_carriedJump / g_carriedJumps : 0.0, quantile(g_carriedJumpList, 0.5),
                 quantile(g_carriedJumpList, 0.99), g_carriedJumpMax, static_cast<long long>(g_carriedJumps),
                 g_carriedSteps > 0 ? g_carriedStep / g_carriedSteps : 0.0, quantile(g_carriedStepList, 0.5),
                 quantile(g_carriedStepList, 0.99), g_carriedStepMax);
  }
  if (const AuroraStats* stats = aurora_get_stats(); stats != nullptr) {
    std::fprintf(stderr, "draws: the last game frame drew %u times (%u merged), %u KB of uniforms\n",
                 stats->drawCallCount, stats->mergedDrawCallCount, stats->lastUniformSize / 1024);
  }
  if (g_motion == Motion::Predict) {
    std::fprintf(stderr,
                 "camera path: the shown position moved %.4f at most from one presented frame to the next; it was "
                 "%.4f at most off the camera's path\n",
                 g_pathStepMax, g_pathOffMax);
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
  g_ageIntegral = 0.0;
  g_ageTimeMs = 0.0;
  g_ageMaxMs = 0.0;
  g_firstShownMs = 0.0;
  g_firstShown = 0;
  g_moved = 0;
  g_presented = 0;
  g_cuts = 0;
  g_backwards = 0;
  std::fill(std::begin(g_alphaBins), std::end(g_alphaBins), 0);
  g_blended = 0;
  g_blendBackwards = 0;
  g_carriedFrames = 0;
  g_ridingFrames = 0;
  g_carriedJump = g_carriedJumpMax = g_carriedStep = g_carriedStepMax = 0.0;
  g_carriedJumps = g_carriedSteps = 0;
  g_carriedJumpList.clear();
  g_carriedStepList.clear();
  std::fill(std::begin(g_blendBins), std::end(g_blendBins), 0);
}

// The camera's position in the world, from a world-to-eye matrix: p = -R^-1 * t.
Vec3 cameraPosition(const f32 view[3][4]) {
  const double a = view[0][0], b = view[0][1], c = view[0][2];
  const double d = view[1][0], e = view[1][1], f = view[1][2];
  const double g = view[2][0], h = view[2][1], i = view[2][2];
  const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
  if (std::fabs(det) < 1e-12) {
    return {0.0, 0.0, 0.0};
  }
  const double inv[3][3] = {{(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det},
                            {(f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det},
                            {(d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det}};
  const double t[3] = {view[0][3], view[1][3], view[2][3]};
  return {-(inv[0][0] * t[0] + inv[0][1] * t[1] + inv[0][2] * t[2]),
          -(inv[1][0] * t[0] + inv[1][1] * t[1] + inv[1][2] * t[2]),
          -(inv[2][0] * t[0] + inv[2][1] * t[1] + inv[2][2] * t[2])};
}

// How a frame's camera moved since the frame before: the move in the frame's eye space, R_N * (p_N - p_N-1).
struct CameraMove {
  bool blend = false;  // false: a cut, a camera switch, a jump, or no view to blend from
  double eye[3]{};
  double length = 0.0;  // in the world
};

CameraMove cameraMove(const FrameView& frame) {
  CameraMove move;
  if (!frame.hasView || !frame.hasPrevView) {
    return move;
  }
  const Vec3 now = cameraPosition(frame.view);
  const Vec3 before = cameraPosition(frame.prevView);
  const double d[3] = {now.x - before.x, now.y - before.y, now.z - before.z};
  move.length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  if (frame.cut != 0 || frame.camera != frame.prevCamera || move.length > kMaxCameraStep) {
    return move;
  }
  for (int r = 0; r < 3; ++r) {
    move.eye[r] = frame.view[r][0] * d[0] + frame.view[r][1] * d[1] + frame.view[r][2] * d[2];
  }
  move.blend = true;
  return move;
}

// --- Predicting the camera's position on foot (game thread) ---
//
// The game sets the player's camera from the player before it moves him (Gameloop_Loop, then the scene's update), so a
// frame is drawn from where the player was an update earlier, and the next update's camera is known as the frame is
// drawn: the player's camera matrix and place as this update left them (scene.cpp works it out: pcCameraProbes'
// nextEye). Frames between updates show the camera moving there, so the camera is never behind the player's own
// movement: on foot it shows where the game has the player at that moment, starting and stopping exactly when he does,
// with walls, slopes and crouching already the game's. That move is tested against the level all the same, and cut
// short of anything in its way (kProbeMargin before it). A second line, from this update's eye to where the frame
// before's move ended, checks what was shown: if it crosses something, the eye was shown past a wall the real eye
// stopped at (counted, --camera-log and at exit; none expected).
bool g_predictOn = false;      // --smooth-motion: the probes run (headless too, so golden runs test them)
std::FILE* g_cameraLog = nullptr;     // --camera-log: a line per game frame (game thread)
std::FILE* g_presentLog = nullptr;    // and one per presented frame (render worker)
bool g_pendingLookReported = false;
Vec3 g_lastTarget{};           // where the frame before's predicted move ended, in the world
bool g_lastTargetValid = false;
double g_probeHit[PC_CAMERA_PROBES] = {-2.0, -2.0};  // this frame's probe distances, -1 none, -2 not tested
double g_rawMove[3]{};         // the last update's camera move, for the log
int g_checkProbe = -1;         // which probe is the check, and which the predicted move
int g_predictProbe = -1;
// Game thread statistics, read at exit.
std::atomic<int64_t> g_predictFrames = 0, g_clampedFrames = 0, g_checkedFrames = 0, g_crossedFrames = 0;

int cameraProbes(PCCameraProbe* probes, const f32* nextEye) {
  FrameView& f = g_pending;
  std::fill(std::begin(f.predict), std::end(f.predict), 0.0f);
  f.predictFlags &= kPredictTurn;  // (pcReportNextView has run)
  std::fill(std::begin(g_probeHit), std::end(g_probeHit), -2.0);
  std::fill(std::begin(g_rawMove), std::end(g_rawMove), 0.0);
  g_checkProbe = g_predictProbe = -1;
  if (!g_predictOn || !f.hasView) {
    return 0;
  }
  const Vec3 p = cameraPosition(f.view);
  const Vec3 before = g_lastHasView ? cameraPosition(g_lastView) : p;
  g_rawMove[0] = p.x - before.x;
  g_rawMove[1] = p.y - before.y;
  g_rawMove[2] = p.z - before.z;
  const double moved =
      std::sqrt(g_rawMove[0] * g_rawMove[0] + g_rawMove[1] * g_rawMove[1] + g_rawMove[2] * g_rawMove[2]);
  const bool continuous = g_lastHasView && f.camera == g_lastCamera && g_pendingCut == 0 && moved <= kMaxCameraStep;
  int n = 0;
  // The check: the real eye now against where the frame before's move ended, if it went anywhere.
  if (continuous && g_lastTargetValid) {
    g_checkProbe = n;
    PCCameraProbe& probe = probes[n++];
    probe.from[0] = static_cast<f32>(p.x);
    probe.from[1] = static_cast<f32>(p.y);
    probe.from[2] = static_cast<f32>(p.z);
    probe.to[0] = static_cast<f32>(g_lastTarget.x);
    probe.to[1] = static_cast<f32>(g_lastTarget.y);
    probe.to[2] = static_cast<f32>(g_lastTarget.z);
    probe.distance = -1.0f;
  }
  // The player steers his own view: on foot (not carried), alive and not on a gun.
  const bool steers = g_pendingLookReported && !f.look.mounted &&
                      (f.look.active || f.look.mouseYawScale != 0.0f || f.look.mousePitchScale != 0.0f);
  if (!(continuous && nextEye != nullptr && steers && f.carried == 0)) {
    return n;
  }
  const double move[3] = {nextEye[0] - p.x, nextEye[1] - p.y, nextEye[2] - p.z};
  const double length = std::sqrt(move[0] * move[0] + move[1] * move[1] + move[2] * move[2]);
  if (!(length <= kMaxCameraStep)) {
    return n;  // a jump: the next frame is a cut
  }
  f.predictFlags |= kPredictOn;
  for (int i = 0; i < 3; ++i) {
    f.predict[i] = static_cast<f32>(move[i]);
  }
  if (length > 1e-5) {
    g_predictProbe = n;
    PCCameraProbe& probe = probes[n++];
    const double reach = (length + kProbeMargin) / length;
    probe.from[0] = static_cast<f32>(p.x);
    probe.from[1] = static_cast<f32>(p.y);
    probe.from[2] = static_cast<f32>(p.z);
    probe.to[0] = static_cast<f32>(p.x + move[0] * reach);
    probe.to[1] = static_cast<f32>(p.y + move[1] * reach);
    probe.to[2] = static_cast<f32>(p.z + move[2] * reach);
    probe.distance = -1.0f;
  }
  return n;
}

void cameraProbesDone(const PCCameraProbe* probes, int count) {
  FrameView& f = g_pending;
  for (int i = 0; i < count; ++i) {
    const PCCameraProbe& probe = probes[i];
    if (i == g_checkProbe) {
      g_probeHit[0] = probe.distance;
      continue;
    }
    if (i != g_predictProbe) {
      continue;
    }
    g_probeHit[1] = probe.distance;
    if (probe.distance < 0.0f) {
      continue;
    }
    // Cut short: the eye stays kProbeMargin before the hit. A line that starts inside something (crouched under a
    // ledge, say) hits at once, and the camera then waits for the update.
    const double length = std::sqrt(f.predict[0] * f.predict[0] + f.predict[1] * f.predict[1] +
                                    f.predict[2] * f.predict[2]);
    const double allowed = std::max(0.0, static_cast<double>(probe.distance) - kProbeMargin);
    if (length > allowed) {
      const double scale = length > 0.0 ? allowed / length : 0.0;
      for (f32& v : f.predict) {
        v = static_cast<f32>(v * scale);
      }
      f.predictFlags |= kPredictClamped;
    }
  }
}

// Game thread, as the frame is handed over: keeps what the next frame's check needs, and logs.
void finishPrediction() {
  FrameView& f = g_pending;
  const Vec3 p = f.hasView ? cameraPosition(f.view) : Vec3{};
  const bool on = (f.predictFlags & kPredictOn) != 0;
  if (g_predictOn) {
    g_predictFrames += on;
    g_clampedFrames += (f.predictFlags & kPredictClamped) != 0;
    if (g_probeHit[0] > -2.0) {
      ++g_checkedFrames;
      g_crossedFrames += g_probeHit[0] >= 0.0;
    }
  }
  if (g_cameraLog != nullptr) {
    std::fprintf(g_cameraLog, "%u,%d,%d,%u,%u,%.5f,%.5f,%.5f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.4f,%.4f,%llx\n", f.frame,
                 f.hasView ? 1 : 0, f.look.active ? 1 : 0, f.predictFlags, f.cut | (f.carried << 8), p.x, p.y, p.z,
                 g_rawMove[0], g_rawMove[1], g_rawMove[2], f.predict[0], f.predict[1], f.predict[2], g_probeHit[0],
                 g_probeHit[1], static_cast<unsigned long long>(f.camera));
  }
  // Only a move that went somewhere is checked: one cut short to nothing showed the real eye.
  g_lastTargetValid = on && (f.predict[0] != 0.0f || f.predict[1] != 0.0f || f.predict[2] != 0.0f);
  if (g_lastTargetValid) {
    g_lastTarget = {p.x + f.predict[0], p.y + f.predict[1], p.z + f.predict[2]};
  }
  std::fill(std::begin(g_probeHit), std::end(g_probeHit), -2.0);
  g_pendingLookReported = false;
}

// The eye-space translation that shows the camera at phase `alpha` of the move (0: the frame before's position, 1:
// the frame's own), or past it when extrapolating.
void cameraShift(const CameraMove& move, double alpha, double shift[3]) {
  for (int r = 0; r < 3; ++r) {
    shift[r] = move.blend ? (1.0 - alpha) * move.eye[r] : 0.0;
  }
}

// The angle between two views' rotations. From the sine as well as the trace: a view whose rows aren't quite 1 long (the
// game's sine table) would look turned by up to a degree from the cosine alone.
double angleDegrees(const double a[3][3], const double b[3][3]) {
  double d[3][3];  // A * B^T: its trace is 1 + 2 cos, and its skew part 2 sin
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      d[r][c] = a[r][0] * b[c][0] + a[r][1] * b[c][1] + a[r][2] * b[c][2];
    }
  }
  const double x = d[2][1] - d[1][2], y = d[0][2] - d[2][0], z = d[1][0] - d[0][1];
  return std::atan2(std::sqrt(x * x + y * y + z * z), d[0][0] + d[1][1] + d[2][2] - 1.0) * (180.0 / M_PI);
}

// The snap check, as a new game frame is first presented after turned frames: how far the view it starts from (the
// next update's: FrameView::nextYaw) is from the last turned frame's. The update took the motion that frame showed, so
// the two match unless something else turned the view: recoil, a shake, or motion since that frame.
void checkSnap(const FrameView& frame) {
  double own[3][3];
  float fix[4][4];
  turnFix(fix, own, frame.view, turnAxis(frame.look), frame.nextYaw - frame.extraYaw, frame.nextPitch - frame.extraPitch);
  const double degrees = angleDegrees(g_predicted, own);
  ++g_snaps;
  g_snapDeg += degrees;
  g_snapMaxDeg = std::max(g_snapMaxDeg, degrees);
}

// Whether the frame was drawn from the player's own view: the camera looks where the player's pitch says. A
// scripted camera doesn't, and isn't turned.
bool followsLook(const FrameView& frame) {
  if ((frame.predictFlags & kPredictTurn) != 0) {
    return true;  // the player's camera, and where he turns it is known
  }
  const double forwardZ = -frame.view[2][2];
  const double elevation = std::asin(std::clamp(forwardZ, -1.0, 1.0));
  return std::fabs(elevation - frame.nextPitch + frame.look.pitch) < 0.05;
}

// How far the view is turned from the frame's own at time `t`: to where the player looks after the frame's update, and
// on by the input that has arrived since, as the next update will turn it. `stick`: with the analog input held now (the
// keyboard's look keys and a stick the game reads itself), whose state is from padNs.
void liveTurn(const FrameView& frame, int64_t t, bool stick, const MouseTotals& motion, float& yaw, float& pitch,
              int64_t& padNs) {
  const double left = 1.0 - blend::alphaAt(static_cast<double>(t - frame.frameNs), kUpdateNs);
  float yawTurn = 0.0f;
  float pitchTarget = frame.look.pitch;
  if (stick) {
    PADStatus pad;
    {
      std::lock_guard lock{g_inputLock};
      pad = g_pads[frame.look.port];
      padNs = g_padsNs;
    }
    // How far into the next update we are. The next update turns by one update's worth.
    const double progress = std::clamp((t - (frame.frameNs - frame.lookLeadNs)) / kUpdateNs, 0.0, 1.0);
    int yawValue = keyValue(pad, frame.look.yawKey);
    int pitchValue = keyValue(pad, frame.look.pitchKey);
    // The keyboard's look keys, which the input manager adds to the keys as a C stick (bindings.cpp).
    PADStatus keys{};
    if (frame.look.port == 0 && keyboardLook(&keys)) {
      PCLookKey yawKey = frame.look.yawKey;
      PCLookKey pitchKey = frame.look.pitchKey;
      yawKey.input = 2;
      pitchKey.input = 3;
      yawValue = std::clamp(yawValue + keyValue(keys, yawKey), -128, 127);
      pitchValue = std::clamp(pitchValue + keyValue(keys, pitchKey), -128, 127);
    }
    yawTurn += static_cast<float>(frame.look.yawScale * yawValue * progress);
    pitchTarget += static_cast<float>(frame.look.pitchScale * pitchValue * progress);
  }
  // The mouse motion the frame's update didn't take, all of it: the next update takes it whole.
  if (frame.look.mouseYawScale != 0.0f || frame.look.mousePitchScale != 0.0f) {
    float mouseYaw, mousePitch;
    mouseLookRadians(motion.x - frame.mouseTaken.x, motion.y - frame.mouseTaken.y, &mouseYaw, &mousePitch);
    yawTurn += mouseYaw * frame.look.mouseYawScale;
    pitchTarget += mousePitch * frame.look.mousePitchScale;
  }
  const float pitchLimit = frame.look.mounted ? frame.look.pitchRoom : kPitchLimit;
  pitchTarget = std::clamp(pitchTarget, -pitchLimit, pitchLimit);
  if (frame.look.mounted && frame.look.yawRoom < static_cast<float>(M_PI)) {
    yawTurn = std::clamp(frame.look.yaw + yawTurn, -frame.look.yawRoom, frame.look.yawRoom) - frame.look.yaw;
  }
  yaw = frame.nextYaw + yawTurn - static_cast<float>(left * frame.extraYaw);
  pitch = frame.nextPitch + (pitchTarget - frame.look.pitch) - static_cast<float>(left * frame.extraPitch);
}

// A view that isn't the player's, such as a scripted camera: its turn since the frame before, shown over the update as
// its move is. The eye-space change from the frame's own view to where it is at `phase`; false if it doesn't turn.
bool panFix(const FrameView& frame, double phase, float fix[4][4]) {
  double now[3][4]{}, before[3][4]{}, nowInverse[3][4]{};
  double a[3][3], b[3][3];
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      now[r][c] = a[r][c] = frame.view[r][c];
      before[r][c] = b[r][c] = frame.prevView[r][c];
      nowInverse[c][r] = frame.view[r][c];
    }
  }
  const double degrees = angleDegrees(a, b);
  blend::Parts from, to;
  if (!(degrees > 1e-3 && degrees < kMaxExtraDegrees) || !blend::decompose(before, from) ||
      !blend::decompose(now, to)) {
    return false;
  }
  double shown[3][4], out[3][4];
  blend::compose(blend::blendParts(from, to, phase), shown);
  blend::multiply(shown, nowInverse, out);
  std::memset(fix, 0, sizeof(float[4][4]));
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      fix[r][c] = static_cast<float>(out[r][c]);
    }
  }
  fix[3][3] = 1.0f;
  return true;
}

// The zoom at `phase`, as a change of eye space: x and y grow as the view narrows.
bool zooms(const FrameView& frame) {
  return frame.zoomDrawn > 0.0f && (std::fabs(frame.zoomFrom - frame.zoomDrawn) > 1e-5f ||
                                    std::fabs(frame.zoomNext - frame.zoomDrawn) > 1e-5f);
}

void zoomFix(const FrameView& frame, double phase, float fix[4][4]) {
  const ZoomScale s = zoomScale(frame.zoomDrawn, frame.zoomFrom + (frame.zoomNext - frame.zoomFrom) * phase);
  for (int c = 0; c < 4; ++c) {
    fix[0][c] = static_cast<float>(fix[0][c] * s.x);
    fix[1][c] = static_cast<float>(fix[1][c] * s.y);
  }
}

// --latency's aim check: where the last presented frame looked, and how far from it the game's shots would go.
std::mutex g_aimLock;
double g_shownForward[3]{};
bool g_shownForwardValid = false;
int64_t g_aims = 0;
double g_aimDeg = 0.0, g_aimMaxDeg = 0.0, g_cameraAimDeg = 0.0, g_cameraAimMaxDeg = 0.0;

void noteAimShown(const double turned[3][3]) {
  if (!g_latency) {
    return;
  }
  std::lock_guard lock{g_aimLock};
  g_shownForwardValid = turned != nullptr;
  for (int c = 0; c < 3 && turned != nullptr; ++c) {
    g_shownForward[c] = -turned[2][c];
  }
}

double degreesFromShown(const f32 direction[3]) {
  const double dot = direction[0] * g_shownForward[0] + direction[1] * g_shownForward[1] +
                     direction[2] * g_shownForward[2];
  const Vec3 across = cross({direction[0], direction[1], direction[2]},
                            {g_shownForward[0], g_shownForward[1], g_shownForward[2]});
  return std::atan2(std::sqrt(across.x * across.x + across.y * across.y + across.z * across.z), dot) * (180.0 / M_PI);
}

void noteAim(const f32 camera[3], const f32 aim[3]) {
  std::lock_guard lock{g_aimLock};
  if (!g_shownForwardValid) {
    return;
  }
  const double before = degreesFromShown(camera), after = degreesFromShown(aim);
  ++g_aims;
  g_aimDeg += after;
  g_aimMaxDeg = std::max(g_aimMaxDeg, after);
  g_cameraAimDeg += before;
  g_cameraAimMaxDeg = std::max(g_cameraAimMaxDeg, before);
}

void printAim() {
  std::lock_guard lock{g_aimLock};
  if (g_aims > 0) {
    std::fprintf(stderr,
                 "aim: shots would go %.4f degrees from the view on screen on average, %.4f at most; along the game's "
                 "camera %.4f, %.4f (%lld updates)\n",
                 g_aimDeg / g_aims, g_aimMaxDeg, g_cameraAimDeg / g_aims, g_cameraAimMaxDeg,
                 static_cast<long long>(g_aims));
  }
  g_aims = 0;
  g_aimDeg = g_aimMaxDeg = g_cameraAimDeg = g_cameraAimMaxDeg = 0.0;
}

// Render worker: whether to draw the last frame again now, and turned how. With waitMicros null, a new frame is
// about to be presented for the first time: it is turned by mouse motion its update didn't take, if there is any,
// and by nothing else.
// The render worker's camera move for the frame on hand (cameraMove), worked out when it is first presented.
CameraMove g_move;
double g_lastShift[3]{};
// While the camera moves between updates, Aurora doesn't present a new frame when it is finished
// (aurora_set_replay_presents): the hook's next call presents it, off the game's path. The frame it last saw.
bool g_deferred = false;
u32 g_frameOnHand = 0;
double g_lastZoom = -1.0;   // the phase the zoom was last drawn at, for the frame on hand
double g_lastPan = -1.0;    // and a scripted camera's turn
double g_lastAlpha = -1.0;  // the alpha objects were last drawn at, for the frame on hand
double g_prevPhase = 0.0;

void identityFix(float fix[4][4]) {
  std::memset(fix, 0, sizeof(float[4][4]));
  for (int i = 0; i < 4; ++i) {
    fix[i][i] = 1.0f;
  }
}

// --latency: a frame is presented at `t` showing the camera where it was at `shownTimeNs`.
void notePresent(int64_t t, int64_t shownTimeNs, bool fresh, int64_t frameNs) {
  if (!g_latency) {
    return;
  }
  if (g_shownValid) {
    const double heldMs = (t - g_shownAtNs) / 1e6;
    const double ageMs = (g_shownAtNs - g_shownTimeNs) / 1e6;
    // The age grows from ageMs to ageMs + heldMs while the frame is on screen.
    g_ageIntegral += heldMs * (ageMs + heldMs / 2.0);
    g_ageTimeMs += heldMs;
    g_ageMaxMs = std::max(g_ageMaxMs, ageMs + heldMs);
    g_backwards += shownTimeNs < g_shownTimeNs;
  }
  if (fresh) {
    g_firstShownMs += (t - frameNs) / 1e6;
    ++g_firstShown;
  }
  ++g_presented;
  g_shownAtNs = t;
  g_shownTimeNs = shownTimeNs;
  g_shownValid = true;
}

// --latency's riding check, for a picture about to be presented: where the carried objects are, as seen from the
// camera's position shown (moved by `shift` in eye space), in directions of the world: the view's turning, which
// moves everything on screen alike, left out.
void noteCarried(const FrameView& frame, const double shift[3], bool newFrame, bool objects) {
  g_carriedNow.clear();
  if (objects) {
    for (const CarriedSample& sample : carriedSamples()) {
      CarriedShown shown{sample.object, {}};
      const double eye[3] = {sample.pos[0] + shift[0], sample.pos[1] + shift[1], sample.pos[2] + shift[2]};
      // Only what is in front of the camera, and not so close that a tiny move is a large angle.
      if (!(-eye[2] > 1.0) || std::fabs(eye[0]) > -2.0 * eye[2] || std::fabs(eye[1]) > -2.0 * eye[2]) {
        continue;
      }
      double length = 0.0;
      for (int c = 0; c < 3; ++c) {
        shown.dir[c] = frame.view[0][c] * eye[0] + frame.view[1][c] * eye[1] + frame.view[2][c] * eye[2];
        length += shown.dir[c] * shown.dir[c];
      }
      length = std::sqrt(length);
      if (!(length > 1e-6)) {
        continue;
      }
      for (double& v : shown.dir) {
        v /= length;
      }
      g_carriedNow.push_back(shown);
    }
  }
  for (const CarriedShown& now : g_carriedNow) {
    for (const CarriedShown& before : g_carriedShown) {
      if (before.object != now.object) {
        continue;
      }
      const double dot = now.dir[0] * before.dir[0] + now.dir[1] * before.dir[1] + now.dir[2] * before.dir[2];
      const double mrad = 1000.0 * std::acos(std::clamp(dot, -1.0, 1.0));
      if (newFrame) {
        g_carriedJumpList.push_back(mrad);
        g_carriedJump += mrad;
        g_carriedJumpMax = std::max(g_carriedJumpMax, mrad);
        ++g_carriedJumps;
      } else {
        g_carriedStepList.push_back(mrad);
        g_carriedStep += mrad;
        g_carriedStepMax = std::max(g_carriedStepMax, mrad);
        ++g_carriedSteps;
      }
      break;
    }
  }
  g_carriedShown.swap(g_carriedNow);
}

// Predict (render worker): the camera's path through the frame on hand. Shown at phase t, it is at
// s + (target - s) * t: it starts where the frame before's path was headed, so it never jumps when a new game frame
// arrives, and reaches the target as the next update is due. On foot the target is where the next update's camera will
// be (FrameView::predict), and the frame before's target was this frame's own position: the camera moves at an even
// pace along the positions the game gives it. Riding, or from a view not the player's, the target is the frame's own
// position, so the camera glides in one update to where the update put it, as objects do.
struct CameraPath {
  Vec3 p{};       // the frame's own position
  Vec3 s{};       // where the path starts
  Vec3 target{};
  bool ahead = false;  // the target is the next update's position
  bool moves = false;  // it shows anything but p
};
CameraPath g_path;
Vec3 g_prevTarget{};        // the frame before's target, in the world
bool g_prevTargetValid = false;
uint64_t g_prevTargetCamera = 0;
Vec3 g_shownPos{};          // the camera position the last presented frame showed, in the world
bool g_shownPosValid = false;
uint64_t g_shownCamera = 0;

Vec3 pathAt(const CameraPath& path, double phase) {
  const double k = std::clamp(phase, 0.0, 1.0);
  return {path.s.x + (path.target.x - path.s.x) * k, path.s.y + (path.target.y - path.s.y) * k,
          path.s.z + (path.target.z - path.s.z) * k};
}

double distance(const Vec3& a, const Vec3& b) {
  return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

// A new game frame: the path from where the camera is shown now.
void startPath(const FrameView& frame) {
  g_path = {};
  g_prevTargetValid = g_prevTargetValid && frame.hasView;
  if (!frame.hasView) {
    return;
  }
  g_path.p = cameraPosition(frame.view);
  g_path.s = g_path.target = g_path.p;
  const bool keep = g_move.blend && g_prevTargetValid && g_prevTargetCamera == frame.camera &&
                    distance(g_prevTarget, g_path.p) <= kMaxCameraStep;
  if (keep) {
    g_path.s = g_prevTarget;
    g_path.ahead = (frame.predictFlags & kPredictOn) != 0;
    if (g_path.ahead) {
      g_path.target = {g_path.p.x + frame.predict[0], g_path.p.y + frame.predict[1], g_path.p.z + frame.predict[2]};
    }
    g_path.moves = distance(g_path.s, g_path.p) > 0.0 || distance(g_path.target, g_path.p) > 0.0;
  }  // else a cut: shown where the update put it
  g_prevTarget = g_path.target;
  g_prevTargetValid = true;
  g_prevTargetCamera = frame.camera;
}

// The camera is shown at `shown` in a presented frame.
void noteShown(const FrameView& frame, const Vec3& shown, int64_t t, double phase, bool newFrame) {
  const Vec3 p = cameraPosition(frame.view);
  if (g_shownPosValid && g_shownCamera == frame.camera && frame.hasView) {
    const double step = distance(shown, g_shownPos);
    if (step <= 2.0 * kMaxCameraStep) {
      g_pathStepMax = std::max(g_pathStepMax, step);
    }
  }
  if (g_path.ahead) {
    // Off the camera's path: the nearer of the lines from the update before's position to this one's, and from this
    // one's to the next one's. An overshoot past a stop or a corner shows here.
    const auto off = [&](const Vec3& a, const Vec3& b) {
      const double ab[3] = {b.x - a.x, b.y - a.y, b.z - a.z};
      const double ax[3] = {shown.x - a.x, shown.y - a.y, shown.z - a.z};
      const double length2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
      const double k =
          length2 > 1e-12 ? std::clamp((ax[0] * ab[0] + ax[1] * ab[1] + ax[2] * ab[2]) / length2, 0.0, 1.0) : 0.0;
      const double d[3] = {ax[0] - k * ab[0], ax[1] - k * ab[1], ax[2] - k * ab[2]};
      return std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    };
    double d = off(p, g_path.target);
    if (frame.hasPrevView) {
      d = std::min(d, off(cameraPosition(frame.prevView), p));
    }
    if (distance(g_path.s, p) <= kMaxCameraStep) {
      g_pathOffMax = std::max(g_pathOffMax, d);
    }
  }
  if (g_presentLog != nullptr && frame.hasView) {
    std::fprintf(g_presentLog, "%lld,%u,%.4f,%d,%d,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f\n", static_cast<long long>(t),
                 frame.frame, phase, newFrame ? 1 : 0, g_path.ahead ? 1 : 0, shown.x, shown.y, shown.z, p.x, p.y, p.z);
  }
  g_shownPos = shown;
  g_shownPosValid = frame.hasView != FALSE;
  g_shownCamera = frame.camera;
}

bool replay(const void* user, float fix[4][4], uint32_t* waitMicros) {
  FrameView frame;
  std::memcpy(&frame, user, sizeof(frame));
  std::lock_guard replayLock{g_replayLock};
  const bool fresh = waitMicros == nullptr;
  if (frame.boot != g_boot.load(std::memory_order_acquire)) {
    // A frame of the boot before an in-place restart: shown as drawn, or as it is on screen, until the new boot's
    // first frame. Its mouse totals and frame number mean nothing now.
    if (!fresh) {
      *waitMicros = 1000;
    }
    return false;
  }
  const int64_t t = now();
  // Deferred presenting: the first call for a new frame, which presents it at once.
  const bool first = g_deferred && !fresh && frame.frame != g_frameOnHand;
  const bool newFrame = fresh || first;
  g_frameOnHand = frame.frame;
  const bool stick = !fresh && frame.look.active && frame.look.port >= 0 && frame.look.port < PAD_CHANMAX;
  const bool mouse = frame.look.mouseYawScale != 0.0f || frame.look.mousePitchScale != 0.0f;
  const bool turns = frame.hasView && ((frame.predictFlags & kPredictTurn) != 0 ||
                                       ((frame.look.active || mouse) && followsLook(frame)));
  if (newFrame) {
    ++g_frames;
    g_lookFrames += frame.look.active && frame.hasView && followsLook(frame);
    // The game's frame itself shows no turn, and all the mouse motion its update took.
    g_lastYaw = 0.0f;
    g_lastPitch = 0.0f;
    g_shownMouse = std::max(g_shownMouse, frame.mouseTaken.count);
    // Nor a moved camera.
    std::fill(std::begin(g_lastShift), std::end(g_lastShift), 0.0);
    g_move = g_motion != Motion::Off ? cameraMove(frame) : CameraMove{};
    if (g_motion == Motion::Predict) {
      startPath(frame);
    }
    g_cuts += g_motion != Motion::Off && frame.hasView && !g_move.blend && g_move.length > 0.0;
    g_lastAlpha = g_lastZoom = g_lastPan = -1.0;
    g_carriedFrames += frame.carried != 0;
  }
  if (!fresh) {
    printLatency(t);
    *waitMicros = 1000;
  }
  // Where in the move from the frame before to this one the camera is shown, and the moment of the game that is.
  const double phase = blend::alphaAt(static_cast<double>(t - frame.frameNs), kUpdateNs);
  // The camera moves only when blended or extrapolated, or by default while something carries it (riding: then it is
  // blended like the objects, so that what carries it stays still in the view); objects are blended in every mode.
  // Riding starts and ends with a game frame: a frame that starts blending starts where the frame before ended, and
  // one that stops shows its own position, one update on, so the picture never goes back.
  const bool riding = g_motion == Motion::Hold && frame.carried != 0 && !g_holdRiding;
  const bool cameraMoves = g_motion == Motion::Predict
                               ? g_path.moves
                               : (g_motion != Motion::Hold || riding) && g_move.blend && g_move.length > 0.0;
  g_ridingFrames += newFrame && riding && cameraMoves;
  const bool objects = objectBlendPending(frame.frame);
  const bool zooming = g_motion == Motion::Predict && zooms(frame);
  float panned[4][4];
  const bool pans = g_motion == Motion::Predict && !turns && g_move.blend && panFix(frame, phase, panned);
  const bool moves = cameraMoves || objects || zooming || pans;
  const double alpha = g_motion == Motion::Extrapolate || (g_motion == Motion::Predict && g_path.ahead) ? 1.0 + phase
                                                                                                        : phase;
  // The camera's position at alpha is the update before's moved towards the last one's, so its moment is theirs
  // interpolated: updates aren't handed over exactly an update apart.
  const double updateNs =
      frame.prevFrameNs != 0 ? static_cast<double>(frame.frameNs - frame.prevFrameNs) : static_cast<double>(kUpdateNs);
  const int64_t shownTimeNs =
      cameraMoves ? frame.frameNs - static_cast<int64_t>((1.0 - alpha) * updateNs) : frame.frameNs;
  // A new frame shown as the game drew it: by Aurora, or deferred, by presenting it untouched now.
  const auto asDrawn = [&] {
    if (newFrame) {
      notePresent(t, shownTimeNs, true, frame.frameNs);
      if (frame.hasView) {
        noteShown(frame, cameraPosition(frame.view), t, phase, true);
      }
    }
    if (first) {
      identityFix(fix);
      std::fill(std::begin(g_lastShift), std::end(g_lastShift), 0.0);
      return true;
    }
    return false;
  };
  if (!turns) {
    g_hasPrediction = g_hasPrediction && !newFrame;
    if (!moves) {
      return asDrawn();
    }
  }
  if (turns && newFrame && g_hasPrediction) {
    checkSnap(frame);
    g_hasPrediction = false;
  }
  const bool turnInput = turns && (stick || mouse || (frame.predictFlags & kPredictTurn) != 0);
  if (!(turnInput || moves)) {
    return asDrawn();
  }
  if (!newFrame) {
    const int64_t since = t - std::max(g_lastPresentNs, frame.frameNs);
    if (since < g_intervalNs) {
      *waitMicros = static_cast<uint32_t>((g_intervalNs - since) / 1000);
      return false;
    }
  }

  float yaw = 0.0f;
  float pitch = 0.0f;
  int64_t padNs = 0;
  MouseTotals motion{};
  if (turnInput) {
    if (mouse) {
      motion = mouseMotion();
    }
    liveTurn(frame, t, stick, motion, yaw, pitch, padNs);
  }

  double shift[3];
  Vec3 shown{};
  if (g_motion == Motion::Predict) {
    // C = V_shown * V_N^-1: translate by R_N * (p_N - p_shown).
    shown = cameraMoves ? pathAt(g_path, phase) : g_path.p;
    const double d[3] = {g_path.p.x - shown.x, g_path.p.y - shown.y, g_path.p.z - shown.z};
    for (int r = 0; r < 3; ++r) {
      shift[r] = cameraMoves ? frame.view[r][0] * d[0] + frame.view[r][1] * d[1] + frame.view[r][2] * d[2] : 0.0;
    }
  } else {
    cameraShift(cameraMoves ? g_move : CameraMove{}, alpha, shift);
  }
  const bool shiftSame = shift[0] == g_lastShift[0] && shift[1] == g_lastShift[1] && shift[2] == g_lastShift[2];
  const bool objectsSame = !objects || phase == g_lastAlpha;
  const bool viewSame = (!zooming || phase == g_lastZoom) && (!pans || phase == g_lastPan);
  if (yaw == g_lastYaw && pitch == g_lastPitch && shiftSame && objectsSame && viewSame && !first) {
    if (fresh) {
      notePresent(t, shownTimeNs, true, frame.frameNs);
      if (frame.hasView) {
        noteShown(frame, cameraPosition(frame.view), t, phase, true);
      }
    }
    return false;  // it would look the same as what is on screen
  }
  if (turnInput) {
    turnFix(fix, g_predicted, frame.view, turnAxis(frame.look), yaw, pitch);
    g_hasPrediction = true;
  } else if (pans) {
    std::memcpy(fix, panned, sizeof(panned));
  } else {
    identityFix(fix);
  }
  noteAimShown(turnInput ? g_predicted : nullptr);
  // Moved, then turned: fix = turn * C, and C only translates.
  if (cameraMoves) {
    for (int r = 0; r < 3; ++r) {
      fix[r][3] = static_cast<float>(fix[r][0] * shift[0] + fix[r][1] * shift[1] + fix[r][2] * shift[2]);
    }
  }
  if (zooming) {  // last: the picture is scaled, whatever it shows
    zoomFix(frame, phase, fix);
  }
  g_lastZoom = g_lastPan = phase;
  g_lastYaw = yaw;
  g_lastPitch = pitch;
  std::copy(std::begin(shift), std::end(shift), std::begin(g_lastShift));
  if (objects) {
    // Objects partway from the update before to this one: never past either.
    writeObjectBlend(frame.frame, phase);
    g_lastAlpha = phase;
    ++g_blended;
    g_blendBins[std::clamp(static_cast<int>(phase * 5.0), 0, 4)]++;
    g_blendBackwards += newFrame ? 0 : phase < g_prevPhase;
    g_prevPhase = phase;
  }
  if (g_latency) {
    noteCarried(frame, shift, newFrame, objects);
  }
  // Deferred, a new frame's first present doesn't move the redrawn frames after it: they keep their cadence from
  // when the frame was handed over (frameNs), as when Aurora presents new frames itself. Later ones would read the
  // controllers' state from further into the game's next update, while the main thread can't refresh it.
  if (!(g_deferred && newFrame)) {
    g_lastPresentNs = t;
  }
  notePresent(t, shownTimeNs, newFrame, frame.frameNs);
  if (frame.hasView) {
    if (g_motion != Motion::Predict) {
      // shown = p_N - R_N^T * shift
      const Vec3 p = cameraPosition(frame.view);
      shown = {p.x - (frame.view[0][0] * shift[0] + frame.view[1][0] * shift[1] + frame.view[2][0] * shift[2]),
               p.y - (frame.view[0][1] * shift[0] + frame.view[1][1] * shift[1] + frame.view[2][1] * shift[2]),
               p.z - (frame.view[0][2] * shift[0] + frame.view[1][2] * shift[1] + frame.view[2][2] * shift[2])};
    }
    noteShown(frame, shown, t, phase, newFrame);
  }
  if (cameraMoves) {
    ++g_moved;
    g_alphaBins[std::clamp(static_cast<int>(phase * 5.0), 0, 4)]++;
  }

  if (fresh) {
    ++g_freshTurns;
  } else if (!first) {
    ++g_replays;
  }
  if (stick && turnInput && padNs != 0) {  // 0: no pad read yet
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

// --blend-test: the alphas each game frame is redrawn at, and where the results go.
std::vector<float> g_testAlphas;
bool g_testObjects = true;  // what the test redraws move: objects, the camera or both
bool g_testCamera = true;
bool g_testTurn = true;
std::FILE* g_testLog = nullptr;
std::filesystem::path g_testDir;
int g_testEvery = 0;
u32 g_testFrom = 0;
std::vector<uint8_t> g_testFrame;  // the game's frame on hand, RGB
std::vector<uint8_t> g_testPrev;   // and the one before
u32 g_testFrameNumber = 0;
u32 g_testPrevNumber = 0;
uint32_t g_testWidth = 0;
uint32_t g_testHeight = 0;

bool testFix(const void* user, int index, float fix[4][4]) {
  FrameView frame;
  std::memcpy(&frame, user, sizeof(frame));
  if (index == -2) {
    writeObjectBlend(frame.frame, 1.0);  // the frame's own matrices back
    return true;
  }
  if (index < 0) {
    return frame.frame + 1 >= g_testFrom;  // the frame before the first tested is read back, to compare with
  }
  if (static_cast<size_t>(index) >= g_testAlphas.size() || frame.frame < g_testFrom) {
    return false;
  }
  const double alpha = g_testAlphas[index];
  if (g_testObjects) {
    writeObjectBlend(frame.frame, alpha);
  }
  double shift[3];
  const CameraMove move = cameraMove(frame);
  cameraShift(g_testCamera ? move : CameraMove{}, alpha, shift);
  std::memset(fix, 0, sizeof(float[4][4]));
  for (int i = 0; i < 4; ++i) {
    fix[i][i] = 1.0f;
  }
  for (int r = 0; r < 3; ++r) {
    fix[r][3] = static_cast<float>(shift[r]);
  }
  if (g_testTurn && move.blend && alpha < 1.0) {  // at 1, exactly the frame's own view
    // The view's rotation too, slerped from the frame before's: fix = V_alpha * V_N^-1, with the camera-to-world
    // matrices V^-1 blended. Alpha 0 then draws from exactly the frame before's view.
    double now[3][4], before[3][4], camNow[3][4], camBefore[3][4];
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 4; ++c) {
        now[r][c] = frame.view[r][c];
        before[r][c] = frame.prevView[r][c];
      }
    }
    const double identity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    blend::eyeChange(identity, now, camNow);  // V^-1
    blend::eyeChange(identity, before, camBefore);
    blend::Parts a, b;
    if (blend::decompose(camBefore, a) && blend::decompose(camNow, b)) {
      double cam[3][4], view[3][4], out[3][4];
      blend::Parts p = blend::blendParts(a, b, alpha);
      p.s[0] = p.s[1] = p.s[2] = 1.0;
      p.t[0] = camNow[0][3];  // the translation as cameraShift has it, if asked for
      p.t[1] = camNow[1][3];
      p.t[2] = camNow[2][3];
      if (g_testCamera) {
        for (int i = 0; i < 3; ++i) {
          p.t[i] = camBefore[i][3] + (camNow[i][3] - camBefore[i][3]) * alpha;
        }
      }
      blend::compose(p, cam);
      blend::eyeChange(identity, cam, view);  // V_alpha
      blend::multiply(view, camNow, out);     // V_alpha * V_N^-1
      for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
          fix[r][c] = static_cast<float>(out[r][c]);
        }
      }
    }
  }
  return true;
}

void writePpm(const std::filesystem::path& path, const std::vector<uint8_t>& rgb, uint32_t width, uint32_t height) {
  std::FILE* f = std::fopen(path.string().c_str(), "wb");
  if (f == nullptr) {
    std::fprintf(stderr, "can't write %s\n", path.string().c_str());
    return;
  }
  std::fprintf(f, "P6\n%u %u\n255\n", width, height);
  std::fwrite(rgb.data(), 1, rgb.size(), f);
  std::fclose(f);
}

// Mean absolute difference per colour byte, and how many bytes differ.
std::pair<double, size_t> difference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
  if (a.size() != b.size() || a.empty()) {
    return {-1.0, 0};
  }
  uint64_t sum = 0;
  size_t differ = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    const int d = std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i]));
    sum += d;
    differ += d != 0;
  }
  return {static_cast<double>(sum) / a.size(), differ};
}

// A redraw between the two game frames, against the nearer of them pixel by pixel: the mean over all colour bytes of
// min(|redraw - frame|, |redraw - frame before|), and the largest excess of a 64-pixel tile's such mean over the
// tile's own change between the two frames. Something drawn between the frames where neither has anything like it (a
// stretched or torn triangle, a smear) makes a tile unlike both by more than they differ from each other.
std::pair<double, double> nearestDifference(const std::vector<uint8_t>& rgb, uint32_t width, uint32_t height) {
  constexpr uint32_t kTile = 64;
  uint64_t total = 0;
  double worst = -1e9;
  for (uint32_t ty = 0; ty < height; ty += kTile) {
    for (uint32_t tx = 0; tx < width; tx += kTile) {
      uint64_t sum = 0, change = 0, n = 0;
      for (uint32_t y = ty; y < std::min(ty + kTile, height); ++y) {
        for (uint32_t x = tx; x < std::min(tx + kTile, width); ++x) {
          const size_t i = (static_cast<size_t>(y) * width + x) * 3;
          for (int k = 0; k < 3; ++k) {
            const int a = std::abs(static_cast<int>(rgb[i + k]) - static_cast<int>(g_testFrame[i + k]));
            const int b = std::abs(static_cast<int>(rgb[i + k]) - static_cast<int>(g_testPrev[i + k]));
            sum += std::min(a, b);
            change += std::abs(static_cast<int>(g_testFrame[i + k]) - static_cast<int>(g_testPrev[i + k]));
          }
          n += 3;
        }
      }
      total += sum;
      worst = std::max(worst, static_cast<double>(sum) / static_cast<double>(n) -
                                  static_cast<double>(change) / static_cast<double>(n));
    }
  }
  return {static_cast<double>(total) / static_cast<double>(rgb.size()), worst};
}

// Where alpha 0 differs most from the frame before: the worst 64-pixel tiles, with the game's own frame's difference
// from the frame before in the same tile (blend_tiles.csv).
std::FILE* g_testTiles = nullptr;

void writeTiles(u32 frame, const std::vector<uint8_t>& rgb, uint32_t width, uint32_t height) {
  constexpr uint32_t kTile = 64;
  struct Tile {
    uint32_t x, y;
    double redraw, game;
  };
  std::vector<Tile> tiles;
  for (uint32_t ty = 0; ty < height; ty += kTile) {
    for (uint32_t tx = 0; tx < width; tx += kTile) {
      uint64_t a = 0, g = 0, n = 0;
      for (uint32_t y = ty; y < std::min(ty + kTile, height); ++y) {
        for (uint32_t x = tx; x < std::min(tx + kTile, width); ++x) {
          const size_t i = (static_cast<size_t>(y) * width + x) * 3;
          for (int k = 0; k < 3; ++k) {
            a += std::abs(static_cast<int>(rgb[i + k]) - static_cast<int>(g_testPrev[i + k]));
            g += std::abs(static_cast<int>(g_testFrame[i + k]) - static_cast<int>(g_testPrev[i + k]));
          }
          n += 3;
        }
      }
      tiles.push_back({tx, ty, static_cast<double>(a) / n, static_cast<double>(g) / n});
    }
  }
  std::sort(tiles.begin(), tiles.end(), [](const Tile& p, const Tile& q) { return p.redraw > q.redraw; });
  for (size_t i = 0; i < std::min<size_t>(tiles.size(), 5); ++i) {
    std::fprintf(g_testTiles, "%u,%u,%u,%.3f,%.3f\n", frame, tiles[i].x, tiles[i].y, tiles[i].redraw, tiles[i].game);
  }
  std::fflush(g_testTiles);
}

// The game's frame (index -1) or its redraw at g_testAlphas[index], read back.
void testCapture(const void* user, int index, const uint8_t* rgba, uint32_t width, uint32_t height,
                 uint32_t bytesPerRow) {
  FrameView frame;
  std::memcpy(&frame, user, sizeof(frame));
  std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3);
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* row = rgba + static_cast<size_t>(y) * bytesPerRow;
    for (uint32_t x = 0; x < width; ++x) {
      std::memcpy(&rgb[(static_cast<size_t>(y) * width + x) * 3], row + x * 4, 3);
    }
  }
  const bool dump = !g_testDir.empty() && g_testEvery > 0 && frame.frame % g_testEvery == 0;
  const bool consecutive = g_testPrevNumber + 1 == frame.frame && g_testWidth == width && g_testHeight == height;
  const CameraMove move = cameraMove(frame);
  char name[64];
  if (index < 0) {
    g_testPrev.swap(g_testFrame);
    g_testPrevNumber = g_testFrameNumber;
    g_testFrame = std::move(rgb);
    g_testFrameNumber = frame.frame;
    const bool follows = g_testPrevNumber + 1 == frame.frame && g_testWidth == width && g_testHeight == height;
    g_testWidth = width;
    g_testHeight = height;
    const auto [vsPrev, differPrev] = follows ? difference(g_testFrame, g_testPrev) : std::pair<double, size_t>{-1.0, 0};
    std::fprintf(g_testLog, "%u,game,%u,%d,%.5f,,%.4f,,%zu,,\n", frame.frame, frame.cut, move.blend ? 1 : 0,
                 move.length, vsPrev, differPrev);
    if (dump) {
      std::snprintf(name, sizeof name, "blend_%06u_game.ppm", frame.frame);
      writePpm(g_testDir / name, g_testFrame, width, height);
    }
  } else {
    const float alpha = g_testAlphas[index];
    const auto [vsOwn, differOwn] = difference(rgb, g_testFrame);
    const auto [vsPrev, differPrev] =
        consecutive ? difference(rgb, g_testPrev) : std::pair<double, size_t>{-1.0, 0};
    const auto [nearest, nearestTile] = consecutive && alpha > 0.0f && alpha < 1.0f
                                            ? nearestDifference(rgb, width, height)
                                            : std::pair<double, double>{-1.0, -1.0};
    std::fprintf(g_testLog, "%u,%.3f,%u,%d,%.5f,%.4f,%.4f,%zu,%zu,%.4f,%.3f\n", frame.frame, alpha, frame.cut,
                 move.blend ? 1 : 0, move.length, vsOwn, vsPrev, differOwn, differPrev, nearest, nearestTile);
    if (alpha == 0.0f && consecutive && g_testTiles != nullptr) {
      writeTiles(frame.frame, rgb, width, height);
    }
    if (dump) {
      std::snprintf(name, sizeof name, "blend_%06u_a%.3f.ppm", frame.frame, alpha);
      writePpm(g_testDir / name, rgb, width, height);
    }
  }
  std::fflush(g_testLog);
}

}  // namespace

void initMotionLog(const std::string& path) {
  if (path.empty()) {
    return;
  }
  g_motionLog = std::fopen(path.c_str(), "w");
  if (g_motionLog == nullptr) {
    std::fprintf(stderr, "can't write %s\n", path.c_str());
    return;
  }
  std::fprintf(g_motionLog, "frame,ms,step,view,camera,x,y,z,move,turn_deg,cut,carried\n");
}

void initCameraPrediction(bool on, const std::string& log) {
  g_predictOn = on;
  if (on && !log.empty()) {
    g_cameraLog = std::fopen(log.c_str(), "w");
    if (g_cameraLog == nullptr) {
      std::fprintf(stderr, "can't write %s\n", log.c_str());
      return;
    }
    std::fprintf(g_cameraLog,
                 "frame,view,look,flags,cut,x,y,z,mx,my,mz,px,py,pz,check_hit,probe_hit,camera\n");
  }
}

void printPredictionSummary() {
  if (!g_predictOn) {
    return;
  }
  std::fprintf(stderr,
               "camera prediction: %lld game frames predicted, %lld cut short by a wall; %lld checked, %lld shown past "
               "a wall\n",
               static_cast<long long>(g_predictFrames.load()), static_cast<long long>(g_clampedFrames.load()),
               static_cast<long long>(g_checkedFrames.load()), static_cast<long long>(g_crossedFrames.load()));
  if (g_cameraLog != nullptr) {
    std::fflush(g_cameraLog);
  }
  if (g_presentLog != nullptr) {
    std::fflush(g_presentLog);
  }
}

void initSmoothView(int fps, bool latency, const SmoothMotion& motion) {
  g_latency = latency;
  g_statsNs = now();
  g_motion = motion.extrapolate                          ? Motion::Extrapolate
             : !motion.blend                              ? Motion::Off
             : motion.blendCamera                         ? Motion::Blend
             : motion.holdCamera || motion.holdCameraOnFoot ? Motion::Hold
                                                          : Motion::Predict;
  g_holdRiding = motion.holdCamera;
  if (!motion.cameraLog.empty() && g_motion != Motion::Off) {
    const std::string path = motion.cameraLog + ".present.csv";
    g_presentLog = std::fopen(path.c_str(), "w");
    if (g_presentLog == nullptr) {
      std::fprintf(stderr, "can't write %s\n", path.c_str());
    } else {
      std::fprintf(g_presentLog, "t_ns,frame,phase,new,ahead,x,y,z,px,py,pz\n");
    }
  }
  if (!motion.testAlphas.empty()) {
    // Every game frame is presented as it is, then redrawn at each alpha and read back.
    g_testAlphas = motion.testAlphas;
    g_testDir = motion.testDir;
    g_testEvery = motion.testEvery;
    g_testFrom = static_cast<u32>(motion.testFrom);
    g_testObjects = motion.testObjects;
    g_testCamera = motion.testCamera;
    g_testTurn = motion.testTurn;
    std::error_code ec;
    std::filesystem::create_directories(g_testDir, ec);  // if it can't be made, the log below says so
    const auto path = (g_testDir / "blend_test.csv").string();
    g_testLog = std::fopen(path.c_str(), "w");
    if (g_testLog == nullptr) {
      std::fprintf(stderr, "can't write %s\n", path.c_str());
      std::exit(2);
    }
    std::fprintf(g_testLog,
                 "frame,alpha,cut,blended,move,mad_vs_own,mad_vs_prev,differ_vs_own,differ_vs_prev,mad_nearest,"
                 "tile_excess_max\n");
    g_testTiles = std::fopen((g_testDir / "blend_tiles.csv").string().c_str(), "w");
    if (g_testTiles != nullptr) {
      std::fprintf(g_testTiles, "frame,x,y,mad_alpha0_vs_prev,mad_game_vs_prev\n");
    }
    aurora_set_replay_test(testFix, testCapture);
    return;
  }
  if (fps > 0 && fps <= 60) {
    return;  // the game's own frames only
  }
  g_intervalNs = fps > 0 ? 1'000'000'000LL / fps : 0;
  g_paced = true;
  // The port paces presenting itself. Without vsync Aurora presents in mailbox mode, which doesn't tear; on D3D12 it
  // still presents no faster than the display refreshes. Past that takes --no-vsync, which lets frames tear.
  aurora_enable_vsync(false);
  g_deferred = g_motion != Motion::Off;
  aurora_set_replay_presents(g_deferred);
  aurora_set_replay_hook(replay);
}

bool presentPaced() { return g_paced; }

bool setPresentRate(int fps) {
  if (!g_paced || (fps > 0 && fps <= 60)) {
    return false;
  }
  g_intervalNs = fps > 0 ? 1'000'000'000LL / fps : 0;
  return true;
}

void attachFrameView() {
  g_pending.frameNs = now();
  g_pending.prevFrameNs = g_lastFrameNs;
  g_pending.lookLeadNs = static_cast<s32>(std::clamp<int64_t>(g_pending.frameNs - g_pendingLookNs, 0, INT32_MAX));
  g_pending.mouseTaken = mouseTaken();
  std::memcpy(g_pending.prevView, g_lastView, sizeof(g_lastView));
  g_pending.hasPrevView = g_lastHasView;
  g_pending.prevCamera = g_lastCamera;
  g_pending.cut = g_pendingCut;
  g_pending.step = g_pendingStep;
  g_pending.frame = ++g_frameCount;
  g_pending.tags = takeDrawTagCounts();
  g_pending.boot = g_boot.load(std::memory_order_relaxed);
  {
    FrameView& f = g_pending;
    const bool same = f.hasView && f.zoomDrawn > 0.0f && g_lastFrame.hasView && g_lastFrame.zoomDrawn > 0.0f &&
                      f.camera == g_lastCamera && f.cut == 0;
    if (!(std::fabs(f.zoomNext - f.zoomDrawn) <= kMaxZoomStep)) {
      f.zoomNext = f.zoomDrawn;  // there at once, with the next frame
    }
    f.zoomFrom = same && std::fabs(g_lastFrame.zoomNext - f.zoomDrawn) <= kMaxZoomStep ? g_lastFrame.zoomNext
                                                                                       : f.zoomDrawn;
    g_nextKnown = (f.predictFlags & kPredictTurn) != 0;
  }
  finishPrediction();
  if (g_motionLog != nullptr) {
    const CameraMove move = cameraMove(g_pending);
    const Vec3 p = cameraPosition(g_pending.view);
    double turn = 0.0;
    if (g_pending.hasView && g_pending.hasPrevView) {
      double a[3][3], b[3][3];
      for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
          a[r][c] = g_pending.view[r][c];
          b[r][c] = g_pending.prevView[r][c];
        }
      }
      turn = angleDegrees(a, b);
    }
    std::fprintf(g_motionLog, "%u,%.3f,%.2f,%d,%llx,%.5f,%.5f,%.5f,%.5f,%.4f,%u,%u\n", g_pending.frame,
                 g_lastFrameNs != 0 ? (g_pending.frameNs - g_lastFrameNs) / 1e6 : 0.0, g_pending.step,
                 g_pending.hasView ? 1 : 0, static_cast<unsigned long long>(g_pending.camera), p.x, p.y, p.z,
                 g_pending.hasView && g_pending.hasPrevView ? move.length : 0.0, turn, g_pending.cut, g_pending.carried);
    std::fflush(g_motionLog);
  }
  g_lastFrameNs = g_pending.frameNs;
  std::memcpy(g_lastView, g_pending.view, sizeof(g_lastView));
  g_lastHasView = g_pending.hasView;
  g_lastCamera = g_pending.camera;
  g_lastFrame = g_pending;
  aurora_set_frame_user(&g_pending, sizeof(g_pending));
  g_pending = {};
  g_pendingCut = 0;
}

ZoomScale zoomScale(double drawn, double shown) {
  constexpr double kDown = 0.75;  // the game's half height is this much of the angle (CCamera::ASPECT_4x3)
  return {std::tan(drawn) / std::tan(shown), std::tan(drawn * kDown) / std::tan(shown * kDown)};
}

bool frameInfo(const void* user, FrameInfo& out) {
  FrameView frame;
  std::memcpy(&frame, user, sizeof(frame));
  if (frame.frame == 0) {
    return false;
  }
  out.frame = frame.frame;
  out.hasView = frame.hasView != FALSE;
  std::memcpy(out.view, frame.view, sizeof(out.view));
  out.continuous = cameraMove(frame).blend;
  out.cut = frame.cut;
  out.step = frame.step;
  out.tags = frame.tags;
  out.carried = frame.carried;
  out.boot = frame.boot;
  out.weaponFrom = frame.zoomFrom * frame.weaponZoom;
  out.weaponTo = frame.zoomNext * frame.weaponZoom;
  return true;
}

void rebootSmoothView() {
  {
    // The render worker: whatever it redraws from now on is of the old boot until the new boot's first frame, which
    // starts from what a new process has.
    std::lock_guard replayLock{g_replayLock};
    g_boot.fetch_add(1, std::memory_order_release);
    g_frameOnHand = 0;
    g_move = {};
    std::fill(std::begin(g_lastShift), std::end(g_lastShift), 0.0);
    g_lastAlpha = -1.0;
    g_prevPhase = 0.0;
    g_lastPresentNs = 0;
    g_lastYaw = 0.0f;
    g_lastPitch = 0.0f;
    std::memset(g_predicted, 0, sizeof(g_predicted));
    g_hasPrediction = false;
    g_shownMouse = 0;  // the mouse's counts start again (rebootMouse)
    g_shownAtNs = 0;
    g_shownTimeNs = 0;
    g_shownValid = false;
    g_carriedShown.clear();
    g_carriedNow.clear();
    g_path = {};
    g_prevTarget = {};
    g_prevTargetValid = false;
    g_prevTargetCamera = 0;
    g_shownPos = {};
    g_shownPosValid = false;
    g_shownCamera = 0;
  }
  // The game thread's, stopped.
  g_pending = {};
  g_pendingLookNs = 0;
  g_pendingStep = 1.0f;
  g_pendingCut = 0;
  std::memset(g_lastView, 0, sizeof(g_lastView));
  g_lastHasView = FALSE;
  g_lastCamera = 0;
  g_frameCount = 0;
  g_lastFrameNs = 0;
  g_lastFrame = {};
  g_nextKnown = false;
  g_pendingLookReported = false;
  g_lastTarget = {};
  g_lastTargetValid = false;
  std::fill(std::begin(g_probeHit), std::end(g_probeHit), -2.0);
  std::fill(std::begin(g_rawMove), std::end(g_rawMove), 0.0);
  g_checkProbe = g_predictProbe = -1;
  // The new boot's PADInit hasn't run: no reads until it reports its view.
  g_padReady.store(false, std::memory_order_release);
  std::lock_guard lock{g_inputLock};
  std::memset(g_pads, 0, sizeof(g_pads));
  g_padsNs = 0;
}

void readFreshInput() {
  if (!g_padReady.load(std::memory_order_acquire)) {
    return;  // PADRead before the game's PADInit would abort
  }
  PADStatus pads[PAD_CHANMAX];
  PADRead(pads);
  PADClamp(pads);  // as the game does after every read (ipad.cpp)
  pcFilterPads(pads);
  std::lock_guard lock{g_inputLock};
  std::memcpy(g_pads, pads, sizeof(pads));
  g_padsNs = now();
}

}  // namespace pc

extern "C" void pcReportLook(const PCLook* look) {
  pc::g_pending.look = *look;
  pc::g_pendingLookReported = true;

  pc::g_pendingLookNs = pc::now();
  pc::g_padReady.store(true, std::memory_order_release);
}

extern "C" void pcReportView(const f32 view[3][4], const void* camera) {
  std::memcpy(pc::g_pending.view, view, sizeof(pc::g_pending.view));
  pc::g_pending.hasView = TRUE;
  pc::g_pending.camera = reinterpret_cast<uintptr_t>(camera);
}

extern "C" void pcReportZoom(f32 drawn, f32 next, f32 weapon) {
  const bool good = drawn > 0.01f && drawn < 1.4f && next > 0.01f && next < 1.4f;
  pc::g_pending.zoomDrawn = pc::g_pending.zoomFrom = good ? drawn : 0.0f;
  pc::g_pending.zoomNext = good ? next : 0.0f;
  pc::g_pending.weaponZoom = good && weapon > 0.0f && weapon * std::max(drawn, next) < 1.4f ? weapon : 0.0f;
}

extern "C" void pcReportCarried(u32 how) { pc::g_pending.carried = how; }

extern "C" void pcReportViewCut(u32 reason) { pc::g_pendingCut |= reason; }

extern "C" void pcReportUpdateStep(f32 step) { pc::g_pendingStep = step; }

extern "C" int pcCameraProbes(PCCameraProbe* probes, const f32* nextEye) { return pc::cameraProbes(probes, nextEye); }

extern "C" void pcCameraProbesDone(const PCCameraProbe* probes, int count) { pc::cameraProbesDone(probes, count); }

extern "C" void pcReportNextView(const f32 forward[3]) {
  using namespace pc;
  FrameView& f = g_pending;
  if (!g_pendingLookReported || !f.hasView || g_pendingCut != 0) {
    return;
  }
  // The camera looks down eye -z: its forward is minus the view's third row. Both as seen along what the player turns
  // about: straight up, or a mounted gun's own axis.
  const Vec3 up = turnAxis(f.look);
  const Vec3 across = normalized(cross({0.0, 1.0, 0.0}, up)), along = cross(up, across);
  const auto seen = [&](double x, double y, double z) {
    return Vec3{x * across.x + y * across.y + z * across.z, x * along.x + y * along.y + z * along.z,
                x * up.x + y * up.y + z * up.z};
  };
  const Vec3 from = seen(-f.view[2][0], -f.view[2][1], -f.view[2][2]), to = seen(forward[0], forward[1], forward[2]);
  const double level = std::hypot(from.x, from.y), nextLevel = std::hypot(to.x, to.y);
  if (level < 1e-3 || nextLevel < 1e-3) {
    return;  // straight up or down, past the player's limit: not his view
  }
  const double toYaw = std::atan2(to.y, to.x), toPitch = -std::atan2(to.z, nextLevel);
  const double turn = toYaw - std::atan2(from.y, from.x);
  f.nextYaw = static_cast<f32>(std::remainder(turn, 2.0 * M_PI));
  // Pitch grows looking down.
  f.nextPitch = static_cast<f32>(std::atan2(from.z, level) + toPitch);
  f.predictFlags |= kPredictTurn;
  // What the player's own input didn't turn, since where the frame before said this one's redraws would start.
  const double extraYaw = std::remainder(toYaw - g_nextYaw - f.look.turnYaw, 2.0 * M_PI);
  const double extraPitch = toPitch - g_nextPitch - f.look.turnPitch;
  constexpr double kMax = kMaxExtraDegrees * M_PI / 180.0;
  if (g_motion == Motion::Predict && g_nextKnown && f.camera == g_lastCamera && std::fabs(extraYaw) < kMax &&
      std::fabs(extraPitch) < kMax) {
    f.extraYaw = static_cast<f32>(extraYaw);
    f.extraPitch = static_cast<f32>(extraPitch);
  }
  g_nextYaw = toYaw;
  g_nextPitch = toPitch;
}

extern "C" void pcTurnMargin(f32* yaw, f32* pitch) {
  using namespace pc;
  // To the next update's view, and as far again with the input that arrives before its frame.
  const bool redraws = presentPaced() && (g_pending.predictFlags & kPredictTurn) != 0;
  *yaw = redraws ? 2.0f * std::fabs(g_pending.nextYaw) + std::fabs(g_pending.extraYaw) : 0.0f;
  *pitch = redraws ? 2.0f * std::fabs(g_pending.nextPitch) + std::fabs(g_pending.extraPitch) : 0.0f;
  if (redraws && g_pending.look.mounted) {  // the frame has the update's view already, but not that input
    *yaw += 2.0f * std::fabs(g_pending.look.turnYaw);
    *pitch += 2.0f * std::fabs(g_pending.look.turnPitch);
  }
  if (presentPaced() && !redraws && g_pending.hasView && g_lastHasView && g_pending.camera == g_lastCamera &&
      g_pendingCut == 0) {  // a scripted camera's redraws start from the frame before's view
    double a[3][3], b[3][3];
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c) {
        a[r][c] = g_pending.view[r][c];
        b[r][c] = g_lastView[r][c];
      }
    }
    if (const double degrees = angleDegrees(a, b); degrees < kMaxExtraDegrees) {
      *yaw = *pitch = static_cast<f32>(degrees * M_PI / 180.0);
    }
  }
  if (presentPaced()) {  // zooming out, they end wider than the frame is drawn
    const f32 wider = std::min(std::max({g_pending.zoomNext, g_lastFrame.zoomNext, g_pending.zoomDrawn}) -
                                   g_pending.zoomDrawn, static_cast<f32>(kMaxZoomStep));
    *yaw += wider;
    *pitch += wider;
  }
}

extern "C" void pcShownAim(s32 port, f32 direction[3]) {
  using namespace pc;
  const FrameView& frame = g_lastFrame;
  if (!presentPaced() || port != 0 || !frame.hasView || frame.look.port != port ||
      (frame.predictFlags & kPredictTurn) == 0 || frame.look.mounted) {  // the gun has its own aim
    return;
  }
  const double level = std::hypot(direction[0], direction[1]);
  if (level < 1e-3) {
    return;
  }
  float yaw, pitch;
  int64_t padNs;
  const bool stick = frame.look.active && port < PAD_CHANMAX;
  liveTurn(frame, now(), stick, mouseMotion(), yaw, pitch, padNs);
  // The camera has turned to the last update's view (nextYaw) already: what has arrived since is missing.
  const double turn = std::atan2(direction[1], direction[0]) + (yaw - frame.nextYaw);
  const double elevation = std::atan2(direction[2], level) - (pitch - frame.nextPitch);
  const f32 camera[3] = {direction[0], direction[1], direction[2]};
  direction[0] = static_cast<f32>(std::cos(turn) * std::cos(elevation));
  direction[1] = static_cast<f32>(std::sin(turn) * std::cos(elevation));
  direction[2] = static_cast<f32>(std::sin(elevation));
  if (g_latency) {
    noteAim(camera, direction);
  }
}
