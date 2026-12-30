// The mouse in the game's menus (pc/menu_mouse.h).
//
// The menus are UI Studio screens whose scripts keep the selected item in their variables and move it when the
// control pad is pressed. The screens the mouse knows are described in menu_screens.inc (tools/menu_screens.py,
// from the screens' scripts): their items, the variable that holds the selection and the pad events that move it,
// and for screens with two panels, which has the pad and how it moves there. Which items there are, and which is
// selected, come from those descriptions and the variables in game memory; where an item is, from what its control
// draws (the studio reports each active control and its texts and polygons as it draws them).
//
// Pointing at an item makes it the selected one in that update: the studio sends the screen's own presses one after
// another (IStudio's PCMenuJump) until the variable holds the item's value, so nothing between is drawn and only the
// last press's sound plays. Only a pointer entering an item does that; moving inside it, leaving it for empty space
// or not moving changes nothing. A left click on an item selects it and presses A; on a screen with nothing to point
// at (the title, a briefing, a screen not described) it presses A. A legend (a button's picture and its text: "Enter
// SELECT", "Esc GO BACK") presses its button. The right button and the back button (Mouse4) press B. The wheel
// presses the selection's previous and next events (up and down where nothing is described).
//
// Debug: PC_MENU_MOUSE_LOG=1 prints the screen, its items, the selection and the pointer as they change ("menu
// check:" lines, which tools/menu_mouse_check.py reads), PC_MENU_VARS=1 the script variables a press changes.

#include "menu_mouse.hpp"

#include "bindings.hpp"
#include "menu_screens.hpp"
#include "mouse.hpp"
#include "name_entry.hpp"
#include "settings_legend.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>
#include <pc/input.h>
#include <pc/menu_mouse.h>

#include <algorithm>
#include <cctype>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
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

// Pixels round a text, and round a desk object's shape, that still count as in it.
constexpr float kTextMargin = 3.0f;
constexpr float kShapeMargin = 3.0f;
// A legend's button picture is about 24 pixels square (in the game's 640x448).
constexpr float kLegendMost = 64.0f;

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


// The screen descriptions (tools/menu_screens.py).
#include "menu_screens.inc"

// A click target that presses a button: a legend.
struct Button {
  float x0, y0, x1, y1;
  int key;
};

Frame g_building;
Frame g_frame;            // the last frame drawn
int g_frameAge = 0;       // input updates since it was drawn
std::vector<int> g_open;  // the controls being drawn, innermost last

// The pointer, in the game's 640x448, from the event watch (any thread) or a script.
std::mutex g_lock;
float g_x = -1.0f, g_y = -1.0f;
unsigned g_moves = 0;  // changes with each motion
bool g_scripted = false;
std::atomic_bool g_scriptPoints{false};  // a --press script that points (pointer=X/Y): only then do its clicks count
SDL_Window* g_window = nullptr;

// The game thread's state.
unsigned g_seenMoves = 0;
bool g_previous[5]{};  // left, right, back, wheel up, wheel down at the last update
int g_pressKey = -1;   // a press to give this update (each lasts one update, so edge keys see it once)

// The screens' files by their data (pcMenuScreenFile), and each studio's screen that gets the pad (pcMenuStudioTop).
std::unordered_map<const void*, std::string> g_screenFiles;
std::unordered_map<const void*, const void*> g_tops;

// An item of the described screen: its group and index in the description.
struct Ref {
  int group = -1, item = -1;
  bool valid() const { return group >= 0; }
  bool operator==(const Ref& o) const { return group == o.group && item == o.item; }
  bool operator!=(const Ref& o) const { return !(*this == o); }
};

// The jump asked for (pcMenuJumpWanted): its steps, and the item it goes to.
struct JumpStep {
  unsigned event, control, offset;
  int value;
  unsigned most;
};
std::vector<JumpStep> g_jump;
bool g_jumpWanted = false;
const void* g_jumpStudio = nullptr;  // the studio to send it
Ref g_jumpTo;
// The sounds of a jump's presses (pcMenuSoundHeld): held back while holding, the last press's played once after.
struct HeldSound {
  unsigned short group, id;
  int sound;
};
bool g_holdSounds = false;
std::vector<HeldSound> g_heldSounds;

// The item the pointer is in (entering one selects it, and nothing else does), the item a click is waiting on (it
// presses A once the item is selected), and items a jump didn't get to on this screen (not pointable until the
// screen changes: Next Mission without a game).
Ref g_under;
Ref g_clickFor;
int g_clickWait = 0;
// The item pointed at last, until it is selected: a jump that gets part of the way (a list that takes one press an
// update, the memory card's files reading the file after each) goes on in the next updates, aimed again each time,
// so a scrolling list ends with the row under the pointer selected. Given up after kPendingIdle updates without a move.
Ref g_pending;
int g_pendingIdle = 0;
const MenuGroupDesc* g_pendingGroup = nullptr;
int g_pendingLeft[2] = {0, 0};  // where the last jump left its list (its selection, its row): moved since, by the keys
bool g_pendingKnown = false;
constexpr int kPendingIdle = 120;
std::vector<Ref> g_unreachable;
const void* g_screenData = nullptr;  // the screen they are on
// The port's own item to select or leave (takeMenuExtraPoint).
struct ExtraPoint {
  bool wanted = false;
  std::string text;
  bool select = false, sound = false;
} g_extraPoint;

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

