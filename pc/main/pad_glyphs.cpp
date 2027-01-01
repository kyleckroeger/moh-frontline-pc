#include "pad_glyphs.hpp"

#include "bindings.hpp"

#include <SDL3/SDL_gamepad.h>

#include <algorithm>
#include <cmath>
#include <functional>

namespace pc::padglyphs {
namespace {

using keycaps::Image;

struct Rgb {
  uint8_t r, g, b;
};

// The typewriter keys' metal and ink (keycaps.cpp), for the shapes drawn here: a dull nickel rim, matte black.
constexpr Rgb kOutline{16, 16, 12};
constexpr Rgb kRimTop{150, 146, 134};
constexpr Rgb kRimBottom{132, 128, 117};
constexpr Rgb kInkTop{30, 29, 27};
constexpr Rgb kInkBottom{24, 23, 21};
constexpr Rgb kLabel{222, 214, 192};
constexpr Rgb kBrassTop{171, 146, 82};
constexpr Rgb kBrassBottom{128, 107, 57};

// Each pad's face buttons, muted to sit with the worn keys: printed colours faded as old paint is.
constexpr Rgb kXboxColors[4] = {{118, 168, 84}, {198, 88, 70}, {88, 134, 198}, {214, 182, 78}};  // A B X Y
constexpr Rgb kPlayColors[4] = {{132, 160, 214}, {212, 108, 100}, {204, 146, 186}, {104, 182, 156}};

// Lays a shape over the image: `distance` is its signed distance (negative inside) at a pixel's centre.
void paint(Image& image, const std::function<float(float, float)>& distance, Rgb top, Rgb bottom, float y0 = 0,
           float y1 = -1) {
  if (y1 < 0) {
    y1 = static_cast<float>(image.height);
  }
  for (int y = 0; y < image.height; ++y) {
    const float t = std::clamp((y + 0.5f - y0) / std::max(1.0f, y1 - y0), 0.0f, 1.0f);
    const float c[3] = {top.r + (bottom.r - top.r) * t, top.g + (bottom.g - top.g) * t,
                        top.b + (bottom.b - top.b) * t};
    for (int x = 0; x < image.width; ++x) {
      const float cover = std::clamp(0.5f - distance(x + 0.5f, y + 0.5f), 0.0f, 1.0f);
      if (cover <= 0.0f) {
        continue;
      }
      uint8_t* d = &image.rgba[(static_cast<size_t>(y) * image.width + x) * 4];
      const float da = d[3] / 255.0f;
      const float outA = cover + da * (1 - cover);
      for (int k = 0; k < 3; ++k) {
        const float v = (c[k] * cover + d[k] * da * (1 - cover)) / outA;
        d[k] = static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 255.0f)));
      }
      d[3] = static_cast<uint8_t>(std::lround(outA * 255));
    }
  }
}

float segment(float px, float py, float ax, float ay, float bx, float by) {
  const float vx = bx - ax, vy = by - ay;
  const float t = std::clamp(((px - ax) * vx + (py - ay) * vy) / (vx * vx + vy * vy), 0.0f, 1.0f);
  return std::hypot(px - ax - vx * t, py - ay - vy * t);
}

float box(float px, float py, float cx, float cy, float hx, float hy, float radius) {
  const float qx = std::fabs(px - cx) - (hx - radius), qy = std::fabs(py - cy) - (hy - radius);
  return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - radius;
}

Image blank(int width, int height) {
  Image image;
  image.width = width;
  image.height = height;
  image.rgba.assign(static_cast<size_t>(width) * height * 4, 0);
  return image;
}

// A PlayStation face button: a round key with its shape drawn in.
Image playButton(Glyph glyph, int width, int height) {
  Image image = keycaps::drawKey({""}, width, height);
  const float cx = width * 0.5f, cy = height * 0.5f, r = height * 0.17f, w = std::max(2.0f, height * 0.055f);
  const Rgb color = kPlayColors[glyph];
  switch (glyph) {
  case kSouth:  // cross
    paint(image, [&](float x, float y) {
      const float d = r * 0.92f;
      return std::min(segment(x, y, cx - d, cy - d, cx + d, cy + d), segment(x, y, cx - d, cy + d, cx + d, cy - d)) -
             w * 0.5f;
    }, color, color);
    break;
  case kEast:  // circle
    paint(image, [&](float x, float y) { return std::fabs(std::hypot(x - cx, y - cy) - r) - w * 0.5f; }, color,
          color);
    break;
  case kWest:  // square
    paint(image, [&](float x, float y) { return std::fabs(box(x, y, cx, cy, r * 0.85f, r * 0.85f, w * 0.3f)) - w * 0.5f; },
          color, color);
    break;
  default: {  // triangle
    const float ax = cx, ay = cy - r * 1.05f, bx = cx + r, by = cy + r * 0.68f, qx = cx - r, qy = by;
    paint(image, [&](float x, float y) {
      return std::min({segment(x, y, ax, ay, bx, by), segment(x, y, bx, by, qx, qy), segment(x, y, qx, qy, ax, ay)}) -
             w * 0.5f;
    }, color, color);
    break;
  }
  }
  return image;
}

