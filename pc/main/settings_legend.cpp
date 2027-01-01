#include "settings_legend.hpp"

#include "game_keys.hpp"
#include "keycaps.hpp"
#include "loading_text.hpp"
#include "pad_devices.hpp"
#include "pad_glyphs.hpp"
#include "prompts.hpp"
#include "pause_settings.hpp"
#include "settings_overlay.hpp"

#include <aurora/imgui.h>
#include <imgui.h>
#include <pc/input.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

namespace pc {
namespace {

constexpr const char* kFontFile = "popupdisplay.gfn";  // in shell.viv: the legends' font (the shell's library 9, 8)
constexpr const char* kText = "SETTINGS";
constexpr float kGameWidth = 640.0f, kGameHeight = 448.0f;

// Defaults for a row whose legends have no text: the main menu's bottom row, as the desk draws "Enter SELECT" (its
// key picture 24 square at 22,408, the text 4 right of it at 50,412), 20 from the left (its BROWSE picture's edge).
constexpr MenuRect kDefaultKey{22.0f, 408.0f, 46.0f, 432.0f};
constexpr float kDefaultMargin = 20.0f;
constexpr float kDefaultGap = 4.0f;          // from the key picture's right edge to the text's pen
constexpr float kDefaultTextOffset = 4.0f;   // the text's top below the key picture's
constexpr float kDefaultColor[4] = {110.0f, 110.0f, 110.0f, 110.0f};  // the legends' grey
// Room kept clear round it, in the game's units: a word's space to the side, a little above and below.
constexpr float kClearX = 16.0f, kClearY = 2.0f;

// The pause screen's row as its file has it: CHANGE's picture starts at 196, CHOOSE's word ends at 448, and 48 is left
// between the two legends. F1 SETTINGS follows at the same distance, laid out as CHOOSE (a 24 wide picture, the word 6
// after it).
constexpr float kPauseLeft = 196.0f, kPauseRight = 448.0f, kPauseApart = 48.0f;
constexpr float kPauseKey = 24.0f, kPauseGap = 6.0f;

const bool g_log = std::getenv("PC_SETTINGS_LEGEND_LOG") != nullptr;

GameFont g_font;
bool g_loaded = false;
// The key's pictures, made once each: F1, or a controller's Back, for each key style.
std::map<std::pair<int, int>, ImTextureID> g_keyTextures;

// Where the hint was last drawn, for clicks (game thread): its key's picture and its word, and when.
std::mutex g_areaLock;
MenuRect g_area{};
std::chrono::steady_clock::time_point g_areaDrawn{};
constexpr auto kAreaFresh = std::chrono::milliseconds(250);  // not drawn since: gone (another screen, the overlay)
constexpr float kClickMargin = 2.0f;  // as the menu mouse gives the game's legends

// The choose sound a click plays, as message 530 numbers it. The front end's screens (shell.viv's .scr scripts) all
// play from the shell's sounds: 0 as they move, 1 as A chooses, 2 as B goes back (the Mission Log, Options' lists,
// the journals, the results and after-mission screens, the save screens). The main menu's desk plays each object's
// own as A goes into it, none of them the settings': it gets the lists' 1. The pause screen plays from the in-level
// sounds, where 0 chooses and 1 moves (PauseScr.scr's row, control 5, through message 530).
constexpr int kFrontEndChoose = 1;
constexpr int kPauseChoose = 0;

// The font's picture, its alpha times `gain` (1 or more) and clamped: made once for each gain (the front end's 1 and
// the pause screen's).
ImTextureID fontTexture(float gain) {
  static std::map<float, ImTextureID> made;
  const auto found = made.find(gain);
  if (found != made.end()) {
    return found->second;
  }
  std::vector<uint8_t> rgba = g_font.rgba;
  for (size_t i = 3; i < rgba.size(); i += 4) {
    rgba[i] = static_cast<uint8_t>(std::min(255.0f, rgba[i] * gain + 0.5f));
  }
  return made[gain] = aurora_imgui_add_texture(static_cast<uint32_t>(g_font.width),
                                               static_cast<uint32_t>(g_font.height), rgba.data());
}

bool overlaps(const MenuRect& a, const MenuRect& b) {
  return std::min(a.x1, b.x1) > std::max(a.x0, b.x0) && std::min(a.y1, b.y1) > std::max(a.y0, b.y0);
}

}  // namespace

bool loadSettingsLegendFont() {
  std::vector<uint8_t> bytes;
  if (!readShellFile(kFontFile, &bytes) || !parseGameFont(bytes.data(), bytes.size(), &g_font)) {
    std::fprintf(stderr, "settings hint: %s couldn't be read from shell.viv: no F1 SETTINGS legend\n",
                 kFontFile);
    return false;
  }
  g_loaded = true;
  return true;
}

float pauseLegendShift() {
  static const float shift = [] {
    float width = 0.0f, height = 0.0f;
    legendTextSize(kText, 1.0f, &width, &height);
    const float right = kPauseRight + kPauseApart + kPauseKey + kPauseGap + width;
    return std::round(0.5f * (kGameWidth - (kPauseLeft + right)));  // (whole units: the text's coordinates are)
  }();
  return g_loaded ? shift : 0.0f;
}

SettingsLegendPlace placeSettingsLegend(const MenuLayout& layout, float textWidth, float textHeight) {
  SettingsLegendPlace place;
  if (layout.pauseRow) {  // after the last of the row, as far from it as the others are from each other
    const MenuLegend* last = nullptr;
    for (const MenuLegend& legend : layout.legends) {
      if (legend.hasText && (last == nullptr || legend.key.x0 > last->key.x0)) {
        last = &legend;
      }
    }
    if (last != nullptr) {
      const float x = last->text.x1 + kPauseApart;
      place.key = {x, last->key.y0, x + (last->key.x1 - last->key.x0), last->key.y1};
      place.textX = place.key.x1 + (last->text.x0 - last->key.x1);
      place.textY = last->text.y0;
      std::copy(last->color, last->color + 4, place.color);
      place.shown = true;
    }
    return place;
  }
  // The legends in the picture's lower half (the Mission Log has its row at the top: not a row to join).
  const MenuLegend* row = nullptr;
  float margin = kGameWidth;
  for (const MenuLegend& legend : layout.legends) {
    if (legend.key.y0 < kGameHeight * 0.5f) {
      continue;
    }
    margin = std::min(margin, legend.key.x0);
    if (row == nullptr || legend.key.y0 > row->key.y0 + 1.0f) {
      row = &legend;
    }
  }
  if (row == nullptr) {
    return place;  // only beside a row of the game's own legends at the bottom: not during the start-up movies and
                   // title (no legends, the user's choice), nor where the legends are elsewhere (the Mission Log's
                   // along its top, the password keyboard's in its plate) or on a screen of text (the save screens'
                   // messages on their cards)
  }
  MenuRect key = kDefaultKey;
  float gap = kDefaultGap, textOffset = kDefaultTextOffset;
  std::copy(kDefaultColor, kDefaultColor + 4, place.color);
  if (row != nullptr) {
    key = row->key;
    if (row->hasText) {
      gap = row->text.x0 - row->key.x1;
      textOffset = row->text.y0 - row->key.y0;
      std::copy(row->color, row->color + 4, place.color);
    }
  }
  if (row == nullptr || margin > 2.0f * kDefaultMargin) {
    margin = kDefaultMargin;  // no legends, or a row that doesn't start at the edge (centred, or on a card): the
                              // main menu's margin
  }
  const float keyWidth = key.x1 - key.x0, keyHeight = key.y1 - key.y0;
  // The key picture is a square with the key in its middle: the margin the legends keep is from the picture's edge.
  const float right = kGameWidth - margin;
  place.textX = right - textWidth;
  place.textY = key.y0 + textOffset;
  place.key = {place.textX - gap - keyWidth, key.y0, place.textX - gap, key.y1};
  // What it covers: the key's picture and the text, with room round them. Taken (a legend row reaching the right
  // side, as on the save screens' cards, which end short of the picture's edge): not shown on that screen. (A row up
  // was tried: on those cards it hangs over the card's edge, which the port can't see.)
  const MenuRect covers{place.key.x0 - kClearX, std::min(key.y0, place.textY) - kClearY, right + kClearX,
                        std::max(key.y1, place.textY + textHeight) + kClearY};
  for (const MenuLegend& legend : layout.legends) {
    if (overlaps(covers, legend.key) || (legend.hasText && overlaps(covers, legend.text))) {
      return place;
    }
  }
  for (const MenuRect& text : layout.texts) {
    if (overlaps(covers, text)) {
      return place;
    }
  }
  place.shown = true;
  return place;
}

void drawSettingsLegend(ImDrawList* list, float width, float height) {
  const MenuLayout layout = menuLayout();
  float textWidth = 0.0f, textHeight = 0.0f;
  std::vector<PlacedGlyph> glyphs;
  if (g_loaded) {  // (without the legends' font, which the disc has, no legend: loadSettingsLegendFont says so)
    glyphs = layoutText(g_font, kText, &textWidth);
    for (const PlacedGlyph& p : glyphs) {
      textHeight = std::max(textHeight, p.y + g_font.glyphs[p.code].height);
    }
  }
  SettingsLegendPlace place = placeSettingsLegend(layout, textWidth, textHeight);
  place.shown = place.shown && g_loaded;
  if (g_log) {
    static std::string last;
    char line[160];
    std::snprintf(line, sizeof line, "settings hint: %zu legends, %zu texts: %s at %.0f,%.0f", layout.legends.size(),
                  layout.texts.size(), place.shown ? "shown" : "hidden", place.key.x0, place.key.y0);
    if (line != last) {
      std::fprintf(stderr, "%s\n", line);
      for (const MenuLegend& l : layout.legends) {
        std::fprintf(stderr, "  legend key %.1f,%.1f-%.1f,%.1f text %.1f,%.1f-%.1f,%.1f colour %.0f %.0f %.0f %.0f\n",
                     l.key.x0, l.key.y0, l.key.x1, l.key.y1, l.text.x0, l.text.y0, l.text.x1, l.text.y1, l.color[0],
                     l.color[1], l.color[2], l.color[3]);
      }
      last = line;
    }
  }
  {
    std::lock_guard lock{g_areaLock};
    g_area = place.shown ? MenuRect{place.key.x0, std::min(place.key.y0, place.textY), place.textX + textWidth,
                                    std::max(place.key.y1, place.textY + textHeight)}
                         : MenuRect{};
    g_areaDrawn = std::chrono::steady_clock::now();
  }
  // With a controller in use the key is its Back button, which opens the settings too: a controller without one (the
  // GameCube's) gets no hint.
  const bool keys = keyboardPrompts();
  if (!place.shown || (!keys && !padHasBack())) {
    return;
  }
  // The game's 640x448 in the window: the largest centred rectangle of its shape.
  const float scale = std::min(width / kGameWidth, height / kGameHeight);
  const float left = 0.5f * (width - kGameWidth * scale), top = 0.5f * (height - kGameHeight * scale);
  const auto at = [&](float x, float y) { return ImVec2(left + x * scale, top + y * scale); };
  // The key: the prompts' picture of F1, as the legends' key pictures are drawn (keycaps.hpp makes the same 128 square
  // the prompts give the game).
  const std::pair<int, int> which{keys ? -1 : static_cast<int>(padFamily()), static_cast<int>(keycaps::style())};
  auto texture = g_keyTextures.find(which);
  if (texture == g_keyTextures.end()) {
    keycaps::Face face;
    face.label = "F1";
    const keycaps::Image image =
        keys ? keycaps::drawKey(face, 128, 128) : padglyphs::draw(padFamily(), padglyphs::kBack, 128, 128);
    texture = g_keyTextures.emplace(which, aurora_imgui_add_texture(static_cast<uint32_t>(image.width),
                                                                static_cast<uint32_t>(image.height), image.rgba.data())).first;
  }
  list->AddImage(texture->second, at(place.key.x0, place.key.y0), at(place.key.x1, place.key.y1));
  // The text in the legends' colour, as the game's font draws it (font.cpp): the studio's colour (0-255) doubled
  // into the vertex colour, its alpha halved then doubled, and the result doubled again (TEV scale 2), each clamped.
  // The last doubling is of the letter's own alpha times the vertex's: over 1 (the pause screen's 200, not the front
  // end's 110) it makes the letters' soft edges heavier, which only a picture with those edges can show.
  const auto channel = [](float c, bool alpha) {
    const float vertex = std::clamp(alpha ? std::floor(c * 0.5f) * 2.0f : c * 2.0f, 0.0f, 255.0f) / 255.0f;
    return std::min(1.0f, vertex * 2.0f);
  };
  const ImU32 color = ImGui::ColorConvertFloat4ToU32(ImVec4(channel(place.color[0], false),
                                                           channel(place.color[1], false),
                                                           channel(place.color[2], false), channel(place.color[3], true)));
  const ImTextureID font = fontTexture(std::max(1.0f, std::floor(place.color[3] * 0.5f) * 4.0f / 255.0f));
  const float iw = 1.0f / g_font.width, ih = 1.0f / g_font.height;
  for (const PlacedGlyph& p : glyphs) {
    const GameFont::Glyph& g = g_font.glyphs[p.code];
    if (g.width == 0 || g.height == 0) {
      continue;
    }
    list->AddImage(font, at(place.textX + p.x, place.textY + p.y),
                   at(place.textX + p.x + g.width, place.textY + p.y + g.height), ImVec2(g.u * iw, g.v * ih),
                   ImVec2((g.u + g.width) * iw, (g.v + g.height) * ih), color);
  }
}

bool legendFontLoaded() { return g_loaded; }

void legendTextSize(const char* text, float size, float* width, float* height) {
  if (!g_loaded) {
    const float fallback = 13.0f * size;  // about the legends' height
    *width = 0.6f * fallback * static_cast<float>(std::strlen(text));
    *height = fallback;
    return;
  }
  float w = 0.0f, h = 0.0f;
  for (const PlacedGlyph& p : layoutText(g_font, text, &w)) {
    h = std::max(h, p.y + g_font.glyphs[p.code].height);
  }
  *width = w * size;
  *height = h * size;
}

void drawLegendText(ImDrawList* list, const char* text, float size, float x, float y, float unit, unsigned color) {
  if (!g_loaded) {  // (no font: no text; loadSettingsLegendFont says so)
    return;
  }
  const ImTextureID font = fontTexture(1.0f);
  float width = 0.0f;
  const float iw = 1.0f / g_font.width, ih = 1.0f / g_font.height, k = size * unit;
  for (const PlacedGlyph& p : layoutText(g_font, text, &width)) {
    const GameFont::Glyph& g = g_font.glyphs[p.code];
    if (g.width == 0 || g.height == 0) {
      continue;
    }
    list->AddImage(font, ImVec2(x + p.x * k, y + p.y * k), ImVec2(x + (p.x + g.width) * k, y + (p.y + g.height) * k),
                   ImVec2(g.u * iw, g.v * ih), ImVec2((g.u + g.width) * iw, (g.v + g.height) * ih), color);
  }
}

bool clickSettingsLegend(float x, float y, int context) {
  {
    std::lock_guard lock{g_areaLock};
    if (g_area.x1 <= g_area.x0 || std::chrono::steady_clock::now() - g_areaDrawn > kAreaFresh ||
        x < g_area.x0 - kClickMargin || x > g_area.x1 + kClickMargin || y < g_area.y0 - kClickMargin ||
        y > g_area.y1 + kClickMargin) {
      return false;
    }
  }
  const int sound = context == PC_INPUT_MENU ? kFrontEndChoose : kPauseChoose;
  if (g_log || std::getenv("PC_MENU_MOUSE_LOG") != nullptr) {
    std::fprintf(stderr, "settings hint: clicked at %.0f,%.0f: the settings open (sound %d)\n", x, y, sound);
  }
  playPauseScreenSound(sound);
  openOverlay();
  return true;
}

}  // namespace pc
