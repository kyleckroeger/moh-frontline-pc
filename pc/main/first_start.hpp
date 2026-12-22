// The first start's question: CHOOSE HOW TO PLAY, MODERN or CLASSIC (user_settings.hpp's Experience: the picture
// preset, the HUD, crouch and lean). Asked once, before the game starts (main.cpp's runFirstStart loop presents frames
// with only this on a black screen), drawn in the game's legend font with the port's white box round the choice, as
// the main menu's quit question is. The keys (Up/Down or Left/Right, Enter) and the mouse (pointing selects, a click
// chooses) pick one; there's no way past it without choosing, other than closing the window. F1 changes it all later.
#pragma once

struct ImDrawList;

namespace pc {

// Whether to ask: settings.ini has no experience yet, and this isn't a test run (scripted, --press or headless), unless
// PC_FIRST_START=1 asks for it there.
bool firstStartWanted(bool testRun);

// The question's state: open until a choice is made.
void openFirstStart();
bool firstStartOpen();
// Once a presented frame, while it's open: the keys and the mouse (bindings' menu presses, the menu pointer). A choice
// sets the settings (chooseExperience) and closes it.
void firstStartUpdate();
// Closes it unanswered (it can't be drawn, or Esc): the settings stay, and the next start asks again.
void skipFirstStart();

// Draws it, if it's open, into `list` over everything, for a window `width` x `height`: kept in one function so it
// can draw elsewhere later.
void drawFirstStart(ImDrawList* list, float width, float height);

}  // namespace pc
