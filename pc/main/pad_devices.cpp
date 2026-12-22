#include "pad_devices.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_mouse.h>
#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <vector>

namespace pc {
namespace {

// A stick counts as used past a third of the way (drift on a worn stick stays well under it), a trigger past a
// quarter. SDL's axes run to ±32767; its triggers from 0.
constexpr int kStickUsed = 11000;
constexpr int kTriggerUsed = 8000;
// The mouse counts as used when one motion event moves it this far (a nudged desk doesn't).
constexpr float kMouseUsed = 4.0f;

std::atomic_bool g_padUsed{false};
std::atomic<PadFamily> g_detected{PadFamily::Xbox};
std::atomic<PadButtons> g_override{PadButtons::Automatic};
std::atomic<unsigned> g_version{1};
void (*g_toggleSettings)() = nullptr;

PadFamily familyOf(SDL_GamepadType type, Uint16 vendor, Uint16 product) {
  if (vendor == 0x057e && product == 0x0337) {
    return PadFamily::GameCube;  // the GameCube controller adapter
  }
  switch (type) {
  case SDL_GAMEPAD_TYPE_PS3:
  case SDL_GAMEPAD_TYPE_PS4:
  case SDL_GAMEPAD_TYPE_PS5:
    return PadFamily::PlayStation;
  case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
  case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
  case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
  case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
    return PadFamily::Nintendo;
  case SDL_GAMEPAD_TYPE_GAMECUBE:
    return PadFamily::GameCube;
  default:
    return PadFamily::Xbox;  // Xbox pads, and the generic ones that copy them
  }
}

void changed() { g_version.fetch_add(1); }

void setUsed(bool pad) {
  if (g_padUsed.exchange(pad) != pad) {
    changed();
  }
}

void setDetected(PadFamily family) {
  if (g_detected.exchange(family) != family) {
    changed();
  }
}

void detectFrom(SDL_JoystickID which) {
  setDetected(familyOf(SDL_GetGamepadTypeForID(which), SDL_GetGamepadVendorForID(which),
                       SDL_GetGamepadProductForID(which)));
}

// The first connected controller's kind (none: unchanged).
void detectFirst() {
  int count = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&count);
  if (ids != nullptr && count > 0) {
    detectFrom(ids[0]);
  }
  SDL_free(ids);
}

bool SDLCALL watch(void*, SDL_Event* event) {
  switch (event->type) {
  case SDL_EVENT_KEY_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_WHEEL:
    setUsed(false);
    break;
  case SDL_EVENT_MOUSE_MOTION:
    if (std::abs(event->motion.xrel) + std::abs(event->motion.yrel) > kMouseUsed) {
      setUsed(false);
    }
    break;
  case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    detectFrom(event->gbutton.which);
    setUsed(true);
    if (event->gbutton.button == SDL_GAMEPAD_BUTTON_BACK && g_toggleSettings != nullptr) {
      g_toggleSettings();
    }
    break;
  case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
    const bool trigger = event->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ||
                         event->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
    if (std::abs(static_cast<int>(event->gaxis.value)) > (trigger ? kTriggerUsed : kStickUsed)) {
      detectFrom(event->gaxis.which);
      setUsed(true);
    }
    break;
  }
  case SDL_EVENT_GAMEPAD_ADDED:
    if (!g_padUsed.load()) {
      detectFrom(event->gdevice.which);  // the buttons it will show once used
    }
    break;
  case SDL_EVENT_GAMEPAD_REMOVED:
    setUsed(false);
    break;
  default:
    break;
  }
  return true;
}

// --- the virtual pad for tests ---

enum class Step { Attach, Detach, Button, Axis };
struct ScriptItem {
  int frame;
  int frames;
  Step step;
  int what;     // the button or axis; Attach: the kind's index in kKinds
  int value;    // Axis: the value held
};
std::vector<ScriptItem> g_script;
std::vector<int> g_keyboardFrames;
int g_scriptDone = -1;

struct Kind {
  const char* name;
  Uint16 vendor, product;
  const char* label;
};
constexpr Kind kKinds[] = {
    {"xbox", 0x045e, 0x0b12, "Virtual Xbox Series controller"},
    {"ps5", 0x054c, 0x0ce6, "Virtual DualSense"},
    {"ps4", 0x054c, 0x09cc, "Virtual DualShock 4"},
    {"switch", 0x057e, 0x2009, "Virtual Switch Pro controller"},
    {"gamecube", 0x057e, 0x0337, "Virtual GameCube adapter"},
};

SDL_JoystickID g_virtualId = 0;
SDL_Joystick* g_virtual = nullptr;
bool g_held[SDL_GAMEPAD_BUTTON_COUNT]{};
Sint16 g_axes[SDL_GAMEPAD_AXIS_COUNT]{};

