#include "settings_overlay.hpp"
#include "keyboard.hpp"

#include "bindings.hpp"
#include "menu_mouse.hpp"
#include "mouse.hpp"
#include "pad_devices.hpp"

#include <dolphin/pad.h>

#include <algorithm>
#include <cstdlib>
#include <vector>

namespace pc {
namespace {

// Full stick. Aurora's PADClamp, which the game calls after every PADRead (ipad.cpp), takes a PC range of ±127 down
// to the GameCube's clamped range (main stick ±72, C stick ±59), so 127 is a pad pushed all the way.
constexpr s8 kStick = 127;

struct Press {
  int frame;
  int frames;  // how long it's held
  u16 button;
  s8 lookX;
  s8 lookY;
  s8 moveX;
  s8 moveY;
};

struct Name {
  const char* name;
  u16 button;
  s8 lookX = 0;  // the C stick, which turns the view
  s8 lookY = 0;
  s8 moveX = 0;  // the main stick, which moves the player
  s8 moveY = 0;
};

constexpr Name kNames[] = {
    {"start", PAD_BUTTON_START}, {"a", PAD_BUTTON_A},       {"b", PAD_BUTTON_B},       {"x", PAD_BUTTON_X},
    {"y", PAD_BUTTON_Y},         {"z", PAD_TRIGGER_Z},      {"l", PAD_TRIGGER_L},      {"r", PAD_TRIGGER_R},
    {"up", PAD_BUTTON_UP},       {"down", PAD_BUTTON_DOWN}, {"left", PAD_BUTTON_LEFT}, {"right", PAD_BUTTON_RIGHT},
    {"lookleft", 0, -kStick, 0}, {"lookright", 0, kStick, 0}, {"lookup", 0, 0, kStick}, {"lookdown", 0, 0, -kStick},
    {"forward", 0, 0, 0, 0, kStick},     {"back", 0, 0, 0, 0, -kStick},
    {"strafeleft", 0, 0, 0, -kStick, 0}, {"straferight", 0, 0, 0, kStick, 0},
};

constexpr int kPressFrames = 6;

std::vector<Press> g_presses;

// Scripted mouse motion: counts, all of it at its frame.
struct MouseMove {
  int frame;
  double x;
  double y;
};
std::vector<MouseMove> g_mouseMoves;
int g_mouseDone = -1;  // moves up to this frame have been made

// Scripted pointer positions in menus, in the game's 640x448: "pointer=X/Y".
struct PointerMove {
  int frame;
  float x;
  float y;
};
std::vector<PointerMove> g_pointerMoves;

bool parsePointer(const std::string& what, int frame) {
  if (what.rfind("pointer=", 0) != 0) {
    return false;
  }
  const char* text = what.c_str() + 8;
  char* end = nullptr;
  const float x = std::strtof(text, &end);
  if (end == text || *end != '/') {
    return false;
  }
  const char* second = end + 1;
  const float y = std::strtof(second, &end);
  if (end == second || *end != '\0') {
    return false;
  }
  g_pointerMoves.push_back({frame, x, y});
  useScriptedMenuPointer();
  return true;
}

// "mousex=N" or "mousey=N", N a signed number of counts.
bool parseMouseMove(const std::string& what, int frame) {
  const bool x = what.rfind("mousex=", 0) == 0;
  if (!x && what.rfind("mousey=", 0) != 0) {
    return false;
  }
  const char* text = what.c_str() + 7;
  char* end = nullptr;
  const double counts = std::strtod(text, &end);
  if (end == text || *end != '\0') {
    return false;
  }
  g_mouseMoves.push_back({frame, x ? counts : 0.0, x ? 0.0 : counts});
  return true;
}

}  // namespace

bool setScriptedPresses(const std::string& list) {
  size_t at = 0;
  while (at < list.size()) {
    size_t end = list.find(',', at);
    if (end == std::string::npos) {
      end = list.size();
    }
    const std::string item = list.substr(at, end - at);
    at = end + 1;
    char* rest = nullptr;
    const long frame = std::strtol(item.c_str(), &rest, 10);
    if (rest == item.c_str() || frame < 0) {
      return false;
    }
    int frames = kPressFrames;
    if (*rest == '-') {  // FROM-TO: held from FROM through TO
      char* to = nullptr;
      const long last = std::strtol(rest + 1, &to, 10);
      if (to == rest + 1 || last < frame) {
        return false;
      }
      frames = static_cast<int>(last - frame + 1);
      rest = to;
    }
    if (*rest != ':') {
      return false;
    }
    if (addPadScript(static_cast<int>(frame), frames, rest + 1)) {  // the virtual controller's (pad_devices.hpp)
      continue;
    }
    if (parseMouseMove(rest + 1, static_cast<int>(frame))) {
      noteScriptedKeyboard(static_cast<int>(frame));
      g_presses.push_back({static_cast<int>(frame), 0, 0, 0, 0, 0, 0});  // scripted from here on: the keyboard is replaced
      continue;
    }
    const std::string what = rest + 1;
    if (parsePointer(what, static_cast<int>(frame))) {
      noteScriptedKeyboard(static_cast<int>(frame));
      g_presses.push_back({static_cast<int>(frame), 0, 0, 0, 0, 0, 0});
      continue;
    }
    if (what.rfind("ui=", 0) == 0) {  // the settings overlay's, not the game's
      if (!addOverlayScript(static_cast<int>(frame), what.substr(3))) {
        return false;
      }
      continue;
    }
    if (what.rfind("key=", 0) == 0) {
      if (!addScriptedKey(static_cast<int>(frame), frames, what.substr(4))) {
        return false;
      }
      noteScriptedKeyboard(static_cast<int>(frame));
      g_presses.push_back({static_cast<int>(frame), 0, 0, 0, 0, 0, 0});
      continue;
    }
    const Name* found = nullptr;
    for (const Name& name : kNames) {
      if (name.name == std::string(rest + 1)) {
        found = &name;
      }
    }
    if (found == nullptr) {
      return false;
    }
    g_presses.push_back(
        {static_cast<int>(frame), frames, found->button, found->lookX, found->lookY, found->moveX, found->moveY});
  }
  return true;
}

bool scriptedInput() { return !g_presses.empty(); }

void rebootKeyboardPad() { g_mouseDone = -1; }

void updateKeyboardPad(int frame) {
  setBindingsFrame(frame);
  for (const MouseMove& move : g_mouseMoves) {
    if (move.frame > g_mouseDone && move.frame <= frame) {
      addScriptedMouseMotion(move.x, move.y);
    }
  }
  for (const PointerMove& move : g_pointerMoves) {
    if (move.frame > g_mouseDone && move.frame <= frame) {
      setScriptedMenuPointer(move.x, move.y);
    }
  }
  g_mouseDone = std::max(g_mouseDone, frame);
  if (!g_presses.empty()) {
    PADStatus pad{};
    for (const Press& press : g_presses) {
      if (frame >= press.frame && frame < press.frame + press.frames) {
        pad.button |= press.button;
        pad.substickX = static_cast<s8>(std::clamp(pad.substickX + press.lookX, -128, 127));  // presses can overlap
        pad.substickY = static_cast<s8>(std::clamp(pad.substickY + press.lookY, -128, 127));
        pad.stickX = static_cast<s8>(std::clamp(pad.stickX + press.moveX, -128, 127));
        pad.stickY = static_cast<s8>(std::clamp(pad.stickY + press.moveY, -128, 127));
      }
    }
    pad.triggerLeft = (pad.button & PAD_TRIGGER_L) ? 255 : 0;
    pad.triggerRight = (pad.button & PAD_TRIGGER_R) ? 255 : 0;
    pad.err = PAD_ERR_NONE;
    // A test's virtual controller (pad_devices.hpp) reaches the game while the script's own pad is idle.
    if (virtualPadAttached() && pad.button == 0 && pad.stickX == 0 && pad.stickY == 0 && pad.substickX == 0 &&
        pad.substickY == 0 && !overlayOpen()) {
      PADClearVirtualStatus(0);
      return;
    }
    PADSetVirtualStatus(0, &pad);
    return;
  }
  if (PADCount() != 0 && overlayOpen()) {
    // The settings are open (the controller's Back, or F1): the controller works them, not the game.
    PADStatus idle{};
    idle.err = PAD_ERR_NONE;
    PADSetVirtualStatus(0, &idle);
    return;
  }
  if (PADCount() != 0) {
    PADClearVirtualStatus(0);
    return;
  }
  // No controller: an idle one stands in, so the game finds one in port 1. The keyboard and mouse drive the game's
  // actions through their bindings (bindings.cpp), not through it.
  PADStatus pad{};
  pad.err = PAD_ERR_NONE;
  PADSetVirtualStatus(0, &pad);
}

}  // namespace pc
