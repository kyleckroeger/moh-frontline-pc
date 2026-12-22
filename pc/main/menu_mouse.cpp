// The mouse in the game's menus (pc/menu_mouse.h).
//
// The menus are UI Studio screens whose scripts move a highlight when the control pad is pressed; nothing in the
// screen data says which item is highlighted or where it is. So the port watches the studio draw: each frame it
// reports every active control of the screen that gets the control pad and what the control draws (texts and
// polygons, their bounds in the game's 640x448 and their colour once running colour animations end).
//
// Items: the screen's visible texts, in lists. Texts drawn under the same top control, aligned in a column (left
// edges, centres or right edges), make a list; texts left alone make a row list with others in their row (the pause
// screen's CONTINUE and QUIT). A legend (a button's picture and the text beside it: "Enter SELECT", "Esc GO BACK")
// is not an item: a click on it presses that button.
//
// The highlighted item of a list: the one whose controls are animated (the highlight's pulse or fade) when the
// others' aren't; else the one under an enabled control when the others aren't; else the one whose colour differs
// from all the others'. The list the control pad moves in is the one whose highlighted item lies under the deepest
// enabled control.
//
// Pointing at an item moves the highlight to it with the control pad's presses, one every few updates, checking
// after each that the highlight moved: up and down in a column, left and right in a row, and between lists the way
// from one to the other (never sideways within a row, where left and right change values). A left click on an
// item goes there and presses A; on a screen without a list to point at (a title, a briefing, a results screen) it
// presses A. The right button and the back button (Mouse4) press B. The wheel presses up and down, or left and
// right in a row list and on an item with a value beside it.
//
// Debug: PC_MENU_MOUSE_LOG=1 prints the current screen's controls, draws, lists and moves.

#include "menu_mouse.hpp"

#include "name_entry.hpp"
#include "settings_legend.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>
#include <pc/input.h>
#include <pc/menu_mouse.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <string>
#include <vector>

