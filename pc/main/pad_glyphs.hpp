// Controller buttons drawn by code, for the prompts while a controller is in use: Xbox, PlayStation and Nintendo
// pads' buttons in the keys' own style (keycaps.hpp: the game's typewriter key, or the port's keycaps), so they sit
// beside the game's legends as the keyboard's keys do. Round keys for the face buttons with the pad's letter in a
// muted version of its colour (Xbox) or its shape drawn in (PlayStation), bars for the shoulders and triggers, a
// matte cross for the D-pad and a dished key for the sticks. Nothing is copied from any controller's artwork.
//
// The GameCube's buttons are the game's own pictures from the disc: those aren't drawn here.
#pragma once

#include "keycaps.hpp"
#include "pad_devices.hpp"

#include <string>

namespace pc::padglyphs {

// SDL's positional buttons (south is Xbox A, PlayStation cross, Nintendo B), as the game's GameCube buttons reach
// them through Aurora: GameCube A is south, B east, X west, Y north, Z the right shoulder, L and R the triggers.
enum Glyph {
  kSouth,
  kEast,
  kWest,
  kNorth,
  kLeftShoulder,
  kRightShoulder,
  kLeftTrigger,
  kRightTrigger,
  kStart,
  kBack,
  kDPad,  // with `lit` an arm (keycaps::Arrow), or none
  kLeftStick,
  kRightStick,
  kLeftStickPress,
  kRightStickPress,
  kGlyphs,
};

// A button's picture at a size. `lit`: the D-pad's arm to light (keycaps::kNoArrow for none).
keycaps::Image draw(PadFamily family, Glyph glyph, int width, int height, int lit = keycaps::kNoArrow);

// The button's name as text says it ("A", "Cross", "B", "Options", "LT"...).
std::string name(PadFamily family, Glyph glyph);

// The picture for one of a controller's bindable inputs (bindings.hpp), and the D-pad's arm to light. glyph -1: none
// (a paddle, the touchpad).
struct PadPicture {
  int glyph;
  int lit;
};
PadPicture pictureOf(int input);

// Whether the picture is a wide one (shoulders, triggers, Start and Back), drawn at about 1.4 times its height.
bool wide(Glyph glyph);

}  // namespace pc::padglyphs
