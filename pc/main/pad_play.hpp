// Playing with a controller: the Modern layout, and the sticks.
//
// Two controller layouts (settings.ini's pad_layout):
//
// - modern: the controller's buttons drive the game's actions through bindings of their own (bindings.hpp's pad
//   inputs; bindings.ini's [pad_play] and [pad_menu]), as the keyboard's keys do, so every button a modern controller
//   has can be used and rebound. The left stick moves as the GameCube's Control Stick. The right stick turns the view
//   at a rate, added to the yaw and pitch where the mouse's motion is (mouse.hpp), so it is as fine as a float, shows
//   in frames between updates, and isn't held to the GameCube's top speed.
// - original: the controller is the GameCube's, through Aurora: the game's own five layouts, its custom ones, its
//   turning. A GameCube controller always plays so, having no buttons to spare, and so does multiplayer.
//
// There is no aim assist in either: the original game has none (a shot goes where the camera points, give or take the
// weapon's spread), and the port adds none.
#pragma once

#include <dolphin/pad.h>

#include <string>

namespace pc {

struct PadSettings {
  bool modern = true;
  double sensitivity = 1.5;       // 1: the GameCube's top turning speed
  double aimSensitivity = 0.75;   // times the game's own slow-down while aiming
  double scopeSensitivity = 1.0;  // and through a scope
  bool invert = false;
  double deadZone = 0.12;  // of a stick's reach
  bool southpaw = false;   // the sticks trade places
  bool crouchHold = false;
  int vibration = 50;  // percent
};
void setPadSettings(const PadSettings& settings);
PadSettings padSettings();

// Whether the controller plays in the Modern layout now.
bool padModern();
bool padCrouchHold();

// pad_devices.cpp: the controller in use moved an axis (SDL's, -32768 to 32767); all zero when it leaves.
void notePadAxis(int axis, int value);
void resetPadAxes();
// Main thread, once a frame: the turning follows the settings and the device in use.
void updatePadPlay();

// A stick past its dead zone, as the part of its reach left over, 0 to 1 long, in the direction it is held: round, so
// that no direction sticks to an axis. Full at 95% of the reach, which worn sticks still make.
struct Stick {
  double x, y;
};
Stick shapeStick(int x, int y, double deadZone);
// The turn a shaped stick makes, in radians a second (x right, y down).
Stick lookRate(const Stick& stick, const PadSettings& settings);
// The moving stick as a clamped GameCube stick; false if it rests.
bool padMoveStick(PADStatus* pad);

// What the controller in use calls an input (bindings.hpp's pad inputs): "A", "Cross", "RB", "D-pad Up".
std::string padInputLabel(int input);

// keyboard.cpp: whether the PC's controller is what the game's port 1 reads (pcFilterPads acts only then).
void setPadReachesGame(bool reaches);

}  // namespace pc