namespace pc {
namespace {

// The game's keys for the control pad and buttons in menus (IStudio.cpp's inputs 121..136).
constexpr int kKeyStart = 121;
constexpr int kKeyUp = 123;
constexpr int kKeyDown = 124;
constexpr int kKeyLeft = 125;
constexpr int kKeyRight = 126;
constexpr int kKeyB = 127;
constexpr int kKeyA = 128;
constexpr int kKeyY = 129;
constexpr int kKeyX = 130;
constexpr int kKeyL = 133;
constexpr int kKeyR = 134;

// The game's picture.
constexpr float kGameWidth = 640.0f;
constexpr float kGameHeight = 448.0f;

// Input updates from one press to the next while moving the highlight: pressed, released, then the screen drawn
// with the result.
constexpr int kStepUpdates = 3;
// Presses to give up after.
constexpr int kMaxSteps = 16;
// Input updates to wait for a highlight that can't be told before giving up on the item pointed at.
constexpr int kUnknownUpdates = 30;

struct Node {
  const void* studio;
  u32 screen;
  u32 control;
  u32 flags;
  int parent;  // index in nodes, or -1
  int depth;
};

struct Draw {
  u32 kind;
  float x0, y0, x1, y1;
  float color[4];
  std::string text;
  int node;  // the innermost control drawing it, or -1
};

// A picture's shape: its pixels that show (alpha at least half), with the holes inside filled (a highlight drawn as
// a glow round its object covers the object too).
struct Mask {
  int width = 0, height = 0;
  std::vector<uint8_t> inside;
  float filled = 1.0f;  // the share of the picture inside
  bool at(int x, int y) const {
    return x >= 0 && y >= 0 && x < width && y < height && inside[static_cast<size_t>(y) * width + x] != 0;
  }
};
using MaskPtr = std::shared_ptr<const Mask>;

// A polygon's place on the screen: its bounds, and where its texture's corners (0,0), (1,0), (1,1), (0,1) land.
struct Shape {
  MaskPtr mask;  // null: the whole rectangle
  float corners[8]{};
};

// A polygon of a control that takes A, drawn or not, where it would be (pcMenuMeasured).
struct Measured {
  int parent;  // the drawn control it is below
  u32 control;
  float x0, y0, x1, y1;
  std::string name;
  Shape shape;
};

struct Frame {
  std::vector<Node> nodes;
  std::vector<Draw> draws;
  std::vector<Measured> measured;
  int backdrop = -1;  // the draw that is the screen's backdrop, if its picture is known
  int extraLitParent = -1;  // addMenuExtraText: a lit extra item's parent, whose other controls don't count as lit
};

const bool g_log = std::getenv("PC_MENU_MOUSE_LOG") != nullptr;

// Pictures (the desks' highlight pictures and backdrops), by name, decoded from their shape files once. The shell's
// pictures are CMPR: format 0x1e at +0x30, width and height at +0x34, the blocks from +0x40 in tiles of 8x8 however
// big the picture.
struct Picture {
  int width = 0, height = 0;
  std::vector<uint8_t> rgba;
  const uint8_t* at(int x, int y) const { return rgba.data() + (static_cast<size_t>(y) * width + x) * 4; }
};
std::unordered_map<std::string, std::shared_ptr<const Picture>> g_pictures;

void expand565(unsigned c, int* out) {
  out[0] = (c >> 11 & 31) * 255 / 31;
  out[1] = (c >> 5 & 63) * 255 / 63;
  out[2] = (c & 31) * 255 / 31;
}

std::shared_ptr<const Picture> pictureOf(const std::string& name, const void* file) {
  const auto found = g_pictures.find(name);
  if (found != g_pictures.end()) {
    return found->second;
  }
  std::shared_ptr<Picture> picture;
  const uint8_t* data = static_cast<const uint8_t*>(file);
  if (data != nullptr && data[0] == 'S' && data[1] == 'H' && data[2] == 'P' && data[3] == 'G' && data[0x30] == 0x1e) {
    const int w = data[0x34] << 8 | data[0x35], h = data[0x36] << 8 | data[0x37];
    if (w > 0 && h > 0 && w <= 1024 && h <= 1024) {
      picture = std::make_shared<Picture>();
      picture->width = w;
      picture->height = h;
      picture->rgba.assign(static_cast<size_t>(w) * h * 4, 0);
      const uint8_t* b = data + 0x40;
      for (int ty = 0; ty < h; ty += 8) {
        for (int tx = 0; tx < w; tx += 8) {
          for (int sub = 0; sub < 4; ++sub, b += 8) {
            const int sx = tx + (sub % 2) * 4, sy = ty + (sub / 2) * 4;
            const unsigned c0 = b[0] << 8 | b[1], c1 = b[2] << 8 | b[3];
            int pal[4][4];
            expand565(c0, pal[0]);
            expand565(c1, pal[1]);
            for (int k = 0; k < 3; ++k) {
              pal[2][k] = c0 > c1 ? (2 * pal[0][k] + pal[1][k]) / 3 : (pal[0][k] + pal[1][k]) / 2;
              pal[3][k] = c0 > c1 ? (pal[0][k] + 2 * pal[1][k]) / 3 : 0;
            }
            pal[0][3] = pal[1][3] = pal[2][3] = 255;
            pal[3][3] = c0 > c1 ? 255 : 0;
            const uint32_t bits = static_cast<uint32_t>(b[4]) << 24 | b[5] << 16 | b[6] << 8 | b[7];
            for (int i = 0; i < 16; ++i) {
              const int x = sx + i % 4, y = sy + i / 4;
              if (x < w && y < h) {
                uint8_t* o = picture->rgba.data() + (static_cast<size_t>(y) * w + x) * 4;
                const int* c = pal[bits >> (30 - 2 * i) & 3];
                for (int k = 0; k < 4; ++k) {
                  o[k] = static_cast<uint8_t>(c[k]);
                }
              }
            }
          }
        }
      }
    }
  }
  if (g_log) {
    std::fprintf(stderr, "menu mouse: picture %s: %s\n", name.c_str(), picture ? "decoded" : "not CMPR");
  }
  g_pictures.emplace(name, picture);
  return picture;
}

struct Item {
  float x0, y0, x1, y1;
  float rgb[3];
  int node;
  int top;  // the node under the screen's first control that it's drawn in (or the first control)
  int list = -1;
  std::string text;
  bool animated = false;  // controls between it and its list's common control
  bool picture = false;   // a picture, not a text
  int order = -1;         // on a desk: its control's index, the order the desk turns in
  int enabled = -1;       // the depth of the deepest enabled control above it, -1 for none (the screen's own excluded)
  Shape shape;            // a desk object: its highlight picture's shape
  bool boxText = false;   // a line of a message box's text (boxTexts), not a choice
  float cx() const { return 0.5f * (x0 + x1); }
  float cy() const { return 0.5f * (y0 + y1); }
};

struct List {
  std::vector<int> items;
  bool row = false;  // laid out in a row: left and right move in it
  bool pictures = false;  // of pictures: the control pad moves the way the legend lights it
  bool separate = false;  // drawn by more than one control (not one control's lines)
  bool ring = false;      // a desk: right (or down) turns to the next control, and the last to the first
  int focus = -1;    // the highlighted item, or -1 if that can't be told
  float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
};

// A click target that presses a button: a legend.
struct Button {
  float x0, y0, x1, y1;
  int key;
};

struct Screen {
  bool padUpDown = false;     // the legend's control pad shows up or down lit
  bool padLeftRight = false;  // or left or right
  std::vector<Item> items;
  std::vector<List> lists;
  std::vector<Button> buttons;
  int active = -1;  // the list the control pad moves in
  int focus() const { return active >= 0 ? lists[active].focus : -1; }
};

Frame g_building;
Frame g_frame;            // the last frame drawn
int g_frameAge = 0;       // input updates since it was drawn
std::vector<int> g_open;  // the controls being drawn, innermost last
std::string g_logged;

// The pointer, in the game's 640x448, from the event watch (any thread) or a script.
std::mutex g_lock;
float g_x = -1.0f, g_y = -1.0f;
unsigned g_moves = 0;  // changes with each motion
bool g_scripted = false;
std::atomic_bool g_scriptPoints{false};  // a --press script that points (pointer=X/Y): only then do its clicks count
SDL_Window* g_window = nullptr;
std::atomic_bool g_captured{false};

// The game thread's state.
unsigned g_seenMoves = 0;
bool g_previous[5]{};  // left, right, back, wheel up, wheel down at the last update
struct Seek {
  bool on = false;
  std::string text;  // the target item, by its text and place
  float cx = 0, cy = 0;
  bool accept = false;  // press A when there
  int steps = 0;
  int wait = 0;          // updates until the next look
  int stalls = 0;        // presses that moved nothing
  std::string lastFocus;  // the highlighted item's text before the last press
  std::vector<std::string> visited;  // the items the highlight has been on
  bool otherWay = false;  // going round in a circle: the other axis (pictures)
  int keepKey = -1;       // pictures: the press the seek keeps to (their order goes round, as on a desk)
  float lastFx = 0, lastFy = 0;
  int unknown = 0;  // updates in a row the highlight couldn't be told
  bool jumped = false;  // a desk: the object was asked for in one update (g_jump)
} g_seek;
// A desk object to go to in one update (pcMenuJumpWanted): the studio's pad event, the object's control, the control
// in use, the most presses.
struct Jump {
  bool wanted = false;
  unsigned event = 0, control = 0, from = 0, most = 0;
} g_jump;
// The sounds of a jump's presses (pcMenuSoundHeld): held back while holding, the last press's played once after.
struct HeldSound {
  unsigned short group, id;
  int sound;
};
bool g_holdSounds = false;
std::vector<HeldSound> g_heldSounds;
// The item the pointer is in (its hover area), by its text and place: the pointer selects an item when it enters its
// area, and nothing else selects one, so the highlight stays put while the mouse doesn't move or moves inside it.
struct Under {
  bool on = false;
  std::string text;
  float cx = 0, cy = 0;
} g_under;
// Input updates the legend's control pad still counts as lit for: up or down, left or right.
int g_padUpDown = 0;
int g_padLeftRight = 0;
int g_pressKey = -1;  // a press to give this update (each lasts one update, so edge keys see it once)

// Window coordinates to the game's: the game's shape is the largest centred rectangle of 640x448's aspect (black
// bars in the original shape; menus keep it with Fill too).
void toGame(SDL_Window* window, float wx, float wy, float* gx, float* gy) {
  int w = 0, h = 0;
  SDL_GetWindowSize(window, &w, &h);
  if (w <= 0 || h <= 0) {
    *gx = *gy = -1.0f;
    return;
  }
  const float aspect = kGameWidth / kGameHeight;
  float pw = static_cast<float>(w), ph = static_cast<float>(h);
  if (pw / ph > aspect) {
    pw = ph * aspect;
  } else {
    ph = pw / aspect;
  }
  const float left = 0.5f * (static_cast<float>(w) - pw);
  const float top = 0.5f * (static_cast<float>(h) - ph);
  *gx = (wx - left) * kGameWidth / pw;
  *gy = (wy - top) * kGameHeight / ph;
}

bool SDLCALL watchEvents(void*, SDL_Event* event) {
  if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.which != SDL_TOUCH_MOUSEID && g_window != nullptr &&
      !SDL_GetWindowRelativeMouseMode(g_window)) {
    float gx, gy;
    toGame(g_window, event->motion.x, event->motion.y, &gx, &gy);
    std::lock_guard lock{g_lock};
    g_x = gx;
    g_y = gy;
    ++g_moves;
  }
  return true;
}

// The button a legend's picture stands for (the shell names them after another console's buttons; prompts.cpp).
int legendKey(const std::string& name) {
  static const struct {
    const char* name;
    int key;
  } kLegends[] = {{"X_button", kKeyA}, {"Tri_button", kKeyB}, {"Cir_button", kKeyX}, {"Squ_button", kKeyY},
                  {"L1_button", kKeyL}, {"L2_button", kKeyL}, {"R1_button", kKeyR}, {"R2_button", kKeyR},
                  {"Start_button", kKeyStart}};
  const size_t slash = name.find_last_of("\\/");
  const std::string base = name.substr(slash == std::string::npos ? 0 : slash + 1);
  for (const auto& legend : kLegends) {
    if (base.rfind(legend.name, 0) == 0) {
      return legend.key;
    }
  }
  if (base.rfind("DPad_", 0) == 0) {
    return 0;  // the control pad's picture: its text says what it does, but there's nothing to press
  }
  return -1;
}

bool blank(const std::string& text) {
  return std::all_of(text.begin(), text.end(), [](unsigned char c) { return c <= ' '; });
}

bool overlapsRow(float a0, float a1, float b0, float b1) { return std::min(a1, b1) - std::max(a0, b0) > 0.0f; }

float brightness(const float rgb[3]) { return rgb[0] + rgb[1] + rgb[2]; }

bool isHighlight(const std::string& name) {
  const size_t slash = name.find_last_of("\\/");
  const std::string base = name.substr(slash == std::string::npos ? 0 : slash + 1);
  return base.find("HL") != std::string::npos && base.rfind("DPad_", 0) != 0;
}

float rectDistance(float ax0, float ay0, float ax1, float ay1, float bx0, float by0, float bx1, float by1) {
  const float dx = std::max({0.0f, bx0 - ax1, ax0 - bx1});
  const float dy = std::max({0.0f, by0 - ay1, ay0 - by1});
  return std::sqrt(dx * dx + dy * dy);
}

// Screens of pictures (the Audio options' knobs, the Bonus screen's boxes): pictures of one size, each drawn by a
// control of its own, make a list; the highlighted one is the one nearest a highlight picture (*_HL), which the
// screens draw beside or over the item in use only.
void addPictureList(const Frame& frame, Screen& screen) {
  const auto& nodes = frame.nodes;
  std::vector<Item> pictures;
  std::vector<const Draw*> highlights;
  std::vector<const Draw*> faded;  // highlights blinking off just now
  for (const Draw& d : frame.draws) {
    if (d.kind != PC_MENU_POLY || d.node < 0 || !(nodes[d.node].flags & PC_MENU_CURRENT) ||
        nodes[d.node].parent < 0 || legendKey(d.text) >= 0) {
      continue;  // the screen's own pictures are its backdrop
    }
    const float w = d.x1 - d.x0, h = d.y1 - d.y0;
    if (w < 8.0f || h < 8.0f || w * h > 0.4f * kGameWidth * kGameHeight) {
      continue;  // a backdrop
    }
    if (isHighlight(d.text)) {
      (d.color[3] >= 8.0f ? highlights : faded).push_back(&d);
      continue;
    }
    if (d.color[3] < 8.0f) {
      continue;
    }
    bool repeat = false;  // one item a control
    for (Item& other : pictures) {
      if (other.node == d.node) {
        other.x0 = std::min(other.x0, d.x0);
        other.y0 = std::min(other.y0, d.y0);
        other.x1 = std::max(other.x1, d.x1);
        other.y1 = std::max(other.y1, d.y1);
        repeat = true;
      }
    }
    if (repeat) {
      continue;
    }
    Item item;
    item.x0 = d.x0;
    item.y0 = d.y0;
    item.x1 = d.x1;
    item.y1 = d.y1;
    // Spaces padding a line (the memory card screens pad theirs to 40 characters) aren't part of what shows: the box
    // loses their share of the width (as many characters' worth, the font's spaces being about as wide).
    if (d.text.find('\r') == std::string::npos) {
      const size_t first = d.text.find_first_not_of(' ');
      const size_t last = d.text.find_last_not_of(' ');
      const float per = (d.x1 - d.x0) / static_cast<float>(d.text.size());
      item.x0 += per * 0.8f * static_cast<float>(first);
      item.x1 -= per * 0.8f * static_cast<float>(d.text.size() - 1 - last);
    }
    std::memcpy(item.rgb, d.color, sizeof item.rgb);
    item.node = d.node;
    item.text = d.text;
    item.picture = true;
    item.top = d.node;
    for (int n = d.node; n >= 0; n = nodes[n].parent) {
      if (nodes[n].parent >= 0 && (nodes[n].flags & PC_MENU_ENABLED) && item.enabled < nodes[n].depth) {
        item.enabled = nodes[n].depth;
      }
    }
    pictures.push_back(std::move(item));
  }
  if (highlights.empty()) {
    highlights = faded;
  }
  if (highlights.empty()) {
    return;
  }
  // The largest set of one size.
  std::vector<int> best;
  for (size_t i = 0; i < pictures.size(); ++i) {
    std::vector<int> group;
    const float w = pictures[i].x1 - pictures[i].x0, h = pictures[i].y1 - pictures[i].y0;
    for (size_t j = 0; j < pictures.size(); ++j) {
      const float w2 = pictures[j].x1 - pictures[j].x0, h2 = pictures[j].y1 - pictures[j].y0;
      if (std::fabs(w2 - w) <= 0.2f * w && std::fabs(h2 - h) <= 0.2f * h) {
        group.push_back(static_cast<int>(j));
      }
    }
    if (group.size() > best.size()) {
      best = group;
    }
  }
  if (best.size() < 2) {
    return;
  }
  List list;
  const int index = static_cast<int>(screen.lists.size());
  float nearest = 1e9f;
  bool tie = false;
  int focus = -1;
  for (int i : best) {
    Item item = pictures[i];
    item.list = index;
    const int at = static_cast<int>(screen.items.size());
    for (const Draw* hl : highlights) {
      const float d = rectDistance(item.x0, item.y0, item.x1, item.y1, hl->x0, hl->y0, hl->x1, hl->y1);
      if (d < nearest - 1.0f) {
        nearest = d;
        focus = at;
        tie = false;
      } else if (d <= nearest + 1.0f && focus != at) {
        tie = true;
      }
    }
    list.items.push_back(at);
    list.x0 = std::min(list.x0, item.x0);
    list.y0 = std::min(list.y0, item.y0);
    list.x1 = std::max(list.x1, item.x1);
    list.y1 = std::max(list.y1, item.y1);
    screen.items.push_back(std::move(item));
  }
  list.pictures = true;
  list.focus = !tie && nearest < 48.0f ? focus : -1;
  screen.lists.push_back(std::move(list));
}

// Desks (the main menu, the Options screen): of the controls below one control that take A, only the one in use is
// drawn, with its highlight picture (*_HL) over its object. The others' highlight pictures, measured where they would
// be drawn, make a list with it, in the order the desk turns.
// A desk object's shape, from its highlight picture: the pixels that show, if the picture has clear ones (the
// folder, the pistol); else, as most highlight pictures are the object lit up in a rectangle of the backdrop, the
// pixels that differ from the backdrop beneath them (the largest such patch). Holes are filled. Null: use the
// rectangle.
std::unordered_map<std::string, MaskPtr> g_masks;
constexpr int kLitDifference = 40;  // the largest channel difference that is still the backdrop
constexpr int kSpeck = 16;          // lit patches smaller than this are compression noise

long long cross(const std::pair<int, int>& o, const std::pair<int, int>& a, const std::pair<int, int>& b) {
  return static_cast<long long>(a.first - o.first) * (b.second - o.second) -
         static_cast<long long>(a.second - o.second) * (b.first - o.first);
}

// The convex hull of points, anticlockwise (Andrew's monotone chain).
std::vector<std::pair<int, int>> convexHull(std::vector<std::pair<int, int>> points) {
  std::sort(points.begin(), points.end());
  points.erase(std::unique(points.begin(), points.end()), points.end());
  if (points.size() < 3) {
    return points;
  }
  std::vector<std::pair<int, int>> hull(2 * points.size());
  size_t k = 0;
  for (size_t i = 0; i < points.size(); ++i) {
    while (k >= 2 && cross(hull[k - 2], hull[k - 1], points[i]) <= 0) {
      --k;
    }
    hull[k++] = points[i];
  }
  for (size_t i = points.size() - 1, t = k + 1; i > 0; --i) {
    while (k >= t && cross(hull[k - 2], hull[k - 1], points[i - 1]) <= 0) {
      --k;
    }
    hull[k++] = points[i - 1];
  }
  hull.resize(k - 1);
  return hull;
}

bool insideHull(const std::vector<std::pair<int, int>>& hull, int x, int y) {
  if (hull.size() < 3) {
    return false;
  }
  for (size_t i = 0; i < hull.size(); ++i) {
    if (cross(hull[i], hull[(i + 1) % hull.size()], {x, y}) < 0) {
      return false;
    }
  }
  return true;
}

MaskPtr shapeOf(const Frame& frame, const std::string& name, const float* corners) {
  const Draw* backdrop = frame.backdrop >= 0 ? &frame.draws[frame.backdrop] : nullptr;
  char key[512];
  std::snprintf(key, sizeof key, "%s|%s|%.0f,%.0f,%.0f,%.0f,%.0f,%.0f", name.c_str(),
                backdrop ? backdrop->text.c_str() : "", corners[0], corners[1], corners[2], corners[3], corners[6],
                corners[7]);
  const auto found = g_masks.find(key);
  if (found != g_masks.end()) {
    return found->second;
  }
  MaskPtr result;
  const auto known = g_pictures.find(name);
  const Picture* picture = known != g_pictures.end() ? known->second.get() : nullptr;
  if (picture != nullptr) {
    const int w = picture->width, h = picture->height;
    const size_t n = static_cast<size_t>(w) * h;
    std::vector<uint8_t> shows(n, 0);
    size_t showing = 0;
    for (size_t i = 0; i < n; ++i) {
      shows[i] = picture->rgba[i * 4 + 3] >= 128;
      showing += shows[i];
    }
    const char* how = "its clear pixels";
    bool lit = false;  // from the backdrop: the lit pixels may be only a glow round the object
    if (showing > 0.95 * n) {
      how = "the backdrop";
      const auto back = backdrop ? g_pictures.find(backdrop->text) : g_pictures.end();
      const Picture* b = back != g_pictures.end() ? back->second.get() : nullptr;
      showing = 0;
      if (b != nullptr) {
        const float ax = corners[2] - corners[0], ay = corners[3] - corners[1];
        const float bx = corners[6] - corners[0], by = corners[7] - corners[1];
        for (int y = 0; y < h; ++y) {
          for (int x = 0; x < w; ++x) {
            const float u = (x + 0.5f) / w, v = (y + 0.5f) / h;
            const float sx = corners[0] + u * ax + v * bx, sy = corners[1] + u * ay + v * by;
            const int px = static_cast<int>((sx - backdrop->x0) / (backdrop->x1 - backdrop->x0) * b->width);
            const int py = static_cast<int>((sy - backdrop->y0) / (backdrop->y1 - backdrop->y0) * b->height);
            const size_t i = static_cast<size_t>(y) * w + x;
            shows[i] = 0;
            if (px < 0 || py < 0 || px >= b->width || py >= b->height) {
              continue;
            }
            const uint8_t* p = picture->at(x, y);
            const uint8_t* q = b->at(px, py);
            int diff = 0;
            for (int k = 0; k < 3; ++k) {
              diff = std::max(diff, std::abs(p[k] - q[k]));
            }
            shows[i] = diff > kLitDifference;
          }
        }
        // Patches of a few pixels are where the two pictures were compressed differently, not the object.
        std::vector<int> label(n, 0);
        std::vector<int> sizes{0};
        int next = 0;
        std::vector<size_t> stack;
        for (size_t s0 = 0; s0 < n; ++s0) {
          if (!shows[s0] || label[s0]) {
            continue;
          }
          const int id = ++next;
          int size = 0;
          label[s0] = id;
          stack.push_back(s0);
          while (!stack.empty()) {
            const size_t i = stack.back();
            stack.pop_back();
            ++size;
            const int x = static_cast<int>(i % w), y = static_cast<int>(i / w);
            for (int dy = -1; dy <= 1; ++dy) {
              for (int dx = -1; dx <= 1; ++dx) {
                const int nx = x + dx, ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= w || ny >= h) {
                  continue;
                }
                const size_t j = static_cast<size_t>(ny) * w + nx;
                if (shows[j] && !label[j]) {
                  label[j] = id;
                  stack.push_back(j);
                }
              }
            }
          }
          sizes.push_back(size);
        }
        for (size_t i = 0; i < n; ++i) {
          shows[i] = shows[i] && sizes[label[i]] >= kSpeck;
          showing += shows[i];
        }
        lit = true;
      }
    }
    if (showing > 0.02 * n) {
      // Fill the holes: what the picture's edge can't reach through clear pixels is inside.
      auto mask = std::make_shared<Mask>();
      mask->width = w;
      mask->height = h;
      std::vector<uint8_t> outside(n, 0);
      std::vector<size_t> stack;
      const auto seed = [&](size_t i) {
        if (!shows[i] && !outside[i]) {
          outside[i] = 1;
          stack.push_back(i);
        }
      };
      for (int x = 0; x < w; ++x) {
        seed(x);
        seed(static_cast<size_t>(h - 1) * w + x);
      }
      for (int y = 0; y < h; ++y) {
        seed(static_cast<size_t>(y) * w);
        seed(static_cast<size_t>(y) * w + w - 1);
      }
      while (!stack.empty()) {
        const size_t i = stack.back();
        stack.pop_back();
        const int x = static_cast<int>(i % w), y = static_cast<int>(i / w);
        if (x > 0) seed(i - 1);
        if (x < w - 1) seed(i + 1);
        if (y > 0) seed(i - w);
        if (y < h - 1) seed(i + w);
      }
      mask->inside.resize(n);
      size_t count = 0;
      for (size_t i = 0; i < n; ++i) {
        mask->inside[i] = !outside[i];
        count += mask->inside[i];
      }
      mask->filled = static_cast<float>(count) / n;
      if (lit) {
        // A glow that doesn't close round its object (cut off by the screen's edge) fills nothing: then the hull of
        // the lit pixels is the object.
        std::vector<std::pair<int, int>> points;
        for (size_t i = 0; i < n; ++i) {
          if (shows[i]) {
            points.emplace_back(static_cast<int>(i % w), static_cast<int>(i / w));
          }
        }
        const std::vector<std::pair<int, int>> hull = convexHull(points);
        std::vector<uint8_t> inHull(n, 0);
        size_t hullCount = 0;
        for (int y = 0; y < h; ++y) {
          for (int x = 0; x < w; ++x) {
            const size_t i = static_cast<size_t>(y) * w + x;
            inHull[i] = mask->inside[i] || insideHull(hull, x, y);
            hullCount += inHull[i];
          }
        }
        if (count < hullCount / 2) {
          how = "the backdrop (the hull of its glow)";
          mask->inside = std::move(inHull);
          mask->filled = static_cast<float>(hullCount) / n;
        }
      }
      result = std::move(mask);
    }
    if (g_log) {
      std::fprintf(stderr, "menu mouse: shape of %s from %s: %s\n", name.c_str(), how,
                   result ? "found" : "none, its rectangle");
    }
  }
  if (picture != nullptr) {  // (a picture not decoded yet is tried again)
    g_masks.emplace(key, result);
  }
  return result;
}

