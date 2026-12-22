// Quitting the game from inside it (quit_game.hpp).

#include "quit_game.hpp"

#include "game_layer.hpp"
#include "menu_mouse.hpp"
#include "pause_settings.hpp"
#include "settings_legend.hpp"
#include "settings_overlay.hpp"

#include <imgui.h>
#include <pc/input.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace pc {
namespace {

constexpr const char* kDesk = "Master_Main.SCR";
constexpr const char* kQuestion = "QUIT THE GAME?";
constexpr const char* kChoices[2] = {"NO", "YES"};
constexpr float kGameWidth = 640.0f, kGameHeight = 448.0f;
constexpr float kTextSize = 1.5f;   // times the legends' font
constexpr float kQuestionY = 190.0f;
constexpr float kChoiceY = 232.0f;
constexpr float kChoiceApart = 90.0f;  // from NO's centre to YES's
// The box round the choice, as the pause screen's SETTINGS item has it: a few units round the letters.
constexpr float kPadX = 8.0f, kPadTop = 4.0f, kPadBottom = 6.0f;
// The front end's sounds (message 530, as settings_legend.cpp has them): 0 moves, 1 chooses, 2 goes back.
constexpr int kMoveSound = 0, kChooseSound = 1, kBackSound = 2;

bool g_enabled = true;
std::atomic_bool g_open{false};
std::atomic_int g_choice{0};  // 0 NO (the first selected), 1 YES
std::atomic_bool g_quit{false};
std::atomic<const char*> g_from{""};
unsigned g_seenMoves = 0;

struct Box {
  float x0, y0, x1, y1;
  bool contains(float x, float y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }
};

// A choice's box in the game's 640x448, and its text's pen.
Box choiceBox(int choice, float* penX, float* penY) {
  float w, h;
  legendTextSize(kChoices[choice], kTextSize, &w, &h);
  const float centre = kGameWidth * 0.5f + (choice == 1 ? -0.5f : 0.5f) * kChoiceApart;  // YES left, NO right
  *penX = centre - 0.5f * w;
  *penY = kChoiceY;
  return {*penX - kPadX, kChoiceY - kPadTop, *penX + w + kPadX, kChoiceY + h + kPadBottom};
}

void closeQuestion() {
  g_open = false;
}

void choose(int choice) {
  playPauseScreenSound(kChooseSound);
  if (choice == 1) {
    requestQuit("the main menu");
  } else {
    std::fprintf(stderr, "quit: the main menu's question: NO\n");
    closeQuestion();
  }
}

}  // namespace

void initQuitGame(bool scripted) {
  const char* on = std::getenv("PC_QUIT_CONFIRM");
  g_enabled = !scripted || (on != nullptr && on[0] == '1');
}

void requestQuit(const char* from) {
  g_from = from;
  if (!g_quit.exchange(true)) {
    std::fprintf(stderr, "quit: asked for in %s\n", from);
  }
}

bool quitRequested() { return g_quit.load(); }

const char* quitRequestedFrom() { return g_from.load(); }

bool quitConfirmOpen() { return g_open.load(); }

bool quitConfirmInput(int context, const QuitConfirmKeys& keys) {
  if (!g_enabled || g_quit.load()) {
    return g_open.load();  // quitting: the question stays up, and the game gets nothing more
  }
  if (!g_open.load()) {
    if (!keys.back || context != PC_INPUT_MENU || overlayOpen() || !menuScreenIs(kDesk)) {
      return false;
    }
    g_open = true;
    g_choice = 0;
    float x, y;
    menuPointer(&x, &y, &g_seenMoves);  // only a pointer moved from now selects
    playPauseScreenSound(kMoveSound);
    std::fprintf(stderr, "quit: the main menu asks\n");
    return true;
  }
  if (context != PC_INPUT_MENU || overlayOpen()) {  // F1 opened the settings over it, or the desk went: NO
    closeQuestion();
    return false;
  }
  // The pointer: moving onto a choice selects it (its move sound once); a click on one chooses it.
  float x, y;
  unsigned moves;
  menuPointer(&x, &y, &moves);
  const bool moved = moves != g_seenMoves;
  g_seenMoves = moves;
  int pointed = -1;
  for (int i = 0; i < 2; ++i) {
    float px, py;
    if (choiceBox(i, &px, &py).contains(x, y)) {
      pointed = i;
    }
  }
  if (moved && pointed >= 0 && pointed != g_choice.load()) {
    g_choice = pointed;
    playPauseScreenSound(kMoveSound);
  }
  if (keys.click && pointed >= 0) {
    g_choice = pointed;
    choose(pointed);
    return true;
  }
  if (keys.back) {
    playPauseScreenSound(kBackSound);
    std::fprintf(stderr, "quit: the main menu's question: NO (back)\n");
    closeQuestion();
    return true;
  }
  if (keys.accept) {
    choose(g_choice.load());
    return true;
  }
  if (keys.left || keys.right || keys.up || keys.down) {
    g_choice = 1 - g_choice.load();
    playPauseScreenSound(kMoveSound);
  }
  return true;
}

void drawQuitConfirm(ImDrawList* list, float width, float height) {
  if (!g_open.load()) {
    return;
  }
  list->AddRectFilled(kLayerAllMin, kLayerAllMax, IM_COL32(0, 0, 0, 170));  // the whole picture, the bars' sides too
  // The game's 640x448 in the window: the largest centred rectangle of its shape, as the menus are drawn.
  const float unit = std::min(width / kGameWidth, height / kGameHeight);
  const float left = 0.5f * (width - kGameWidth * unit), top = 0.5f * (height - kGameHeight * unit);
  float w, h;
  legendTextSize(kQuestion, kTextSize, &w, &h);
  drawLegendText(list, kQuestion, kTextSize, left + (kGameWidth - w) * 0.5f * unit, top + kQuestionY * unit, unit,
                 IM_COL32(222, 222, 222, 255));
  const int selected = g_choice.load();
  for (int i = 0; i < 2; ++i) {
    float px, py;
    const Box box = choiceBox(i, &px, &py);
    const bool lit = i == selected;
    if (lit) {
      list->AddRect(ImVec2(left + box.x0 * unit, top + box.y0 * unit), ImVec2(left + box.x1 * unit, top + box.y1 * unit),
                    IM_COL32(255, 255, 255, 255), 0.0f, 0, std::max(1.0f, unit));
    }
    drawLegendText(list, kChoices[i], kTextSize, left + px * unit, top + py * unit, unit,
                   lit ? IM_COL32(255, 255, 255, 255) : IM_COL32(128, 128, 128, 255));
  }
}

}  // namespace pc
