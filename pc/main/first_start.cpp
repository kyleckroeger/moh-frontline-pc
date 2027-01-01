// The first start's question (first_start.hpp).

#include "first_start.hpp"

#include "bindings.hpp"
#include "game_layer.hpp"
#include "menu_mouse.hpp"
#include "settings.hpp"
#include "settings_legend.hpp"
#include "user_settings.hpp"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace pc {
namespace {

constexpr float kGameWidth = 640.0f, kGameHeight = 448.0f;
constexpr const char* kTitle = "CHOOSE HOW TO PLAY";
constexpr const char* kFooter = "THESE SETTINGS CAN BE CHANGED AT ANY TIME IN THE F1 MENU";
constexpr const char* kSkip = "ESC: CHOOSE NEXT TIME";
struct Choice {
  const char* name;
  const char* about;
  Experience experience;
  float y;  // the name's top in the game's 640x448
};
constexpr Choice kChoices[2] = {
    {"MODERN", "WIDESCREEN, HOLD TO CROUCH, NO LEAN, CROSSHAIR ALWAYS", Experience::Modern, 168.0f},
    {"CLASSIC", "AS ON THE GAMECUBE: 4:3, TOGGLE CROUCH, LEAN", Experience::Classic, 238.0f},
};
constexpr float kTitleSize = 1.6f, kNameSize = 1.5f, kAboutSize = 1.0f;
constexpr float kTitleY = 104.0f, kAboutGap = 6.0f, kFooterY = 330.0f;
constexpr float kPadX = 10.0f, kPadTop = 6.0f, kPadBottom = 7.0f;

std::atomic_bool g_open{false};
std::atomic_int g_selected{0};
unsigned g_seenMoves = 0;

struct Box {
  float x0, y0, x1, y1;
  bool contains(float x, float y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }
};

// A choice's lines and its box (both the same width, round the wider), in the game's 640x448.
struct Placed {
  float nameX, nameY, aboutX, aboutY;
  Box box;
};
Placed place(int i) {
  float widest = 0.0f;
  for (const Choice& c : kChoices) {
    float w, h;
    legendTextSize(c.name, kNameSize, &w, &h);
    widest = std::max(widest, w);
    legendTextSize(c.about, kAboutSize, &w, &h);
    widest = std::max(widest, w);
  }
  const Choice& c = kChoices[i];
  float nw, nh, aw, ah;
  legendTextSize(c.name, kNameSize, &nw, &nh);
  legendTextSize(c.about, kAboutSize, &aw, &ah);
  Placed p;
  p.nameX = 0.5f * (kGameWidth - nw);
  p.nameY = c.y;
  p.aboutX = 0.5f * (kGameWidth - aw);
  p.aboutY = c.y + nh + kAboutGap;
  p.box = {0.5f * (kGameWidth - widest) - kPadX, c.y - kPadTop, 0.5f * (kGameWidth + widest) + kPadX,
           p.aboutY + ah + kPadBottom};
  return p;
}

void choose(int i, const char* how) {
  const Choice& c = kChoices[i];
  std::fprintf(stderr, "first start: %s chosen (%s)\n", c.name, how);
  chooseExperience(userSettings(), settings(), c.experience);
  g_open = false;
  resuppressBindings();  // Enter, still held, isn't the game's first press
}

}  // namespace

bool firstStartWanted(bool testRun) {
  if (experienceChosen(settings())) {
    return false;
  }
  const char* forced = std::getenv("PC_FIRST_START");
  return !testRun || (forced != nullptr && forced[0] == '1');
}

void openFirstStart() {
  g_open = true;
  g_selected = 0;
  float x, y;
  menuPointer(&x, &y, &g_seenMoves);
}

bool firstStartOpen() { return g_open.load(); }

void skipFirstStart() {
  g_open = false;
  resuppressBindings();
}

void firstStartUpdate() {
  if (!g_open.load()) {
    return;
  }
  QuitConfirmKeys keys{};
  takeMenuPresses(&keys);
  // The pointer: moving onto a choice selects it; a click on one chooses it.
  float x, y;
  unsigned moves;
  menuPointer(&x, &y, &moves);
  const bool moved = moves != g_seenMoves;
  g_seenMoves = moves;
  int pointed = -1;
  for (int i = 0; i < 2; ++i) {
    if (place(i).box.contains(x, y)) {
      pointed = i;
    }
  }
  if (moved && pointed >= 0 && pointed != g_selected.load()) {
    g_selected = pointed;
    std::fprintf(stderr, "first start: the pointer selects %s at %.0f,%.0f\n", kChoices[pointed].name, x, y);
  }
  if (keys.click && pointed >= 0) {
    g_selected = pointed;
    choose(pointed, "a click on it");
    return;
  }
  if (keys.accept) {
    choose(g_selected.load(), "the accept key");
    return;
  }
  if (keys.back) {
    std::fprintf(stderr, "first start: skipped (Esc): asked again at the next start\n");
    skipFirstStart();
    return;
  }
  if (keys.up || keys.down || keys.left || keys.right) {
    g_selected = 1 - g_selected.load();
    std::fprintf(stderr, "first start: a key selects %s\n", kChoices[g_selected.load()].name);
  }
}

void drawFirstStart(ImDrawList* list, float width, float height) {
  if (!g_open.load()) {
    return;
  }
  list->AddRectFilled(kLayerAllMin, kLayerAllMax, IM_COL32(0, 0, 0, 255));  // the whole picture, the bars' sides too
  // The game's 640x448 in the window: the largest centred rectangle of its shape, as the menus are drawn.
  const float unit = std::min(width / kGameWidth, height / kGameHeight);
  const float left = 0.5f * (width - kGameWidth * unit), top = 0.5f * (height - kGameHeight * unit);
  const auto text = [&](const char* s, float size, float x, float y, ImU32 color) {
    drawLegendText(list, s, size, left + x * unit, top + y * unit, unit, color);
  };
  const auto centred = [&](const char* s, float size, float y, ImU32 color) {
    float w, h;
    legendTextSize(s, size, &w, &h);
    text(s, size, 0.5f * (kGameWidth - w), y, color);
  };
  centred(kTitle, kTitleSize, kTitleY, IM_COL32(222, 222, 222, 255));
  const int selected = g_selected.load();
  for (int i = 0; i < 2; ++i) {
    const Placed p = place(i);
    const bool lit = i == selected;
    if (lit) {
      list->AddRect(ImVec2(left + p.box.x0 * unit, top + p.box.y0 * unit),
                    ImVec2(left + p.box.x1 * unit, top + p.box.y1 * unit), IM_COL32(255, 255, 255, 255), 0.0f, 0,
                    std::max(1.0f, unit));
    }
    text(kChoices[i].name, kNameSize, p.nameX, p.nameY, lit ? IM_COL32(255, 255, 255, 255) : IM_COL32(128, 128, 128, 255));
    text(kChoices[i].about, kAboutSize, p.aboutX, p.aboutY,
         lit ? IM_COL32(210, 210, 210, 255) : IM_COL32(110, 110, 110, 255));
  }
  centred(kFooter, kAboutSize, kFooterY, IM_COL32(150, 150, 150, 255));
  centred(kSkip, kAboutSize, kFooterY + 20.0f, IM_COL32(110, 110, 110, 255));
}

}  // namespace pc
