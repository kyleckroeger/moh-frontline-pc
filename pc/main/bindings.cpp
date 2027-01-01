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
#include "pad_devices.hpp"
#include "pad_play.hpp"
#include "quit_game.hpp"
#include "menu_mouse.hpp"
#include "parity.hpp"
#include "name_entry.hpp"
#include "screen_skip.hpp"
#include "settings.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_scancode.h>
#include <pc/input.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string_view>
#include <vector>

namespace pc {
namespace {

// Inputs: SDL's scancodes, then the mouse buttons, then the wheel's two directions.
constexpr int kMouse = kInputMouse1;  // + mouseIndex(SDL's button): Mouse1 left, Mouse2 right, Mouse3 middle, 4, 5
constexpr int kWheelUp = kInputWheelUp;
constexpr int kWheelDown = kInputWheelDown;
constexpr int kInputs = kInputPadEnd;  // the controller's after the wheel
static_assert(kInputMouse1 == SDL_SCANCODE_COUNT && kOverlayKey == SDL_SCANCODE_F1);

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
  const char* label;  // for the settings overlay
  Kind kind;
  int target;  // the game's key, the axis, or the PC_ACTION_* bit
  int sign;    // Axis: which way
  const char* defaults;
  const char* help;
};

// The game's keys, from player.cpp (CPlayerObject::BeginUpdate), Pause.cpp, IStudio.cpp and the controller
// layouts' movement names (ConfigGC.cpp, the shell's text 741-755).
constexpr Action kActions[] = {
    {true, "forward", "Move forward", Kind::Axis, 1, 1, "W", "move forward (MOVE)"},
    {true, "back", "Move back", Kind::Axis, 1, -1, "S", "move back"},
    {true, "strafe_left", "Step left", Kind::Axis, 0, -1, "A", "step left (STRAFE)"},
    {true, "strafe_right", "Step right", Kind::Axis, 0, 1, "D", "step right"},
    {true, "turn_left", "Turn left", Kind::Axis, 2, -1, "Left", "turn left, as the C stick does (TURN); the mouse turns too"},
    {true, "turn_right", "Turn right", Kind::Axis, 2, 1, "Right", "turn right"},
    {true, "look_up", "Look up", Kind::Axis, 3, 1, "Up", "look up (LOOK)"},
    {true, "look_down", "Look down", Kind::Axis, 3, -1, "Down", "look down"},
    {true, "fire", "Fire", Kind::Key, 14, 0, "Mouse1", "fire, or throw a grenade in hand (FIRE)"},
    {true, "aim", "Aim / scope", Kind::Key, 16, 0, "Mouse2", "aim or look through the scope, while held (AIM)"},
    {true, "jump", "Jump", Kind::Key, 11, 0, "Space", "jump (JUMP)"},
    {true, "crouch", "Crouch", Kind::Key, 12, 0, "Ctrl, C", "crouch, or stand up again (CROUCH)"},
    {true, "use", "Use", Kind::Key, 13, 0, "E", "open, pick up, use (ACTION)"},
    {true, "reload", "Reload", Kind::Key, 15, 0, "R", "reload (RELOAD)"},
    {true, "melee", "Melee", Kind::Key, 21, 0, "Q", "hit with the weapon (MELEE)"},
    {true, "next_weapon", "Next weapon", Kind::Key, 19, 0, "Wheel Down", "next weapon (NEXT WEAPON)"},
    {true, "previous_weapon", "Previous weapon", Kind::Key, 20, 0, "Wheel Up", "previous weapon (PREV. WEAPON)"},
    {true, "weapon_1", "Main weapon", Kind::Pc, PC_ACTION_WEAPON(1), 0, "1",
     "the rifle, submachine gun or machine gun; again for the next one carried"},
    {true, "weapon_2", "Pistol", Kind::Pc, PC_ACTION_WEAPON(2), 0, "2", "the pistol; again for the next one carried"},
    {true, "weapon_3", "Heavy / special", Kind::Pc, PC_ACTION_WEAPON(3), 0, "3",
     "the sniper rifle, shotgun, bazooka or Panzerschreck; again for the next one carried"},
    {true, "weapon_4", "Grenades", Kind::Pc, PC_ACTION_WEAPON(4), 0, "4",
     "switch to the grenades (Fire throws one); again for the other kind"},
    {true, "zoom_in", "Zoom in", Kind::Key, 142, 0, "Wheel Up", "zoom the sniper scope in, while looking through it"},
    {true, "zoom_out", "Zoom out", Kind::Key, 143, 0, "Wheel Down", "zoom it out"},
    {true, "center_view", "Level the view", Kind::Key, 22, 0, "V", "level the view (CENTER VIEW)"},
    {true, "hint", "Call HQ for a hint", Kind::Key, 126, 0, "Tab", "call HQ for a hint"},
    {true, "pause", "Pause", Kind::Key, 121, 0, "Escape", "pause (START)"},
    {false, "up", "Up", Kind::Key, 123, 0, "Up, W", "up (the control pad)"},
    {false, "down", "Down", Kind::Key, 124, 0, "Down, S", "down"},
    {false, "left", "Left", Kind::Key, 125, 0, "Left, A", "left"},
    {false, "right", "Right", Kind::Key, 126, 0, "Right, D", "right"},
    {false, "accept", "Accept (A)", Kind::Key, 128, 0, "Enter, Space", "accept (A)"},
    {false, "back", "Back (B)", Kind::Key, 127, 0, "Escape, Backspace", "go back (B)"},
    {false, "start", "Start", Kind::Key, 121, 0, "P", "START, as the screens name it"},
    {false, "x", "X", Kind::Key, 130, 0, "X", "X, as the screens name it"},
    {false, "y", "Y", Kind::Key, 129, 0, "Y", "Y"},
    {false, "z", "Z", Kind::Key, 132, 0, "Z", "Z"},
    {false, "l", "L", Kind::Key, 133, 0, "Q", "L"},
    {false, "r", "R", Kind::Key, 134, 0, "E", "R"},
};
constexpr int kActionCount = static_cast<int>(sizeof(kActions) / sizeof(kActions[0]));

// The controller's buttons for each action in the Modern layout, named by place (inputFromName's "Pad ..."). Up and
// Down zoom while a sniper scope is up, when the weapons can't be changed, as the game's own Up and Down do.
struct PadDefault {
  bool play;
  const char* name;
  const char* defaults;
};
constexpr PadDefault kPadDefaults[] = {
    {true, "fire", "Pad RT"},          {true, "aim", "Pad LT"},
    {true, "jump", "Pad South"},       {true, "crouch", "Pad East"},
    {true, "reload", "Pad West"},      {true, "use", "Pad North"},
    {true, "melee", "Pad RS"},         {true, "center_view", "Pad LS"},
    {true, "next_weapon", "Pad RB"},   {true, "previous_weapon", "Pad LB"},
    {true, "weapon_1", "Pad Up"},      {true, "weapon_2", "Pad Down"},
    {true, "weapon_3", "Pad Right"},   {true, "weapon_4", "Pad Left"},
    {true, "zoom_in", "Pad Up"},       {true, "zoom_out", "Pad Down"},
    {true, "hint", "Pad Back"},        {true, "pause", "Pad Start"},
    {false, "up", "Pad Up, Pad Stick Up"},          {false, "down", "Pad Down, Pad Stick Down"},
    {false, "left", "Pad Left, Pad Stick Left"},    {false, "right", "Pad Right, Pad Stick Right"},
    {false, "accept", "Pad South"},    {false, "back", "Pad East"},
    {false, "start", "Pad Start"},     {false, "x", "Pad West"},
    {false, "y", "Pad North"},         {false, "z", "Pad RB"},
    {false, "l", "Pad LT"},            {false, "r", "Pad RT"},
};
constexpr const char* padDefaultsOf(const Action& action) {
  for (const PadDefault& entry : kPadDefaults) {
    if (entry.play == action.play && std::string_view{entry.name} == action.name) {
      return entry.defaults;
    }
  }
  return "";
}

// The names of a controller's inputs in bindings.ini, from kInputPad0 on: SDL's buttons by place, the triggers, the
// left stick's ways.
constexpr const char* kPadNames[] = {
    "Pad South", "Pad East", "Pad West", "Pad North", "Pad Back", "Pad Guide", "Pad Start", "Pad LS", "Pad RS",
    "Pad LB", "Pad RB", "Pad Up", "Pad Down", "Pad Left", "Pad Right", "Pad Misc1", "Pad Paddle1", "Pad Paddle2",
    "Pad Paddle3", "Pad Paddle4", "Pad Touchpad", "Pad Misc2", "Pad Misc3", "Pad Misc4", "Pad Misc5", "Pad Misc6",
    "Pad LT", "Pad RT", "Pad Stick Up", "Pad Stick Down", "Pad Stick Left", "Pad Stick Right"};
static_assert(static_cast<int>(std::size(kPadNames)) == kInputPadEnd - kInputPad0);
static_assert(kInputPadLeftTrigger - kInputPad0 == SDL_GAMEPAD_BUTTON_COUNT);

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
constexpr int kCrouch = findAction("crouch", true);
static_assert(kCrouch >= 0);
std::atomic_bool g_crouchByPad{false};  // the last crouch came from the controller, not a key

// The game key each of the keyboard's stick axes drives, as the default layout maps the sticks (input.cpp's
// g_config_keymap): strafe from the main stick's X, move from its Y, turn from the C stick's X, look from its Y.
constexpr int kAxisKeys[4] = {8, 7, 9, 10};

std::vector<int> g_bound[kActionCount];
std::vector<int> g_padBound[kActionCount];  // the controller's buttons, in the Modern layout
std::filesystem::path g_file;   // bindings.ini, once loaded
std::atomic<unsigned> g_version{1};  // changes with every edit, for prompts that show keys

// The settings overlay: while it's open no key reaches the game, and keys held when it closes wait to be let go.
std::atomic_bool g_blocked{false};
// Listening for the key to bind: the next key, mouse button or wheel notch, kept here. Escape cancels.
std::atomic_bool g_listening{false};
std::atomic_bool g_listeningPad{false};  // for a controller's button, not a key
std::atomic_int g_heard{kNoInput};
bool g_resuppress = false;  // under g_lock: at the next input update, keys held then wait to be let go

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

// Left and right Ctrl, Shift and Alt are one key each, as are Enter and the keypad's Enter: the left one (Enter)
// stands for both, in bindings and in what is heard, and either physical key holds it.
constexpr int kKeyPairs[][2] = {{SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL},
                                {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT},
                                {SDL_SCANCODE_LALT, SDL_SCANCODE_RALT},
                                {SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER}};

int oneKey(int input) {
  for (const auto& pair : kKeyPairs) {
    if (input == pair[1]) {
      return pair[0];
    }
  }
  return input;
}

std::string trim(const std::string& text) {
  const size_t begin = text.find_first_not_of(" \t\r\n");
  if (begin == std::string::npos) {
    return {};
  }
  return text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
}

// "A, Ctrl": the inputs, or false at a name that is none. Repeats ("Left Ctrl, Right Ctrl": both Ctrl) count once.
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
    if (input < 0 || input == kOverlayKey) {
      *bad = input == kOverlayKey ? name + " (it opens the settings)" : name;
      return false;
    }
    if (std::find(inputs->begin(), inputs->end(), input) == inputs->end()) {
      inputs->push_back(input);
    }
  }
  return true;
}