void addDeskList(const Frame& frame, Screen& screen) {
  const auto& nodes = frame.nodes;
  for (size_t p = 0; p < nodes.size(); ++p) {
    if (!(nodes[p].flags & PC_MENU_CURRENT)) {
      continue;
    }
    bool measured = false;
    for (const Measured& m : frame.measured) {
      measured |= m.parent == static_cast<int>(p) && isHighlight(m.name);
    }
    if (!measured) {
      continue;
    }
    // The one in use: a control right below, taking A, drawing its highlight picture (visible, or, while it blinks,
    // the enabled one's).
    int shownNode = -1;
    Item shown;
    for (int pass = 0; pass < 2 && shownNode < 0; ++pass) {
      for (const Draw& d : frame.draws) {
        if (d.kind != PC_MENU_POLY || d.node < 0 || !isHighlight(d.text)) {
          continue;
        }
        int n = d.node;
        while (n >= 0 && nodes[n].parent != static_cast<int>(p)) {
          n = nodes[n].parent;
        }
        if (n < 0 || !(nodes[n].flags & PC_MENU_ACCEPTS) ||
            (pass == 0 ? d.color[3] < 8.0f : !(nodes[n].flags & PC_MENU_ENABLED))) {
          continue;
        }
        if (shownNode < 0) {
          shownNode = n;
          shown.x0 = d.x0;
          shown.y0 = d.y0;
          shown.x1 = d.x1;
          shown.y1 = d.y1;
          shown.text = d.text;
        } else if (n == shownNode) {
          shown.x0 = std::min(shown.x0, d.x0);
          shown.y0 = std::min(shown.y0, d.y0);
          shown.x1 = std::max(shown.x1, d.x1);
          shown.y1 = std::max(shown.y1, d.y1);
        }
      }
    }
    if (shownNode < 0) {
      continue;
    }
    shown.node = shownNode;
    shown.order = static_cast<int>(nodes[shownNode].control);
    for (const Measured& m : frame.measured) {  // its shape, as measured
      if (m.parent == static_cast<int>(p) && m.control == nodes[shownNode].control && m.name == shown.text) {
        shown.shape = m.shape;
        shown.shape.mask = shapeOf(frame, m.name, m.shape.corners);
      }
    }
    std::vector<Item> desk{shown};
    // The others, where they would be.
    for (const Measured& m : frame.measured) {
      if (m.parent != static_cast<int>(p) || m.control == nodes[shownNode].control || !isHighlight(m.name) ||
          m.x1 - m.x0 < 8.0f || m.y1 - m.y0 < 8.0f) {
        continue;
      }
      const int key = -2 - static_cast<int>(m.control);  // not drawn
      auto other = std::find_if(desk.begin(), desk.end(), [&](const Item& item) { return item.node == key; });
      if (other != desk.end()) {
        other->x0 = std::min(other->x0, m.x0);
        other->y0 = std::min(other->y0, m.y0);
        other->x1 = std::max(other->x1, m.x1);
        other->y1 = std::max(other->y1, m.y1);
        continue;
      }
      Item item;
      item.x0 = m.x0;
      item.y0 = m.y0;
      item.x1 = m.x1;
      item.y1 = m.y1;
      item.node = key;
      item.order = static_cast<int>(m.control);
      item.text = m.name;
      item.shape = m.shape;
      item.shape.mask = shapeOf(frame, m.name, m.shape.corners);
      desk.push_back(std::move(item));
    }
    if (desk.size() < 2) {
      continue;
    }
    List list;
    list.pictures = true;
    list.separate = true;
    list.ring = true;
    const int index = static_cast<int>(screen.lists.size());
    for (Item& item : desk) {
      item.rgb[0] = item.rgb[1] = item.rgb[2] = 255.0f;
      item.top = static_cast<int>(p);
      item.picture = true;
      item.list = index;
      item.enabled = 99;  // the desk is what the control pad turns
      list.items.push_back(static_cast<int>(screen.items.size()));
      list.x0 = std::min(list.x0, item.x0);
      list.y0 = std::min(list.y0, item.y0);
      list.x1 = std::max(list.x1, item.x1);
      list.y1 = std::max(list.y1, item.y1);
      screen.items.push_back(std::move(item));
    }
    list.focus = list.items[0];
    screen.lists.push_back(std::move(list));
  }
}