bool isHighlight(const std::string& name) {
  const size_t slash = name.find_last_of("\\/");
  const std::string base = name.substr(slash == std::string::npos ? 0 : slash + 1);
  return base.find("HL") != std::string::npos && base.rfind("DPad_", 0) != 0;
}


// PC_MENU_VARS=1: the top screen's name, and its controls' script variables that change (small whole numbers).
const bool g_varsLog = std::getenv("PC_MENU_VARS") != nullptr;
std::map<const void*, std::vector<std::vector<uint8_t>>> g_varsSeenBy;  // by studio
std::map<const void*, const void*> g_varsData;  // by studio

void logVars(const void* studio, const void* data) {
  if (!g_varsLog) {
    return;
  }
  const int frame = bindingsFrame();
  const auto found = g_screenFiles.find(data);
  const std::string name = data == nullptr ? "none" : found == g_screenFiles.end() ? "?" : found->second;
  std::vector<std::vector<uint8_t>>& g_varsSeen = g_varsSeenBy[studio];
  std::vector<const uint8_t*> controls;
  for (unsigned i = 0; i < 4096; ++i) {
    const auto* c = static_cast<const uint8_t*>(pcMenuStudioControl(studio, i));
    if (c == nullptr) {
      break;
    }
    controls.push_back(c);
  }
  std::vector<std::vector<uint8_t>> now(controls.size());
  for (size_t i = 0; i < controls.size(); ++i) {
    size_t size = 0x3000;
    for (const uint8_t* other : controls) {
      if (other > controls[i] && static_cast<size_t>(other - controls[i]) < size) {
        size = static_cast<size_t>(other - controls[i]);
      }
    }
    now[i].assign(controls[i], controls[i] + size);
  }
  if (data != g_varsData[studio]) {
    std::fprintf(stderr, "menu vars: frame %d: screen %s, %zu controls\n", frame, name.c_str(), controls.size());
    g_varsData[studio] = data;
    for (size_t i = 0; std::getenv("PC_MENU_VARS")[0] == '2' && i < now.size(); ++i) {  // the small numbers at the start
      std::string line;
      for (size_t o = 0x64; o + 4 <= now[i].size(); o += 4) {
        const int v = now[i][o] << 24 | now[i][o + 1] << 16 | now[i][o + 2] << 8 | now[i][o + 3];
        if (v != 0 && v >= -1 && v <= 64) {
          char t[32];
          std::snprintf(t, sizeof t, " +%#zx=%d", o, v);
          line += t;
        }
      }
      std::fprintf(stderr, "menu vars:   ctl %zu (%zu bytes) enable %d events %d:%s\n", i, now[i].size(),
                   now[i][7], now[i][0x63], line.c_str());
    }
  } else {
    for (size_t i = 0; i < now.size() && i < g_varsSeen.size(); ++i) {
      for (size_t o = 0; o + 4 <= now[i].size() && o + 4 <= g_varsSeen[i].size(); o += 4) {
        const int v = now[i][o] << 24 | now[i][o + 1] << 16 | now[i][o + 2] << 8 | now[i][o + 3];
        const int w = g_varsSeen[i][o] << 24 | g_varsSeen[i][o + 1] << 16 | g_varsSeen[i][o + 2] << 8 | g_varsSeen[i][o + 3];
        if (v != w && (o == 4 || o == 0x60 || (o >= 0x64 && v >= -1 && v <= 4096 && w >= -1 && w <= 4096))) {
          std::fprintf(stderr, "menu vars: frame %d: %s ctl %zu +%#zx: %d -> %d\n", frame, name.c_str(), i, o,
                       w, v);
        }
      }
    }
  }
  g_varsSeenBy[studio] = std::move(now);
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


// The screen that gets the pad, as the mouse sees it in an update.
struct Screen {
  const void* studio = nullptr;
  const void* data = nullptr;
  std::string file;
  const MenuScreenDesc* desc = nullptr;
  std::vector<Button> buttons;
};

uint32_t beWord(const uint8_t* p) { return static_cast<uint32_t>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

// A word of the screen's script variables, or false if the control isn't there.
bool readWord(const Screen& screen, unsigned control, unsigned offset, int* value) {
  const auto* c = static_cast<const uint8_t*>(pcMenuStudioControl(screen.studio, control));
  if (c == nullptr) {
    return false;
  }
  *value = static_cast<int>(beWord(c + offset));
  return true;
}

// A list's selection and row (the row 0 where it has none).
bool listPlace(const Screen& screen, const MenuGroupDesc& g, int place[2]) {
  place[1] = 0;
  return readWord(screen, g.control, g.offset, &place[0]) &&
         (g.cursorControl == 0xffffu || readWord(screen, g.cursorControl, g.cursorOffset, &place[1]));
}

// UISControlInfo_t: enable at +4, eventsEnabled at +0x60.
bool controlEnabled(const Screen& screen, unsigned control) {
  const auto* c = static_cast<const uint8_t*>(pcMenuStudioControl(screen.studio, control));
  return c != nullptr && beWord(c + 4) != 0 && beWord(c + 0x60) != 0;
}

bool holds(const Screen& screen, const MenuCond* conds, int count) {
  for (int i = 0; i < count; ++i) {
    const MenuCond& c = conds[i];
    int v = 0;
    switch (c.kind) {
    case kMenuEnabled:
      if (!controlEnabled(screen, c.control)) {
        return false;
      }
      break;
    case kMenuIs:
    case kMenuIsNot:
      if (!readWord(screen, c.control, c.offset, &v) || (v == c.value) != (c.kind == kMenuIs)) {
        return false;
      }
      break;
    default:
      return false;
    }
  }
  return true;
}

bool shown(const Screen& screen, const MenuGroupDesc& g) { return holds(screen, g.show, g.showCount); }
bool focused(const Screen& screen, const MenuGroupDesc& g) {
  return shown(screen, g) && holds(screen, g.focus, g.focusCount);
}

// The port's own item: lit as addMenuExtraText said.
bool extraLit(const char* text) {
  for (const Draw& d : g_frame.draws) {
    if (d.node >= 0 && g_frame.nodes[d.node].control == 0xffffu && d.text == text) {
      return (g_frame.nodes[d.node].flags & PC_MENU_ANIMATED) != 0;
    }
  }
  return false;
}

// Whether a list has the pad and its selection holds the item's value (rows: the cursor is on its row).
bool atValue(const Screen& screen, const MenuGroupDesc& g, const MenuItemDesc& it) {
  int v = 0;
  if (g.cursorControl != 0xffffu) {
    return focused(screen, g) && readWord(screen, g.cursorControl, g.cursorOffset, &v) && v == it.value;
  }
  return focused(screen, g) && readWord(screen, g.control, g.offset, &v) && v == it.value;
}

// Whether an item is the selected one: its list has the pad and its selection holds the item's value (the port's
// own item: it is lit; the others aren't selected while it is).
bool isSelected(const Screen& screen, Ref ref) {
  if (screen.desc == nullptr || !ref.valid()) {
    return false;
  }
  const MenuGroupDesc& g = screen.desc->groups[ref.group];
  const MenuItemDesc& it = g.items[ref.item];
  if (it.area == kMenuAreaExtra) {
    return extraLit(it.extra);
  }
  for (int i = 0; i < g.itemCount; ++i) {
    if (g.items[i].area == kMenuAreaExtra && extraLit(g.items[i].extra)) {
      return false;
    }
  }
  return atValue(screen, g, it);
}

// The selected item, if any.
Ref selectedItem(const Screen& screen) {
  for (int gi = 0; screen.desc != nullptr && gi < screen.desc->groupCount; ++gi) {
    const MenuGroupDesc& g = screen.desc->groups[gi];
    for (int ii = 0; ii < g.itemCount; ++ii) {
      if (isSelected(screen, {gi, ii})) {
        return {gi, ii};
      }
    }
  }
  return {};
}

// An item's area: where the pointer selects it.
struct Area {
  Ref ref;
  float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
  Shape shape;          // a desk object: only its picture's pixels that show, and kShapeMargin round them
  float radius = 0.0f;  // a typewriter key: the circle round its centre
  bool empty() const { return x1 <= x0 || y1 <= y0; }
  void add(float ax0, float ay0, float ax1, float ay1) {
    x0 = std::min(x0, ax0);
    y0 = std::min(y0, ay0);
    x1 = std::max(x1, ax1);
    y1 = std::max(y1, ay1);
  }
};

// Whether node `n` is control `control` of the screen that gets the pad, or below it.
bool under(const Frame& frame, int n, unsigned control) {
  for (; n >= 0; n = frame.nodes[n].parent) {
    if (frame.nodes[n].control == control && (frame.nodes[n].flags & PC_MENU_CURRENT)) {
      return true;
    }
  }
  return false;
}

// A text's box without the spaces padding it (the memory card screens pad their lines to 40 characters; the font's
// spaces are about as wide as its letters).
void textBox(const Draw& d, float* x0, float* x1) {
  *x0 = d.x0;
  *x1 = d.x1;
  if (d.text.find('\r') == std::string::npos && !d.text.empty()) {
    const size_t first = d.text.find_first_not_of(' ');
    const size_t last = d.text.find_last_not_of(' ');
    const float per = (d.x1 - d.x0) / static_cast<float>(d.text.size());
    *x0 += per * 0.8f * static_cast<float>(first);
    *x1 -= per * 0.8f * static_cast<float>(d.text.size() - 1 - last);
  }
}

Area areaOf(const Frame& frame, const MenuItemDesc& it) {
  Area a;
  switch (it.area) {
  case kMenuAreaDraws:
  case kMenuAreaTexts:
  case kMenuAreaTextRow:
    for (const Draw& d : frame.draws) {
      if (d.node < 0 || d.color[3] < 8.0f || d.x1 <= d.x0 || !under(frame, d.node, it.control)) {
        continue;
      }
      if (d.kind == PC_MENU_TEXT && !blank(d.text)) {
        float x0, x1;
        textBox(d, &x0, &x1);
        a.add(x0 - kTextMargin, d.y0 - kTextMargin, x1 + kTextMargin, d.y1 + kTextMargin);
      } else if (d.kind == PC_MENU_POLY && it.area == kMenuAreaDraws) {
        a.add(d.x0, d.y0, d.x1, d.y1);
      }
    }
    if (it.area == kMenuAreaTextRow && !a.empty()) {
      a.x1 = std::max(a.x1, static_cast<float>(it.last));
    }
    break;
  case kMenuAreaDesk:
    for (const Measured& m : frame.measured) {
      if (m.control != it.control || !isHighlight(m.name) || m.parent < 0 ||
          !(frame.nodes[m.parent].flags & PC_MENU_CURRENT)) {
        continue;
      }
      if (a.empty()) {
        a.shape = m.shape;
        a.shape.mask = shapeOf(frame, m.name, m.shape.corners);
      }
      a.add(m.x0, m.y0, m.x1, m.y1);
    }
    if (!a.empty() && a.shape.mask) {
      a.x0 -= kShapeMargin;
      a.y0 -= kShapeMargin;
      a.x1 += kShapeMargin;
      a.y1 += kShapeMargin;
    }
    break;
  case kMenuAreaLine:
    for (const Draw& d : frame.draws) {
      if (d.node < 0 || d.kind != PC_MENU_TEXT || d.color[3] < 8.0f || frame.nodes[d.node].control != it.control ||
          !(frame.nodes[d.node].flags & PC_MENU_CURRENT)) {
        continue;
      }
      const size_t first = d.text.find_first_not_of(' '), last = d.text.find_last_not_of(' ');
      if (first != std::string::npos && d.text.compare(first, last - first + 1, it.extra) == 0) {
        float x0, x1;
        textBox(d, &x0, &x1);
        a.add(x0 - kTextMargin, d.y0 - kTextMargin, x1 + kTextMargin, d.y1 + kTextMargin);
      }
    }
    break;
  case kMenuAreaRows: {
    std::vector<const Draw*> shown;
    for (const Draw& d : frame.draws) {
      if (d.node >= 0 && d.kind == PC_MENU_TEXT && d.color[3] >= 8.0f && !blank(d.text) &&
          frame.nodes[d.node].control >= it.control && frame.nodes[d.node].control <= it.last &&
          (frame.nodes[d.node].flags & PC_MENU_CURRENT)) {
        shown.push_back(&d);
      }
    }
    std::stable_sort(shown.begin(), shown.end(), [](const Draw* l, const Draw* r) { return l->y0 < r->y0; });
    if (it.value >= 0 && static_cast<size_t>(it.value) < shown.size()) {
      const Draw& d = *shown[it.value];
      float x0, x1;
      textBox(d, &x0, &x1);
      a.add(x0 - kTextMargin, d.y0 - kTextMargin, x1 + kTextMargin, d.y1 + kTextMargin);
    }
    break;
  }
  case kMenuAreaExtra:
    for (const Draw& d : frame.draws) {
      if (d.node >= 0 && frame.nodes[d.node].control == 0xffffu && d.text == it.extra) {
        a.add(d.x0 - kTextMargin, d.y0 - kTextMargin, d.x1 + kTextMargin, d.y1 + kTextMargin);
      }
    }
    break;
  case kMenuAreaKey:
    if (const Typewriter t = typewriter(frame); t.on) {
      float cx, cy, r;
      keyCircle(t, it.control, &cx, &cy, &r);
      a.add(cx - r, cy - r, cx + r, cy + r);
      a.radius = r;
    }
    break;
  }
  return a;
}

// The items that can be pointed at now, and their areas.
std::vector<Area> areas(const Screen& screen) {
  std::vector<Area> out;
  for (int gi = 0; screen.desc != nullptr && gi < screen.desc->groupCount; ++gi) {
    const MenuGroupDesc& g = screen.desc->groups[gi];
    if (!shown(screen, g)) {
      continue;
    }
    for (int ii = 0; ii < g.itemCount; ++ii) {
      const Ref ref{gi, ii};
      if (std::find(g_unreachable.begin(), g_unreachable.end(), ref) != g_unreachable.end()) {
        continue;
      }
      Area a = areaOf(g_frame, g.items[ii]);
      if (!a.empty()) {
        a.ref = ref;
        out.push_back(std::move(a));
      }
    }
  }
  return out;
}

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

bool inArea(const Area& a, float x, float y) {
  if (x < a.x0 || x > a.x1 || y < a.y0 || y > a.y1) {
    return false;
  }
  if (a.radius > 0.0f) {
    return std::hypot(x - 0.5f * (a.x0 + a.x1), y - 0.5f * (a.y0 + a.y1)) <= a.radius;
  }
  return !a.shape.mask || inShape(a.shape, x, y);
}

// The item whose area the pointer is in, or none (empty space, between items). Where areas overlap (a desk's
// objects), the item the pointer is already in stays; otherwise the smallest area.
Ref itemAt(const std::vector<Area>& list, float x, float y) {
  Ref found;
  float smallest = 1e18f;
  for (const Area& a : list) {
    if (!inArea(a, x, y)) {
      continue;
    }
    if (a.ref == g_under) {
      return g_under;
    }
    const float size = (a.x1 - a.x0) * (a.y1 - a.y0) * (a.shape.mask ? a.shape.mask->filled : 1.0f);
    if (size < smallest) {
      smallest = size;
      found = a.ref;
    }
  }
  return found;
}

// Legends: a button's picture and the visible text just right of it on its row.
std::vector<Button> legendButtons(const Frame& frame) {
  std::vector<Button> buttons;
  for (const Draw& d : frame.draws) {
    if (d.kind != PC_MENU_POLY || d.node < 0 || !(frame.nodes[d.node].flags & PC_MENU_CURRENT) ||
        d.color[3] < 8.0f) {
      continue;
    }
    const int key = legendKey(d.text);
    if (key <= 0 || d.x1 - d.x0 > kLegendMost || d.y1 - d.y0 > kLegendMost) {
      continue;  // the control pad's picture, or a picture that size drawn over the menu (a stray prompt)
    }
    Button button{d.x0, d.y0, d.x1, d.y1, key};
    for (const Draw& t : frame.draws) {
      if (t.kind == PC_MENU_TEXT && t.color[3] >= 8.0f && overlapsRow(t.y0, t.y1, d.y0, d.y1) &&
          t.x0 >= d.x1 - 4.0f && t.x0 <= d.x1 + 24.0f) {
        button.x1 = std::max(button.x1, t.x1);
        button.y0 = std::min(button.y0, t.y0);
        button.y1 = std::max(button.y1, t.y1);
      }
    }
    buttons.push_back(button);
  }
  return buttons;
}

// The screen that gets the pad: the one the last frame drew as current, its file and description.
Screen currentScreen() {
  Screen screen;
  for (const Node& n : g_frame.nodes) {
    if (n.flags & PC_MENU_CURRENT) {
      screen.studio = n.studio;
      break;
    }
  }
  if (screen.studio == nullptr) {
    return screen;
  }
  const auto top = g_tops.find(screen.studio);
  screen.data = top != g_tops.end() ? top->second : nullptr;
  const auto file = g_screenFiles.find(screen.data);
  if (file != g_screenFiles.end()) {
    screen.file = file->second;
    screen.desc = findMenuScreen(screen.file.c_str());
  }
  screen.buttons = legendButtons(g_frame);
  return screen;
}

// The steps that make `ref` the selected item: its list gets the pad, then its selection is pressed to its value.
std::vector<JumpStep> stepsTo(const Screen& screen, Ref ref) {
  std::vector<JumpStep> steps;
  const MenuGroupDesc& g = screen.desc->groups[ref.group];
  const MenuItemDesc& it = g.items[ref.item];
  if (!holds(screen, g.focus, g.focusCount)) {
    for (int i = 0; i < g.enterCount; ++i) {
      const MenuStep& e = g.enter[i];
      steps.push_back({e.event, e.control, e.offset, e.value, 8});
    }
  }
  int now = 0;
  if (!readWord(screen, g.control, g.offset, &now)) {
    return {};
  }
  if (g.prev == 0 && g.next == 0) {
    // The typewriter: the way name_entry.cpp knows the script moves, a run of presses of one direction a step.
    int at = now;
    for (int guard = 0; at != it.value && guard < kNameKeys; ++guard) {
      const int key = nameKeyStep(at, it.value);
      if (key < kKeyUp || key > kKeyRight) {
        return {};
      }
      const unsigned event = static_cast<unsigned>(key - kKeyStart);
      at = nameKeyMove(at, key - kKeyUp);
      if (!steps.empty() && steps.back().event == event && steps.back().control == g.control) {
        steps.back().value = at;
        ++steps.back().most;
      } else {
        steps.push_back({event, g.control, g.offset, at, 1});
      }
    }
    return steps;
  }
  int value = it.value;
  if (g.cursorControl != 0xffffu) {  // rows: as many entries on as the rows between
    int cursor = 0;
    if (!readWord(screen, g.cursorControl, g.cursorOffset, &cursor)) {
      return {};
    }
    value = now - cursor + it.value;
  }
  steps.push_back({value > now ? g.next : g.prev, g.control, g.offset, value, static_cast<unsigned>(g.itemCount + 2)});
  return steps;
}

// Makes `ref` the selected item: the port's own item at once, the screen's by a jump in this update's event pass.
void select(const Screen& screen, Ref ref) {
  const MenuGroupDesc& g = screen.desc->groups[ref.group];
  const MenuItemDesc& it = g.items[ref.item];
  // The port's own item among the group's: it is selected, or left (and if the screen's selection is already where
  // the pointer is, leaving it is the move and makes its sound).
  const MenuItemDesc* own = nullptr;
  for (int i = 0; i < g.itemCount; ++i) {
    own = g.items[i].area == kMenuAreaExtra ? &g.items[i] : own;
  }
  if (it.area == kMenuAreaExtra) {
    g_extraPoint = {true, it.extra, true, true};
    if (g_log) {
      std::fprintf(stderr, "menu mouse: select %s (the port's)\n", it.extra);
    }
    return;
  }
  const bool there = atValue(screen, g, it);
  if (own != nullptr && extraLit(own->extra)) {
    g_extraPoint = {true, own->extra, false, there};
    if (there) {
      return;
    }
  }
  if (g_pending != ref) {
    g_pendingIdle = 0;
  }
  g_pending = ref;
  g_pendingGroup = &g;
  g_pendingKnown = false;
  g_jump = stepsTo(screen, ref);
  g_jumpWanted = !g_jump.empty();
  g_jumpStudio = screen.studio;
  g_jumpTo = ref;
  if (g_log) {
    std::fprintf(stderr, "menu mouse: jump to %s (%zu steps, to %d)\n", it.name, g_jump.size(),
                 g_jump.empty() ? -1 : g_jump.back().value);
  }
}

// PC_MENU_MOUSE_LOG: what tools/menu_mouse_check.py reads, as it changes.
struct CheckLog {
  std::string screen, items, selected, under, values;
} g_checkLog;

std::string refName(const Screen& screen, Ref ref) {
  if (!ref.valid() || screen.desc == nullptr) {
    return "none";
  }
  char text[160];
  std::snprintf(text, sizeof text, "%d.%d \"%s\"", ref.group, ref.item, screen.desc->groups[ref.group].items[ref.item].name);
  return text;
}

void logCheck(const Screen& screen, const std::vector<Area>& list, Ref selected, Ref pointed) {
  const int frame = bindingsFrame();
  char line[256];
  std::snprintf(line, sizeof line, "%s %s", screen.file.empty() ? "none" : screen.file.c_str(),
                screen.desc != nullptr ? "described" : "undescribed");
  if (line != g_checkLog.screen) {
    g_checkLog.screen = line;
    std::fprintf(stderr, "menu check: %d screen %s\n", frame, line);
  }
  // Each item's area, and a point in it that is in no other (nearest its middle), for the check to point at.
  std::string items;
  for (const Area& a : list) {
    float px = -1.0f, py = -1.0f, best = 1e18f;
    // A list's rows: near the text's left end, where every row's text is whatever the list scrolls into it.
    const bool row = screen.desc != nullptr && screen.desc->groups[a.ref.group].items[a.ref.item].area == kMenuAreaRows;
    const float cx = row ? std::min(a.x0 + kTextMargin + 6.0f, 0.5f * (a.x0 + a.x1)) : 0.5f * (a.x0 + a.x1);
    const float cy = 0.5f * (a.y0 + a.y1);
    for (float y = std::floor(a.y0) + 1.0f; y < a.y1; y += 2.0f) {
      for (float x = std::floor(a.x0) + 1.0f; x < a.x1; x += 2.0f) {
        const float d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
        if (d >= best || !inArea(a, x, y)) {
          continue;
        }
        bool alone = true;
        for (const Area& other : list) {
          alone &= &other == &a || !inArea(other, x, y);
        }
        if (alone) {
          best = d;
          px = x;
          py = y;
        }
      }
    }
    std::snprintf(line, sizeof line, " %d.%d %.0f %.0f %.0f %.0f %.0f %.0f;", a.ref.group, a.ref.item, a.x0, a.y0,
                  a.x1, a.y1, px, py);
    items += line;
  }
  if (items != g_checkLog.items) {
    g_checkLog.items = items;
    std::fprintf(stderr, "menu check: %d items%s\n", frame, items.c_str());
  }
  // Each shown list's selection: the item at its value (or row), whether or not the list has the pad.
  std::string values;
  for (int gi = 0; screen.desc != nullptr && gi < screen.desc->groupCount; ++gi) {
    const MenuGroupDesc& g = screen.desc->groups[gi];
    int v = 0;
    const bool rows = g.cursorControl != 0xffffu;
    if (!shown(screen, g) || !readWord(screen, rows ? g.cursorControl : g.control, rows ? g.cursorOffset : g.offset, &v)) {
      continue;
    }
    for (int ii = 0; ii < g.itemCount; ++ii) {
      if (g.items[ii].area != kMenuAreaExtra && g.items[ii].value == v) {
        std::snprintf(line, sizeof line, " %d.%d", gi, ii);
        values += line;
      }
    }
  }
  if (values != g_checkLog.values) {
    g_checkLog.values = values;
    std::fprintf(stderr, "menu check: %d lists%s\n", frame, values.c_str());
  }
  const std::string sel = refName(screen, selected);
  if (sel != g_checkLog.selected) {
    g_checkLog.selected = sel;
    std::fprintf(stderr, "menu check: %d selected %s\n", frame, sel.c_str());
  }
  const std::string at = refName(screen, pointed);
  if (at != g_checkLog.under) {
    g_checkLog.under = at;
    std::fprintf(stderr, "menu check: %d under %s\n", frame, at.c_str());
  }
}

// PC_MENU_MOUSE_LOG=2: the controls of the screen with the pad and what they draw, as it changes (to describe a
// screen: which control draws which item).
void logFrame(const Frame& frame) {
  static std::string logged;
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
    if (!draws && !(n.flags & PC_MENU_ENABLED)) {
      continue;
    }
    std::snprintf(line, sizeof line, "%*sctl %u%s\n", n.depth * 2, "", n.control,
                  (n.flags & PC_MENU_ENABLED) ? " enabled" : "");
    text += line;
    for (const Draw& d : frame.draws) {
      if (d.node == static_cast<int>(i) && d.color[3] >= 8.0f) {
        std::snprintf(line, sizeof line, "%*s  %s %.0f,%.0f-%.0f,%.0f rgb %.0f %.0f %.0f \"%.40s\"\n", n.depth * 2, "",
                      d.kind == PC_MENU_TEXT ? "text" : "poly", d.x0, d.y0, d.x1, d.y1, d.color[0], d.color[1],
                      d.color[2], d.text.c_str());
        text += line;
      }
    }
  }
  if (text != logged) {
    logged = text;
    std::fprintf(stderr, "menu frame: %d\n%s", bindingsFrame(), text.c_str());
  }
}

void press(int key, const char* why) {
  g_pressKey = key;
  if (g_log) {
    std::fprintf(stderr, "menu mouse: press %d (%s)\n", key, why);
  }
}

}  // namespace