std::string joinInputs(const std::vector<int>& inputs) {
  std::string text;
  for (int input : inputs) {
    text += (text.empty() ? "" : ", ") + inputName(input);
  }
  return text;
}

// Writes the bindings as they stand, with the comments that explain the file; beside the file, then moved over it.
bool writeFile(const std::filesystem::path& path) {
  std::filesystem::path temp = path;
  temp += ".new";
  {
    std::ofstream file{temp, std::ios::binary | std::ios::trunc};
    if (!file) {
      std::fprintf(stderr, "bindings: can't write %s\n", temp.string().c_str());
      return false;
    }
    file << "# Medal of Honor: Frontline: keys and mouse buttons.\n"
            "#\n"
            "#   action = key, key, ...\n"
            "#\n"
            "# Keys are named as SDL names them: A, 1, Space, Escape, Tab, Up, F2, Keypad 1\n"
            "# (https://wiki.libsdl.org/SDL3/SDL_Scancode). Ctrl, Shift and Alt are either one of the pair, and\n"
            "# Enter is either Enter key. Mouse buttons: Mouse1 (left), Mouse2 (right), Mouse3 (middle), Mouse4,\n"
            "# Mouse5, Wheel Up, Wheel Down. Up to two keys an action. Leave the right side empty for no key. An\n"
            "# action left out keeps its default. Delete this file to get the defaults back. F1 opens the\n"
            "# settings, where the keys can be changed too; it can't be bound.\n"
            "#\n"
            "# [play] holds while you play; [menu] in the menus and on the pause screen, where the keys stand for\n"
            "# the controller's buttons the screens name.\n"
            "#\n"
            "# [pad_play] is a controller's buttons in the Modern controller layout, by place whatever the controller\n"
            "# calls them: Pad South, East, West, North (A, B, X, Y on an Xbox controller), LB, RB, LT,\n"
            "# RT, LS, RS (the sticks pressed), Up, Down, Left, Right (the D-pad), Start, Back, Paddle1 to Paddle4,\n"
            "# Touchpad, Misc1 to Misc6. The sticks move and look; the menus use the buttons they show.\n";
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
      file << action.name << " = " << joinInputs(g_bound[i]) << "\n";
    }
    file << "\n[pad_play]\n";
    for (int i = 0; i < kActionCount; ++i) {
      if (padBindable(i)) {
        file << kActions[i].name << " = " << joinInputs(g_padBound[i]) << "\n";
      }
    }
    if (!file) {
      std::fprintf(stderr, "bindings: can't write %s\n", temp.string().c_str());
      return false;
    }
  }
  std::error_code ec;
  std::filesystem::rename(temp, path, ec);
  if (ec) {
    std::fprintf(stderr, "bindings: can't write %s: %s\n", path.string().c_str(), ec.message().c_str());
    return false;
  }
  return true;
}

