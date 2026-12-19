// Key bindings: keys and mouse buttons to the game's actions (pc/input.h).
//
// Two sets: the player's, while the player is in play (alive and updated since the last input update, with no
// pause, death or intro screen up), and the menus', otherwise (the front end, the pause screen, death). On the pause screen the player's pause keys also work,
// as START, which resumes, in place of anything the menus bind them to. A key held when the context changes does
// nothing until it is released, so the Escape that pauses doesn't also resume.
//
// The real keyboard and mouse are followed through an SDL event watch, so a tap shorter than a game frame still
// counts for one input update. With --press, scripted keys replace them and are held by frame number, so lockstep
// runs stay reproducible.

#include "bindings.hpp"
#include "parity.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_scancode.h>
#include <pc/input.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string_view>
#include <vector>

namespace pc {
namespace {

// Inputs: SDL's scancodes, then the mouse buttons, then the wheel's two directions.
constexpr int kMouse = SDL_SCANCODE_COUNT;  // + SDL_BUTTON_LEFT - 1 ...
constexpr int kWheelUp = kMouse + 5;
constexpr int kWheelDown = kWheelUp + 1;
constexpr int kInputs = kWheelDown + 1;

// A wheel notch holds its input for this many input updates, then lets go for one, so a key that acts once per
// press acts once per notch, and zooming moves a step.
constexpr int kWheelHold = 4;

enum class Kind {
  Key,   // one of the game's keys (CInputManager::GetValue)
  Axis,  // half of one of the keyboard's stick axes: 0 strafe, 1 move, 2 turn, 3 look
  Pc,    // a PC_ACTION_*: no game key of its own
};

struct Action {
  bool play;  // the player's set, or the menus'
  const char* name;
  Kind kind;
  int target;  // the game's key, the axis, or the PC_ACTION_* bit
  int sign;    // Axis: which way
  const char* defaults;
  const char* help;
};

// The game's keys, from player.cpp (CPlayerObject::BeginUpdate), Pause.cpp, IStudio.cpp and the controller
// layouts' movement names (ConfigGC.cpp, the shell's text 741-755).
constexpr Action kActions[] = {
    {true, "forward", Kind::Axis, 1, 1, "W", "move forward (MOVE)"},
    {true, "back", Kind::Axis, 1, -1, "S", "move back"},
    {true, "strafe_left", Kind::Axis, 0, -1, "A", "step left (STRAFE)"},
    {true, "strafe_right", Kind::Axis, 0, 1, "D", "step right"},
    {true, "turn_left", Kind::Axis, 2, -1, "Left", "turn left, as the C stick does (TURN); the mouse turns too"},
    {true, "turn_right", Kind::Axis, 2, 1, "Right", "turn right"},
    {true, "look_up", Kind::Axis, 3, 1, "Up", "look up (LOOK)"},
    {true, "look_down", Kind::Axis, 3, -1, "Down", "look down"},
    {true, "fire", Kind::Key, 14, 0, "Mouse1", "fire, or throw a grenade in hand (FIRE)"},
    {true, "aim", Kind::Key, 16, 0, "Mouse2", "aim or look through the scope, while held (AIM)"},
    {true, "jump", Kind::Key, 11, 0, "Space", "jump (JUMP)"},
    {true, "crouch", Kind::Key, 12, 0, "Left Ctrl, Right Ctrl, C", "crouch, or stand up again (CROUCH)"},
    {true, "use", Kind::Key, 13, 0, "E", "open, pick up, use (ACTION)"},
    {true, "reload", Kind::Key, 15, 0, "R", "reload (RELOAD)"},
    {true, "melee", Kind::Key, 21, 0, "Q", "hit with the weapon (MELEE)"},
    {true, "grenade", Kind::Pc, PC_ACTION_GRENADE, 0, "F",
     "throw a grenade: switch to it, throw when the pin is pulled and the key is let go, switch back"},
    {true, "next_weapon", Kind::Key, 19, 0, "Wheel Down", "next weapon (NEXT WEAPON)"},
    {true, "previous_weapon", Kind::Key, 20, 0, "Wheel Up", "previous weapon (PREV. WEAPON)"},
    {true, "weapon_1", Kind::Pc, PC_ACTION_WEAPON(1), 0, "1", "the first weapon carried, in next weapon's order"},
    {true, "weapon_2", Kind::Pc, PC_ACTION_WEAPON(2), 0, "2", "the second"},
    {true, "weapon_3", Kind::Pc, PC_ACTION_WEAPON(3), 0, "3", ""},
    {true, "weapon_4", Kind::Pc, PC_ACTION_WEAPON(4), 0, "4", ""},
    {true, "weapon_5", Kind::Pc, PC_ACTION_WEAPON(5), 0, "5", ""},
    {true, "weapon_6", Kind::Pc, PC_ACTION_WEAPON(6), 0, "6", ""},
    {true, "weapon_7", Kind::Pc, PC_ACTION_WEAPON(7), 0, "7", ""},
    {true, "weapon_8", Kind::Pc, PC_ACTION_WEAPON(8), 0, "8", ""},
    {true, "weapon_9", Kind::Pc, PC_ACTION_WEAPON(9), 0, "9", ""},
    {true, "zoom_in", Kind::Key, 142, 0, "Wheel Up", "zoom the sniper scope in, while looking through it"},
    {true, "zoom_out", Kind::Key, 143, 0, "Wheel Down", "zoom it out"},
    {true, "center_view", Kind::Key, 22, 0, "V", "level the view (CENTER VIEW)"},
    {true, "hint", Kind::Key, 126, 0, "Tab", "call HQ for a hint"},
    {true, "pause", Kind::Key, 121, 0, "Escape", "pause (START)"},
    {false, "up", Kind::Key, 123, 0, "Up, W", "up (the control pad)"},
    {false, "down", Kind::Key, 124, 0, "Down, S", "down"},
    {false, "left", Kind::Key, 125, 0, "Left, A", "left"},
    {false, "right", Kind::Key, 126, 0, "Right, D", "right"},
    {false, "accept", Kind::Key, 128, 0, "Return, Keypad Enter, Space", "accept (A)"},
    {false, "back", Kind::Key, 127, 0, "Escape, Backspace", "go back (B)"},
    {false, "start", Kind::Key, 121, 0, "P", "START, as the screens name it"},
    {false, "x", Kind::Key, 130, 0, "X", "X, as the screens name it"},
    {false, "y", Kind::Key, 129, 0, "Y", "Y"},
    {false, "z", Kind::Key, 132, 0, "Z", "Z"},
    {false, "l", Kind::Key, 133, 0, "Q", "L"},
    {false, "r", Kind::Key, 134, 0, "E", "R"},
};
constexpr int kActionCount = static_cast<int>(sizeof(kActions) / sizeof(kActions[0]));

constexpr int findAction(const char* name, bool play) {
  for (int i = 0; i < kActionCount; ++i) {
    if (kActions[i].play == play && std::string_view{kActions[i].name} == name) {
      return i;
    }
  }
  return -1;
}
constexpr int kPause = findAction("pause", true);
static_assert(kPause >= 0);

// The game key each of the keyboard's stick axes drives, as the default layout maps the sticks (input.cpp's
// g_config_keymap): strafe from the main stick's X, move from its Y, turn from the C stick's X, look from its Y.
constexpr int kAxisKeys[4] = {8, 7, 9, 10};

std::vector<int> g_bound[kActionCount];

std::mutex g_lock;
bool g_down[kInputs]{};     // real inputs held
bool g_latched[kInputs]{};  // and pressed since the last input update
int g_wheelNotches[2]{};    // notches not yet played: up, down
int g_wheelPhase[2]{};
float g_wheelRest = 0.0f;
bool g_real = false;

struct ScriptedKey {
  int frame;
  int frames;
  int input;
};
std::vector<ScriptedKey> g_scripted;
int g_frame = 0;

// The game thread's view, from the last input update.
int g_context = PC_INPUT_MENU;
bool g_suppressed[kInputs]{};

std::string lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
  return text;
}

std::string trim(const std::string& text) {
  const size_t begin = text.find_first_not_of(" \t\r\n");
  if (begin == std::string::npos) {
    return {};
  }
  return text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
}

int inputFromName(const std::string& name) {
  const std::string text = lower(name);
  for (int button = 1; button <= 5; ++button) {
    if (text == "mouse" + std::to_string(button)) {
      return kMouse + button - 1;
    }
  }
  if (text == "wheel up" || text == "wheelup") {
    return kWheelUp;
  }
  if (text == "wheel down" || text == "wheeldown") {
    return kWheelDown;
  }
  const SDL_Scancode code = SDL_GetScancodeFromName(name.c_str());
  return code == SDL_SCANCODE_UNKNOWN ? -1 : static_cast<int>(code);
}

std::string inputName(int input) {
  if (input >= kMouse && input < kWheelUp) {
    return "Mouse" + std::to_string(input - kMouse + 1);
  }
  if (input == kWheelUp) {
    return "Wheel Up";
  }
  if (input == kWheelDown) {
    return "Wheel Down";
  }
  return SDL_GetScancodeName(static_cast<SDL_Scancode>(input));
}

// "A, Left Ctrl": the inputs, or false at a name that is none.
bool parseInputs(const std::string& list, std::vector<int>* inputs, std::string* bad) {
  inputs->clear();
  std::stringstream stream{list};
  std::string name;
  while (std::getline(stream, name, ',')) {
    name = trim(name);
    if (name.empty()) {
      continue;
    }
    const int input = inputFromName(name);
    if (input < 0) {
      *bad = name;
      return false;
    }
    inputs->push_back(input);
  }
  return true;
}

void writeDefaults(const std::filesystem::path& path) {
  std::ofstream file{path};
  if (!file) {
    std::fprintf(stderr, "bindings: can't write %s\n", path.string().c_str());
    return;
  }
  file << "# Medal of Honor: Frontline: keys and mouse buttons.\n"
          "#\n"
          "#   action = key, key, ...\n"
          "#\n"
          "# Keys are named as SDL names them: A, 1, Space, Left Ctrl, Left Shift, Return, Escape, Tab, Up, F1,\n"
          "# Keypad 1 (https://wiki.libsdl.org/SDL3/SDL_Scancode). Mouse buttons: Mouse1 (left), Mouse2 (right),\n"
          "# Mouse3 (middle), Mouse4, Mouse5, Wheel Up, Wheel Down. Leave the right side empty for no key. An\n"
          "# action left out keeps its default. Delete this file to get the defaults back.\n"
          "#\n"
          "# [play] holds while you play; [menu] in the menus and on the pause screen, where the keys stand for\n"
          "# the controller's buttons the screens name. A controller works too, as its layout in the game's\n"
          "# options sets it.\n";
  bool play = false;
  for (int i = 0; i < kActionCount; ++i) {
    const Action& action = kActions[i];
    if (i == 0 || action.play != play) {
      play = action.play;
      file << "\n[" << (play ? "play" : "menu") << "]\n";
    }
    if (action.help[0] != '\0') {
      file << "# " << action.help << "\n";
    }
    file << action.name << " = " << action.defaults << "\n";
  }
}

void hold(int input, bool down) {
  std::lock_guard lock{g_lock};
  g_down[input] = down;
  if (down) {
    g_latched[input] = true;
  }
}

bool SDLCALL watchEvents(void*, SDL_Event* event) {
  switch (event->type) {
  case SDL_EVENT_KEY_DOWN:
  case SDL_EVENT_KEY_UP:
    if (event->type == SDL_EVENT_KEY_DOWN && (event->key.mod & SDL_KMOD_ALT) != 0 &&
        (event->key.scancode == SDL_SCANCODE_RETURN || event->key.scancode == SDL_SCANCODE_KP_ENTER)) {
      break;  // Alt+Enter switches full screen (window_state.cpp); it isn't also Enter
    }
    if (!event->key.repeat && event->key.scancode > SDL_SCANCODE_UNKNOWN && event->key.scancode < SDL_SCANCODE_COUNT) {
      hold(event->key.scancode, event->type == SDL_EVENT_KEY_DOWN);
    }
    break;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (event->button.which != SDL_TOUCH_MOUSEID && event->button.button >= 1 && event->button.button <= 5) {
      hold(kMouse + event->button.button - 1, event->type == SDL_EVENT_MOUSE_BUTTON_DOWN);
    }
    break;
  case SDL_EVENT_MOUSE_WHEEL: {
    std::lock_guard lock{g_lock};
    float y = event->wheel.y;
    if (event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
      y = -y;
    }
    g_wheelRest += y;
    while (std::fabs(g_wheelRest) >= 1.0f) {
      const int direction = g_wheelRest > 0.0f ? 0 : 1;
      g_wheelNotches[direction] = std::min(g_wheelNotches[direction] + 1, 3);
      g_wheelRest += direction == 0 ? -1.0f : 1.0f;
    }
    break;
  }
  case SDL_EVENT_WINDOW_FOCUS_LOST: {
    std::lock_guard lock{g_lock};
    std::fill(std::begin(g_down), std::end(g_down), false);
    break;
  }
  default:
    break;
  }
  return true;
}

// The inputs held for this input update. take: it is one, so latched presses and wheel notches are used up.
void sample(bool now[kInputs], bool take) {
  std::lock_guard lock{g_lock};
  if (!g_real) {
    std::fill(now, now + kInputs, false);
    for (const ScriptedKey& key : g_scripted) {
      if (g_frame >= key.frame && g_frame < key.frame + key.frames) {
        now[key.input] = true;
      }
    }
    return;
  }
  for (int i = 0; i < kInputs; ++i) {
    now[i] = g_down[i] || g_latched[i];
  }
  for (int direction = 0; direction < 2; ++direction) {
    int phase = g_wheelPhase[direction];
    if (phase == 0 && g_wheelNotches[direction] > 0) {
      phase = kWheelHold + 1;
      if (take) {
        --g_wheelNotches[direction];
      }
    }
    now[kWheelUp + direction] = phase > 1;
    if (take && phase > 0) {
      g_wheelPhase[direction] = phase - 1;
    }
  }
  if (take) {
    std::fill(std::begin(g_latched), std::end(g_latched), false);
  }
}

bool held(int action, const bool now[kInputs]) {
  for (int input : g_bound[action]) {
    if (now[input] && !g_suppressed[input]) {
      return true;
    }
  }
  return false;
}

// The keyboard's stick axes as a controller's sticks, clamped as the game clamps them (ipad.cpp).
PADStatus sticks(const int axes[4]) {
  PADStatus pads[PAD_CHANMAX]{};
  const auto full = [](int axis) { return static_cast<s8>(std::clamp(axis, -1, 1) * 127); };
  pads[0].stickX = full(axes[0]);
  pads[0].stickY = full(axes[1]);
  pads[0].substickX = full(axes[2]);
  pads[0].substickY = full(axes[3]);
  PADClamp(pads);
  return pads[0];
}

}  // namespace

