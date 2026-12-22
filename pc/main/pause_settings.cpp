// The pause screen's SETTINGS item (pc/pause_settings.h).
//
// Why on the PC side: the pause screen's two items are UI Studio controls driven by its compiled script (a selection
// index, colour rates, the moves left and right and what A does). A third control would mean new controls, rates
// and script in the screen file, with offsets shifting through the file. Instead the item is drawn with CONTINUE's
// own text draw (its font, the game's resolution and colours) and its selection lives here: the screen's own
// selection stays on CONTINUE or QUIT while SETTINGS is selected, and the presses that move onto or off SETTINGS,
// or accept it, are taken before the screen sees them.
//
// The row is CONTINUE, SETTINGS, QUIT. Right from CONTINUE and left from QUIT land on SETTINGS (taken); from
// SETTINGS, the way towards the game's selected item just leaves SETTINGS (taken), the other way is given to the
// game, which moves to its other item. A on SETTINGS opens the overlay (taken); B goes on to the game.

#include "pause_settings.hpp"

#include "menu_mouse.hpp"
#include "settings_overlay.hpp"

#include <pc/pause_settings.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace pc {
namespace {

bool g_enabled = false;

// CONTINUE or QUIT as drawn in a frame.
struct Text {
  bool seen = false;
  float rect[4]{};
  float settled = 0.0f;  // red of its colour once animations end: 127 lit, 64 not
  u8 color[4]{};         // the font's colour as the game gives it
};
struct Row {
  Text items[2];  // CONTINUE, QUIT
  bool complete() const {
    return items[0].seen && items[1].seen && std::fabs(items[0].rect[1] - items[1].rect[1]) < 8.0f;
  }
  // The game's selected item: the brighter.
  int lit() const { return items[1].settled > items[0].settled ? 1 : 0; }
};
Row g_building;
Row g_last;          // the last frame's row, if it was drawn
int g_age = 99;      // input updates since the row was drawn
bool g_selected = false;
// The pause screen's own sounds (PauseScr.scr's row, control 5, through message 530): 1 as its left and right move,
// 0 as A chooses. One to play for a press SETTINGS took, or -1.
constexpr int kMoveSound = 1;
constexpr int kAcceptSound = 0;
int g_sound = -1;
std::atomic_bool g_shown{false};

int which(const char* text) {
  if (text == nullptr) {
    return -1;
  }
  if (std::strcmp(text, "CONTINUE") == 0) {
    return 0;
  }
  if (std::strcmp(text, "QUIT") == 0) {
    return 1;
  }
  return -1;
}

bool shown() { return g_enabled && g_age <= 2 && g_last.complete(); }

// The runs with a box: their bytes, the box and the line width. A few, the latest last.
struct BoxedRun {
  std::string bytes;
  float box[5];
};
std::vector<BoxedRun> g_boxed;

}  // namespace

void initPauseSettings(bool scripted) {
  const char* on = std::getenv("PC_PAUSE_SETTINGS");
  g_enabled = !scripted || (on != nullptr && on[0] == '1');
  if (std::getenv("PC_MENU_MOUSE_LOG") != nullptr) {
    std::fprintf(stderr, "pause settings: %s\n", g_enabled ? "on" : "off (scripted)");
  }
}

void rebootPauseSettings() {
  g_building = {};
  g_last = {};
  g_age = 99;
  g_selected = false;
  g_shown = false;
  g_boxed.clear();
}

bool pauseSettingsShown() { return g_shown.load(std::memory_order_relaxed); }

}  // namespace pc

using namespace pc;

extern "C" void pcPauseTextColor(const char* text, const f32 settled[4], u8 color[4]) {
  const int i = which(text);
  if (!g_enabled || i < 0) {
    return;
  }
  Text& t = g_building.items[i];
  t.seen = true;
  t.settled = settled[0];
  std::memcpy(t.color, color, 4);
  // While SETTINGS is selected, the game's selected item is drawn as its other one is.
  if (g_selected && shown() && i == g_last.lit()) {
    std::memcpy(color, g_last.items[1 - i].color, 4);
  }
}