// The keyboard layout (pc/input.h's PC_LAYOUT_*): what strafing while aiming does. The keys are the same in both.
std::atomic_int g_layout{PC_LAYOUT_CLASSIC};

// The keys the removed Lean keys layout moved from Classic's defaults (its Q and E leaned): a bindings.ini from it
// has these, which migrateLeanKeys puts back.
struct LayoutKey {
  const char* action;
  const char* keys;
};
constexpr LayoutKey kOldLeanKeys[] = {{"use", "F"}, {"melee", "V"}, {"center_view", ""}};

void setPadDefaults() {
  for (int i = 0; i < kActionCount; ++i) {
    std::string bad;
    if (!parseInputs(padDefaultsOf(kActions[i]), &g_padBound[i], &bad)) {
      std::fprintf(stderr, "bindings: default for %s names no button: %s\n", kActions[i].name, bad.c_str());
    }
  }
}

void setDefaults() {
  for (int i = 0; i < kActionCount; ++i) {
    std::string bad;
    if (!parseInputs(kActions[i].defaults, &g_bound[i], &bad)) {
      std::fprintf(stderr, "bindings: default for %s names no key: %s\n", kActions[i].name, bad.c_str());
    }
  }
}

void hold(int input, bool down) {
  std::lock_guard lock{g_lock};
  g_down[input] = down;
  if (down) {
    g_latched[input] = true;
  }
}

