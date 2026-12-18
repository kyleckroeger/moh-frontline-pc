#include "keyboard.hpp"

#include "mouse.hpp"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <dolphin/pad.h>

#include <algorithm>
#include <cstdlib>
#include <vector>

namespace pc {
namespace {

struct Key {
  SDL_Scancode code;
  u16 button;
};

constexpr Key kButtons[] = {
    {SDL_SCANCODE_RETURN, PAD_BUTTON_START}, {SDL_SCANCODE_SPACE, PAD_BUTTON_A},
    {SDL_SCANCODE_BACKSPACE, PAD_BUTTON_B},  {SDL_SCANCODE_X, PAD_BUTTON_X},
    {SDL_SCANCODE_C, PAD_BUTTON_Y},          {SDL_SCANCODE_Z, PAD_TRIGGER_Z},
    {SDL_SCANCODE_Q, PAD_TRIGGER_L},         {SDL_SCANCODE_E, PAD_TRIGGER_R},
    {SDL_SCANCODE_1, PAD_BUTTON_UP},         {SDL_SCANCODE_2, PAD_BUTTON_DOWN},
    {SDL_SCANCODE_3, PAD_BUTTON_LEFT},       {SDL_SCANCODE_4, PAD_BUTTON_RIGHT},
};

// Full stick. Aurora's PADClamp, which the game calls after every PADRead (ipad.cpp), takes a PC range of ±127 down
// to the GameCube's clamped range (main stick ±72, C stick ±59), so 127 is a pad pushed all the way.
constexpr s8 kStick = 127;

struct Press {
  int frame;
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
    if (rest == item.c_str() || *rest != ':' || frame < 0) {
      return false;
    }
    if (parseMouseMove(rest + 1, static_cast<int>(frame))) {
      g_presses.push_back({static_cast<int>(frame), 0, 0, 0, 0, 0});  // scripted from here on: the keyboard is replaced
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
    g_presses.push_back({static_cast<int>(frame), found->button, found->lookX, found->lookY, found->moveX, found->moveY});
  }
  return true;
}

bool scriptedInput() { return !g_presses.empty(); }

void updateKeyboardPad(int frame) {
  for (const MouseMove& move : g_mouseMoves) {
    if (move.frame > g_mouseDone && move.frame <= frame) {
      addScriptedMouseMotion(move.x, move.y);
    }
  }
  g_mouseDone = std::max(g_mouseDone, frame);
  if (!g_presses.empty()) {
    PADStatus pad{};
    for (const Press& press : g_presses) {
      if (frame >= press.frame && frame < press.frame + kPressFrames) {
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
    PADSetVirtualStatus(0, &pad);
    return;
  }
  if (PADCount() != 0) {
    PADClearVirtualStatus(0);
    return;
  }
  const bool* down = SDL_GetKeyboardState(nullptr);
  if (down == nullptr) {
    return;
  }
  const auto axis = [&](SDL_Scancode negative, SDL_Scancode positive) -> s8 {
    return static_cast<s8>((down[positive] ? kStick : 0) - (down[negative] ? kStick : 0));
  };
  PADStatus pad{};
  for (const Key& key : kButtons) {
    if (down[key.code]) {
      pad.button |= key.button;
    }
  }
  pad.stickX = axis(SDL_SCANCODE_A, SDL_SCANCODE_D);
  pad.stickY = axis(SDL_SCANCODE_S, SDL_SCANCODE_W);
  pad.substickX = axis(SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT);
  pad.substickY = axis(SDL_SCANCODE_DOWN, SDL_SCANCODE_UP);
  pad.triggerLeft = down[SDL_SCANCODE_Q] ? 255 : 0;
  pad.triggerRight = down[SDL_SCANCODE_E] ? 255 : 0;
  pad.err = PAD_ERR_NONE;
  PADSetVirtualStatus(0, &pad);
}

}  // namespace pc