// Message boxes (the memory card screens): one control draws a column of lines at one left edge, its text with blank
// lines after it, and then, over those blank lines and below them in the same column, its choices (Slot A; YES and
// NO). The column's lines before the blank ones, and anything else the control draws (the free blocks), are text.
// Marks those draws; a control with no choices drawn after its column isn't a message box, and nothing is marked.
std::vector<bool> boxTexts(const Frame& frame) {
  std::vector<bool> text(frame.draws.size(), false);
  std::vector<std::vector<int>> byNode(frame.nodes.size());
  for (size_t j = 0; j < frame.draws.size(); ++j) {
    const Draw& d = frame.draws[j];
    if (d.kind == PC_MENU_TEXT && d.node >= 0) {
      byNode[d.node].push_back(static_cast<int>(j));
    }
  }
  for (const std::vector<int>& draws : byNode) {
    if (draws.size() < 3) {
      continue;
    }
    const float left = frame.draws[draws[0]].x0;
    size_t end = 1;  // the column: lines at its left edge, each below the last
    while (end < draws.size() && std::fabs(frame.draws[draws[end]].x0 - left) < 1.0f &&
           frame.draws[draws[end]].y0 > frame.draws[draws[end - 1]].y0 + 1.0f) {
      ++end;
    }
    size_t blanks = end;  // where its blank lines at the end start
    while (blanks > 0 && blank(frame.draws[draws[blanks - 1]].text)) {
      --blanks;
    }
    if (blanks == 0 || blanks == end) {
      continue;
    }
    const float from = frame.draws[draws[blanks]].y0 - 1.0f;
    std::vector<bool> choice(draws.size(), false);
    bool any = false;
    for (size_t k = end; k < draws.size(); ++k) {
      const Draw& d = frame.draws[draws[k]];
      choice[k] = !blank(d.text) && std::fabs(d.x0 - left) < 1.0f && d.y0 >= from;
      any |= choice[k];
    }
    if (!any) {
      continue;
    }
    for (size_t k = 0; k < draws.size(); ++k) {
      text[draws[k]] = !choice[k];
    }
  }
  return text;
}

// A legend's button picture is about 24 pixels square (in the game's 640x448).
constexpr float kLegendMost = 64.0f;

Screen analyse(const Frame& frame) {
  Screen screen;
  const auto& nodes = frame.nodes;
  // Legends: a button's picture and the visible text just right of it on its row. The control pad's picture lights
  // the directions that do something; the lights blink, so menuMouseUpdate remembers them a while.
  std::vector<bool> legendText(frame.draws.size(), false);
  for (const Draw& d : frame.draws) {
    if (d.kind != PC_MENU_POLY || d.node < 0 || !(nodes[d.node].flags & PC_MENU_CURRENT) || d.color[3] < 8.0f) {
      continue;
    }
    const int key = legendKey(d.text);
    if (key < 0) {
      continue;
    }
    if (d.x1 - d.x0 > kLegendMost || d.y1 - d.y0 > kLegendMost) {
      continue;  // not a legend's button: a picture that size drawn over the menu (a stray prompt) takes no clicks
    }
    const auto named = [&](const char* name) { return d.text.find(name) != std::string::npos; };
    screen.padUpDown |= named("DPad_UpHL") || named("DPad_DownHL");
    screen.padLeftRight |= named("DPad_LeftHL") || named("DPad_RightHL");
    Button button{d.x0, d.y0, d.x1, d.y1, key};
    for (size_t j = 0; j < frame.draws.size(); ++j) {
      const Draw& t = frame.draws[j];
      if (t.kind == PC_MENU_TEXT && t.color[3] >= 8.0f && overlapsRow(t.y0, t.y1, d.y0, d.y1) &&
          t.x0 >= d.x1 - 4.0f && t.x0 <= d.x1 + 24.0f) {
        legendText[j] = true;
        button.x1 = std::max(button.x1, t.x1);
        button.y0 = std::min(button.y0, t.y0);
        button.y1 = std::max(button.y1, t.y1);
      }
    }
    if (key > 0) {
      screen.buttons.push_back(button);
    }
  }
  // Items: the visible texts.
  const std::vector<bool> boxText = boxTexts(frame);
  for (size_t j = 0; j < frame.draws.size(); ++j) {
    const Draw& d = frame.draws[j];
    if (d.kind != PC_MENU_TEXT || legendText[j] || d.node < 0 || !(nodes[d.node].flags & PC_MENU_CURRENT) ||
        d.color[3] < 8.0f || blank(d.text) || d.x1 <= d.x0) {
      continue;
    }
    bool repeat = false;  // drawn twice (a shadow)
    for (const Item& other : screen.items) {
      repeat |= other.text == d.text && std::fabs(other.x0 - d.x0) < 4.0f && std::fabs(other.y0 - d.y0) < 4.0f;
    }
    if (repeat) {
      continue;
    }
    Item item;
    item.x0 = d.x0;
    item.y0 = d.y0;
    item.x1 = d.x1;
    item.y1 = d.y1;
    std::memcpy(item.rgb, d.color, sizeof item.rgb);
    item.node = d.node;
    item.text = d.text;
    item.boxText = boxText[j];
    int top = d.node;
    while (nodes[top].parent >= 0 && nodes[nodes[top].parent].parent >= 0) {
      top = nodes[top].parent;
    }
    item.top = top;
    screen.items.push_back(std::move(item));
  }
  auto& items = screen.items;
  const int count = static_cast<int>(items.size());
  // Texts that go together: under the same top control, or each alone under a control of its own beside the other's
  // (the after-mission menu: Save, Continue, Replay Level and Return to War Room, a control each).
  std::vector<int> perTop(nodes.size(), 0);
  for (const Item& item : items) {
    ++perTop[item.top];
  }
  const auto together = [&](const Item& a, const Item& b) {
    return a.top == b.top || (perTop[a.top] == 1 && perTop[b.top] == 1 && nodes[a.top].parent == nodes[b.top].parent);
  };
  // Lists: columns first, then rows of what is left alone.
  std::vector<int> parent(count);
  for (int i = 0; i < count; ++i) {
    parent[i] = i;
  }
  const auto find = [&](int i) {
    while (parent[i] != i) {
      i = parent[i] = parent[parent[i]];
    }
    return i;
  };
  for (int i = 0; i < count; ++i) {
    for (int j = i + 1; j < count; ++j) {
      const Item& a = items[i];
      const Item& b = items[j];
      if (!together(a, b) || overlapsRow(a.y0, a.y1, b.y0, b.y1)) {
        continue;
      }
      const float height = std::max(a.y1 - a.y0, b.y1 - b.y0);
      const float gap = std::max(a.y0, b.y0) - std::min(a.y1, b.y1);
      if (gap > 3.0f * height) {
        continue;
      }
      if (std::fabs(a.x0 - b.x0) <= 3.0f || std::fabs(a.cx() - b.cx()) <= 3.0f || std::fabs(a.x1 - b.x1) <= 3.0f) {
        parent[find(i)] = find(j);
      }
    }
  }
  std::vector<int> size(count, 0);
  for (int i = 0; i < count; ++i) {
    ++size[find(i)];
  }
  std::vector<bool> inRow(count, false);
  for (int i = 0; i < count; ++i) {
    if (size[find(i)] != 1) {
      continue;
    }
    for (int j = i + 1; j < count; ++j) {
      if (size[find(j)] == 1 && together(items[i], items[j]) &&
          std::fabs(items[i].cy() - items[j].cy()) <= 0.5f * (items[i].y1 - items[i].y0)) {
        parent[find(i)] = find(j);
        inRow[i] = inRow[j] = true;
      }
    }
  }
  std::vector<int> listOf(count, -1);
  for (int i = 0; i < count; ++i) {
    const int root = find(i);
    if (listOf[root] < 0) {
      listOf[root] = static_cast<int>(screen.lists.size());
      screen.lists.emplace_back();
    }
    List& list = screen.lists[listOf[root]];
    for (int other : list.items) {
      list.separate |= items[other].node != items[i].node;
    }
    list.items.push_back(i);
    list.row |= inRow[i];
    items[i].list = listOf[root];
    list.x0 = std::min(list.x0, items[i].x0);
    list.y0 = std::min(list.y0, items[i].y0);
    list.x1 = std::max(list.x1, items[i].x1);
    list.y1 = std::max(list.y1, items[i].y1);
  }
  // Each list's highlighted item.
  const auto ancestors = [&](int node) {
    std::vector<int> chain;
    for (; node >= 0; node = nodes[node].parent) {
      chain.push_back(node);
    }
    return chain;
  };
  for (List& list : screen.lists) {
    // The deepest control common to the list's items.
    std::vector<int> common = ancestors(items[list.items[0]].node);
    for (int i : list.items) {
      const std::vector<int> chain = ancestors(items[i].node);
      common.erase(std::remove_if(common.begin(), common.end(),
                                  [&](int n) { return std::find(chain.begin(), chain.end(), n) == chain.end(); }),
                   common.end());
    }
    const int shared = common.empty() ? -1 : common.front();
    for (int i : list.items) {
      Item& item = items[i];
      for (int n = item.node; n >= 0; n = nodes[n].parent) {
        if (nodes[n].parent >= 0 && (nodes[n].flags & PC_MENU_ENABLED) && item.enabled < nodes[n].depth) {
          item.enabled = nodes[n].depth;
        }
        if (n != shared && list.items.size() > 1 && (nodes[n].flags & PC_MENU_ANIMATED)) {
          bool below = false;  // between the item and the common control
          for (int m = item.node; m >= 0 && m != shared; m = nodes[m].parent) {
            below |= m == n;
          }
          item.animated |= below;
        }
      }
    }
    if (list.items.size() == 1) {
      list.focus = list.items[0];
      continue;
    }
    const auto unique = [&](auto&& test) {
      int found = -1;
      for (int i : list.items) {
        if (test(items[i])) {
          if (found >= 0) {
            return -1;
          }
          found = i;
        }
      }
      return found;
    };
    list.focus = unique([](const Item& item) { return item.animated; });
    if (list.focus < 0) {
      int deepest = -1;
      for (int i : list.items) {
        deepest = std::max(deepest, items[i].enabled);
      }
      bool differ = false;
      for (int i : list.items) {
        differ |= items[i].enabled != deepest;
      }
      if (differ) {
        list.focus = unique([&](const Item& item) { return item.enabled == deepest; });
      }
    }
    if (list.focus < 0) {
      // A colour all the others share, and one item without it.
      const auto same = [](const Item& a, const Item& b) {
        for (int c = 0; c < 3; ++c) {
          if (std::fabs(a.rgb[c] - b.rgb[c]) > 2.0f) {
            return false;
          }
        }
        return true;
      };
      for (int i : list.items) {
        int matches = 0;
        for (int j : list.items) {
          matches += j != i && same(items[i], items[j]);
        }
        if (matches == 0) {
          bool othersAgree = true;
          for (int j : list.items) {
            for (int k : list.items) {
              othersAgree &= j == i || k == i || same(items[j], items[k]);
            }
          }
          if (othersAgree && list.items.size() > 2) {
            list.focus = i;
          } else if (othersAgree && list.items.size() == 2) {
            // Two can't say which is the odd one: the one without the colour most of the screen's texts have (red
            // on the paper screens' grey), else the brighter.
            const int other = list.items[0] == i ? list.items[1] : list.items[0];
            const auto common = [&](int k) {
              int n = 0;
              for (const Item& item : items) {
                n += same(item, items[k]);
              }
              return n;
            };
            if (common(other) >= 3 && common(i) == 1) {
              list.focus = i;
            } else if (common(i) >= 3 && common(other) == 1) {
              list.focus = other;
            } else if (brightness(items[i].rgb) > brightness(items[other].rgb) + 8.0f) {
              list.focus = i;
            } else if (brightness(items[other].rgb) > brightness(items[i].rgb) + 8.0f) {
              list.focus = other;
            }
          }
          break;
        }
      }
    }
  }
  addPictureList(frame, screen);
  addDeskList(frame, screen);
  // The list the control pad moves in.
  int best = -1;
  for (size_t l = 0; l < screen.lists.size(); ++l) {
    const List& list = screen.lists[l];
    if (list.focus < 0) {
      continue;
    }
    const Item& focus = items[list.focus];
    if (best < 0) {
      best = static_cast<int>(l);
      continue;
    }
    const Item& current = items[screen.lists[best].focus];
    const auto rank = [](const Item& item, const List& list) {
      return item.enabled * 4 + (item.animated ? 2 : 0) + (list.items.size() > 1 ? 1 : 0);
    };
    if (rank(focus, list) > rank(current, screen.lists[best])) {
      best = static_cast<int>(l);
    }
  }
  screen.active = best;
  return screen;
}