void loadBindings(const std::string& userDir) {
  for (int i = 0; i < kActionCount; ++i) {
    std::string bad;
    if (!parseInputs(kActions[i].defaults, &g_bound[i], &bad)) {
      std::fprintf(stderr, "bindings: default for %s names no key: %s\n", kActions[i].name, bad.c_str());
    }
  }
  if (userDir.empty()) {
    return;
  }
  const std::filesystem::path path = std::filesystem::path{userDir} / "bindings.ini";
  std::ifstream file{path};
  if (!file) {
    writeDefaults(path);
    return;
  }
  std::string line;
  int number = 0;
  int section = -1;  // 1 play, 0 menu
  while (std::getline(file, line)) {
    ++number;
    line = trim(line);
    if (line.empty() || line[0] == '#' || line[0] == ';') {
      continue;
    }
    const auto report = [&](const std::string& why) {
      std::fprintf(stderr, "%s:%d: %s, ignored: %s\n", path.string().c_str(), number, why.c_str(), line.c_str());
    };
    if (line.front() == '[' && line.back() == ']') {
      const std::string name = lower(trim(line.substr(1, line.size() - 2)));
      section = name == "play" ? 1 : name == "menu" ? 0 : -1;
      if (section < 0) {
        report("no such section (play or menu)");
      }
      continue;
    }
    const size_t equals = line.find('=');
    if (equals == std::string::npos) {
      report("not action = keys");
      continue;
    }
    if (section < 0) {
      report("not in [play] or [menu]");
      continue;
    }
    const std::string name = lower(trim(line.substr(0, equals)));
    int found = -1;
    for (int i = 0; i < kActionCount; ++i) {
      if (kActions[i].play == (section == 1) && name == kActions[i].name) {
        found = i;
      }
    }
    if (found < 0) {
      report("no such action");
      continue;
    }
    std::vector<int> inputs;
    std::string bad;
    if (!parseInputs(line.substr(equals + 1), &inputs, &bad)) {
      report("no key named " + bad);
      continue;
    }
    g_bound[found] = inputs;
  }
}

