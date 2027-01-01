#include "pad_devices.hpp"

#include "bindings.hpp"
#include "focus_pause.hpp"
#include "pad_play.hpp"
#include "settings_overlay.hpp"

#include <aurora/input.hpp>
#include <aurora/pad.hpp>
#include <dolphin/pad.h>
#include <pc/game_options.h>
#include <pc/input.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_timer.h>
#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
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

// An event of a controller's, or of the keyboard's or mouse's, at `ms`. Both always play, together too: this is only
// about what the prompts show. They change to the one just used at once if the other has been still for a moment, and
// not at all while both are in use, or they would flicker.
constexpr Uint64 kStillMs = 400;
std::atomic<Uint64> g_lastEventMs[2]{};  // the keyboard's or mouse's, a controller's
void noteUse(bool pad, Uint64 ms) {
  g_lastEventMs[pad ? 1 : 0] = ms;
  const Uint64 other = g_lastEventMs[pad ? 0 : 1].load();
  if (other == 0 || ms >= other + kStillMs) {
    setUsed(pad);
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

// The controller that plays (the last one used), 0 for none yet; its triggers and left stick as buttons, held or not.
std::atomic<SDL_JoystickID> g_active{0};
std::mutex g_unknownLock;
std::string g_unknown;
SDL_JoystickID g_unknownId = 0;

// An axis held as a button: pressed past `on`, let go under `off`, so a finger resting on the edge doesn't flicker.
struct AxisButton {
  int axis;
  int sign;
  int on, off;
  int input;
};
constexpr int kTriggerOn = 9000, kTriggerOff = 6000;   // of 32767
constexpr int kWayOn = 18000, kWayOff = 13000;         // the left stick as the menus' control pad
constexpr AxisButton kAxisButtons[] = {
    {SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 1, kTriggerOn, kTriggerOff, kInputPadLeftTrigger},
    {SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 1, kTriggerOn, kTriggerOff, kInputPadRightTrigger},
    {SDL_GAMEPAD_AXIS_LEFTY, -1, kWayOn, kWayOff, kInputPadStickUp},
    {SDL_GAMEPAD_AXIS_LEFTY, 1, kWayOn, kWayOff, kInputPadStickUp + 1},
    {SDL_GAMEPAD_AXIS_LEFTX, -1, kWayOn, kWayOff, kInputPadStickUp + 2},
    {SDL_GAMEPAD_AXIS_LEFTX, 1, kWayOn, kWayOff, kInputPadStickUp + 3},
};
bool g_axisHeld[std::size(kAxisButtons)]{};

void releaseActive() {
  releasePadInputs();
  resetPadAxes();
  std::fill(std::begin(g_axisHeld), std::end(g_axisHeld), false);
}

std::string nameOf(SDL_JoystickID which) {
  const char* name = SDL_GetGamepadNameForID(which);
  return name != nullptr ? name : "a controller";
}

// The controller `which` plays from now on.
void useDevice(SDL_JoystickID which) {
  if (g_active.exchange(which) != which) {
    releaseActive();
    std::fprintf(stderr, "controller: playing with %s (%04x:%04x, %s buttons)\n", nameOf(which).c_str(),
                 SDL_GetGamepadVendorForID(which), SDL_GetGamepadProductForID(which),
                 padFamilyName(familyOf(SDL_GetGamepadTypeForID(which), SDL_GetGamepadVendorForID(which),
                                        SDL_GetGamepadProductForID(which))));
  }
}

void noteAxis(int axis, int value) {
  notePadAxis(axis, value);
  for (size_t i = 0; i < std::size(kAxisButtons); ++i) {
    const AxisButton& button = kAxisButtons[i];
    if (button.axis != axis) {
      continue;
    }
    const bool held = value * button.sign > (g_axisHeld[i] ? button.off : button.on);
    if (held != g_axisHeld[i]) {
      g_axisHeld[i] = held;
      holdPadInput(button.input, held);
    }
  }
}

// A joystick SDL can't use as a gamepad: named in the log, with what a mapping for it needs, and in the settings.
void noteUnknown(SDL_JoystickID which) {
  if (SDL_IsGamepad(which)) {
    return;
  }
  const char* name = SDL_GetJoystickNameForID(which);
  char guid[33];
  SDL_GUIDToString(SDL_GetJoystickGUIDForID(which), guid, sizeof guid);
  std::fprintf(stderr, "controller: no button mapping for %s (GUID %s): a line for it in gamecontrollerdb.txt in the "
               "user folder adds one\n", name != nullptr ? name : "an unnamed device", guid);
  std::lock_guard lock{g_unknownLock};
  g_unknown = name != nullptr ? name : "an unnamed device";
  g_unknownId = which;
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
    noteUse(false, event->common.timestamp / SDL_NS_PER_MS);
    break;
  case SDL_EVENT_MOUSE_MOTION:
    if (std::abs(event->motion.xrel) + std::abs(event->motion.yrel) > kMouseUsed) {
      noteUse(false, event->common.timestamp / SDL_NS_PER_MS);
    }
    break;
  case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    useDevice(event->gbutton.which);
    detectFrom(event->gbutton.which);
    noteUse(true, event->common.timestamp / SDL_NS_PER_MS);
    if (event->gbutton.button == SDL_GAMEPAD_BUTTON_BACK && g_toggleSettings != nullptr && !listeningForInput() &&
        (overlayOpen() || !padModern() || bindingsContext() != PC_INPUT_PLAY)) {
      g_toggleSettings();
    } else if (holdPadInput(kInputPad0 + event->gbutton.button, true) && !listeningForInput()) {
      overlayPadButton(event->gbutton.button);
    }
    break;
  case SDL_EVENT_GAMEPAD_BUTTON_UP:
    if (event->gbutton.which == g_active.load()) {
      holdPadInput(kInputPad0 + event->gbutton.button, false);
    }
    break;
  case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
    const bool trigger = event->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ||
                         event->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
    if (std::abs(static_cast<int>(event->gaxis.value)) > (trigger ? kTriggerUsed : kStickUsed)) {
      useDevice(event->gaxis.which);
      detectFrom(event->gaxis.which);
      noteUse(true, event->common.timestamp / SDL_NS_PER_MS);
    }
    if (event->gaxis.which == g_active.load()) {
      noteAxis(event->gaxis.axis, event->gaxis.value);
    }
    break;
  }
  case SDL_EVENT_GAMEPAD_ADDED:
    if (!g_padUsed.load()) {
      detectFrom(event->gdevice.which);  // the buttons it will show once used
    }
    break;
  case SDL_EVENT_GAMEPAD_REMOVED:
    if (event->gdevice.which == g_active.load()) {
      std::fprintf(stderr, "controller: the one in use is gone\n");
      g_active = 0;
      releaseActive();
      if (g_padUsed.load() && bindingsContext() == PC_INPUT_PLAY) {
        owePause();
      }
      g_lastEventMs[1] = 0;
      setUsed(false);
    }
    break;
  case SDL_EVENT_JOYSTICK_ADDED:
    noteUnknown(event->jdevice.which);
    break;
  case SDL_EVENT_JOYSTICK_REMOVED: {
    std::lock_guard lock{g_unknownLock};
    if (event->jdevice.which == g_unknownId) {
      g_unknown.clear();
      g_unknownId = 0;
    }
    break;
  }
  default:
    break;
  }
  return true;
}