// Desk objects the highlight went round without reaching: not pointable until the screen has no desk.
std::vector<std::string> g_unreachable;

// An item's hover area: where the pointer selects it. A text: its box (the line's full height, so no gaps between
// letters) and a few pixels round it. A picture (a desk object, a knob): its rectangle.
constexpr float kTextMargin = 3.0f;

struct Area {
  float x0, y0, x1, y1;
  int item;
  Shape shape;  // a desk object: only its picture's pixels that show, and kShapeMargin round them
};

// Pixels round a desk object's shape that still count as in it.
constexpr float kShapeMargin = 3.0f;

// Where a point falls in a shape's picture, from its corners (an affine map: UI Studio's quads are parallelograms).
bool shapeUv(const Shape& shape, float x, float y, float* u, float* v) {
  const float* c = shape.corners;
  const float ax = c[2] - c[0], ay = c[3] - c[1];  // (0,0) to (1,0)
  const float bx = c[6] - c[0], by = c[7] - c[1];  // (0,0) to (0,1)
  const float det = ax * by - ay * bx;
  if (std::fabs(det) < 1e-6f) {
    return false;
  }
  const float px = x - c[0], py = y - c[1];
  *u = (px * by - py * bx) / det;
  *v = (ax * py - ay * px) / det;
  return true;
}

bool inShapeExactly(const Shape& shape, float x, float y) {
  float u, v;
  if (!shapeUv(shape, x, y, &u, &v) || u < 0.0f || v < 0.0f || u >= 1.0f || v >= 1.0f) {
    return false;
  }
  const Mask& m = *shape.mask;
  return m.at(static_cast<int>(u * m.width), static_cast<int>(v * m.height));
}

bool inShape(const Shape& shape, float x, float y) {
  if (inShapeExactly(shape, x, y)) {
    return true;
  }
  constexpr float d = kShapeMargin, e = kShapeMargin * 0.7071f;
  static const float kAround[8][2] = {{d, 0}, {-d, 0}, {0, d}, {0, -d}, {e, e}, {-e, e}, {e, -e}, {-e, -e}};
  for (const auto& o : kAround) {
    if (inShapeExactly(shape, x + o[0], y + o[1])) {
      return true;
    }
  }
  return false;
}

// The items that can be pointed at and their areas.
std::vector<Area> hoverAreas(const Screen& screen) {
  std::vector<Area> areas;
  for (size_t i = 0; i < screen.items.size(); ++i) {
    const Item& item = screen.items[i];
    const List& list = screen.lists[item.list];
    if (list.items.size() == 1 && item.list != screen.active) {
      continue;  // a text alone, not the one the control pad moves: a heading or a label
    }
    if (list.focus < 0 && !list.separate) {
      continue;  // lines of one control (a description), no highlight: not a menu
    }
    if ((list.ring || !list.separate) &&
        std::find(g_unreachable.begin(), g_unreachable.end(), item.text) != g_unreachable.end()) {
      continue;
    }
    if (item.boxText) {
      continue;  // a message box's text (boxTexts), not one of its choices
    }
    if (list.focus >= 0 && item.node != screen.items[list.focus].node &&
        std::count_if(list.items.begin(), list.items.end(),
                      [&](int other) { return screen.items[other].node == item.node; }) >= 2) {
      continue;  // lines of a text drawn by one control, beside items drawn by a control each: text, not items
    }
    if (item.shape.mask) {
      areas.push_back({item.x0 - kShapeMargin, item.y0 - kShapeMargin, item.x1 + kShapeMargin,
                       item.y1 + kShapeMargin, static_cast<int>(i), item.shape});
      continue;
    }
    const float m = item.picture ? 0.0f : kTextMargin;
    areas.push_back({item.x0 - m, item.y0 - m, item.x1 + m, item.y1 + m, static_cast<int>(i), {}});
  }
  return areas;
}

bool inArea(const Area& a, float x, float y) {
  if (x < a.x0 || x > a.x1 || y < a.y0 || y > a.y1) {
    return false;
  }
  return !a.shape.mask || inShape(a.shape, x, y);
}

int findItem(const Screen& screen, const std::string& text, float cx, float cy);

// The item whose area the pointer is in, or -1 (empty space, between items). Where areas overlap (a desk's objects),
// the item the pointer is already in stays; otherwise the smallest area.
int itemAt(const Screen& screen, float x, float y) {
  const std::vector<Area> areas = hoverAreas(screen);
  const int kept = g_under.on ? findItem(screen, g_under.text, g_under.cx, g_under.cy) : -1;
  int found = -1;
  float smallest = 1e18f;
  for (const Area& a : areas) {
    if (!inArea(a, x, y)) {
      continue;
    }
    if (a.item == kept) {
      return kept;
    }
    const float size = (a.x1 - a.x0) * (a.y1 - a.y0) * (a.shape.mask ? a.shape.mask->filled : 1.0f);
    if (size < smallest) {
      smallest = size;
      found = a.item;
    }
  }
  return found;
}

