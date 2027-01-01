// Mouse look.
//
// The cursor is captured (SDL's relative mouse mode, which reads raw motion,
// without Windows' pointer acceleration) while the game window has focus and
// the player is in play: the player's update ran in the last half second. So it
// is freed on Alt+Tab or any other loss of focus, and in the menus and the
// pause screen, where the player doesn't update. Aurora sets the mode, from an
// input layer's pointer preference, on the main thread.
//
// Motion is counted the moment SDL queues it (an event watch, which may run on
// any thread), not when the main thread next polls events, so frames drawn
// between updates show it within a millisecond. Each player update takes all
// motion counted since the last one (pcTakeMouseLook) and adds it straight to
// the yaw and pitch: no acceleration, no smoothing. A redrawn frame shows the
// motion its update didn't take, so the next update turns by exactly what is
// already on screen.
//
// With --press, the real mouse is ignored and scripted motion is counted at
// its frame instead, so lockstep runs stay reproducible.

#include "mouse.hpp"

#include "first_start.hpp"

#include <aurora/input.hpp>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_mouse.h>
#include <pc/view.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>

namespace pc {
namespace {

// How long after the player's last update the cursor stays captured, in game frames.
constexpr int kInPlayFrames = 30;
// How long after a menu last had the pad the cursor still shows, in game frames: from one menu to the next takes up to
// three seconds, while the game saves. A movie since then hides it until the next menu.
constexpr int kMenuFrames = 200;
constexpr int kMovieFrames = 12;

SDL_Window* g_window = nullptr;
std::atomic<double> g_radiansPerCount = 0.0;
std::atomic<float> g_pitchSign = 1.0f;
std::atomic_bool g_freed = false;  // the settings overlay is open
std::atomic<float> g_aimScale[2] = {1.0f, 1.0f};  // pcAimMouseScale: PC_AIM_SIGHTS, PC_AIM_SCOPE
std::atomic_bool g_originalAimScaling = false;
bool g_scripted = false;

std::mutex g_lock;
MouseTotals g_motion{};  // every count so far
MouseTotals g_taken{};   // the counts player updates have taken or dropped
bool g_tookThisFrame = false;
// When recent motions arrived, by number.
constexpr uint64_t kArrivals = 4096;
int64_t g_arrivalNs[kArrivals]{};

// The controller's stick: its rate, and until when its turn has been counted. g_lock.
StickLook g_stick;
int64_t g_stickNs = 0;
bool g_stickLockstep = false;
MouseTotals g_stickMotion{}, g_stickTaken{};  // the part of g_motion and g_taken that is the stick's
double g_stickShare = 0.0;                    // of the last turn a player update took: 1 all the stick's, 0 the mouse's
constexpr double kStickMostSeconds = 0.1;  // a longer gap is a stall: the view doesn't swing round after it

// Counts the stick's turn over `seconds`, as the mouse motion that would make it. g_lock held.
void turnStick(double seconds) {
  const double perCount = g_radiansPerCount.load();
  if (perCount > 0.0) {
    const double x = g_stick.yawRate * seconds / perCount;
    const double y = g_stick.pitchRate * seconds / perCount * g_pitchSign.load();  // (the mouse's inversion, undone)
    g_motion.x += x;
    g_motion.y += y;
    g_stickMotion.x += x;
    g_stickMotion.y += y;
  }
}

int64_t now();

// The stick's turn up to now. g_lock held.
void advanceStick() {
  if (g_stickLockstep) {
    return;
  }
  const int64_t t = now();
  if (g_stick.yawRate != 0.0 || g_stick.pitchRate != 0.0) {
    turnStick(std::min((t - g_stickNs) / 1e9, kStickMostSeconds));
  }
  g_stickNs = t;
}

// Game frames so far, and the last in which a player update took the motion.
std::atomic_int g_frame = 0;
std::atomic_int g_lastTakeFrame = -kInPlayFrames - 1;
std::atomic_int g_lastMenuFrame = -kMenuFrames - 1;
std::atomic_int g_lastMovieFrame = -kMenuFrames - 1;

// Main thread sets, any thread reads.
std::atomic_bool g_wantCapture = false;
std::atomic_bool g_hidden = false;
std::atomic_bool g_captured = false;

bool nothingToPointAt() {
  const int menu = g_lastMenuFrame.load(std::memory_order_relaxed);
  return g_frame - menu > kMenuFrames || g_lastMovieFrame.load(std::memory_order_relaxed) - menu > kMovieFrames;
}

int64_t now() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void add(double x, double y) {
  if (x == 0.0 && y == 0.0) {
    return;
  }
  std::lock_guard lock{g_lock};
  g_motion.x += x;
  g_motion.y += y;
  ++g_motion.count;
  g_arrivalNs[g_motion.count % kArrivals] = now();
}

bool SDLCALL watchEvents(void*, SDL_Event* event) {
  switch (event->type) {
  case SDL_EVENT_MOUSE_MOTION:
    if (event->motion.which != SDL_TOUCH_MOUSEID && g_captured.load(std::memory_order_relaxed)) {
      add(event->motion.xrel, event->motion.yrel);
    }
    break;
  case SDL_EVENT_WINDOW_FOCUS_LOST:
    g_captured = false;
    break;
  default:
    break;
  }
  return true;
}

aurora::input::EventResult passEvent(const aurora::input::InputEvent&, void*) {
  return aurora::input::EventResult::Pass;
}

aurora::input::PointerMode pointerMode(void*) {
  return g_wantCapture.load(std::memory_order_relaxed) ? aurora::input::PointerMode::Relative
         : g_hidden.load(std::memory_order_relaxed)    ? aurora::input::PointerMode::Hidden
                                                       : aurora::input::PointerMode::None;
}

}  // namespace

void initMouse(SDL_Window* window, double sensitivity, bool invert, bool scripted) {
  g_window = window;
  g_radiansPerCount = sensitivity * kMouseDegreesPerCount * (M_PI / 180.0);
  g_pitchSign = invert ? -1.0f : 1.0f;
  g_scripted = scripted;
  if (window == nullptr || scripted) {
    return;
  }
  SDL_AddEventWatch(watchEvents, nullptr);
  (void)aurora::input::register_layer({
      .label = "mouse look",
      .priority = aurora::input::kGameLayerPriority + 10,
      .onEvent = passEvent,
      .pointerMode = pointerMode,
  });
}

void rebootMouse() {
  {
    std::lock_guard lock{g_lock};
    g_motion = {};
    g_taken = {};
    g_tookThisFrame = false;
    std::fill(std::begin(g_arrivalNs), std::end(g_arrivalNs), 0);
  }
  g_frame = 0;
  g_lastTakeFrame = -kInPlayFrames - 1;
  g_lastMenuFrame = g_lastMovieFrame = -kMenuFrames - 1;
  g_wantCapture = false;  // Aurora frees the cursor at its next poll, as updateMouseCapture would
  g_captured = false;
}

void updateMouseCapture() {
  if (g_window == nullptr || g_scripted) {
    return;
  }
  const bool focused = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS) != 0;
  const bool inPlay = g_frame - g_lastTakeFrame.load(std::memory_order_relaxed) <= kInPlayFrames;
  g_wantCapture = focused && inPlay && !g_freed.load();
  // With nothing to point at, a movie, a loading screen or the like, the cursor is hidden over the window.
  g_hidden = !g_freed.load() && !firstStartOpen() && nothingToPointAt();
  // Aurora applies the preference when it next polls events; motion counts only once relative mode is on.
  g_captured = g_wantCapture && SDL_GetWindowRelativeMouseMode(g_window);
}