// --- the virtual pad for tests ---

enum class Step { Attach, Detach, Button, Axis };
struct ScriptItem {
  int pad;  // 0 pad=, 1 pad2=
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

// pad= and pad2=: a second player's.
struct VirtualPad {
  SDL_JoystickID id = 0;
  SDL_Joystick* joystick = nullptr;
  bool held[SDL_GAMEPAD_BUTTON_COUNT]{};
  Sint16 axes[SDL_GAMEPAD_AXIS_COUNT]{};
};
VirtualPad g_virtuals[2];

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

void attach(VirtualPad& v, int kind) {
  if (v.joystick != nullptr) {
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
  v.id = SDL_AttachVirtualJoystick(&desc);
  v.joystick = v.id != 0 ? SDL_OpenJoystick(v.id) : nullptr;
  std::fprintf(stderr, "pad: attached %s (%s)\n", kKinds[kind].label, v.joystick != nullptr ? "ok" : SDL_GetError());
  std::fill(std::begin(v.held), std::end(v.held), false);
  std::fill(std::begin(v.axes), std::end(v.axes), static_cast<Sint16>(0));
  if (v.joystick != nullptr) {
    SDL_SetJoystickVirtualAxis(v.joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
    SDL_SetJoystickVirtualAxis(v.joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
  }
}

void detach(VirtualPad& v) {
  if (v.joystick == nullptr) {
    return;
  }
  SDL_CloseJoystick(v.joystick);
  SDL_DetachVirtualJoystick(v.id);
  v.joystick = nullptr;
  v.id = 0;
  std::fprintf(stderr, "pad: detached\n");
}

// The script's buttons and sticks of one of them, as of `frame`.
void playScript(int pad, int frame) {
  VirtualPad& v = g_virtuals[pad];
  if (v.joystick == nullptr) {
    return;
  }
  bool held[SDL_GAMEPAD_BUTTON_COUNT]{};
  int axes[SDL_GAMEPAD_AXIS_COUNT]{};
  axes[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] = axes[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] = SDL_JOYSTICK_AXIS_MIN;
  for (const ScriptItem& item : g_script) {
    if (item.pad != pad || frame < item.frame || frame >= item.frame + item.frames) {
      continue;
    }
    if (item.step == Step::Button) {
      held[item.what] = true;
    } else if (item.step == Step::Axis) {
      axes[item.what] = item.value;
    }
  }
  for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b) {
    if (held[b] != v.held[b]) {
      SDL_SetJoystickVirtualButton(v.joystick, b, held[b]);
      v.held[b] = held[b];
    }
  }
  for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; ++a) {
    if (axes[a] != v.axes[a]) {
      SDL_SetJoystickVirtualAxis(v.joystick, a, static_cast<Sint16>(axes[a]));
      v.axes[a] = static_cast<Sint16>(axes[a]);
    }
  }
}

void runScript(int frame) {
  for (const ScriptItem& item : g_script) {
    if (item.frame > g_scriptDone && item.frame <= frame) {
      if (item.step == Step::Attach) {
        attach(g_virtuals[item.pad], item.what);
      } else if (item.step == Step::Detach) {
        detach(g_virtuals[item.pad]);
      }
    }
  }
  for (const int at : g_keyboardFrames) {
    if (at > g_scriptDone && at <= frame) {
      setUsed(false);
    }
  }
  g_scriptDone = std::max(g_scriptDone, frame);
  for (int i = 0; i < static_cast<int>(std::size(g_virtuals)); ++i) {
    playScript(i, frame);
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
    int count = 0;
    SDL_JoystickID* ids = SDL_GetJoysticks(&count);
    for (int i = 0; ids != nullptr && i < count; ++i) {
      noteUnknown(ids[i]);
    }
    SDL_free(ids);
  }
}

void loadPadMappings(const std::string& userDir) {
  const std::filesystem::path path = std::filesystem::path{userDir} / "gamecontrollerdb.txt";
  std::error_code ec;
  if (userDir.empty() || !std::filesystem::exists(path, ec)) {
    return;
  }
  const int added = SDL_AddGamepadMappingsFromFile(path.string().c_str());
  if (added < 0) {
    std::fprintf(stderr, "controller: can't read %s: %s\n", path.string().c_str(), SDL_GetError());
  } else {
    std::fprintf(stderr, "controller: %d mappings from %s\n", added, path.string().c_str());
  }
}

bool gameCubePad() { return g_detected.load() == PadFamily::GameCube; }

std::string padName() {
  if (const SDL_JoystickID active = g_active.load(); active != 0) {
    return nameOf(active);
  }
  int count = 0;
  SDL_JoystickID* ids = SDL_WasInit(SDL_INIT_GAMEPAD) ? SDL_GetGamepads(&count) : nullptr;
  const std::string name = ids != nullptr && count > 0 ? nameOf(ids[0]) : std::string();
  SDL_free(ids);
  return name;
}

std::string unknownPadName() {
  std::lock_guard lock{g_unknownLock};
  return g_unknown;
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
  // The first controller is player 1's, the next ones the players' after him, in the order they come. In a campaign
  // level, where there's one player, the one that plays is the one last used. Not in the menus: there every port is
  // heard, and another player's button joins a match.
  using aurora::pad::PortAssignment;
  static bool portsSet = false;
  if (!portsSet && SDL_WasInit(SDL_INIT_GAMEPAD)) {
    portsSet = true;
    for (uint32_t port = 0; port < 4; ++port) {
      if (aurora::pad::port_preference(port).state != PortAssignment::Auto) {
        aurora::pad::set_port_auto(port);
      }
    }
  }
  const SDL_JoystickID active = g_active.load();
  if (active != 0 && pcGameMultiplayer() == 0 && bindingsContext() != PC_INPUT_MENU) {
    // Only if it isn't there already: a port given a controller ignores the sticks held at the time.
    const auto source = aurora::input::source_for_gamepad(active);
    if (aurora::pad::port_controller(0) != source && aurora::pad::set_port_controller(0, source)) {
      for (uint32_t port = 1; port < 4; ++port) {
        aurora::pad::set_port_auto(port);
      }
    }
  } else if (active == 0 && aurora::pad::port_preference(0).state == PortAssignment::Controller) {
    aurora::pad::set_port_auto(0);
  }
  // Each shakes as the setting says: set as soon as a controller is in a port, not at its first use, as this too makes
  // the port ignore the sticks held then.
  static aurora::input::SourceId shaken[4]{};
  static int vibration = -1;
  const int wanted = padSettings().vibration;
  const auto strength = static_cast<u16>(std::clamp(wanted, 0, 100) * 65535 / 100);
  for (uint32_t port = 0; port < 4; ++port) {
    const auto source = aurora::pad::port_controller(port);
    if (source != 0 && (source != shaken[port] || wanted != vibration)) {
      PADSetRumbleIntensity(port, strength, strength);
    }
    shaken[port] = source;
  }
  vibration = wanted;
  updatePadPlay();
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
    const auto set = [&](ImGuiConfigFlags flag, bool on) {
      io.ConfigFlags = on ? (io.ConfigFlags | flag) : (io.ConfigFlags & ~flag);
    };
    set(ImGuiConfigFlags_NoMouseCursorChange, hide);
    set(ImGuiConfigFlags_NavEnableGamepad, padNavigates());
  }
}

bool addPadScript(int frame, int frames, const std::string& item) {
  const int pad = item.rfind("pad2=", 0) == 0 ? 1 : 0;
  if (pad == 0 && item.rfind("pad=", 0) != 0) {
    return false;
  }
  const std::string what = item.substr(item.find('=') + 1);
  if (what.rfind("attach:", 0) == 0) {
    for (int i = 0; i < static_cast<int>(std::size(kKinds)); ++i) {
      if (what.substr(7) == kKinds[i].name) {
        g_script.push_back({pad, frame, 1, Step::Attach, i, 0});
        return true;
      }
    }
    return false;
  }
  if (what == "detach") {
    g_script.push_back({pad, frame, 1, Step::Detach, 0, 0});
    return true;
  }
  if (what == "lt" || what == "rt") {
    g_script.push_back({pad, frame, frames, Step::Axis,
                        what == "lt" ? SDL_GAMEPAD_AXIS_LEFT_TRIGGER : SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,
                        SDL_JOYSTICK_AXIS_MAX});
    return true;
  }
  if (what == "drift") {
    g_script.push_back({pad, frame, frames, Step::Axis, SDL_GAMEPAD_AXIS_LEFTX, 3000});
    return true;
  }
  for (const ButtonName& button : kButtons) {
    if (what == button.name) {
      g_script.push_back({pad, frame, frames, Step::Button, button.button, 0});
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
          {pad, frame, frames, Step::Axis, axis.axis, what.back() == '+' ? SDL_JOYSTICK_AXIS_MAX : SDL_JOYSTICK_AXIS_MIN});
      return true;
    }
  }
  return false;
}