int findItem(const Screen& screen, const std::string& text, float cx, float cy) {
  for (size_t i = 0; i < screen.items.size(); ++i) {
    const Item& item = screen.items[i];
    if (item.text == text && std::fabs(item.cx() - cx) < 8.0f && std::fabs(item.cy() - cy) < 8.0f) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

// The name screens' typewriter (name_entry.cpp): its keys are painted in the backdrop, not drawn as items, so they
// are placed from where the backdrop is drawn. A key's area is its rim's circle and a few pixels round it.
struct Typewriter {
  bool on = false;
  float x0 = 0, y0 = 0, sx = 1, sy = 1;  // the backdrop: the game's x is x0 + the picture's x * sx
};

Typewriter typewriter(const Frame& frame) {
  Typewriter t;
  if (!nameEntryScreen()) {
    return t;
  }
  const auto endsWith = [](const std::string& text, const char* tail) {
    const size_t n = std::strlen(tail);
    if (text.size() < n) {
      return false;
    }
    for (size_t i = 0; i < n; ++i) {
      const char c = text[text.size() - n + i];
      if ((c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c) != tail[i]) {
        return false;
      }
    }
    return true;
  };
  for (const Draw& d : frame.draws) {
    if (d.kind == PC_MENU_POLY && d.x1 > d.x0 && d.y1 > d.y0 &&
        (endsWith(d.text, "\\save_master.gsh") || endsWith(d.text, "\\password_master.gsh"))) {
      t = {true, d.x0, d.y0, (d.x1 - d.x0) / kGameWidth, (d.y1 - d.y0) / kGameHeight};
      break;
    }
  }
  return t;
}

// A key's circle on the screen: centre and radius, its area's margin included.
void keyCircle(const Typewriter& t, int key, float* cx, float* cy, float* r) {
  const NameKeyCap cap = nameKeyCap(key);
  *cx = t.x0 + cap.x * t.sx;
  *cy = t.y0 + cap.y * t.sy;
  *r = cap.r * std::min(t.sx, t.sy) + kTextMargin;
}

int keyAt(const Typewriter& t, float x, float y) {
  for (int key = 0; t.on && key < kNameKeys; ++key) {
    float cx, cy, r;
    keyCircle(t, key, &cx, &cy, &r);
    if (std::hypot(x - cx, y - cy) <= r) {
      return key;
    }
  }
  return -1;
}

int g_keyUnder = -1;  // the typewriter key the pointer is in, as g_under

// Whether an item has a value beside it: another visible text on its row, in another list.
bool hasValue(const Screen& screen, int item) {
  const Item& a = screen.items[item];
  for (const Item& b : screen.items) {
    if (b.list != a.list && b.top == a.top && b.x0 > a.x1 && overlapsRow(a.y0, a.y1, b.y0, b.y1)) {
      return true;
    }
  }
  return false;
}

// Whether the highlight is on `item`: it is the highlighted item, or the list it is in is highlighted as a whole
// (a block of lines in one colour: the difficulty screen's level and its description).
bool highlighted(const Screen& screen, int item) {
  const int focus = screen.focus();
  if (focus < 0) {
    return false;
  }
  if (item == focus) {
    return true;
  }
  if (screen.items[item].list != screen.active || screen.lists[screen.active].pictures) {
    return false;
  }
  // The list in one colour that no text outside it has.
  const auto same = [&](int a) {
    for (int c = 0; c < 3; ++c) {
      if (std::fabs(screen.items[a].rgb[c] - screen.items[focus].rgb[c]) > 2.0f) {
        return false;
      }
    }
    return true;
  };
  for (size_t i = 0; i < screen.items.size(); ++i) {
    const bool inList = screen.items[i].list == screen.active;
    if (!screen.items[i].picture && inList != same(static_cast<int>(i))) {
      return false;
    }
  }
  return true;
}

// The press that moves the highlight from the active list's item toward `target`, or -1 for none.
int stepToward(const Screen& screen, int target, bool otherWay) {
  const int from = screen.focus();
  if (from < 0 || from == target) {
    return -1;
  }
  const Item& f = screen.items[from];
  const Item& t = screen.items[target];
  if (f.list == t.list && screen.lists[f.list].ring) {
    // The shorter way round, in the controls' order.
    const List& list = screen.lists[f.list];
    int from = 0, to = 0;
    for (int i : list.items) {
      from += screen.items[i].order < f.order;
      to += screen.items[i].order < t.order;
    }
    const int n = static_cast<int>(list.items.size());
    const int forward = ((to - from) % n + n) % n;
    const bool next = forward <= n - forward;
    const bool vertical = g_padUpDown > 0 && g_padLeftRight == 0;  // (down on the main desk opens the object)
    return vertical ? (next ? kKeyDown : kKeyUp) : (next ? kKeyRight : kKeyLeft);
  }
  if (f.list == t.list && screen.lists[f.list].pictures) {
    const float dx = t.cx() - f.cx(), dy = t.cy() - f.cy();
    const bool sideways = (g_padLeftRight > 0 && (g_padUpDown == 0 || std::fabs(dx) > std::fabs(dy))) != otherWay;
    if (sideways) {
      return dx > 0 ? kKeyRight : kKeyLeft;
    }
    return dy > 0 ? kKeyDown : kKeyUp;
  }
  if (f.list == t.list) {
    if (screen.lists[f.list].row) {
      return t.cx() > f.cx() ? kKeyRight : kKeyLeft;
    }
    return t.cy() > f.cy() ? kKeyDown : kKeyUp;
  }
  // To another list: never sideways along a row, where left and right change a value.
  if (overlapsRow(f.y0, f.y1, t.y0, t.y1)) {
    return -1;
  }
  const List& a = screen.lists[f.list];
  const List& b = screen.lists[t.list];
  if (!overlapsRow(a.x0, a.x1, b.x0, b.x1)) {  // side by side
    return b.x0 > a.x1 ? kKeyRight : kKeyLeft;
  }
  return t.cy() > f.cy() ? kKeyDown : kKeyUp;
}

void logScreen(const Frame& frame, const Screen& screen) {
  std::string text;
  char line[512];
  for (size_t i = 0; i < frame.nodes.size(); ++i) {
    const Node& n = frame.nodes[i];
    if (!(n.flags & PC_MENU_CURRENT)) {
      continue;
    }
    bool draws = false;
    for (const Draw& d : frame.draws) {
      draws |= d.node == static_cast<int>(i) && d.color[3] >= 8.0f;
    }
    if (!draws && !(n.flags & (PC_MENU_ENABLED | PC_MENU_ANIMATED))) {
      continue;
    }
    std::snprintf(line, sizeof line, "%*sctl %u.%u%s%s%s\n", n.depth * 2, "", n.screen, n.control,
                  (n.flags & PC_MENU_ENABLED) ? " enabled" : "", (n.flags & PC_MENU_ACCEPTS) ? " A" : "",
                  (n.flags & PC_MENU_ANIMATED) ? " animated" : "");
    text += line;
    for (const Draw& d : frame.draws) {
      if (d.node != static_cast<int>(i) || d.color[3] < 8.0f) {
        continue;
      }
      std::snprintf(line, sizeof line, "%*s  %s %.0f,%.0f-%.0f,%.0f rgb %.0f %.0f %.0f \"%.40s\"\n", n.depth * 2, "",
                    d.kind == PC_MENU_TEXT ? "text" : "poly", d.x0, d.y0, d.x1, d.y1, d.color[0], d.color[1],
                    d.color[2], d.text.c_str());
      text += line;
    }
  }
  for (size_t l = 0; l < screen.lists.size(); ++l) {
    const List& list = screen.lists[l];
    std::snprintf(line, sizeof line, "list %zu%s%s:", l, list.row ? " row" : "",
                  static_cast<int>(l) == screen.active ? " active" : "");
    text += line;
    for (int i : list.items) {
      const Item& it = screen.items[i];
      const size_t slash = it.text.find_last_of("\\/");
      std::snprintf(line, sizeof line, " %s\"%.24s\"", i == list.focus ? "*" : "",
                    it.text.c_str() + (slash == std::string::npos ? 0 : slash + 1));
      text += line;
      if (it.picture) {
        std::snprintf(line, sizeof line, "@%.0f,%.0f-%.0f,%.0f", it.x0, it.y0, it.x1, it.y1);
      } else {
        line[0] = 0;
      }
      text += line;
    }
    text += "\n";
  }
  for (const Measured& m : frame.measured) {
    std::snprintf(line, sizeof line, "measured %d:%u %.0f,%.0f-%.0f,%.0f %s\n", m.parent, m.control, m.x0, m.y0, m.x1,
                  m.y1, m.name.c_str());
    text += line;
  }
  for (const Button& b : screen.buttons) {
    std::snprintf(line, sizeof line, "button %d at %.0f,%.0f-%.0f,%.0f\n", b.key, b.x0, b.y0, b.x1, b.y1);
    text += line;
  }
  if (text != g_logged) {
    g_logged = text;
    std::fprintf(stderr, "menu mouse: screen\n%s", text.c_str());
  }
}

void press(int key, const char* why) {
  g_pressKey = key;
  if (g_log) {
    std::fprintf(stderr, "menu mouse: press %d (%s)\n", key, why);
  }
}

void startSeek(const Screen& screen, int target, bool accept) {
  const Item& t = screen.items[target];
  g_seek = {};
  g_seek.on = true;
  g_seek.text = t.text;
  g_seek.cx = t.cx();
  g_seek.cy = t.cy();
  g_seek.accept = accept;
}

void stopSeek(const char* why) {
  if (g_seek.on && g_log) {
    std::fprintf(stderr, "menu mouse: seek \"%s\" ends: %s\n", g_seek.text.c_str(), why);
  }
  g_seek = {};
}

// One look while moving the highlight to the item pointed at.
void seekStep(const Screen& screen) {
  if (g_seek.wait > 0) {
    --g_seek.wait;
    return;
  }
  const int target = findItem(screen, g_seek.text, g_seek.cx, g_seek.cy);
  if (target < 0) {
    stopSeek("the item is gone");
    return;
  }
  const int focus = screen.focus();
  if (focus < 0) {
    // The highlight can't be told (it blinks, the screen is coming in): wait for it a little, press nothing.
    if (++g_seek.unknown > kUnknownUpdates) {
      stopSeek("the highlight can't be told");
    }
    return;
  }
  g_seek.unknown = 0;
  if (highlighted(screen, target)) {
    if (g_seek.accept) {
      press(kKeyA, "click");
    }
    stopSeek("there");
    return;
  }
  if (focus >= 0 && g_seek.steps > 0) {
    const Item& f = screen.items[focus];
    const bool moved = f.text != g_seek.lastFocus || std::fabs(f.cx() - g_seek.lastFx) > 2.0f ||
                       std::fabs(f.cy() - g_seek.lastFy) > 2.0f;
    g_seek.stalls = moved ? 0 : g_seek.stalls + 1;
  }
  if (focus >= 0) {
    const std::string& here = screen.items[focus].text;
    if (std::find(g_seek.visited.begin(), g_seek.visited.end(), here) != g_seek.visited.end()) {
      // Round in a circle: for pictures, try the other axis once.
      if (g_seek.otherWay || !screen.lists[screen.items[focus].list].pictures ||
          screen.lists[screen.items[focus].list].ring) {
        if (screen.lists[screen.items[focus].list].ring || !screen.lists[screen.items[target].list].separate) {
          g_unreachable.push_back(g_seek.text);
        }
        stopSeek("the highlight goes round without getting there");
        return;
      }
      g_seek.otherWay = true;
      g_seek.keepKey = -1;
      g_seek.visited.clear();
    }
    g_seek.visited.push_back(here);
  }
  // Lines of one control: those the highlight never reaches aren't pointable on this screen after that.
  const bool oneControl = !screen.lists[screen.items[target].list].separate;
  if (g_seek.steps >= kMaxSteps || g_seek.stalls >= 2) {
    if (oneControl) {
      g_unreachable.push_back(g_seek.text);
    }
    stopSeek("the highlight doesn't get there");
    return;
  }
  int key = stepToward(screen, target, g_seek.otherWay);
  if (key >= 0 && focus >= 0 && screen.items[focus].list == screen.items[target].list &&
      screen.lists[screen.items[target].list].pictures) {
    if (g_seek.keepKey < 0) {
      g_seek.keepKey = key;
    }
    key = g_seek.keepKey;
  }
  if (key < 0) {
    if (oneControl) {
      g_unreachable.push_back(g_seek.text);
    }
    stopSeek("no way there");
    return;
  }
  if (focus >= 0) {
    g_seek.lastFocus = screen.items[focus].text;
    g_seek.lastFx = screen.items[focus].cx();
    g_seek.lastFy = screen.items[focus].cy();
  }
  ++g_seek.steps;
  g_seek.wait = kStepUpdates - 1;
  // A desk: the object pointed at becomes the one in use in one update, by the screen's own presses sent one after
  // another (IStudio's PCMenuJump), so it doesn't turn through the objects between, and one press's sound plays.
  const List& list = screen.lists[screen.items[target].list];
  if (!g_seek.jumped && focus >= 0 && screen.items[focus].list == screen.items[target].list && list.ring &&
      screen.items[target].order >= 0 && screen.items[focus].order >= 0 && key >= kKeyUp && key <= kKeyRight) {
    g_seek.jumped = true;
    g_jump = {true, static_cast<unsigned>(key - kKeyStart), static_cast<unsigned>(screen.items[target].order),
              static_cast<unsigned>(screen.items[focus].order), static_cast<unsigned>(list.items.size() + 1)};
    if (g_log) {
      std::fprintf(stderr, "menu mouse: jump to control %d with event %u\n", screen.items[target].order, g_jump.event);
    }
    return;
  }
  press(key, "pointing");
}

}  // namespace

// PC_MENU_MOUSE_DEBUG=1: the hover areas drawn on dumped frames (--dump-frames), to check them.
static const bool g_debug = std::getenv("PC_MENU_MOUSE_DEBUG") != nullptr;
struct Outline {
  float x0, y0, x1, y1;
  int kind;  // 0 an item, 1 the item the pointer is in, 2 a legend button, 3 the pointer
  Area area{};  // an item's area: a desk object's is drawn round its shape
  float radius = 0.0f;  // a typewriter key: a circle round the box's centre
};
static std::mutex g_outlineLock;
static std::vector<Outline> g_outlines;

static void keepOutlines(const Screen& screen, float x, float y) {
  std::vector<Outline> outlines;
  const int under = itemAt(screen, x, y);
  for (const Area& a : hoverAreas(screen)) {
    outlines.push_back({a.x0, a.y0, a.x1, a.y1, a.item == under ? 1 : 0, a});
  }
  for (const Button& b : screen.buttons) {
    outlines.push_back({b.x0 - 2.0f, b.y0 - 2.0f, b.x1 + 2.0f, b.y1 + 2.0f, 2});
  }
  if (const Typewriter board = typewriter(g_frame); board.on) {
    const int keyUnder = keyAt(board, x, y);
    for (int key = 0; key < kNameKeys; ++key) {
      float cx, cy, r;
      keyCircle(board, key, &cx, &cy, &r);
      outlines.push_back({cx - r, cy - r, cx + r, cy + r, key == keyUnder ? 1 : 0, {}, r});
    }
  }
  if (x >= 0.0f && y >= 0.0f) {
    outlines.push_back({x - 4.0f, y - 4.0f, x + 4.0f, y + 4.0f, 3});
  }
  std::lock_guard lock{g_outlineLock};
  g_outlines = std::move(outlines);
}

void drawMenuMouseOutlines(unsigned char* rgba, unsigned width, unsigned height) {
  if (!g_debug) {
    return;
  }
  std::vector<Outline> outlines;
  {
    std::lock_guard lock{g_outlineLock};
    outlines = g_outlines;
  }
  // The game's picture: the largest centred rectangle of its shape, as toGame.
  const float scale = std::min(width / kGameWidth, height / kGameHeight);
  const float left = 0.5f * (width - kGameWidth * scale), top = 0.5f * (height - kGameHeight * scale);
  static const unsigned char kColors[4][3] = {{0, 255, 255}, {255, 0, 255}, {255, 255, 0}, {255, 64, 64}};
  const auto dot = [&](int px, int py, const unsigned char* c) {
    if (px >= 0 && py >= 0 && px < static_cast<int>(width) && py < static_cast<int>(height)) {
      unsigned char* p = rgba + (static_cast<size_t>(py) * width + px) * 4;
      p[0] = c[0];
      p[1] = c[1];
      p[2] = c[2];
    }
  };
  for (const Outline& o : outlines) {
    if (o.radius > 0.0f) {
      const float cx = left + 0.5f * (o.x0 + o.x1) * scale, cy = top + 0.5f * (o.y0 + o.y1) * scale;
      const float r = o.radius * scale;
      const int steps = static_cast<int>(r * 8.0f) + 16;
      for (int t = 0; t < (o.kind == 1 ? 2 : 1); ++t) {
        for (int i = 0; i < steps; ++i) {
          const float a = 6.2831853f * i / steps;
          dot(static_cast<int>(cx + (r - t) * std::cos(a)), static_cast<int>(cy + (r - t) * std::sin(a)), kColors[o.kind]);
        }
      }
      continue;
    }
    if (o.area.shape.mask) {
      // The shape's edge: the game's pixels in it with one beside them that isn't, drawn as blocks of the dump's.
      const unsigned char* c = kColors[o.kind];
      const int gx0 = static_cast<int>(std::floor(o.x0)), gx1 = static_cast<int>(std::ceil(o.x1));
      const int gy0 = static_cast<int>(std::floor(o.y0)), gy1 = static_cast<int>(std::ceil(o.y1));
      const int w = gx1 - gx0 + 3, h = gy1 - gy0 + 3;
      std::vector<uint8_t> in(static_cast<size_t>(w) * h, 0);
      for (int gy = gy0 - 1; gy <= gy1 + 1; ++gy) {
        for (int gx = gx0 - 1; gx <= gx1 + 1; ++gx) {
          in[static_cast<size_t>(gy - gy0 + 1) * w + (gx - gx0 + 1)] = inArea(o.area, gx + 0.5f, gy + 0.5f);
        }
      }
      const int block = std::max(1, static_cast<int>(scale + 0.5f)) * (o.kind == 1 ? 2 : 1);
      for (int j = 1; j < h - 1; ++j) {
        for (int i = 1; i < w - 1; ++i) {
          const size_t k = static_cast<size_t>(j) * w + i;
          if (!in[k] || (in[k - 1] && in[k + 1] && in[k - w] && in[k + w])) {
            continue;
          }
          const int px = static_cast<int>(left + (gx0 + i - 1) * scale), py = static_cast<int>(top + (gy0 + j - 1) * scale);
          for (int b = 0; b < block * block; ++b) {
            dot(px + b % block, py + b / block, c);
          }
        }
      }
      continue;
    }
    const int x0 = static_cast<int>(left + o.x0 * scale), x1 = static_cast<int>(left + o.x1 * scale);
    const int y0 = static_cast<int>(top + o.y0 * scale), y1 = static_cast<int>(top + o.y1 * scale);
    const unsigned char* c = kColors[o.kind];
    for (int t = 0; t < (o.kind == 1 ? 2 : 1); ++t) {
      for (int px = x0; px <= x1; ++px) {
        dot(px, y0 + t, c);
        dot(px, y1 - t, c);
      }
      for (int py = y0; py <= y1; ++py) {
        dot(x0 + t, py, c);
        dot(x1 - t, py, c);
      }
    }
  }
}

void initMenuMouse(SDL_Window* window, bool scripted) {
  g_window = window;
  g_scripted = scripted;
  if (window != nullptr && !scripted) {
    SDL_AddEventWatch(watchEvents, nullptr);
  }
}

void rebootMenuMouse() {
  g_building = {};
  g_frame = {};
  g_frameAge = 0;
  g_open.clear();
  g_logged.clear();
  {
    std::lock_guard lock{g_lock};
    g_x = g_y = -1.0f;  // unknown until the pointer moves; a script's pointer=X/Y moves are made again (keyboard.cpp)
    g_moves = 0;
  }
  g_seenMoves = 0;
  std::fill(std::begin(g_previous), std::end(g_previous), false);
  g_seek = {};
  g_under = {};
  g_padUpDown = 0;
  g_padLeftRight = 0;
  g_pressKey = -1;
  g_unreachable.clear();
  std::lock_guard lock{g_outlineLock};
  g_outlines.clear();
}

void useScriptedMenuPointer() { g_scriptPoints = true; }

void setScriptedMenuPointer(float x, float y) {
  std::lock_guard lock{g_lock};
  g_x = x;
  g_y = y;
  ++g_moves;
}

void addMenuExtraText(float x0, float y0, float x1, float y1, const float settled[4], const char* text, bool lit) {
  const int beside = g_open.empty() ? -1 : g_open.back();
  if (beside < 0) {
    return;
  }
  Node node = g_building.nodes[beside];
  node.control = 0xffffu;
  node.flags = (node.flags & ~static_cast<u32>(PC_MENU_ANIMATED)) | (lit ? PC_MENU_ANIMATED : 0u);
  g_building.nodes.push_back(node);
  const int index = static_cast<int>(g_building.nodes.size()) - 1;
  g_building.draws.push_back({PC_MENU_TEXT, x0, y0, x1, y1, {settled[0], settled[1], settled[2], settled[3]},
                              text, index});
  if (lit) {
    g_building.extraLitParent = node.parent;
  }
}

namespace {

// The legends and texts the last frame drew, for the settings hint (settings_legend.hpp); read on another thread.
std::mutex g_layoutLock;
MenuLayout g_layout;

void publishLayout(const Frame& frame) {
  MenuLayout layout;
  for (const Draw& d : frame.draws) {
    if (d.kind != PC_MENU_POLY || d.node < 0 || !(frame.nodes[d.node].flags & PC_MENU_CURRENT) || d.color[3] < 8.0f ||
        legendKey(d.text) < 0 || d.text.find("HL") != std::string::npos) {
      continue;  // (the control pad's lit arms are laid over its picture: not legends of their own)
    }
    MenuLegend legend{{d.x0, d.y0, d.x1, d.y1}, {}, false, {}};
    for (const Draw& t : frame.draws) {  // its text, as analyse finds it
      if (t.kind == PC_MENU_TEXT && t.color[3] >= 8.0f && !blank(t.text) && overlapsRow(t.y0, t.y1, d.y0, d.y1) &&
          t.x0 >= d.x1 - 4.0f && t.x0 <= d.x1 + 24.0f && !legend.hasText) {
        legend.text = {t.x0, t.y0, t.x1, t.y1};
        std::copy(t.color, t.color + 4, legend.color);
        legend.hasText = true;
      }
    }
    layout.legends.push_back(legend);
  }
  for (const Draw& d : frame.draws) {
    if (d.kind == PC_MENU_TEXT && d.color[3] >= 8.0f && !blank(d.text) && d.x1 > d.x0) {
      layout.texts.push_back({d.x0, d.y0, d.x1, d.y1});
    }
  }
  std::lock_guard lock{g_layoutLock};
  g_layout = std::move(layout);
}

}  // namespace

MenuLayout menuLayout() {
  std::lock_guard lock{g_layoutLock};
  return g_layout;
}

namespace {

void menuMouseFrameTaken() {
  if (!g_building.nodes.empty()) {
    if (const int parent = g_building.extraLitParent; parent >= 0) {
      for (size_t i = 0; i < g_building.nodes.size(); ++i) {
        Node& n = g_building.nodes[i];
        bool below = false;
        for (int up = n.parent; up >= 0 && !below; up = g_building.nodes[up].parent) {
          below = up == parent;
        }
        if (below && n.control != 0xffffu) {
          n.flags &= ~static_cast<u32>(PC_MENU_ANIMATED);
        }
      }
    }
    g_frame = std::move(g_building);
    g_frameAge = 0;
  } else if (++g_frameAge > 2) {
    g_frame = {};
  }
  g_building = {};
  g_open.clear();
}

}  // namespace

void menuMouseFrame() {
  menuMouseFrameTaken();
  publishLayout(g_frame);
}

int menuMouseUpdate(int context, const MenuMouseButtons& buttons) {
  g_pressKey = -1;
  const bool now[5] = {buttons.left, buttons.right, buttons.back, buttons.wheelUp, buttons.wheelDown};
  bool pressed[5];
  for (int i = 0; i < 5; ++i) {
    pressed[i] = now[i] && !g_previous[i];
    g_previous[i] = now[i];
  }
  float x, y;
  unsigned moves;
  {
    std::lock_guard lock{g_lock};
    x = g_x;
    y = g_y;
    moves = g_moves;
  }
  const bool moved = moves != g_seenMoves;
  g_seenMoves = moves;
  if (context == PC_INPUT_PLAY || buttons.blocked) {
    stopSeek(buttons.blocked ? "the settings are open" : "playing");
    return -1;
  }
  const Screen screen = analyse(g_frame);
  if (g_log) {
    logScreen(g_frame, screen);
  }
  if (g_debug) {
    keepOutlines(screen, x, y);
  }
  {  // A new screen (its texts and pictures change): what was unreachable may not be.
    std::vector<std::string> texts;
    for (const Item& item : screen.items) {
      texts.push_back(item.text);
    }
    std::sort(texts.begin(), texts.end());
    std::string signature;
    for (const std::string& t : texts) {
      signature += t;
      signature += '\n';
    }
    static std::string s_signature;
    if (signature != s_signature) {
      s_signature = std::move(signature);
      g_unreachable.clear();
    }
  }
  if (g_scripted && !g_scriptPoints) {
    return -1;  // older scripts press Mouse1 and the wheel for the player: they stay as they were
  }
  g_padUpDown = screen.padUpDown ? 60 : std::max(g_padUpDown - 1, 0);
  g_padLeftRight = screen.padLeftRight ? 60 : std::max(g_padLeftRight - 1, 0);
  const bool inside = x >= 0.0f && y >= 0.0f && x < kGameWidth && y < kGameHeight;
  // The name screens' keys: entering one moves the highlight to it (name_entry.cpp's moves), a click types it.
  const Typewriter board = typewriter(g_frame);
  const int keyUnder = inside ? keyAt(board, x, y) : -1;
  if (!board.on) {
    g_keyUnder = -1;
  } else if (moved) {
    if (keyUnder >= 0 && keyUnder != g_keyUnder) {
      if (g_log) {
        std::fprintf(stderr, "menu mouse: pointer %.0f,%.0f in key %d (entered)\n", x, y, keyUnder);
      }
      nameEntryPoint(keyUnder);
    }
    g_keyUnder = keyUnder;
  }
  // Only a moving pointer selects: entering an item's area makes it the target, once; the highlight is moved there
  // and then left alone. Moving inside the area, leaving it for empty space, or not moving at all does nothing.
  const int under = inside ? itemAt(screen, x, y) : -1;
  if (moved) {
    const bool entered =
        under >= 0 && !(g_under.on && findItem(screen, g_under.text, g_under.cx, g_under.cy) == under);
    if (g_log && keyUnder < 0) {
      std::fprintf(stderr, "menu mouse: pointer %.0f,%.0f in %s%s\n", x, y,
                   under >= 0 ? screen.items[under].text.c_str() : "nothing", entered ? " (entered)" : "");
    }
    if (under >= 0) {
      g_under = {true, screen.items[under].text, screen.items[under].cx(), screen.items[under].cy()};
    } else {
      g_under = {};
    }
    if (entered && !g_seek.accept && !highlighted(screen, under)) {
      startSeek(screen, under, false);
    }
  }
  if (pressed[1] || pressed[2]) {
    stopSeek("back");
    press(kKeyB, "right button");
    return g_pressKey;
  }
  if (pressed[0] && inside && clickSettingsLegend(x, y, context)) {  // the F1 SETTINGS legend's (taken: the game's not)
    stopSeek("settings");
    return -1;
  }
  if (pressed[0] && inside) {
    for (const Button& b : screen.buttons) {
      if (x >= b.x0 - 2.0f && x <= b.x1 + 2.0f && y >= b.y0 - 2.0f && y <= b.y1 + 2.0f) {
        stopSeek("legend");
        press(b.key, "legend");
        return g_pressKey;
      }
    }
    if (board.on) {  // only a key takes a click there
      if (keyUnder >= 0) {
        if (g_log) {
          std::fprintf(stderr, "menu mouse: click types key %d\n", keyUnder);
        }
        stopSeek("key");
        nameEntryClick(keyUnder);
      }
      return g_pressKey;
    }
    if (under >= 0) {
      startSeek(screen, under, true);  // to it, then A
    } else if (hoverAreas(screen).empty()) {
      // A screen with nothing to point at (the title's "press start", a message): a click is A.
      stopSeek("click");
      press(kKeyA, "click");
      return g_pressKey;
    }
  }
  if (pressed[3] || pressed[4]) {
    stopSeek("wheel");
    const int focus = screen.focus();
    // Left and right in a row, beside a value, and where the legend's control pad shows only those lit (the main
    // menu's desk, which turns from one object to the next).
    const bool byLegend = g_padLeftRight > 0 && g_padUpDown == 0;
    const bool sideways = focus < 0 || screen.lists[screen.active].pictures
                              ? byLegend
                              : screen.lists[screen.active].row || hasValue(screen, focus);
    press(sideways ? (pressed[3] ? kKeyLeft : kKeyRight) : (pressed[3] ? kKeyUp : kKeyDown), "wheel");
    return g_pressKey;
  }
  if (g_seek.on) {
    seekStep(screen);
  }
  return g_pressKey;
}

}  // namespace pc