void setMouseSensitivity(double sensitivity) {
  g_radiansPerCount = sensitivity * kMouseDegreesPerCount * (M_PI / 180.0);
}

void setInvertMouse(bool invert) { g_pitchSign = invert ? -1.0f : 1.0f; }

void setAimSensitivity(double sights, double scope) {
  g_aimScale[PC_AIM_SIGHTS] = static_cast<float>(sights);
  g_aimScale[PC_AIM_SCOPE] = static_cast<float>(scope);
}

void setOriginalAimScaling(bool original) { g_originalAimScaling = original; }

void setMouseFreed(bool freed) { g_freed = freed; }

void noteMenuFrame() { g_lastMenuFrame = g_frame.load(); }

void noteMovieFrame() { g_lastMovieFrame = g_frame.load(); }

void setStickLook(const StickLook& look) {
  std::lock_guard lock{g_lock};
  advanceStick();  // the turn so far was at the old rate
  g_stick = look;
}

void setStickLockstep(bool on) { g_stickLockstep = on; }

void addScriptedMouseMotion(double x, double y) { add(x, y); }

void endMouseFrame() {
  ++g_frame;
  std::lock_guard lock{g_lock};
  advanceStick();
  if (!g_tookThisFrame) {
    g_taken = g_motion;
    g_stickTaken = g_stickMotion;
  }
  g_tookThisFrame = false;
}

