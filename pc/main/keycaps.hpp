// Keyboard and mouse prompt art, drawn by code: keycaps, a cluster of four keys and a mouse, in the port's own
// style (dark olive keys with light labels, which read on the menus' paper and on dark scenes alike). Nothing here
// comes from another game. Labels use a Windows font (Bahnschrift, else Segoe UI or Arial).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pc::keycaps {

// Straight (not premultiplied) RGBA, rows top to bottom.
struct Image {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;
};

enum Arrow { kNoArrow = -1, kUp = 0, kRight = 1, kDown = 2, kLeft = 3 };

// How keys look: the port's keycaps, or (an alternative to show) typewriter keys like the code entry screen's.
// GameKey: the game's own typewriter key (the name-entry keyboard's, from the disc: setGameKeyArt); without the art
// it draws as Typewriter.
enum class Style { Keycap, Typewriter, GameKey };
void setStyle(Style style);
Style style();

// One key's face: a label, or an arrow, lit (pressed) or not.
struct Face {
  std::string label;
  int arrow = kNoArrow;
  bool lit = false;
  bool tinted = false;  // the label in `tint` (a controller's coloured letters), not the style's own colour
  uint8_t tint[3]{};
};

// A single key filling the image.
Image drawKey(const Face& face, int width, int height);

// Four keys as arrow keys are laid out (one above three): up, left, down, right.
Image drawCluster(const Face keys[4], int width, int height);

// A mouse: button 1 left, 2 right, 3 middle, 4 and 5 the side buttons (labelled), 6 wheel up, 7 wheel down.
Image drawMouse(int button, int width, int height);

// A line of text in the menus' caption style (light, with a dark outline unless `outline` is false), as large as the
// image's height allows, placed across it by `align` (0 left, 0.5 centred, 1 right).
Image drawCaption(const std::string& text, int width, int height, float align, bool outline = true);

// The game's key picture for Style::GameKey: a round key centred in a square image (clear around it), the same key
// lit (the highlighted key, optional), the face's radius as a share of the image's height, and the labels' colours.
struct GameKeyArt {
  Image key;
  Image lit;
  float face = 0.36f;
  uint8_t label[3] = {220, 220, 214};
  uint8_t litLabel[3] = {24, 24, 22};
};
void setGameKeyArt(const GameKeyArt& art);

// Lays src over dst with its top left at (x, y), scaled in opacity.
void blit(Image& dst, const Image& src, int x, int y, float opacity = 1.0f);

// Whether a font was found for the labels (without one they are left out).
bool haveFont();

// The PNG file of an image, for tests and pictures.
std::vector<uint8_t> encodePng(const Image& image);

}  // namespace pc::keycaps