const MenuScreenDesc* menuScreens(int* count) {
  *count = static_cast<int>(std::size(kMenuScreens));
  return kMenuScreens;
}

const MenuScreenDesc* findMenuScreen(const char* file) {
  for (const MenuScreenDesc& s : kMenuScreens) {
    size_t i = 0;
    for (; s.file[i] != 0 && file[i] != 0; ++i) {
      const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
      if (low(s.file[i]) != low(file[i])) {
        break;
      }
    }
    if (s.file[i] == 0 && file[i] == 0) {
      return &s;
    }
  }
  return nullptr;
}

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

static void keepOutlines(const Screen& screen, const std::vector<Area>& list, Ref pointed, float x, float y) {
  std::vector<Outline> outlines;
  for (const Area& a : list) {
    Outline o{a.x0, a.y0, a.x1, a.y1, a.ref == pointed ? 1 : 0, a, a.radius};
    if (a.radius > 0.0f) {
      o.area.shape.mask = nullptr;
    }
    outlines.push_back(o);
  }
  for (const Button& b : screen.buttons) {
    outlines.push_back({b.x0 - 2.0f, b.y0 - 2.0f, b.x1 + 2.0f, b.y1 + 2.0f, 2});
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
  {
    std::lock_guard lock{g_lock};
    g_x = g_y = -1.0f;  // unknown until the pointer moves; a script's pointer=X/Y moves are made again (keyboard.cpp)
    g_moves = 0;
  }
  g_seenMoves = 0;
  std::fill(std::begin(g_previous), std::end(g_previous), false);
  g_pressKey = -1;
  g_screenFiles.clear();  // the new boot loads its screens again
  g_tops.clear();
  g_jump.clear();
  g_jumpWanted = false;
  g_jumpTo = {};
  g_holdSounds = false;
  g_heldSounds.clear();
  g_under = {};
  g_clickFor = {};
  g_clickWait = 0;
  g_pending = {};
  g_pendingIdle = 0;
  g_unreachable.clear();
  g_screenData = nullptr;
  g_extraPoint = {};
  g_checkLog = {};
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
}

void menuPointer(float* x, float* y, unsigned* moves) {
  std::lock_guard lock{g_lock};
  *x = g_x;
  *y = g_y;
  *moves = g_moves;
}

bool menuScreenIs(const char* file) {
  const std::string name = currentScreen().file;
  return !name.empty() && name.size() == std::strlen(file) &&
         std::equal(name.begin(), name.end(), file, [](char a, char b) { return std::tolower(a) == std::tolower(b); });
}

// Subtitle.SCR: its switch is a variable of control 0; A (event 0) turns it over.
constexpr const char* kSubtitleScreen = "Subtitle.SCR";
constexpr unsigned kSubtitleControl = 0, kSubtitleOffset = 0x74, kSubtitleEvent = 0;

bool menuSubtitles(bool* on) {
  int value = 0;
  if (!menuScreenIs(kSubtitleScreen) || !readWord(currentScreen(), kSubtitleControl, kSubtitleOffset, &value)) {
    return false;
  }
  *on = value != 0;
  return true;
}

void setMenuSubtitles(bool on) {
  bool now = false;
  if (!menuSubtitles(&now) || now == on) {
    return;
  }
  g_pending = {};
  g_pendingGroup = nullptr;
  g_jump = {{kSubtitleEvent, kSubtitleControl, kSubtitleOffset, on ? 1 : 0, 1}};
  g_jumpWanted = true;
  g_jumpStudio = currentScreen().studio;
  g_jumpTo = {};
}

bool takeMenuExtraPoint(const char* text, bool* select, bool* sound) {
  if (!g_extraPoint.wanted || g_extraPoint.text != text) {
    return false;
  }
  *select = g_extraPoint.select;
  *sound = g_extraPoint.sound;
  g_extraPoint = {};
  return true;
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
    g_clickFor = {};
    return -1;
  }
  const Screen screen = currentScreen();
  if (screen.data != g_screenData) {  // a new screen: what was unreachable may not be, and nothing is pointed at
    g_screenData = screen.data;
    g_unreachable.clear();
    g_under = {};
    g_clickFor = {};
    g_pending = {};
  }
  const std::vector<Area> list = areas(screen);
  const bool inside = x >= 0.0f && y >= 0.0f && x < kGameWidth && y < kGameHeight;
  const Ref pointed = inside ? itemAt(list, x, y) : Ref{};
  if (g_log) {
    logCheck(screen, list, selectedItem(screen), pointed);
    if (std::getenv("PC_MENU_MOUSE_LOG")[0] == '2') {
      logFrame(g_frame);
    }
  }
  if (g_debug) {
    keepOutlines(screen, list, pointed, x, y);
  }
  if (g_scripted && !g_scriptPoints) {
    return -1;  // older scripts press Mouse1 and the wheel for the player: they stay as they were
  }
  // A click waiting for its item: A once it is selected (the update after the jump), else it is dropped.
  if (g_clickFor.valid()) {
    if (isSelected(screen, g_clickFor)) {
      g_clickFor = {};
      press(kKeyA, "click");
      return g_pressKey;
    }
    if (g_pending != g_clickFor && --g_clickWait <= 0) {
      if (g_log) {
        std::fprintf(stderr, "menu mouse: the click's item isn't selected: no A\n");
      }
      g_clickFor = {};
    }
  }
  // The item pointed at last, on its way: on, one more part, until it is selected.
  if (g_pending.valid() && !g_jumpWanted) {
    int place[2];
    const bool keys = g_pendingKnown && screen.desc != nullptr && g_pending.group < screen.desc->groupCount &&
                      g_pendingGroup == &screen.desc->groups[g_pending.group] &&
                      listPlace(screen, *g_pendingGroup, place) && (place[0] != g_pendingLeft[0] || place[1] != g_pendingLeft[1]);
    if (keys || screen.desc == nullptr || g_pending.group >= screen.desc->groupCount ||
        g_pending.item >= screen.desc->groups[g_pending.group].itemCount || isSelected(screen, g_pending) ||
        g_pendingIdle > kPendingIdle) {
      g_pending = {};
    } else if (!shown(screen, screen.desc->groups[g_pending.group])) {
      ++g_pendingIdle;  // the list is busy (the card's files, reading the file moved to): on when it's back
    } else {
      select(screen, g_pending);
    }
  }
  // Only a moving pointer selects: entering an item's area selects it, once. Moving inside the area, leaving it for
  // empty space, or not moving at all does nothing.
  if (moved) {
    const bool entered = pointed.valid() && pointed != g_under;
    g_under = pointed;
    if (entered && !isSelected(screen, pointed)) {
      select(screen, pointed);
    }
  }
  if (pressed[1] || pressed[2]) {
    g_clickFor = {};
    press(kKeyB, "right button");
    return g_pressKey;
  }
  if (pressed[0] && inside && clickSettingsLegend(x, y, context)) {  // the F1 SETTINGS legend's (taken: the game's not)
    g_clickFor = {};
    return -1;
  }
  if (pressed[0] && inside) {
    for (const Button& b : screen.buttons) {
      if (x >= b.x0 - 2.0f && x <= b.x1 + 2.0f && y >= b.y0 - 2.0f && y <= b.y1 + 2.0f) {
        g_clickFor = {};
        press(b.key, "legend");
        return g_pressKey;
      }
    }
    if (pointed.valid()) {
      if (isSelected(screen, pointed)) {
        press(kKeyA, "click");
        return g_pressKey;
      }
      select(screen, pointed);  // then A once it is selected
      g_clickFor = pointed;
      g_clickWait = 3;
    } else if (list.empty() && g_pending.valid()) {
      g_clickFor = g_pending;  // the list is busy on the way to the item pointed at last (the card's files): A there
      g_clickWait = 3;
    } else if (list.empty()) {
      // A screen with nothing to point at (the title's "press start", a message, a screen not described): A.
      press(kKeyA, "click");
      return g_pressKey;
    }
  }
  if (pressed[3] || pressed[4]) {
    // The list with the pad: its previous and next events (up and down where nothing is known).
    int prev = 2, next = 3;
    for (int gi = 0; screen.desc != nullptr && gi < screen.desc->groupCount; ++gi) {
      const MenuGroupDesc& g = screen.desc->groups[gi];
      if (g.prev != 0 && focused(screen, g) && (g.itemCount > 1 || gi + 1 == screen.desc->groupCount)) {
        prev = g.prev;
        next = g.next;
        break;
      }
    }
    press(kKeyStart + (pressed[3] ? prev : next), "wheel");
    return g_pressKey;
  }
  return g_pressKey;
}

}  // namespace pc

