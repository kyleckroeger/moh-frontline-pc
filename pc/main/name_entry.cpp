#include "name_entry.hpp"

#include "bindings.hpp"

#include <SDL3/SDL_keyboard.h>
#include <pc/input.h>
#include <pc/screen_skip.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>

namespace pc {
namespace {

constexpr int kNameInputs = kInputWheelDown + 1;  // bindings.cpp's inputs
constexpr unsigned kShell = 0;
constexpr unsigned kSaveName = 6;  // Save_Main.SCR: CHOOSE CODENAME
constexpr unsigned kPassword = 7;  // opt_Password_Main.SCR
// Where each screen's script keeps the highlighted key, in its first control's variables.
constexpr unsigned kSaveSelection = 0x84;
constexpr unsigned kPasswordSelection = 0x7c;

constexpr int kUp = 123, kDown = 124, kLeft = 125, kRight = 126, kAccept = 128;  // the input manager's menu keys
constexpr int kGap = 2;           // input updates from one press to the next: a press, then one with nothing
constexpr int kMoveWaitMost = 8;  // input updates to wait for the highlight to move after a press
constexpr int kTriesMost = 3;     // presses that don't move it before the rest of the typing is dropped

// The letters on the keys, from the scripts' table of the key each index shows (0 for delete and SEND).
constexpr char kLetters[kNameKeys + 1] = "QWERTZUIOASDFGHJKL\0PYXCVBNM\0";

// The screen the shell's studio has current (pcStudioScreen; game thread, as is pcInputKeys).
const void* g_studio = nullptr;
const uint8_t* g_control = nullptr;  // the name screen's first control, null if none is current
unsigned g_offset = 0;

std::deque<int> g_queue;  // keys to press A on, in order
int g_point = -1;         // the key the mouse points at: the highlight goes there, without A (-1 for none)
int g_wait = 0;           // input updates before the next press
int g_moveAge = -1;       // input updates since a control pad press, -1 for none
int g_moveFrom = -1;      // the highlight then
int g_tries = 0;
int g_left = -1;          // where the typing left the highlight, -1 before any (Enter is then A)
bool g_previous[kNameInputs]{};

int selection() {
  if (g_control == nullptr) {
    return -1;
  }
  uint32_t value;
  std::memcpy(&value, g_control + g_offset, 4);
  value = __builtin_bswap32(value);
  return value < static_cast<uint32_t>(kNameKeys) ? static_cast<int>(value) : -1;
}

void reset() {
  g_queue.clear();
  g_point = -1;
  g_wait = 0;
  g_moveAge = -1;
  g_tries = 0;
  g_left = -1;
}

struct Inputs {
  int backspace = -1;
  int enter = -1;
};

const Inputs& inputs() {
  static const Inputs list = [] {
    Inputs in;
    in.backspace = inputFromName("Backspace");
    in.enter = inputFromName("Enter");
    return in;
  }();
  return list;
}

}  // namespace

char nameLetterOfKey(uint32_t key) {
  if (key >= 'a' && key <= 'z') {
    return static_cast<char>(key - 'a' + 'A');
  }
  if (key >= 'A' && key <= 'Z') {
    return static_cast<char>(key);
  }
  return 0;
}

int nameKeyOf(char letter) {
  if (letter >= 'a' && letter <= 'z') {
    letter = static_cast<char>(letter - 'a' + 'A');
  }
  if (letter < 'A' || letter > 'Z') {
    return -1;
  }
  for (int i = 0; i < kNameKeys; ++i) {
    if (kLetters[i] == letter) {
      return i;
    }
  }
  return -1;
}

// The scripts' moves: left and right go along a row (9, 9 and 10 keys) and wrap round it; up and down go 9 keys
// back or on, wrapping over the 27 keys before SEND, and SEND goes up to L and down to O.
int nameKeyMove(int from, int direction) {
  int to = from;
  switch (direction) {
  case 0:
  case 1:
    to = from + (direction == 0 ? -9 : 9);
    if (from == kNameSend) {
      to = direction == 1 ? 8 : 17;
    } else if (to < 0) {
      to += 27;
    } else if (to > 26) {
      to -= 27;
    }
    return to;
  case 2:
  case 3:
    to = from + (direction == 2 ? -1 : 1);
    if (to == -1 && from == 0) {
      to = 8;
    } else if (to == 9 && from == 8) {
      to = 0;
    } else if (to == 8 && from == 9) {
      to = 17;
    } else if (to == 18 && from == 17) {
      to = 9;
    } else if (to == 17 && from == 18) {
      to = 27;
    } else if (to == 28 && from == 27) {
      to = 18;
    }
    return to;
  }
  return from;
}

int nameKeyStep(int from, int to) {
  if (from == to) {
    return kAccept;
  }
  // Breadth first from `to` backwards would need the reverse moves; the board is small, so search forwards.
  int first[kNameKeys];
  int queue[kNameKeys];
  bool seen[kNameKeys]{};
  int head = 0, tail = 0;
  seen[from] = true;
  for (int d = 0; d < 4; ++d) {
    const int next = nameKeyMove(from, d);
    if (next >= 0 && next < kNameKeys && !seen[next]) {
      seen[next] = true;
      first[next] = d;
      queue[tail++] = next;
    }
  }
  while (head < tail) {
    const int at = queue[head++];
    if (at == to) {
      static constexpr int kKeys[4] = {kUp, kDown, kLeft, kRight};
      return kKeys[first[at]];
    }
    for (int d = 0; d < 4; ++d) {
      const int next = nameKeyMove(at, d);
      if (next >= 0 && next < kNameKeys && !seen[next]) {
        seen[next] = true;
        first[next] = first[at];
        queue[tail++] = next;
      }
    }
  }
  return -1;
}

bool nameEntryScreen() { return selection() >= 0; }

void nameEntryPoint(int key) {
  if (key >= 0 && key < kNameKeys && g_queue.empty()) {
    g_point = key;
  }
}

void nameEntryClick(int key) {
  if (key >= 0 && key < kNameKeys) {
    g_point = -1;
    g_queue.push_back(key);
  }
}

// Measured once from the backdrop pictures (their keys' rims): three rows, at the screens' key indices.
NameKeyCap nameKeyCap(int key) {
  static constexpr float kRowY[3] = {276.5f, 350.5f, 416.5f};
  static constexpr float kX[kNameKeys] = {
      107.0f, 161.0f, 212.5f, 263.5f, 316.0f, 369.0f, 425.5f, 480.0f, 537.0f,          // Q W E R T Z U I O
      117.5f, 167.5f, 216.0f, 267.0f, 316.5f, 366.0f, 424.0f, 476.5f, 531.5f,          // A S D F G H J K L
      97.0f,  149.0f, 200.0f, 249.0f, 297.0f, 347.5f, 397.0f, 446.5f, 504.5f, 554.0f,  // delete P Y X C V B N M SEND
  };
  if (key < 0 || key >= kNameKeys) {
    return {0.0f, 0.0f, 0.0f};
  }
  const int row = key < 9 ? 0 : key < 18 ? 1 : 2;
  const bool wide = key == kNameDelete || key == kNameSend;
  return {kX[key], kRowY[row], wide ? 18.0f : 15.0f};
}

int nameEntryKey(int context, const bool* now, bool* consumed) {
  const int at = context == PC_INPUT_MENU ? selection() : -1;
  const Inputs& in = inputs();
  if (at < 0) {
    reset();
    for (int i = 0; i < kNameInputs; ++i) {
      g_previous[i] = now[i];
    }
    return -1;
  }
  const auto pressed = [&](int input) { return input >= 0 && now[input] && !g_previous[input]; };
  // The player moved the highlight themselves: Enter is A again until they type.
  if (g_left >= 0 && g_queue.empty() && g_moveAge < 0 && at != g_left) {
    g_left = -1;
  }
  // Each key types the letter the keyboard's layout prints on it (SDL's key for the scancode), not the letter at
  // that place on a US keyboard.
  for (int input = 0; input < SDL_SCANCODE_COUNT; ++input) {
    const char letter = nameLetterOfKey(SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(input), SDL_KMOD_NONE, false));
    if (letter == 0) {
      continue;
    }
    consumed[input] = true;
    if (pressed(input)) {
      g_queue.push_back(nameKeyOf(letter));
    }
  }
  if (in.backspace >= 0) {
    consumed[in.backspace] = true;
    if (pressed(in.backspace)) {
      g_queue.push_back(kNameDelete);
    }
  }
  if (in.enter >= 0 && (g_left >= 0 || !g_queue.empty())) {
    consumed[in.enter] = true;
    if (pressed(in.enter)) {
      g_queue.push_back(kNameSend);
    }
  }
  for (int i = 0; i < kNameInputs; ++i) {
    g_previous[i] = now[i];
  }
  if (g_moveAge >= 0) {
    ++g_moveAge;
    if (at != g_moveFrom) {
      g_moveAge = -1;
      g_tries = 0;
    } else if (g_moveAge > kMoveWaitMost) {
      g_moveAge = -1;
      if (++g_tries >= kTriesMost) {
        g_queue.clear();  // the screen isn't taking the presses: leave it to the player
        g_point = -1;
        g_tries = 0;
      }
    }
  }
  if (g_wait > 0) {
    --g_wait;
    return -1;
  }
  if (g_moveAge >= 0) {
    return -1;
  }
  if (g_queue.empty()) {
    // The mouse's key: control pad presses to it, and nothing once there.
    const int key = g_point >= 0 ? nameKeyStep(at, g_point) : -1;
    if (key < 0 || key == kAccept) {
      g_point = -1;
      return -1;
    }
    g_wait = kGap - 1;
    g_moveAge = 0;
    g_moveFrom = at;
    return key;
  }
  const int key = nameKeyStep(at, g_queue.front());
  if (key < 0) {
    g_queue.pop_front();
    return -1;
  }
  g_wait = kGap - 1;
  if (key == kAccept) {
    g_queue.pop_front();
    g_left = at;
    if (at == kNameSend) {
      g_left = -1;
      g_queue.clear();
    }
  } else {
    g_moveAge = 0;
    g_moveFrom = at;
  }
  return key;
}

void rebootNameEntry() {
  g_studio = nullptr;
  g_control = nullptr;
  g_offset = 0;
  reset();
  g_moveFrom = -1;
  std::fill(std::begin(g_previous), std::end(g_previous), false);
}

}  // namespace pc

extern "C" void pcStudioScreen(const void* studio, u32 group, u32 id, const void* control, u32 modals) {
  using namespace pc;
  if (group == kShell && (id == kSaveName || id == kPassword) && control != nullptr && modals == 0) {
    g_studio = studio;
    g_control = static_cast<const uint8_t*>(control);
    g_offset = id == kSaveName ? kSaveSelection : kPasswordSelection;
  } else if (studio == g_studio) {
    g_studio = nullptr;
    g_control = nullptr;
  }
}
