// The settings overlay's look (F1), in one place to tune: black and white, as the game's own typewriter keys that
// the prompts show (keycaps.cpp, Style::GameKey): matte, slightly warm black faces in a thin dull metal rim, with
// cream lettering. No colour but a muted red for what needs a restart.
#pragma once

#include <imgui.h>

namespace pc::theme {

constexpr ImVec4 rgba(int r, int g, int b, float a = 1.0f) { return {r / 255.f, g / 255.f, b / 255.f, a}; }

// Panels: the key faces' black, a little lighter for what the mouse is over or holds.
constexpr ImVec4 kBack = rgba(17, 16, 15, 0.96f);  // the window
constexpr ImVec4 kPopup = rgba(22, 21, 20, 0.98f);  // lists that open, tooltips
constexpr ImVec4 kPanel = rgba(30, 29, 27);  // fields, buttons: a key's face
constexpr ImVec4 kPanelHover = rgba(48, 47, 44);
constexpr ImVec4 kPanelActive = rgba(66, 64, 60);
constexpr ImVec4 kHeader = rgba(58, 56, 52);  // the chosen line in a list
constexpr ImVec4 kHeaderHover = rgba(84, 82, 77);

// Lettering: cream as the keys' labels, greys for what matters less.
constexpr ImVec4 kInk = rgba(232, 226, 210);
constexpr ImVec4 kInkBright = rgba(248, 245, 236);  // the title, and what is being typed into (a key listened for)
constexpr ImVec4 kInkDim = rgba(150, 147, 139);
constexpr ImVec4 kInkFaint = rgba(110, 108, 102);  // disabled
constexpr ImVec4 kInkOnCream = rgba(20, 19, 18);  // on a cream (inverted) face

// The keys' metal: rims round fields, keys and the window; darker lines between rows.
constexpr ImVec4 kRim = rgba(138, 135, 126);
constexpr ImVec4 kRimDim = rgba(84, 82, 77);
constexpr ImVec4 kLine = rgba(56, 55, 51);
constexpr ImVec4 kKeyOutline = rgba(6, 6, 5);  // round a key's rim, as the prompts have it

// The cream that marks what is chosen: the open tab, a ticked box, a slider's grab.
constexpr ImVec4 kCream = rgba(222, 214, 192);
constexpr ImVec4 kCreamBright = rgba(244, 238, 222);

// Only for "Restart to apply" and the like.
constexpr ImVec4 kWarn = rgba(196, 92, 78);

// What is behind the open window: the game, darkened.
constexpr ImU32 kDimBehind = IM_COL32(0, 0, 0, 160);

// Fonts (Windows' own): a typewriter face for the title, tabs and headings; a plain sans for the rest. The first
// found is used.
constexpr const char* kBodyFonts[] = {"bahnschrift.ttf", "segoeui.ttf", "arial.ttf"};
constexpr const char* kTypeFonts[] = {"courbd.ttf", "cour.ttf"};
constexpr float kTypeScale = 1.08f;  // Courier is small for its size: a little larger to match the sans
constexpr float kTitleScale = 1.6f;  // the title, against the body's size

// The typewriter face at the overlay's current size (cheats.cpp's headings use it too).
ImFont* typeFont();

// A heading as the overlay's pages have them: typed, with a rule below.
void heading(const char* text);

}  // namespace pc::theme
