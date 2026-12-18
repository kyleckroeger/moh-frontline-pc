// A stand-in until the port has its own input settings: the keyboard as a
// GameCube controller in port 1, when no real controller is connected.
#pragma once

#include <string>

namespace pc {
void updateKeyboardPad(int frame);

// Buttons to press at given frames, as FRAME:BUTTON,... (the --press option),
// and mouse motion, as FRAME:mousex=N or FRAME:mousey=N: N counts, all of it at
// that frame (x right, y down). False if the list is malformed. Replaces the
// keyboard and the real mouse.
bool setScriptedPresses(const std::string& list);

// Whether --press gave a script.
bool scriptedInput();
}