struct ButtonName {
  const char* name;
  int button;  // an SDL_GamepadButton, or -1 - the trigger axis
};
constexpr ButtonName kButtons[] = {
    {"south", SDL_GAMEPAD_BUTTON_SOUTH},
    {"east", SDL_GAMEPAD_BUTTON_EAST},
    {"west", SDL_GAMEPAD_BUTTON_WEST},
    {"north", SDL_GAMEPAD_BUTTON_NORTH},
    {"start", SDL_GAMEPAD_BUTTON_START},
    {"back", SDL_GAMEPAD_BUTTON_BACK},
    {"up", SDL_GAMEPAD_BUTTON_DPAD_UP},
    {"down", SDL_GAMEPAD_BUTTON_DPAD_DOWN},
    {"left", SDL_GAMEPAD_BUTTON_DPAD_LEFT},
    {"right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
    {"lb", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
    {"rb", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
    {"ls", SDL_GAMEPAD_BUTTON_LEFT_STICK},
    {"rs", SDL_GAMEPAD_BUTTON_RIGHT_STICK},
};

void attach(int kind) {
  if (g_virtual != nullptr) {
    return;
  }
  if (!SDL_WasInit(SDL_INIT_GAMEPAD) && !SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
    std::fprintf(stderr, "pad: can't start SDL's gamepads: %s\n", SDL_GetError());
    return;
  }
  SDL_VirtualJoystickDesc desc;
  SDL_INIT_INTERFACE(&desc);
  desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  desc.vendor_id = kKinds[kind].vendor;
  desc.product_id = kKinds[kind].product;
  desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
  desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
  desc.name = kKinds[kind].label;
  g_virtualId = SDL_AttachVirtualJoystick(&desc);
  g_virtual = g_virtualId != 0 ? SDL_OpenJoystick(g_virtualId) : nullptr;
  std::fprintf(stderr, "pad: attached %s (%s)\n", kKinds[kind].label, g_virtual != nullptr ? "ok" : SDL_GetError());
  std::fill(std::begin(g_held), std::end(g_held), false);
  std::fill(std::begin(g_axes), std::end(g_axes), static_cast<Sint16>(0));
  if (g_virtual != nullptr) {
    SDL_SetJoystickVirtualAxis(g_virtual, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
    SDL_SetJoystickVirtualAxis(g_virtual, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
  }
}

void detach() {
  if (g_virtual == nullptr) {
    return;
  }
  SDL_CloseJoystick(g_virtual);
  SDL_DetachVirtualJoystick(g_virtualId);
  g_virtual = nullptr;
  g_virtualId = 0;
  std::fprintf(stderr, "pad: detached\n");
}

void runScript(int frame) {
  for (const ScriptItem& item : g_script) {
    if (item.frame > g_scriptDone && item.frame <= frame) {
      if (item.step == Step::Attach) {
        attach(item.what);
      } else if (item.step == Step::Detach) {
        detach();
      }
    }
  }
  for (const int at : g_keyboardFrames) {
    if (at > g_scriptDone && at <= frame) {
      setUsed(false);
    }
  }
  g_scriptDone = std::max(g_scriptDone, frame);
  if (g_virtual == nullptr) {
    return;
  }
  bool held[SDL_GAMEPAD_BUTTON_COUNT]{};
  int axes[SDL_GAMEPAD_AXIS_COUNT]{};
  axes[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] = axes[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] = SDL_JOYSTICK_AXIS_MIN;
  for (const ScriptItem& item : g_script) {
    if (frame < item.frame || frame >= item.frame + item.frames) {
      continue;
    }
    if (item.step == Step::Button) {
      held[item.what] = true;
    } else if (item.step == Step::Axis) {
      axes[item.what] = item.value;
    }
  }
  for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b) {
    if (held[b] != g_held[b]) {
      SDL_SetJoystickVirtualButton(g_virtual, b, held[b]);
      g_held[b] = held[b];
    }
  }
  for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; ++a) {
    if (axes[a] != g_axes[a]) {
      SDL_SetJoystickVirtualAxis(g_virtual, a, static_cast<Sint16>(axes[a]));
      g_axes[a] = static_cast<Sint16>(axes[a]);
    }
  }
}

bool g_cursorHidden = false;

}  // namespace

bool parsePadButtons(const std::string& text, PadButtons* buttons) {
  static const struct {
    const char* name;
    PadButtons value;
  } kNames[] = {{"auto", PadButtons::Automatic},        {"gamecube", PadButtons::GameCube},
                {"xbox", PadButtons::Xbox},             {"playstation", PadButtons::PlayStation},
                {"nintendo", PadButtons::Nintendo}};
  for (const auto& entry : kNames) {
    if (text == entry.name) {
      *buttons = entry.value;
      return true;
    }
  }
  return false;
}

const char* padButtonsName(PadButtons buttons) {
  switch (buttons) {
  case PadButtons::GameCube:
    return "gamecube";
  case PadButtons::Xbox:
    return "xbox";
  case PadButtons::PlayStation:
    return "playstation";
  case PadButtons::Nintendo:
    return "nintendo";
  default:
    return "auto";
  }
}

void setPadButtons(PadButtons buttons) {
  if (g_override.exchange(buttons) != buttons) {
    changed();
  }
}

void initPadDevices(bool watching, void (*toggleSettings)()) {
  g_toggleSettings = toggleSettings;
  if (!watching) {
    return;
  }
  SDL_AddEventWatch(watch, nullptr);
  if (SDL_WasInit(SDL_INIT_GAMEPAD)) {
    detectFirst();
  }
}

bool padInUse() { return g_padUsed.load(); }

PadFamily padFamily() {
  switch (g_override.load()) {
  case PadButtons::GameCube:
    return PadFamily::GameCube;
  case PadButtons::Xbox:
    return PadFamily::Xbox;
  case PadButtons::PlayStation:
    return PadFamily::PlayStation;
  case PadButtons::Nintendo:
    return PadFamily::Nintendo;
  default:
    return g_detected.load();
  }
}

const char* padFamilyName(PadFamily family) {
  switch (family) {
  case PadFamily::GameCube:
    return "gamecube";
  case PadFamily::PlayStation:
    return "playstation";
  case PadFamily::Nintendo:
    return "nintendo";
  default:
    return "xbox";
  }
}

bool padHasBack() {
  if (!SDL_WasInit(SDL_INIT_GAMEPAD)) {
    return false;
  }
  int count = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&count);
  bool back = false;
  for (int i = 0; i < count && ids != nullptr && !back; ++i) {
    SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i]);
    back = pad != nullptr && SDL_GamepadHasButton(pad, SDL_GAMEPAD_BUTTON_BACK);
  }
  SDL_free(ids);
  return back;
}

