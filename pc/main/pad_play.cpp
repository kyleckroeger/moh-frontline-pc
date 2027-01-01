#include "pad_play.hpp"

#include "bindings.hpp"
#include "first_start.hpp"
#include "mouse.hpp"
#include "pad_devices.hpp"
#include "pad_glyphs.hpp"
#include "quit_game.hpp"
#include "screen_skip.hpp"
#include "settings_overlay.hpp"

#include <SDL3/SDL_gamepad.h>
#include <pc/game_options.h>
#include <pc/input.h>
#include <pc/pad.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace pc {
namespace {

// The GameCube's turn with the C stick all the way: 0.00035156251 radians an update for each of the key's 127 units
// (player.cpp), 59.94 updates a second. 153 degrees a second.
constexpr double kOriginalTurn = 0.00035156251 * 127 * 59.94;
// Looking up and down is slower than turning by this much, as the view has less far to go.
constexpr double kPitchShare = 0.75;
// The response: the square of how far the stick is past its dead zone, for a fine middle and the full speed at the rim.
constexpr double kCurve = 2.0;
constexpr double kFullAt = 0.95;
// The GameCube's Control Stick once clamped (PADClamp): 72 along an axis, 40 and 40 on a diagonal.
constexpr double kStickMost = 72, kStickCorner = 40;

std::mutex g_lock;  // the settings and axes
PadSettings g_settings;
int g_axes[SDL_GAMEPAD_AXIS_COUNT]{};

std::atomic_bool g_modern{true};
std::atomic_bool g_crouchHold{false};
std::atomic_bool g_reaches{false};

std::mutex g_filterLock;
struct Waiting {  // pcFilterPads: buttons and triggers that wait to be let go
  unsigned buttons = 0;
  bool left = false, right = false;
};
Waiting g_waiting[4];

Stick stickOf(bool look, const PadSettings& settings) {  // g_lock held
  const bool right = look != settings.southpaw;
  return shapeStick(g_axes[right ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_LEFTX],
                    g_axes[right ? SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_LEFTY], settings.deadZone);
}

}  // namespace

void setPadSettings(const PadSettings& settings) {
  {
    std::lock_guard lock{g_lock};
    g_settings = settings;
  }
  g_modern = settings.modern;
  g_crouchHold = settings.crouchHold;
  updatePadPlay();
}

PadSettings padSettings() {
  std::lock_guard lock{g_lock};
  return g_settings;
}

bool padModern() { return g_modern.load() && !gameCubePad() && pcGameMultiplayer() == 0; }

bool padCrouchHold() { return g_crouchHold.load(); }

Stick shapeStick(int x, int y, double deadZone) {
  const double dx = std::clamp(x / 32767.0, -1.0, 1.0), dy = std::clamp(y / 32767.0, -1.0, 1.0);
  const double length = std::hypot(dx, dy);
  if (length <= deadZone || length <= 0.0) {
    return {0.0, 0.0};
  }
  const double past = std::min((length - deadZone) / (kFullAt - deadZone), 1.0);
  return {dx / length * past, dy / length * past};
}

Stick lookRate(const Stick& stick, const PadSettings& settings) {
  const double length = std::hypot(stick.x, stick.y);
  if (length <= 0.0) {
    return {0.0, 0.0};
  }
  const double rate = std::pow(length, kCurve) / length * kOriginalTurn * settings.sensitivity;
  return {stick.x * rate, stick.y * rate * kPitchShare * (settings.invert ? -1.0 : 1.0)};
}

void updatePadPlay() {
  const bool modern = padModern();
  StickLook look;
  {
    std::lock_guard lock{g_lock};
    const Stick rate = modern ? lookRate(stickOf(true, g_settings), g_settings) : Stick{0.0, 0.0};
    look.yawRate = rate.x;
    look.pitchRate = rate.y;
    look.sights = static_cast<float>(g_settings.aimSensitivity);
    look.scope = static_cast<float>(g_settings.scopeSensitivity);
  }
  setStickLook(look);
}

void notePadAxis(int axis, int value) {
  {
    std::lock_guard lock{g_lock};
    if (axis < 0 || axis >= SDL_GAMEPAD_AXIS_COUNT || g_axes[axis] == value) {
      return;
    }
    g_axes[axis] = value;
  }
  updatePadPlay();
}

void resetPadAxes() {
  {
    std::lock_guard lock{g_lock};
    std::fill(std::begin(g_axes), std::end(g_axes), 0);
  }
  updatePadPlay();
}