// The D-pad: a matte cross in a metal rim, the arm meant in brass, each arm's direction engraved.
Image dpad(int width, int height, int lit) {
  Image image = blank(width, height);
  const float cx = width * 0.5f, cy = height * 0.5f;
  const float arm = height * 0.46f, half = height * 0.16f;
  const auto cross = [&](float grow) {
    return [=](float x, float y) {
      return std::min(box(x, y, cx, cy, arm + grow, half + grow, height * 0.03f + grow),
                      box(x, y, cx, cy, half + grow, arm + grow, height * 0.03f + grow));
    };
  };
  const float outline = std::max(1.0f, height * 0.025f), rim = std::max(1.5f, height * 0.04f);
  paint(image, cross(0), kOutline, kOutline);
  paint(image, cross(-outline), kRimTop, kRimBottom);
  paint(image, cross(-outline - rim), kInkTop, kInkBottom);
  static const float kDirs[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};  // keycaps::Arrow order: up, right, down, left
  for (int a = 0; a < 4; ++a) {
    const float ax = cx + kDirs[a][0] * arm * 0.62f, ay = cy + kDirs[a][1] * arm * 0.62f;
    if (a == lit) {
      paint(image, [&](float x, float y) {
        return box(x, y, cx + kDirs[a][0] * (arm + half) * 0.5f, cy + kDirs[a][1] * (arm + half) * 0.5f,
                   kDirs[a][0] != 0 ? (arm - half) * 0.5f - outline - rim : half - outline - rim,
                   kDirs[a][1] != 0 ? (arm - half) * 0.5f - outline - rim : half - outline - rim, height * 0.02f);
      }, kBrassTop, kBrassBottom);
    }
    // A small triangle pointing out along the arm.
    const float s = half * 0.55f;
    const float tipX = ax + kDirs[a][0] * s * 0.7f, tipY = ay + kDirs[a][1] * s * 0.7f;
    const float baseX = ax - kDirs[a][0] * s * 0.5f, baseY = ay - kDirs[a][1] * s * 0.5f;
    const float px = -kDirs[a][1] * s * 0.75f, py = kDirs[a][0] * s * 0.75f;
    const Rgb ink = a == lit ? Rgb{26, 24, 18} : kLabel;
    paint(image, [&](float x, float y) {
      const auto edge = [](float ax_, float ay_, float bx_, float by_, float x_, float y_) {
        const float ex = bx_ - ax_, ey = by_ - ay_;
        return (ex * (y_ - ay_) - ey * (x_ - ax_)) / std::hypot(ex, ey);
      };
      const float p0x = tipX, p0y = tipY, p1x = baseX + px, p1y = baseY + py, p2x = baseX - px, p2y = baseY - py;
      const float sign = edge(p0x, p0y, p1x, p1y, p2x, p2y) > 0 ? -1.0f : 1.0f;
      return std::max({sign * edge(p0x, p0y, p1x, p1y, x, y), sign * edge(p1x, p1y, p2x, p2y, x, y),
                       sign * edge(p2x, p2y, p0x, p0y, x, y)});
    }, ink, ink);
  }
  return image;
}

// A stick: a dished round key, its letter small in the middle; pressed (L3, R3), its rim in brass.
Image stick(bool right, bool pressed, PadFamily family, int width, int height) {
  Image image = blank(width, height);
  const float cx = width * 0.5f, cy = height * 0.5f, r = height * 0.46f;
  const float outline = std::max(1.0f, height * 0.025f), rim = std::max(2.0f, height * 0.07f);
  const auto disc = [&](float radius) { return [=](float x, float y) { return std::hypot(x - cx, y - cy) - radius; }; };
  paint(image, disc(r), kOutline, kOutline);
  paint(image, disc(r - outline), pressed ? kBrassTop : kRimTop, pressed ? kBrassBottom : kRimBottom);
  paint(image, disc(r - outline - rim), kInkTop, kInkBottom);
  // The dish: a fine ring of the rim's metal.
  paint(image, [&](float x, float y) { return std::fabs(std::hypot(x - cx, y - cy) - r * 0.55f) - height * 0.012f; },
        kRimBottom, kRimBottom);
  const std::string label = family == PadFamily::PlayStation ? (right ? (pressed ? "R3" : "R") : (pressed ? "L3" : "L"))
                                                             : (right ? "RS" : "LS");
  keycaps::Image letters = keycaps::drawCaption(label, static_cast<int>(r * 1.1f), static_cast<int>(r * 0.6f), 0.5f,
                                                false);
  keycaps::blit(image, letters, static_cast<int>(cx - letters.width * 0.5f), static_cast<int>(cy - letters.height * 0.5f));
  return image;
}

}  // namespace

