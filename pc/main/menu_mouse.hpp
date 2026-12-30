// The mouse in the game's menus: pointing at an item moves the highlight to it, a left click accepts, the right
// button goes back and the wheel scrolls (menu_mouse.cpp; pc/menu_mouse.h for what the game reports).
#pragma once

#include <SDL3/SDL_video.h>

#include <vector>

namespace pc {

// window: the game's window (null for none). scripted: --press drives the game, and the pointer is the script's.
void initMenuMouse(SDL_Window* window, bool scripted);
// An in-place restart (inplace_restart.hpp): the screens drawn, the controls (in game memory, used again by the new
// boot), the pointer's place, the buttons held, the highlight being moved and the item pointed at are forgotten, as
// in a new process. The pictures and shapes decoded from the disc's files (by name) stay, and so does the setup.
void rebootMenuMouse();

// --press's FRAME:pointer=X/Y: the pointer moves there, in the game's 640x448. A script's clicks and wheel work in
// menus only if it has such an item (useScriptedMenuPointer, as it is read), so scripts that use Mouse1 and the wheel
// for the player alone play as before.
void useScriptedMenuPointer();
void setScriptedMenuPointer(float x, float y);

// Once per input update, on the game thread, first: takes what the studio drew since the last one.
void menuMouseFrame();

// What the menu screen in use drew last, in the game's 640x448 (empty when no menu draws): its legends (a button's
// picture and the text right of it: "Enter SELECT") and every visible text. Any thread (the settings hint reads it).
struct MenuRect {
  float x0, y0, x1, y1;  // a text's: its pen's place (left, top) and its extent
};
struct MenuLegend {
  MenuRect key;
  MenuRect text;
  bool hasText;
  float color[4];  // the text's, once its colour animations end, as the studio has it (0-255; font.cpp doubles it)
};
struct MenuLayout {
  std::vector<MenuLegend> legends;
  std::vector<MenuRect> texts;
};
MenuLayout menuLayout();

// The mouse buttons and wheel as the bindings see them this input update (held, and not waiting to be let go).
struct MenuMouseButtons {
  bool left, right, back, wheelUp, wheelDown;
  bool blocked;  // the settings overlay is open
};
// Then, with the bindings' context (PC_INPUT_*): the game key (pc/input.h) to press this update, or -1.
int menuMouseUpdate(int context, const MenuMouseButtons& buttons);

// A text the port draws among the game's (the pause screen's SETTINGS): an item of its own beside the control drawing
// now, lit (selected) or not. A screen description names it (menu_screens.hpp's kMenuAreaExtra).
void addMenuExtraText(float x0, float y0, float x1, float y1, const float settled[4], const char* text, bool lit);
// The pointer selected that item (select) or moved off it onto the screen's own (!select), once: true with whether its
// move sound is to play (the screen's own selection didn't move, so it plays none).
bool takeMenuExtraPoint(const char* text, bool* select, bool* sound);

// The pointer in the game's 640x448 (negative: not known yet), and a count that changes as it moves. Any thread.
void menuPointer(float* x, float* y, unsigned* moves);
// Game thread, after menuMouseFrame: whether the screen with the pad is screen file `file` (any case:
// "Master_Main.SCR", the main menu's desk).
bool menuScreenIs(const char* file);

// Game thread: the game's Subtitles screen (Options) reads the setting when it opens and writes its own copy back when
// it is left. While it has the pad: menuSubtitles is TRUE with its switch, and setMenuSubtitles turns that switch, by
// the screen's own press in the next event pass, so its picture and what it writes back are right. Else both do nothing.
bool menuSubtitles(bool* on);
void setMenuSubtitles(bool on);

// PC_MENU_MOUSE_DEBUG=1: draws the menus' hover areas (cyan; the one the pointer is in magenta), the legend buttons
// (yellow) and the pointer (red) on a dumped frame (--dump-frames), RGBA. Does nothing otherwise.
void drawMenuMouseOutlines(unsigned char* rgba, unsigned width, unsigned height);

}  // namespace pc
