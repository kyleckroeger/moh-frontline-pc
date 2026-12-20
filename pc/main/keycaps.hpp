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

// One key's face: a label, or an arrow, lit (pressed) or not.
struct Face {
  std::string label;
  int arrow = kNoArrow;
  bool lit = false;
};

// A single key filling the image.
Image drawKey(const Face& face, int width, int height);

// Four keys as arrow keys are laid out (one above three): up, left, down, right.
Image drawCluster(const Face keys[4], int width, int height);

// A mouse: button 1 left, 2 right, 3 middle, 4 and 5 the side buttons (labelled), 6 wheel up, 7 wheel down.
Image drawMouse(int button, int width, int height);

// Whether a font was found for the labels (without one they are left out).
bool haveFont();

// The PNG file of an image, for tests and pictures.
std::vector<uint8_t> encodePng(const Image& image);

}  // namespace pc::keycaps
