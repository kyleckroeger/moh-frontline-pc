// Key bindings: the keyboard and mouse buttons drive the game's actions directly (pc/input.h), whatever controller
// layout is picked in the game's options. The bindings are a table of actions, read from bindings.ini in the user
// folder (written with the defaults when missing).
#pragma once

#include <dolphin/pad.h>

#include <string>

namespace pc {

// Reads DIR/bindings.ini, or writes it with the defaults if there is none. Bad lines are reported and ignored;
// actions the file doesn't name keep their defaults.
void loadBindings(const std::string& userDir);

// Starts following the real keyboard and mouse buttons: not with --press, whose keys replace them.
void initBindings();

// A --press item FRAME:key=NAME: NAME (a key or mouse button, as in bindings.ini) held for the frames a scripted
// press lasts. False if NAME is no key.
bool addScriptedKey(int frame, int frames, const std::string& name);

// Once per game frame, with the frame number: scripted keys are held by it.
void setBindingsFrame(int frame);

// The keyboard's turning and looking in play, now, as a C stick (substickX and substickY, clamped as the game
// clamps a controller's): for frames drawn between updates. False if no look key is held.
bool keyboardLook(PADStatus* pad);

// CGCDevice::Update: the device's analog byte for one of the sticks' axes (0 main stick X, 1 main stick Y, 2 C stick
// X, 3 C stick Y).
u8 analogByte(const PADStatus& pad, unsigned input);

}  // namespace pc
