// Button prompts painted into whole pictures: screens whose GameCube buttons are part of the picture itself, not
// sprites of their own (prompts.hpp covers those).
//
// - The mission journal's pages (J1_1_pg1.gsh ... J5_4_pg3.gsh, 640x448): every page has the round A and B buttons
//   painted at its foot ("A Next Page", "B Exit Journal", "A Begin Level", "B Previous Page"). They are painted
//   out and the keys bound to the menus' accept and back drawn in their place.
// - The controller layout pictures (Config_1.gsh ... Config_5.gsh): the GameCube controller with each button's job.
//   With the keyboard and mouse, the controller gives way to a card listing the keys for those jobs, under the
//   layout's own title.
//
// The pictures are made at twice the game's size so the keys stay sharp on a large screen; the game's quad and its
// texture coordinates don't change, so the page lands where it always did.
#pragma once

#include "keycaps.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pc::pages {

// A GameCube shape file's (SHPG) first picture, if it is CMPR (the format of every shell picture): false otherwise.
bool decodeShape(const uint8_t* file, size_t size, keycaps::Image* out);

// Twice the size, filtered.
keycaps::Image upscale2(const keycaps::Image& image);

// Draws the picture for an input (a key, mouse button or wheel) at a size.
using InputPicture = std::function<keycaps::Image(int input, int width, int height)>;

// A journal page (decoded at the game's size) with its A and B buttons replaced by the pictures of `accept` and
// `back`, at twice the size; `wide` says which inputs get a wider keycap (long names). False if the buttons aren't
// where every page has them.
bool journalPage(const keycaps::Image& page, int accept, int back, const InputPicture& picture,
                 const std::function<bool(int)>& wide, keycaps::Image* out);

// One row of the keyboard and mouse card: a picture and what it does.
struct CardRow {
  keycaps::Image picture;  // drawn at kCardKeyHeight high, at most kCardKeyWidth wide
  std::string label;
};
constexpr int kCardKeyWidth = 88;
constexpr int kCardKeyHeight = 52;

// A controller layout picture (at the game's size) with the controller replaced by the card, at twice the size.
// False if the picture isn't the size the layouts are.
bool layoutPage(const keycaps::Image& page, const std::vector<CardRow>& rows, const std::string& heading,
                const std::string& footer, keycaps::Image* out);

}  // namespace pc::pages