unsigned padDevicesVersion() { return g_version.load(); }

void updatePadDevices(int frame, SDL_Window* window) {
  if (!g_script.empty() || !g_keyboardFrames.empty()) {
    runScript(frame);
  }
  // The cursor: hidden in the menus while the controller is in use (in play the mouse is captured and it's hidden
  // anyway). ImGui mustn't show it again, and its windows navigate with the controller.
  const bool hide = window != nullptr && padInUse();
  if (hide != g_cursorHidden) {
    g_cursorHidden = hide;
    if (hide) {
      SDL_HideCursor();
    } else if (window != nullptr) {
      SDL_ShowCursor();
    }
  }
  if (ImGui::GetCurrentContext() != nullptr) {
    ImGuiIO& io = ImGui::GetIO();
    constexpr ImGuiConfigFlags kPadFlags = ImGuiConfigFlags_NoMouseCursorChange | ImGuiConfigFlags_NavEnableGamepad;
    io.ConfigFlags = hide ? (io.ConfigFlags | kPadFlags) : (io.ConfigFlags & ~kPadFlags);
  }
}

bool addPadScript(int frame, int frames, const std::string& item) {
  if (item.rfind("pad=", 0) != 0) {
    return false;
  }
  const std::string what = item.substr(4);
  if (what.rfind("attach:", 0) == 0) {
    for (int i = 0; i < static_cast<int>(std::size(kKinds)); ++i) {
      if (what.substr(7) == kKinds[i].name) {
        g_script.push_back({frame, 1, Step::Attach, i, 0});
        return true;
      }
    }
    return false;
  }
  if (what == "detach") {
    g_script.push_back({frame, 1, Step::Detach, 0, 0});
    return true;
  }
  if (what == "lt" || what == "rt") {
    g_script.push_back({frame, frames, Step::Axis,
                        what == "lt" ? SDL_GAMEPAD_AXIS_LEFT_TRIGGER : SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,
                        SDL_JOYSTICK_AXIS_MAX});
    return true;
  }
  if (what == "drift") {
    g_script.push_back({frame, frames, Step::Axis, SDL_GAMEPAD_AXIS_LEFTX, 3000});
    return true;
  }
  for (const ButtonName& button : kButtons) {
    if (what == button.name) {
      g_script.push_back({frame, frames, Step::Button, button.button, 0});
      return true;
    }
  }
  static const struct {
    const char* name;
    int axis;
  } kAxes[] = {{"leftx", SDL_GAMEPAD_AXIS_LEFTX},
               {"lefty", SDL_GAMEPAD_AXIS_LEFTY},
               {"rightx", SDL_GAMEPAD_AXIS_RIGHTX},
               {"righty", SDL_GAMEPAD_AXIS_RIGHTY}};
  for (const auto& axis : kAxes) {
    const std::string_view name{axis.name};
    if (what.size() == name.size() + 1 && what.compare(0, name.size(), name) == 0 &&
        (what.back() == '+' || what.back() == '-')) {
      g_script.push_back(
          {frame, frames, Step::Axis, axis.axis, what.back() == '+' ? SDL_JOYSTICK_AXIS_MAX : SDL_JOYSTICK_AXIS_MIN});
      return true;
    }
  }
  return false;
}

bool padScripted() { return !g_script.empty(); }

bool virtualPadAttached() { return g_virtual != nullptr; }

void noteScriptedKeyboard(int frame) { g_keyboardFrames.push_back(frame); }

void notePadEventForTest(bool pad, int gamepadType) {
  if (pad) {
    setDetected(familyOf(static_cast<SDL_GamepadType>(gamepadType), 0, 0));
  }
  setUsed(pad);
}

}  // namespace pc