MouseTotals mouseMotion() {
  std::lock_guard lock{g_lock};
  advanceStick();
  return g_motion;
}

MouseTotals mouseTaken() {
  std::lock_guard lock{g_lock};
  return g_taken;
}

int64_t mouseArrivalNs(uint64_t n) {
  std::lock_guard lock{g_lock};
  return n > 0 && n <= g_motion.count && g_motion.count - n < kArrivals ? g_arrivalNs[n % kArrivals] : 0;
}

void mouseLookRadians(double x, double y, float* yaw, float* pitch) {
  const double perCount = g_radiansPerCount.load();
  *yaw = static_cast<float>(-x * perCount);
  *pitch = static_cast<float>(y * perCount) * g_pitchSign.load();
}

}  // namespace pc

extern "C" void pcTakeMouseLook(s32 port, f32* yaw, f32* pitch) {
  *yaw = 0.0f;
  *pitch = 0.0f;
  if (port != 0) {
    return;  // the mouse belongs to the first player
  }
  pc::MouseTotals motion;
  {
    std::lock_guard lock{pc::g_lock};
    pc::advanceStick();
    if (pc::g_stickLockstep) {
      pc::turnStick(1.0 / 59.94);
    }
    motion = {pc::g_motion.x - pc::g_taken.x, pc::g_motion.y - pc::g_taken.y};
    const double stickX = pc::g_stickMotion.x - pc::g_stickTaken.x, stickY = pc::g_stickMotion.y - pc::g_stickTaken.y;
    const double stick = std::hypot(stickX, stickY), mouse = std::hypot(motion.x - stickX, motion.y - stickY);
    if (stick + mouse > 1e-6) {
      pc::g_stickShare = stick / (stick + mouse);
    }
    pc::g_taken = pc::g_motion;
    pc::g_stickTaken = pc::g_stickMotion;
    pc::g_tookThisFrame = true;
  }
  pc::g_lastTakeFrame = pc::g_frame.load();
  if (motion.x != 0.0 || motion.y != 0.0) {
    pc::mouseLookRadians(motion.x, motion.y, yaw, pitch);
  }
}

extern "C" f32 pcAimMouseScale(s32 kind, f32 gameScale) {
  const float mouse =
      pc::g_originalAimScaling.load(std::memory_order_relaxed)
          ? gameScale
          : pc::g_aimScale[kind == PC_AIM_SCOPE ? PC_AIM_SCOPE : PC_AIM_SIGHTS].load(std::memory_order_relaxed);
  // Each by its own sensitivity: the mouse and the stick can turn the view in the same update.
  std::lock_guard lock{pc::g_lock};
  if (pc::g_stickShare <= 0.0) {
    return mouse;
  }
  const float stick = gameScale * (kind == PC_AIM_SCOPE ? pc::g_stick.scope : pc::g_stick.sights);
  return static_cast<float>(mouse + (stick - mouse) * pc::g_stickShare);
}