using namespace pc;

extern "C" {

void pcMenuDrawBegin(const void*) { g_open.clear(); }

BOOL pcMenuJumpWanted(unsigned int* event, unsigned int* control, unsigned int* from, unsigned int* most) {
  if (!g_jump.wanted) {
    return FALSE;
  }
  g_jump.wanted = false;
  *event = g_jump.event;
  *control = g_jump.control;
  *from = g_jump.from;
  *most = g_jump.most;
  return TRUE;
}

void pcMenuHoldSounds(BOOL on) {
  g_holdSounds = on != FALSE;
  if (g_holdSounds) {
    g_heldSounds.clear();  // a new press: only the last press's sounds play
  }
}

BOOL pcMenuSoundHeld(unsigned short group, unsigned short id, int sound) {
  if (!g_holdSounds) {
    return FALSE;
  }
  g_heldSounds.push_back({group, id, sound});
  return TRUE;
}

BOOL pcMenuHeldSound(unsigned int index, unsigned short* group, unsigned short* id, int* sound) {
  if (index >= g_heldSounds.size()) {
    return FALSE;
  }
  *group = g_heldSounds[index].group;
  *id = g_heldSounds[index].id;
  *sound = g_heldSounds[index].sound;
  return TRUE;
}

void pcMenuJumped(unsigned int presses, BOOL reached) {
  if (g_log) {
    std::fprintf(stderr, "menu mouse: jumped with %u presses, %zu sounds (the last press's) played: %s\n", presses,
                 reached ? g_heldSounds.size() : size_t{0}, reached ? "there" : "not there (back where it was)");
  }
  if (!reached && g_seek.on) {
    g_unreachable.push_back(g_seek.text);  // the desk's object isn't in use now (Next Mission without a game)
  }
  g_heldSounds.clear();
}

void pcMenuControlBegin(const void* studio, u32 screen, u32 control, u32 flags) {
  const int parent = g_open.empty() ? -1 : g_open.back();
  const int depth = parent < 0 ? 0 : g_building.nodes[parent].depth + 1;
  g_building.nodes.push_back({studio, screen, control, flags, parent, depth});
  g_open.push_back(static_cast<int>(g_building.nodes.size()) - 1);
}

void pcMenuControlEnd(void) {
  if (!g_open.empty()) {
    g_open.pop_back();
  }
}

BOOL pcMenuMeasureWanted(void) { return g_scripted && !g_scriptPoints ? FALSE : TRUE; }

void pcMenuMeasured(f32 x0, f32 y0, f32 x1, f32 y1, u32 control, const char* name, const f32 corners[8],
                    const void* file) {
  Measured m{g_open.empty() ? -1 : g_open.back(), control, x0, y0, x1, y1, name ? name : "", {}};
  if (isHighlight(m.name)) {  // only the desks' objects get a shape
    pictureOf(m.name, file);
    std::copy(corners, corners + 8, m.shape.corners);
  }
  g_building.measured.push_back(std::move(m));
}

void pcMenuDrawnFile(const void* file) {
  if (g_building.draws.empty() || !(g_scriptPoints || !g_scripted)) {
    return;
  }
  // A backdrop (a picture over most of the screen): the desks' objects are told from it.
  const Draw& d = g_building.draws.back();
  if (d.kind == PC_MENU_POLY && (d.x1 - d.x0) * (d.y1 - d.y0) >= 0.9f * kGameWidth * kGameHeight &&
      pictureOf(d.text, file)) {
    g_building.backdrop = static_cast<int>(g_building.draws.size()) - 1;
  }
}

void pcMenuDrawn(u32 kind, f32 x0, f32 y0, f32 x1, f32 y1, const f32 color[4], const char* text) {
  Draw d{kind, x0, y0, x1, y1, {color[0], color[1], color[2], color[3]}, text ? text : "",
         g_open.empty() ? -1 : g_open.back()};
  g_building.draws.push_back(std::move(d));
}

}  // extern "C"