extern "C" BOOL pcPauseSettingsItem(const char* text, const f32 rect[4], f32 width, f32 height, PCPauseItem* item) {
  const int i = which(text);
  if (!g_enabled || i < 0) {
    return FALSE;
  }
  std::memcpy(g_building.items[i].rect, rect, sizeof(g_building.items[i].rect));
  if (i != 0 || !shown()) {
    return FALSE;
  }
  const Text& c = g_last.items[0];
  const Text& q = g_last.items[1];
  const float centre = 0.25f * (c.rect[0] + c.rect[2] + q.rect[0] + q.rect[2]);
  item->x = centre - 0.5f * width;
  item->y = rect[1];
  // Lit as the game's selected item is (with its pulse: this frame's colour if it was drawn already), or not.
  const int lit = g_last.lit();
  const int from = g_selected ? lit : 1 - lit;
  const Text& source = g_building.items[from].seen ? g_building.items[from] : g_last.items[from];
  std::memcpy(item->color, source.color, 4);
  // A few pixels round the letters (they sit low in the font's box).
  constexpr float kPadX = 6.0f, kPadTop = 3.0f, kPadBottom = 5.0f;
  item->box[0] = item->x - kPadX;
  item->box[1] = item->y - kPadTop;
  item->box[2] = item->x + width + kPadX;
  item->box[3] = item->y + height + kPadBottom;
  item->line = 1.0f;
  const float settled[4] = {g_selected ? 127.0f : 64.0f, g_selected ? 127.0f : 64.0f, g_selected ? 127.0f : 64.0f,
                            127.0f};
  addMenuExtraText(item->x, item->y, item->x + width, item->y + height, settled, "SETTINGS", g_selected);
  return TRUE;
}

extern "C" void pcFontBoxRun(const void* run, unsigned size, const f32 box[4], f32 line) {
  if (g_boxed.size() >= 8) {
    g_boxed.erase(g_boxed.begin());
  }
  BoxedRun boxed{std::string(static_cast<const char*>(run), size), {box[0], box[1], box[2], box[3], line}};
  g_boxed.push_back(std::move(boxed));
}

extern "C" BOOL pcFontBoxFor(const void* run, unsigned size, f32 out[5]) {
  if (g_boxed.empty()) {
    return FALSE;
  }
  for (auto it = g_boxed.rbegin(); it != g_boxed.rend(); ++it) {
    if (it->bytes.size() == size && std::memcmp(it->bytes.data(), run, size) == 0) {
      std::memcpy(out, it->box, sizeof(it->box));
      return TRUE;
    }
  }
  return FALSE;
}

namespace pc {
void playPauseScreenSound(int sound) { g_sound = sound; }
}  // namespace pc

extern "C" int pcPauseSettingsSound(void) {
  const int sound = g_sound;
  g_sound = -1;
  if (sound >= 0 && std::getenv("PC_MENU_MOUSE_LOG") != nullptr) {
    std::fprintf(stderr, "pause settings: sound %d\n", sound);
  }
  return sound;
}

extern "C" void pcPauseSettingsKeys(int* left, int* right, int* accept) {
  if (!g_enabled) {
    return;
  }
  // Once per input update: the row drawn since the last one becomes the last frame's.
  if (g_building.items[0].seen || g_building.items[1].seen) {
    g_last = g_building;
    g_age = 0;
  } else if (g_age < 99) {
    ++g_age;
  }
  g_building = {};
  const bool on = shown();
  if (on != g_shown.load() && std::getenv("PC_MENU_MOUSE_LOG") != nullptr) {
    std::fprintf(stderr, "pause settings: %s\n", on ? "shown" : "gone");
  }
  g_shown = on;
  if (!on) {
    g_selected = false;
    return;
  }
  // The mouse (menu_mouse.cpp): the pointer onto SETTINGS selects it; onto CONTINUE or QUIT leaves it, with the move
  // sound when the screen's own selection is already there (else the screen's move plays its own).
  if (bool select = false, sound = false; takeMenuExtraPoint("SETTINGS", &select, &sound)) {
    if (select != g_selected) {
      g_selected = select;
      g_sound = sound ? kMoveSound : -1;
    }
  }
  const int lit = g_last.lit();
  if (!g_selected) {
    if ((*right != 0 && lit == 0) || (*left != 0 && lit == 1)) {
      *right = *left = 0;
      g_selected = true;
      g_sound = kMoveSound;
    }
    return;
  }
  if (*accept != 0) {
    *accept = 0;
    *left = *right = 0;
    g_sound = kAcceptSound;
    openOverlay();
    return;
  }
  // Off SETTINGS: a press given to the game sounds as the game's own move; one taken sounds here.
  if (*right != 0) {
    g_selected = false;
    if (lit == 1) {
      *right = 0;  // back to QUIT, where the game already is
      g_sound = kMoveSound;
    }
    *left = 0;
  } else if (*left != 0) {
    g_selected = false;
    if (lit == 0) {
      *left = 0;  // back to CONTINUE
      g_sound = kMoveSound;
    }
  }
}