// Rebinding: a press is the input heard (bindings.hpp), not a press for the game.
bool heard(int input) {
  if (!g_listening.load() || (g_listeningPad.load() && input != SDL_SCANCODE_ESCAPE)) {
    return false;
  }
  g_heard = input == SDL_SCANCODE_ESCAPE ? kCancelled : oneKey(input);
  return true;
}

}  // namespace

int mouseInput(int sdlButton) {
  // Games number the buttons left, right, middle; SDL numbers them left, middle, right.
  switch (sdlButton) {
  case SDL_BUTTON_LEFT:
    return kMouse;
  case SDL_BUTTON_RIGHT:
    return kMouse + 1;
  case SDL_BUTTON_MIDDLE:
    return kMouse + 2;
  case SDL_BUTTON_X1:
    return kMouse + 3;
  case SDL_BUTTON_X2:
    return kMouse + 4;
  default:
    return kNoInput;
  }
}

namespace {

bool SDLCALL watchEvents(void*, SDL_Event* event) {
  const bool blocked = g_blocked.load();
  switch (event->type) {
  case SDL_EVENT_KEY_DOWN:
  case SDL_EVENT_KEY_UP:
    if (event->type == SDL_EVENT_KEY_DOWN && (event->key.mod & SDL_KMOD_ALT) != 0 &&
        (event->key.scancode == SDL_SCANCODE_RETURN || event->key.scancode == SDL_SCANCODE_KP_ENTER)) {
      break;  // Alt+Enter switches full screen (window_state.cpp); it isn't also Enter
    }
    if (!event->key.repeat && event->key.scancode > SDL_SCANCODE_UNKNOWN && event->key.scancode < SDL_SCANCODE_COUNT) {
      const bool down = event->type == SDL_EVENT_KEY_DOWN;
      if (down && event->key.scancode != kOverlayKey && heard(event->key.scancode)) {
        break;
      }
      if (!down || !blocked) {
        hold(event->key.scancode, down);
      }
    }
    break;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (event->button.which != SDL_TOUCH_MOUSEID && mouseInput(event->button.button) != kNoInput) {
      const int input = mouseInput(event->button.button);
      const bool down = event->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
      if (down && heard(input)) {
        break;
      }
      if (!down || !blocked) {
        hold(input, down);
      }
    }
    break;
  case SDL_EVENT_MOUSE_WHEEL: {
    if (g_listening.load() && !g_listeningPad.load() && event->wheel.y != 0.0f) {
      const bool up = (event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event->wheel.y : event->wheel.y) > 0.0f;
      heard(up ? kWheelUp : kWheelDown);
      break;
    }
    if (blocked) {
      break;
    }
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
  if (g_blocked.load()) {
    std::fill(now, now + kInputs, false);  // the settings overlay is open
    return;
  }
  if (!g_real) {
    std::fill(now, now + kInputs, false);
    for (const ScriptedKey& key : g_scripted) {
      if (g_frame >= key.frame && g_frame < key.frame + key.frames) {
        now[key.input] = true;
      }
    }
    for (int i = kInputPad0; i < kInputPadEnd; ++i) {  // a test's virtual controller (pad_devices.hpp)
      now[i] = now[i] || g_down[i] || g_latched[i];
      if (take) {
        g_latched[i] = false;
      }
    }
    return;
  }
  for (int i = 0; i < kInputs; ++i) {
    now[i] = g_down[i] || g_latched[i];
  }
  for (const auto& pair : kKeyPairs) {  // either key of a pair holds the one bindings name
    now[pair[0]] = now[pair[0]] || now[pair[1]];
    now[pair[1]] = false;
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

bool held(int action, const bool now[kInputs], bool pad) {
  const auto any = [&](const std::vector<int>& inputs) {
    return std::any_of(inputs.begin(), inputs.end(), [&](int input) { return now[input] && !g_suppressed[input]; });
  };
  return any(g_bound[action]) || (pad && any(g_padBound[action]));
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
  setDefaults();
  setPadDefaults();
  if (userDir.empty()) {
    return;
  }
  const std::filesystem::path path = std::filesystem::path{userDir} / "bindings.ini";
  g_file = path;
  std::vector<std::string> lines;
  bool missing = false;
  if (!readTextLines(path, &lines, &missing)) {
    if (missing) {
      writeFile(path);
    } else {
      // Not written over: the player's keys stay in the file for when it can be read again.
      std::fprintf(stderr, "bindings: can't read %s: the keys are the defaults, and changes to them aren't saved\n",
                   path.string().c_str());
      g_file.clear();
    }
    return;
  }
  int number = 0;
  int section = -1;  // 1 play, 0 menu
  bool pad = false;  // the section is a controller's: pad_play
  int reported = 0;
  bool removed = false;
  constexpr int kReportedMost = 20;  // a file of nothing but bad lines doesn't flood the log
  for (std::string line : lines) {
    ++number;
    line = trim(line);
    if (line.empty() || line[0] == '#' || line[0] == ';') {
      continue;
    }
    const auto report = [&](const std::string& why) {
      if (++reported <= kReportedMost) {
        std::fprintf(stderr, "%s:%d: %s, ignored: %.200s\n", path.string().c_str(), number, why.c_str(),
                     line.c_str());
      } else if (reported == kReportedMost + 1) {
        std::fprintf(stderr, "%s: more lines ignored\n", path.string().c_str());
      }
    };
    if (line.front() == '[' && line.back() == ']') {
      const std::string name = lower(trim(line.substr(1, line.size() - 2)));
      pad = name == "pad_play";
      section = pad || name == "play" ? 1 : name == "menu" ? 0 : -1;
      if (section < 0) {
        report("no such section (play, menu or pad_play)");
      }
      continue;
    }
    const size_t equals = line.find('=');
    if (equals == std::string::npos) {
      report("not action = keys");
      continue;
    }
    if (section < 0) {
      report("not in [play], [menu] or [pad_play]");
      continue;
    }
    const std::string name = lower(trim(line.substr(0, equals)));
    int found = -1;
    for (int i = 0; i < kActionCount; ++i) {
      if (kActions[i].play == (section == 1) && name == kActions[i].name) {
        found = i;
      }
    }
    if (found < 0 && section == 1 && name.size() == 8 && name.compare(0, 7, "weapon_") == 0 && name[7] >= '5' &&
        name[7] <= '9') {
      continue;  // weapon_5 to weapon_9: the nth weapon carried, before the number keys went to kinds of weapon
    }
    if (found < 0 && section == 1 && (name == "lean_left" || name == "lean_right")) {
      continue;  // the removed Lean keys layout's lean keys
    }
    if (found < 0 && section == 1 && name == "grenade") {
      removed = true;  // the removed grenade key: the file is written again without it
      continue;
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
    const bool wrong = std::any_of(inputs.begin(), inputs.end(), [&](int input) { return isPadInput(input) != pad; });
    if (wrong || (pad && kActions[found].kind == Kind::Axis)) {
      report(!pad   ? "a controller's button goes in [pad_play]"
             : wrong ? "a key goes in [play] or [menu]"
                     : "the sticks do this");
      continue;
    }
    if (static_cast<int>(inputs.size()) > kBindingSlots) {
      // An older file could hold three: the first two are kept.
      std::vector<int> dropped(inputs.begin() + kBindingSlots, inputs.end());
      inputs.resize(kBindingSlots);
      report("more than " + std::to_string(kBindingSlots) + " keys; kept " + joinInputs(inputs) + ", left out " +
             joinInputs(dropped));
    }
    (pad ? g_padBound : g_bound)[found] = inputs;
  }
  if (removed) {
    saveBindings();
  }
}

int inputFromName(const std::string& name) {
  const std::string text = lower(name);
  for (int i = 0; i < static_cast<int>(std::size(kPadNames)); ++i) {
    if (text == lower(kPadNames[i])) {
      return kInputPad0 + i;
    }
  }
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
  if (text == "ctrl" || text == "control") {
    return SDL_SCANCODE_LCTRL;
  }
  if (text == "shift") {
    return SDL_SCANCODE_LSHIFT;
  }
  if (text == "alt") {
    return SDL_SCANCODE_LALT;
  }
  if (text == "enter") {
    return SDL_SCANCODE_RETURN;
  }
  const SDL_Scancode code = SDL_GetScancodeFromName(name.c_str());
  return code == SDL_SCANCODE_UNKNOWN ? -1 : oneKey(static_cast<int>(code));
}

std::string inputName(int input) {
  if (isPadInput(input)) {
    return kPadNames[input - kInputPad0];
  }
  if (input >= kMouse && input < kWheelUp) {
    return "Mouse" + std::to_string(input - kMouse + 1);
  }
  if (input == kWheelUp) {
    return "Wheel Up";
  }
  if (input == kWheelDown) {
    return "Wheel Down";
  }
  switch (oneKey(input)) {
  case SDL_SCANCODE_LCTRL:
    return "Ctrl";
  case SDL_SCANCODE_LSHIFT:
    return "Shift";
  case SDL_SCANCODE_LALT:
    return "Alt";
  case SDL_SCANCODE_RETURN:
    return "Enter";
  default:
    return SDL_GetScancodeName(static_cast<SDL_Scancode>(input));
  }
}

std::string inputLabel(int input) {
  if (isPadInput(input)) {
    return padInputLabel(input);  // as the controller in use calls it
  }
  if (input >= kMouse && input < kWheelUp) {
    static const char* const kButtons[] = {"Left Mouse Button", "Right Mouse Button", "Middle Mouse Button",
                                           "Mouse Button 4", "Mouse Button 5"};
    return kButtons[input - kMouse];
  }
  if (input == kWheelUp) {
    return "Wheel Up";
  }
  if (input == kWheelDown) {
    return "Wheel Down";
  }
  switch (input) {
  case SDL_SCANCODE_RETURN:
  case SDL_SCANCODE_KP_ENTER:
    return "Enter";
  case SDL_SCANCODE_ESCAPE:
    return "Esc";
  case SDL_SCANCODE_LCTRL:
  case SDL_SCANCODE_RCTRL:
    return "Ctrl";
  case SDL_SCANCODE_LSHIFT:
  case SDL_SCANCODE_RSHIFT:
    return "Shift";
  case SDL_SCANCODE_LALT:
  case SDL_SCANCODE_RALT:
    return "Alt";
  case SDL_SCANCODE_UP:
    return "Up Arrow";
  case SDL_SCANCODE_DOWN:
    return "Down Arrow";
  case SDL_SCANCODE_LEFT:
    return "Left Arrow";
  case SDL_SCANCODE_RIGHT:
    return "Right Arrow";
  default:
    return input >= 0 ? inputName(input) : std::string();
  }
}

int bindingCount() { return kActionCount; }

BindingAction bindingAction(int action) {
  const Action& a = kActions[action];
  return {a.play, a.name, a.label, a.help};
}

int findBinding(const char* name, bool play) {
  for (int i = 0; i < kActionCount; ++i) {
    if (kActions[i].play == play && std::string_view{kActions[i].name} == name) {
      return i;
    }
  }
  return -1;
}

std::vector<int> boundInputs(int action) {
  std::lock_guard lock{g_lock};
  return g_bound[action];
}

std::vector<int> defaultInputs(int action) {
  std::vector<int> inputs;
  std::string bad;
  parseInputs(kActions[action].defaults, &inputs, &bad);
  return inputs;
}

// The menus get the controller itself, as the GameCube's game did (pad_play.cpp): nothing to bind there.
bool padBindable(int action) { return kActions[action].play && kActions[action].kind != Kind::Axis; }

std::vector<int> boundPadInputs(int action) {
  std::lock_guard lock{g_lock};
  return g_padBound[action];
}

std::vector<int> defaultPadInputs(int action) {
  std::vector<int> inputs;
  std::string bad;
  parseInputs(padDefaultsOf(kActions[action]), &inputs, &bad);
  return inputs;
}

bool parseKeyboardLayout(const std::string& text, int* layout) {
  if (text == "classic") {
    *layout = PC_LAYOUT_CLASSIC;
  } else if (text == "nolean") {
    *layout = PC_LAYOUT_NO_LEAN;
  } else {
    return false;
  }
  return true;
}

const char* keyboardLayoutName(int layout) {
  return layout == PC_LAYOUT_NO_LEAN ? "nolean" : "classic";
}

int keyboardLayout() { return g_layout.load(); }

void setKeyboardLayout(int layout) { g_layout = layout; }

void migrateLeanKeys() {
  {
    std::lock_guard lock{g_lock};
    for (const LayoutKey& key : kOldLeanKeys) {
      const int action = findAction(key.action, true);
      std::vector<int> lean;
      std::string bad;
      parseInputs(key.keys, &lean, &bad);
      if (action >= 0 && g_bound[action] == lean) {
        g_bound[action] = defaultInputs(action);
      }
    }
  }
  ++g_version;
  saveBindings();  // without the lean keys' lines too
}

void setBoundInputs(int action, const std::vector<int>& inputs) {
  std::vector<int> kept;
  for (int input : inputs) {
    input = oneKey(input);
    if (input >= 0 && input < kInputPad0 && input != kOverlayKey &&
        std::find(kept.begin(), kept.end(), input) == kept.end() && static_cast<int>(kept.size()) < kBindingSlots) {
      kept.push_back(input);
    }
  }
  {
    std::lock_guard lock{g_lock};
    g_bound[action] = kept;
  }
  ++g_version;
  saveBindings();
}

void resetBindings() {
  {
    std::lock_guard lock{g_lock};
    setDefaults();
  }
  ++g_version;
  saveBindings();
}

void setBoundPadInputs(int action, const std::vector<int>& inputs) {
  if (!padBindable(action)) {
    return;
  }
  std::vector<int> kept;
  for (int input : inputs) {
    if (isPadInput(input) && std::find(kept.begin(), kept.end(), input) == kept.end() &&
        static_cast<int>(kept.size()) < kBindingSlots) {
      kept.push_back(input);
    }
  }
  {
    std::lock_guard lock{g_lock};
    g_padBound[action] = kept;
  }
  ++g_version;
  saveBindings();
}

void resetPadBindings() {
  {
    std::lock_guard lock{g_lock};
    setPadDefaults();
  }
  ++g_version;
  saveBindings();
}

bool holdPadInput(int input, bool down) {
  if (down && g_listening.load() && g_listeningPad.load()) {
    if (input < kInputPadStickUp) {  // not the stick, which drifts and moves the player
      g_heard = input;
    }
    return true;
  }
  const bool blocked = g_blocked.load();
  if (!down || !blocked) {
    hold(input, down);
  }
  return down && blocked;
}

void releasePadInputs() {
  std::lock_guard lock{g_lock};
  std::fill(g_down + kInputPad0, g_down + kInputPadEnd, false);
  std::fill(g_latched + kInputPad0, g_latched + kInputPadEnd, false);
}

bool saveBindings() {
  if (g_file.empty()) {
    return false;
  }
  std::lock_guard lock{g_lock};
  return writeFile(g_file);
}

unsigned bindingsVersion() { return g_version.load(); }

int bindingsContext() {
  std::lock_guard lock{g_lock};
  return g_context;
}

void setBindingsBlocked(bool blocked) {
  if (g_blocked.exchange(blocked) && !blocked) {
    std::lock_guard lock{g_lock};
    g_resuppress = true;  // keys held as it closes wait to be let go
  }
}

void listenForInput(bool on, bool pad) {
  g_heard = kNoInput;
  g_listeningPad = on && pad;
  g_listening = on;
}

bool listeningForInput() { return g_listening.load(); }

int takeHeardInput() {
  const int heard = g_heard.exchange(kNoInput);
  if (heard != kNoInput) {
    g_listening = false;
  }
  return heard;
}

void hearInput(int input) {
  if (g_listening) {
    g_heard = input == SDL_SCANCODE_ESCAPE ? kCancelled : oneKey(input);
  }
}

void initBindings() {
  g_real = true;
  setScreenSkip(true);  // real play: scripted runs see every screen
  SDL_AddEventWatch(watchEvents, nullptr);
}

void rebootBindings() {
  std::lock_guard lock{g_lock};
  std::fill(std::begin(g_down), std::end(g_down), false);
  std::fill(std::begin(g_latched), std::end(g_latched), false);
  std::fill(std::begin(g_wheelNotches), std::end(g_wheelNotches), 0);
  std::fill(std::begin(g_wheelPhase), std::end(g_wheelPhase), 0);
  g_wheelRest = 0.0f;
  g_resuppress = false;
  g_context = PC_INPUT_MENU;
  std::fill(std::begin(g_suppressed), std::end(g_suppressed), false);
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

int bindingsFrame() {
  std::lock_guard lock{g_lock};
  return g_frame;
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
      if (action.play && action.kind == Kind::Axis && action.target >= 2 && held(i, now, false)) {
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

extern "C" int pcKeyboardLayout(void) { return pc::g_layout.load(); }

namespace pc {
namespace {
std::atomic_bool g_crouchHold{false};
}  // namespace
void setCrouchHold(bool hold) { g_crouchHold = hold; }
}  // namespace pc

// While a controller is in use, its own crouch setting; in the game's own layouts its button toggles, as the game has it.
extern "C" int pcCrouchHold(void) {
  return (pc::g_crouchByPad.load() ? pc::padModern() && pc::padCrouchHold() : pc::g_crouchHold.load()) ? 1 : 0;
}

namespace pc {
namespace {
std::atomic_bool g_crosshairAlways{false};
int g_crosshairNoted = -1;  // the last status, difficulty and lock logged (game thread)
}  // namespace
void setCrosshairAlways(bool always) { g_crosshairAlways = always; }
}  // namespace pc

extern "C" int pcCrosshairAlways(void) { return pc::g_crosshairAlways.load() ? 1 : 0; }

extern "C" void pcNoteCrosshair(int status, int difficulty, int locked) {
  const int noted = (status & 0xff) | (difficulty & 0xff) << 8 | (locked != 0) << 16;
  if (noted != pc::g_crosshairNoted) {
    pc::g_crosshairNoted = noted;
    std::fprintf(stderr, "crosshair: the game's own %s (difficulty %d, %s), the setting %s\n",
                 status != 0 ? "on" : "off (while aiming)", difficulty, locked != 0 ? "locked" : "not locked",
                 pc::g_crosshairAlways.load() ? "Always" : "Classic");
  }
}

namespace pc {
namespace {
// The menu actions newly pressed (their keys held and not waiting to be let go), and the left mouse button, for the
// port's own questions (quit_game.hpp, first_start.hpp). g_lock held.
void menuPresses(const bool now[kInputs], QuitConfirmKeys* keys) {
  static bool before[6]{};
  static bool clickBefore = false;
  static constexpr int kActions6[6] = {findAction("up", false),    findAction("down", false),
                                       findAction("left", false),  findAction("right", false),
                                       findAction("accept", false), findAction("back", false)};
  bool* const pressed[6] = {&keys->up, &keys->down, &keys->left, &keys->right, &keys->accept, &keys->back};
  for (int i = 0; i < 6; ++i) {
    bool down = false;
    down = held(kActions6[i], now, true);  // (a controller's buttons too, in either of its layouts)
    *pressed[i] = down && !before[i];
    before[i] = down;
  }
  const bool click = now[kMouse] && !g_suppressed[kMouse];
  keys->click = click && !clickBefore;
  clickBefore = click;
}
}  // namespace

void takeMenuPresses(QuitConfirmKeys* keys) {
  bool now[kInputs];
  sample(now, true);
  *keys = {};
  std::lock_guard lock{g_lock};
  for (int i = 0; i < kInputs; ++i) {
    if (!now[i]) {
      g_suppressed[i] = false;
    }
  }
  menuPresses(now, keys);
}

void resuppressBindings() {
  std::lock_guard lock{g_lock};
  g_resuppress = true;
}
}  // namespace pc

extern "C" BOOL pcInputKeys(int context, PCInputKeys* out) {
  using namespace pc;
  if (parityInput()) {
    return FALSE;  // --input-script plays the controllers alone
  }
  menuMouseFrame();
  bool now[kInputs];
  sample(now, true);
  std::memset(out, 0, sizeof(*out));
  const bool pad = padModern();  // in play the controller's buttons drive the game's keys too
  int axes[4]{};
  bool any = false;
  // The name entry screens: letters, Backspace and Enter type there (name_entry.cpp), not what they're bound to.
  bool typing[kInputs]{};
  const int typed = nameEntryKey(context, now, typing);
  // The main menu's quit question (quit_game.hpp): while it's open the game gets nothing.
  {
    QuitConfirmKeys keys{};
    {
      std::lock_guard lock{g_lock};
      menuPresses(now, &keys);
    }
    const bool wasOpen = quitConfirmOpen();
    const bool taken = quitConfirmInput(context, keys);
    if (wasOpen && !quitConfirmOpen()) {
      std::lock_guard lock{g_lock};
      g_resuppress = true;  // keys held as it closes wait to be let go
    }
    if (taken) {
      menuMouseUpdate(context, MenuMouseButtons{false, false, false, false, false, true});
      return FALSE;
    }
  }
  {
    std::lock_guard lock{g_lock};
    if (context != g_context || g_resuppress) {
      g_context = context;
      g_resuppress = false;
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
    if (context == PC_INPUT_PLAY) {  // whose way of crouching counts: that of the one that crouched last
      static bool keyBefore = false;
      const bool key = held(kCrouch, now, false);
      if (key) {
        g_crouchByPad = false;
      } else if (pad ? held(kCrouch, now, true) : padInUse() && !keyBefore) {
        g_crouchByPad = true;
      }
      keyBefore = key;
    }
    for (int i = 0; i < kActionCount; ++i) {
      const Action& action = kActions[i];
      bool active = false;
      if (context == PC_INPUT_PLAY) {
        active = action.play && held(i, now, pad);
      } else if (i == kPause) {
        active = context == PC_INPUT_PAUSE && held(i, now, false);
      } else if (!action.play) {
        for (int input : g_bound[i]) {
          active |= now[input] && !g_suppressed[input] && !pauseKeys[input] && !typing[input];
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
  // The mouse in menus (menu_mouse.cpp): pointing, clicks and the wheel as the control pad, A and B.
  MenuMouseButtons mouse{};
  {
    std::lock_guard lock{g_lock};
    const auto down = [&](int input) { return now[input] && !g_suppressed[input]; };
    mouse = {down(kMouse), down(kMouse + 1), down(kMouse + 3), down(kWheelUp), down(kWheelDown), g_blocked.load()};
  }
  if (const int key = menuMouseUpdate(context, mouse); key >= 0 && typed < 0) {
    out->down[key] = 1;
    any = true;
  }
  if (typed >= 0) {
    out->down[typed] = 1;
    any = true;
  }
  if (const int key = screenSkipKey(context); key >= 0) {  // screens a keyboard player goes past
    out->down[key] = 1;
    any = true;
  }
  if (axes[0] != 0 || axes[1] != 0 || axes[2] != 0 || axes[3] != 0) {
    const PADStatus pad = sticks(axes);
    for (unsigned axis = 0; axis < 4; ++axis) {
      if (axes[axis] != 0) {
        out->analog[kAxisKeys[axis]] = std::max<u8>(analogByte(pad, axis), 1);  // 0 means none
      }
    }
  }
  // The controller's moving stick, as the GameCube's Control Stick. With keys held as well, whichever goes further on
  // each axis counts.
  if (PADStatus stick{}; context == PC_INPUT_PLAY && pad && !g_blocked.load() && padMoveStick(&stick)) {
    for (unsigned axis = 0; axis < 2; ++axis) {
      const u8 byte = std::max<u8>(analogByte(stick, axis), 1);
      u8& now = out->analog[kAxisKeys[axis]];
      if (now == 0 || std::abs(byte - 128) > std::abs(now - 128)) {
        now = byte;
      }
    }
    any = true;
  }
  return any ? TRUE : FALSE;
}
