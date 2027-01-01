// Button prompts that follow the input device.
//
// The game's menus and hints name GameCube buttons: in the legends ("A SELECT", "B GO BACK", the control pad's
// "BROWSE"), on the pause screen, and in text ("Press ACTION to Open Door", "Press START to View Objectives", the
// memory card messages' "press the A Button"). While the keyboard and mouse are in use, and no controller is, they
// show the keys those actions are bound to (bindings.ini, so rebinding changes them): keycaps and a mouse drawn by
// code (keycaps.hpp) in place of the button sprites, and the key's name in the text. When a controller is used, its
// own buttons show (pad_glyphs.hpp: Xbox, PlayStation or Nintendo buttons drawn in the keys' style, in the GameCube
// buttons' places and names), or for a GameCube controller the game's own art. The art stays in the game either way.
//
// Only what is drawn changes (pc/prompts.h): game memory is the same with either kind of prompt.
#pragma once

#include <string>

struct SDL_Window;

namespace pc {

enum class PromptStyle {
  Automatic,  // the device last used: the keyboard and mouse until a controller is used
  Keyboard,   // always the keyboard and mouse
  GameCube,   // always the GameCube's buttons
};

// --prompts, for tests: auto, keyboard or gamecube; false if it's none of them.
bool parsePromptStyle(const std::string& text, PromptStyle* style);
const char* promptStyleName(PromptStyle style);

// The device they follow is pad_devices.hpp's.
void initPrompts(PromptStyle style);
// An in-place restart (inplace_restart.hpp): the sprites, files and pages known by their game addresses (used again
// by the new boot), the queued text runs and replaced texts, the alignment and when the controller screens were last
// shown are forgotten, as in a new process; pages' textures are retired, as GX may still read them. The style, the
// device last used (a device the player holds, as the window stays) and the prompts' own textures stay.
void rebootPrompts();
void setPromptStyle(PromptStyle style);
PromptStyle promptStyle();
// settings.ini's button_prompts: whether the hints that name a button show during play (pcPromptHidden).
void setPromptHints(bool on);

// Whether the keyboard and mouse prompts show now.
bool keyboardPrompts();

// Whether one of the controller layout screens (the options' controller configuration and its layouts) was drawn
// in the last few frames: there the GameCube controller is meant, and the settings overlay notes where the keys are.
bool controllerScreenShown();

// The keycap art for each prompt sprite, as PNG files in dir (for tests and the pictures in the reports).
void writePromptPictures(const std::string& dir);

// A journal page's or controller layout's shape file (.gsh from the disc) as the keyboard and mouse prompts show it,
// written as a PNG. False if the file isn't one of those pictures. For tests and pictures to look at.
bool writePagePicture(const std::string& shapeFile, const std::string& png);

// The text a prompt shows in place of `text`, as pcPromptText does; empty if it doesn't change. For tests.
std::string promptTextFor(const std::string& text);

}  // namespace pc