bool padMoveStick(PADStatus* pad) {
  Stick stick;
  {
    std::lock_guard lock{g_lock};
    stick = stickOf(false, g_settings);
  }
  if (stick.x == 0.0 && stick.y == 0.0) {
    return false;
  }
  // The GameCube's stick runs in an octagon: a round one's diagonals are brought in to its corners.
  double x = std::fabs(stick.x) * kStickMost, y = std::fabs(stick.y) * kStickMost;
  const double most = std::max(x, y), least = std::min(x, y);
  const double edge = kStickCorner * most + (kStickMost - kStickCorner) * least;
  if (edge > kStickCorner * kStickMost) {
    const double in = kStickCorner * kStickMost / edge;
    x *= in;
    y *= in;
  }
  *pad = {};
  pad->stickX = static_cast<s8>(std::lround(std::copysign(x, stick.x)));
  pad->stickY = static_cast<s8>(std::lround(std::copysign(y, -stick.y)));  // SDL's y grows downwards
  return pad->stickX != 0 || pad->stickY != 0;
}

std::string padInputLabel(int input) {
  const PadFamily family = padFamily();
  const padglyphs::PadPicture picture = padglyphs::pictureOf(input);
  if (picture.glyph == padglyphs::kDPad) {
    static const char* const kArms[] = {" Up", " Right", " Down", " Left"};
    const int arm = input - kInputPad0;
    return padglyphs::name(family, padglyphs::kDPad) + kArms[arm == SDL_GAMEPAD_BUTTON_DPAD_UP      ? 0
                                                             : arm == SDL_GAMEPAD_BUTTON_DPAD_RIGHT ? 1
                                                             : arm == SDL_GAMEPAD_BUTTON_DPAD_DOWN  ? 2
                                                                                                    : 3];
  }
  if (picture.glyph == padglyphs::kLeftStickPress || picture.glyph == padglyphs::kRightStickPress) {
    return padglyphs::name(family, static_cast<padglyphs::Glyph>(picture.glyph)) +
           (family == PadFamily::PlayStation ? "" : " (press)");
  }
  if (picture.glyph >= 0) {
    return padglyphs::name(family, static_cast<padglyphs::Glyph>(picture.glyph));
  }
  switch (input - kInputPad0) {
  case SDL_GAMEPAD_BUTTON_TOUCHPAD:
    return "Touchpad";
  case SDL_GAMEPAD_BUTTON_GUIDE:
    return "Guide";
  case SDL_GAMEPAD_BUTTON_MISC1:
    return family == PadFamily::PlayStation ? "Mute" : family == PadFamily::Nintendo ? "Capture" : "Share";
  case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1:
    return "Paddle 1";
  case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1:
    return "Paddle 2";
  case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2:
    return "Paddle 3";
  case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2:
    return "Paddle 4";
  default:
    return inputName(input).substr(4);  // without "Pad "
  }
}

void setPadReachesGame(bool reaches) { g_reaches = reaches; }

}  // namespace pc

extern "C" void pcFilterPads(PADStatus* pads) {
  using namespace pc;
  if (!g_reaches.load()) {
    return;
  }
  // In the Modern layout the buttons and sticks play through the bindings. Everywhere else (menus, the pause screen,
  // movies) the game reads the controllers itself, as the GameCube's does.
  const bool taken = (padModern() && bindingsContext() == PC_INPUT_PLAY) || overlayOpen() || quitConfirmOpen() ||
                     firstStartOpen();
  std::lock_guard lock{g_filterLock};
  for (int port = 0; port < 4; ++port) {
    PADStatus& pad = pads[port];
    Waiting& waiting = g_waiting[port];
    if (pad.err != PAD_ERR_NONE) {
      continue;
    }
    if (taken) {
      waiting = {~0u, true, true};
      pad = {};
      pad.err = PAD_ERR_NONE;
      continue;
    }
    waiting.buttons &= pad.button;
    pad.button &= static_cast<u16>(~waiting.buttons);
    waiting.left = waiting.left && pad.triggerLeft != 0;
    waiting.right = waiting.right && pad.triggerRight != 0;
    if (waiting.left) {
      pad.triggerLeft = 0;
    }
    if (waiting.right) {
      pad.triggerRight = 0;
    }
  }
}

extern "C" int pcPadRumble(int port) { return port != 0 || pcGameMultiplayer() != 0 || pc::padInUse() ? 1 : 0; }

extern "C" void pcControllerLayoutPicked(void) {
  // Not the pick before a new game: the Modern layout goes past it (screen_skip.cpp).
  if (pc::padModern() && pc::padInUse() && !pc::newGamePickShown()) {
    pc::pickOriginalPadLayout();
  }
}
