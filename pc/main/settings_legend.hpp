// The settings hint in the menus: "F1 SETTINGS" drawn as one of the game's own legends ("Enter SELECT", "Esc GO
// BACK"), as if the screen had it: the F1 key in the prompts' key art (keycaps.hpp, the game's typewriter key) at the
// legends' key size, and SETTINGS beside it in the legends' font (the shell's PopupDisplay.gfn, read from the disc at
// start-up), size and colour. No box. It sits inside the game's 640x448 picture (the largest centred rectangle of
// its shape, as the menus are drawn, Widescreen fill too), right-aligned as far from its right edge as the legends
// are from its left (the main menu's margin, unless a screen's legends start nearer the edge), on the legends'
// bottom row (on a screen without legends or text, a movie, the main menu's).
// On the pause screen it is the third legend of the row, CHANGE and CHOOSE moved left for it (pauseLegendShift).
//
// It isn't shown where the screen draws a text or legend in that place (the save screens' three legends on their
// cards), where the screen's legends are all in its upper half (the Mission Log, the password keyboard: laid out
// round them), or on a screen of text without legends (the save screens' messages).
#pragma once

#include "menu_mouse.hpp"

struct ImDrawList;

namespace pc {

// After the disc is open. False (with a line in the log) if the font can't be read: the hint is then typed in the
// overlay's own font.
bool loadSettingsLegendFont();

// Where the hint goes on a screen, in the game's 640x448: its key's box (the legends' key pictures are squares with
// the key in their middle), and the text's pen (left, top). Not shown if the screen has no room for it.
struct SettingsLegendPlace {
  bool shown = false;
  MenuRect key{};
  float textX = 0.0f, textY = 0.0f;
  float color[4]{};  // as MenuLegend's
};
SettingsLegendPlace placeSettingsLegend(const MenuLayout& layout, float textWidth, float textHeight);

// The pause screen's bottom row is CHANGE, CHOOSE and F1 SETTINGS, evenly spaced and centred in the picture: how far
// the game's two legends move for it, in the game's units (0 without the legends' font: then there is no F1 SETTINGS).
float pauseLegendShift();

// A left click at x, y in the game's 640x448 (the menu mouse asks before its own): on the hint as last drawn (its
// key's picture or its word, with the margin the game's legends get), it opens the settings, as F1 does, with the
// screen's choose sound, and takes the click (true): the game doesn't get it. The legends don't change when pointed
// at, so neither does the hint. context: pc/input.h's (the front end's screens and the pause screen choose with
// different sounds).
bool clickSettingsLegend(float x, float y, int context);

// Draws it into `list` (the game layer, game_layer.hpp) for an area `width` x `height` (the layer's 640x448). Without
// the legends' font there is no legend.
void drawSettingsLegend(ImDrawList* list, float width, float height);

// Any text in the legends' font (the main menu's quit question, quit_game.cpp): its width and height in the game's
// 640x448 units at `size` times the font's own, and drawn with its pen's top left at x, y in `list`'s units, `unit`
// of them to a game unit. Without the font, nothing is drawn.
bool legendFontLoaded();  // (loadSettingsLegendFont found it)
void legendTextSize(const char* text, float size, float* width, float* height);
void drawLegendText(ImDrawList* list, const char* text, float size, float x, float y, float unit, unsigned color);

}  // namespace pc
