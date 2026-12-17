// A stand-in until the port has its own input settings: the keyboard as a
// GameCube controller in port 1, when no real controller is connected.
#pragma once

#include <string>

namespace pc {
void updateKeyboardPad(int frame);

// Buttons to press at given frames, as FRAME:BUTTON,... (the --press option).
// False if the list is malformed. Replaces the keyboard.
bool setScriptedPresses(const std::string& list);
}