using namespace pc;

extern "C" {

void pcMenuDrawBegin(const void*) { g_open.clear(); }

void pcMenuScreenFile(const char* name, const void* data) {
  if (data == nullptr || name == nullptr) {
    return;
  }
  std::string base = name;
  const size_t slash = base.find_last_of("\\/");
  g_screenFiles[data] = base.substr(slash == std::string::npos ? 0 : slash + 1);
}

BOOL pcMenuJumpWanted(const void* studio, unsigned int step, unsigned int* event, unsigned int* control, unsigned int* offset, int* value,
                      unsigned int* most) {
  if (!g_jumpWanted || studio != g_jumpStudio || step >= g_jump.size()) {
    return FALSE;
  }
  const JumpStep& s = g_jump[step];
  *event = s.event;
  *control = s.control;
  *offset = s.offset;
  *value = s.value;
  *most = s.most;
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

void pcMenuJumped(unsigned int presses, BOOL reached, BOOL moved) {
  if (g_log) {
    std::fprintf(stderr, "menu mouse: jumped with %u presses, %zu sounds (the last press's) played: %s\n", presses,
                 reached || moved ? g_heldSounds.size() : size_t{0},
                 reached ? "there" : moved ? "part of the way" : "not there");
  }
  // Presses that went round and back (the desk's Next Mission without a game): not selectable now. Presses that
  // moved go on next update; presses the screen didn't take (busy) are tried again for a while.
  const bool round = !reached && !moved && presses > 1;
  g_pendingKnown = g_pendingGroup != nullptr &&
                   listPlace(Screen{g_jumpStudio, nullptr, {}, nullptr, {}}, *g_pendingGroup, g_pendingLeft);
  g_pendingIdle = reached || moved ? 0 : g_pendingIdle + 1;
  if (g_jumpTo.valid() && (round || g_pendingIdle > kPendingIdle)) {
    if (g_log) {
      std::fprintf(stderr, "menu check: %d missed %d.%d\n", bindingsFrame(), g_jumpTo.group, g_jumpTo.item);
    }
    g_unreachable.push_back(g_jumpTo);
    g_clickFor = {};
    g_pending = {};
  }
  g_jump.clear();
  g_jumpWanted = false;
  g_jumpTo = {};
  g_heldSounds.clear();
}

void pcMenuStudioTop(const void* studio, const void* data) {
  g_tops[studio] = data;
  logVars(studio, data);
}

void pcMenuControlBegin(const void* studio, u32 screen, u32 control, u32 flags) {
  if ((flags & PC_MENU_CURRENT) != 0 && (flags & PC_MENU_ENABLED) != 0) {
    noteMenuFrame();
  }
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
