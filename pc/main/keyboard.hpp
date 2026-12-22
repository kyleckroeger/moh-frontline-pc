// The controller in port 1 for --press scripts, and an idle one when no real
// controller is connected (the keyboard and mouse go through bindings.cpp).
#pragma once

#include <string>

namespace pc {
void updateKeyboardPad(int frame);

// An in-place restart (inplace_restart.hpp): no scripted mouse motion or pointer move made yet, as in a new process,
// which makes every one up to the frame count at its first update (the count goes on across a restart). The script
// stays.
void rebootKeyboardPad();

// Buttons to press at given frames, as FRAME:BUTTON,... (the --press option),
// or held through a range of frames as FROM-TO:BUTTON,
// keys and mouse buttons as FRAME:key=NAME (bindings.ini's names), and mouse
// motion, as FRAME:mousex=N or FRAME:mousey=N: N counts, all of it at that
// frame (x right, y down). False if the list is malformed. Replaces the
// keyboard and the real mouse.
bool setScriptedPresses(const std::string& list);

// Whether --press gave a script.
bool scriptedInput();
}