bool padScripted() { return !g_script.empty(); }

bool padNavigates() {
  static bool paused = false;
  if (listeningForInput()) {
    paused = true;
  } else if (paused) {
    SDL_Gamepad* pad = SDL_GetGamepadFromID(g_active.load());
    bool held = false;
    for (int b = 0; pad != nullptr && b < SDL_GAMEPAD_BUTTON_COUNT; ++b) {
      held |= SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(b));
    }
    paused = held;
  }
  return !paused;
}

bool virtualPadAttached() { return g_virtuals[0].joystick != nullptr || g_virtuals[1].joystick != nullptr; }

bool virtualPadHolds(int button) {
  return button >= 0 && button < SDL_GAMEPAD_BUTTON_COUNT &&
         std::any_of(std::begin(g_virtuals), std::end(g_virtuals),
                     [&](const VirtualPad& v) {  // as SDL has it by now, so in the order a real one's presses come
                       return v.joystick != nullptr && SDL_GetGamepadButton(SDL_GetGamepadFromID(v.id),
                                                                            static_cast<SDL_GamepadButton>(button));
                     });
}

void noteScriptedKeyboard(int frame) { g_keyboardFrames.push_back(frame); }

void notePadEventForTest(bool pad, int gamepadType) {
  if (pad) {
    setDetected(familyOf(static_cast<SDL_GamepadType>(gamepadType), 0, 0));
  }
  setUsed(pad);
}

}  // namespace pc