bool wide(Glyph glyph) {
  return glyph == kLeftShoulder || glyph == kRightShoulder || glyph == kLeftTrigger || glyph == kRightTrigger ||
         glyph == kStart || glyph == kBack;
}

std::string name(PadFamily family, Glyph glyph) {
  static const char* const kXbox[kGlyphs] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Menu", "View",
                                             "D-pad", "LS", "RS", "LS", "RS"};
  static const char* const kPlay[kGlyphs] = {"Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2",
                                             "Options", "Create", "D-pad", "L", "R", "L3", "R3"};
  static const char* const kNintendo[kGlyphs] = {"B", "A", "Y", "X", "L", "R", "ZL", "ZR", "+", "-",
                                                 "D-pad", "L", "R", "L", "R"};
  static const char* const kCube[kGlyphs] = {"A", "B", "X", "Y", "Z", "Z", "L", "R", "START", "BACK",
                                             "Control Pad", "Control Stick", "C Stick", "", ""};
  switch (family) {
  case PadFamily::PlayStation:
    return kPlay[glyph];
  case PadFamily::Nintendo:
    return kNintendo[glyph];
  case PadFamily::GameCube:
    return kCube[glyph];
  default:
    return kXbox[glyph];
  }
}

Image draw(PadFamily family, Glyph glyph, int width, int height, int lit) {
  if (glyph == kDPad) {
    return dpad(width, height, lit);
  }
  if (glyph == kLeftStick || glyph == kRightStick || glyph == kLeftStickPress || glyph == kRightStickPress) {
    return stick(glyph == kRightStick || glyph == kRightStickPress,
                 glyph == kLeftStickPress || glyph == kRightStickPress, family, width, height);
  }
  if (family == PadFamily::PlayStation && glyph <= kNorth) {
    return playButton(glyph, width, height);
  }
  keycaps::Face face;
  if (family == PadFamily::PlayStation && glyph >= kStart) {
    face.label = glyph == kStart ? "OPTIONS" : "CREATE";
  } else if (family == PadFamily::Xbox && glyph >= kStart) {
    face.label = glyph == kStart ? "MENU" : "VIEW";
  } else {
    face.label = name(family, glyph);
  }
  if (family == PadFamily::Xbox && glyph <= kNorth) {
    face.tinted = true;
    face.tint[0] = kXboxColors[glyph].r;
    face.tint[1] = kXboxColors[glyph].g;
    face.tint[2] = kXboxColors[glyph].b;
  }
  return keycaps::drawKey(face, width, height);
}

PadPicture pictureOf(int input) {
  constexpr int no = keycaps::kNoArrow;
  switch (input - kInputPad0) {
  case SDL_GAMEPAD_BUTTON_SOUTH:
    return {kSouth, no};
  case SDL_GAMEPAD_BUTTON_EAST:
    return {kEast, no};
  case SDL_GAMEPAD_BUTTON_WEST:
    return {kWest, no};
  case SDL_GAMEPAD_BUTTON_NORTH:
    return {kNorth, no};
  case SDL_GAMEPAD_BUTTON_BACK:
    return {kBack, no};
  case SDL_GAMEPAD_BUTTON_START:
    return {kStart, no};
  case SDL_GAMEPAD_BUTTON_LEFT_STICK:
    return {kLeftStickPress, no};
  case SDL_GAMEPAD_BUTTON_RIGHT_STICK:
    return {kRightStickPress, no};
  case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
    return {kLeftShoulder, no};
  case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
    return {kRightShoulder, no};
  case SDL_GAMEPAD_BUTTON_DPAD_UP:
    return {kDPad, keycaps::kUp};
  case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
    return {kDPad, keycaps::kDown};
  case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
    return {kDPad, keycaps::kLeft};
  case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
    return {kDPad, keycaps::kRight};
  case kInputPadLeftTrigger - kInputPad0:
    return {kLeftTrigger, no};
  case kInputPadRightTrigger - kInputPad0:
    return {kRightTrigger, no};
  default:
    return {-1, no};
  }
}

}  // namespace pc::padglyphs