void initBindings() {
  g_real = true;
  SDL_AddEventWatch(watchEvents, nullptr);
}

bool addScriptedKey(int frame, int frames, const std::string& name) {
  const int input = inputFromName(name);
  if (input < 0) {
    return false;
  }
  g_scripted.push_back({frame, frames, input});
  return true;
}

void setBindingsFrame(int frame) {
  std::lock_guard lock{g_lock};
  g_frame = frame;
}

bool keyboardLook(PADStatus* pad) {
  bool now[kInputs];
  sample(now, false);
  int axes[4]{};
  bool any = false;
  {
    std::lock_guard lock{g_lock};
    if (g_context != PC_INPUT_PLAY) {
      return false;
    }
    for (int i = 0; i < kActionCount; ++i) {
      const Action& action = kActions[i];
      if (action.play && action.kind == Kind::Axis && action.target >= 2 && held(i, now)) {
        axes[action.target] += action.sign;
        any = true;
      }
    }
  }
  if (any) {
    *pad = sticks(axes);
  }
  return any;
}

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

}  // namespace pc

extern "C" BOOL pcInputKeys(int context, PCInputKeys* out) {
  using namespace pc;
  if (parityInput()) {
    return FALSE;  // --input-script plays the controllers alone
  }
  bool now[kInputs];
  sample(now, true);
  std::memset(out, 0, sizeof(*out));
  int axes[4]{};
  bool any = false;
  {
    std::lock_guard lock{g_lock};
    if (context != g_context) {
      g_context = context;
      for (int i = 0; i < kInputs; ++i) {
        g_suppressed[i] = now[i];
      }
      g_wheelNotches[0] = g_wheelNotches[1] = 0;
    }
    for (int i = 0; i < kInputs; ++i) {
      if (!now[i]) {
        g_suppressed[i] = false;
      }
    }
    // On the pause screen, the pause keys are START and nothing else.
    bool pauseKeys[kInputs]{};
    if (context == PC_INPUT_PAUSE) {
      for (int input : g_bound[kPause]) {
        pauseKeys[input] = true;
      }
    }
    for (int i = 0; i < kActionCount; ++i) {
      const Action& action = kActions[i];
      bool active = false;
      if (context == PC_INPUT_PLAY) {
        active = action.play && held(i, now);
      } else if (i == kPause) {
        active = context == PC_INPUT_PAUSE && held(i, now);
      } else if (!action.play) {
        for (int input : g_bound[i]) {
          active |= now[input] && !g_suppressed[input] && !pauseKeys[input];
        }
      }
      if (!active) {
        continue;
      }
      any = true;
      switch (action.kind) {
      case Kind::Key:
        out->down[action.target] = 1;
        break;
      case Kind::Axis:
        axes[action.target] += action.sign;
        break;
      case Kind::Pc:
        out->actions |= static_cast<u32>(action.target);
        break;
      }
    }
  }
  if (axes[0] != 0 || axes[1] != 0 || axes[2] != 0 || axes[3] != 0) {
    const PADStatus pad = sticks(axes);
    for (unsigned axis = 0; axis < 4; ++axis) {
      if (axes[axis] != 0) {
        out->analog[kAxisKeys[axis]] = std::max<u8>(analogByte(pad, axis), 1);  // 0 means none
      }
    }
  }
  return any ? TRUE : FALSE;
}
