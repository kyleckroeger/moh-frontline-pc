#include "keycaps.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <atomic>
#include <mutex>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "imstb_truetype.h"

namespace pc::keycaps {
namespace {

struct Color {
  float r, g, b, a;
};

constexpr Color rgb(int r, int g, int b, int a = 255) { return {r / 255.f, g / 255.f, b / 255.f, a / 255.f}; }

// A muted, wartime palette: olive-charcoal keys, bone-white labels, a brass key when lit.
constexpr Color kOutline = rgb(16, 16, 12, 235);
constexpr Color kSkirt = rgb(33, 34, 28);
constexpr Color kFaceTop = rgb(82, 83, 67);
constexpr Color kFaceBottom = rgb(56, 57, 46);
constexpr Color kRim = rgb(128, 128, 104, 200);
constexpr Color kLabel = rgb(240, 234, 214);
constexpr Color kLitTop = rgb(171, 146, 82);
constexpr Color kLitBottom = rgb(128, 107, 57);
constexpr Color kLitLabel = rgb(26, 24, 18);

Color mix(Color a, Color b, float t) {
  return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

// Premultiplied float canvas.
struct Canvas {
  int w, h;
  std::vector<float> px;  // r, g, b, a premultiplied
  Canvas(int width, int height) : w(width), h(height), px(static_cast<size_t>(width) * height * 4, 0.0f) {}

  void blend(int x, int y, Color c, float coverage) {
    if (x < 0 || y < 0 || x >= w || y >= h || coverage <= 0.0f) {
      return;
    }
    const float a = c.a * std::min(coverage, 1.0f);
    float* p = &px[(static_cast<size_t>(y) * w + x) * 4];
    p[0] = c.r * a + p[0] * (1 - a);
    p[1] = c.g * a + p[1] * (1 - a);
    p[2] = c.b * a + p[2] * (1 - a);
    p[3] = a + p[3] * (1 - a);
  }

  Image image() const {
    Image out;
    out.width = w;
    out.height = h;
    out.rgba.resize(px.size());
    for (size_t i = 0; i < px.size(); i += 4) {
      const float a = px[i + 3];
      for (int c = 0; c < 3; ++c) {
        const float v = a > 0.0f ? px[i + c] / a : 0.0f;
        out.rgba[i + c] = static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255));
      }
      out.rgba[i + 3] = static_cast<uint8_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255));
    }
    return out;
  }
};

struct Rect {
  float x0, y0, x1, y1;
};

// Signed distance to a rounded rectangle (negative inside).
float roundedDistance(const Rect& r, float radius, float x, float y) {
  const float cx = (r.x0 + r.x1) * 0.5f;
  const float cy = (r.y0 + r.y1) * 0.5f;
  const float hx = (r.x1 - r.x0) * 0.5f - radius;
  const float hy = (r.y1 - r.y0) * 0.5f - radius;
  const float qx = std::fabs(x - cx) - hx;
  const float qy = std::fabs(y - cy) - hy;
  const float outside = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f));
  return outside + std::min(std::max(qx, qy), 0.0f) - radius;
}

// Fills a rounded rectangle, antialiased; the colour can run from top to bottom.
void fillRounded(Canvas& c, const Rect& r, float radius, Color top, Color bottom) {
  const int x0 = std::max(0, static_cast<int>(std::floor(r.x0)) - 1);
  const int x1 = std::min(c.w - 1, static_cast<int>(std::ceil(r.x1)) + 1);
  const int y0 = std::max(0, static_cast<int>(std::floor(r.y0)) - 1);
  const int y1 = std::min(c.h - 1, static_cast<int>(std::ceil(r.y1)) + 1);
  for (int y = y0; y <= y1; ++y) {
    const float t = std::clamp((y + 0.5f - r.y0) / std::max(1.0f, r.y1 - r.y0), 0.0f, 1.0f);
    const Color color = mix(top, bottom, t);
    for (int x = x0; x <= x1; ++x) {
      const float d = roundedDistance(r, radius, x + 0.5f, y + 0.5f);
      c.blend(x, y, color, std::clamp(0.5f - d, 0.0f, 1.0f));
    }
  }
}

// A filled triangle pointing `arrow` way, centred at (cx, cy), `size` across.
void fillArrow(Canvas& c, float cx, float cy, float size, int arrow, Color color) {
  // Up-pointing triangle, then turned.
  const float h = size * 0.5f;
  float pts[3][2] = {{0, -h * 0.9f}, {h, h * 0.65f}, {-h, h * 0.65f}};
  for (auto& p : pts) {
    float x = p[0], y = p[1];
    for (int i = 0; i < arrow; ++i) {  // a quarter turn clockwise each
      const float nx = -y, ny = x;
      x = nx;
      y = ny;
    }
    p[0] = cx + x;
    p[1] = cy + y;
  }
  const auto edge = [](const float* a, const float* b, float x, float y) {
    return (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]);
  };
  const float area = edge(pts[0], pts[1], pts[2][0], pts[2][1]);
  const int x0 = std::max(0, static_cast<int>(cx - size));
  const int x1 = std::min(c.w - 1, static_cast<int>(cx + size));
  const int y0 = std::max(0, static_cast<int>(cy - size));
  const int y1 = std::min(c.h - 1, static_cast<int>(cy + size));
  constexpr int kSub = 4;
  for (int y = y0; y <= y1; ++y) {
    for (int x = x0; x <= x1; ++x) {
      int inside = 0;
      for (int sy = 0; sy < kSub; ++sy) {
        for (int sx = 0; sx < kSub; ++sx) {
          const float px = x + (sx + 0.5f) / kSub;
          const float py = y + (sy + 0.5f) / kSub;
          const float e0 = edge(pts[0], pts[1], px, py);
          const float e1 = edge(pts[1], pts[2], px, py);
          const float e2 = edge(pts[2], pts[0], px, py);
          if ((area > 0) ? (e0 >= 0 && e1 >= 0 && e2 >= 0) : (e0 <= 0 && e1 <= 0 && e2 <= 0)) {
            ++inside;
          }
        }
      }
      c.blend(x, y, color, inside / static_cast<float>(kSub * kSub));
    }
  }
}

// The label font, loaded once.
std::once_flag g_fontOnce;
std::vector<unsigned char> g_fontData;
stbtt_fontinfo g_font{};
bool g_fontOk = false;

void loadFont() {
  std::call_once(g_fontOnce, [] {
    const char* windir = std::getenv("WINDIR");
    const std::string fonts = std::string(windir != nullptr ? windir : "C:\\Windows") + "\\Fonts\\";
    for (const char* name : {"bahnschrift.ttf", "segoeuib.ttf", "arialbd.ttf", "segoeui.ttf", "arial.ttf"}) {
      std::ifstream file(fonts + name, std::ios::binary);
      if (!file) {
        continue;
      }
      g_fontData.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
      const int offset = stbtt_GetFontOffsetForIndex(g_fontData.data(), 0);
      if (offset >= 0 && stbtt_InitFont(&g_font, g_fontData.data(), offset)) {
        g_fontOk = true;
        return;
      }
    }
    std::fprintf(stderr, "prompts: no font for key labels in %s\n", fonts.c_str());
  });
}

// The typewriter keys' label font (a typewriter's slab serif), loaded once; and whether labels use it now.
std::once_flag g_typeOnce;
std::vector<unsigned char> g_typeData;
stbtt_fontinfo g_typeFont{};
bool g_typeOk = false;
thread_local bool g_typeLabels = false;
std::atomic<Style> g_style{Style::Keycap};

void loadTypeFont() {
  std::call_once(g_typeOnce, [] {
    const char* windir = std::getenv("WINDIR");
    const std::string fonts = std::string(windir != nullptr ? windir : "C:\\Windows") + "\\Fonts\\";
    for (const char* name : {"courbd.ttf", "cour.ttf"}) {
      std::ifstream file(fonts + name, std::ios::binary);
      if (!file) {
        continue;
      }
      g_typeData.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
      const int offset = stbtt_GetFontOffsetForIndex(g_typeData.data(), 0);
      if (offset >= 0 && stbtt_InitFont(&g_typeFont, g_typeData.data(), offset)) {
        g_typeOk = true;
        return;
      }
    }
  });
}

// The game keys' label font: the name-entry keyboard's letters are a bold grotesque.
std::once_flag g_gameOnce;
std::vector<unsigned char> g_gameData;
stbtt_fontinfo g_gameFont{};
bool g_gameOk = false;
thread_local bool g_gameLabels = false;

void loadGameFont() {
  std::call_once(g_gameOnce, [] {
    const char* windir = std::getenv("WINDIR");
    const std::string fonts = std::string(windir != nullptr ? windir : "C:\\Windows") + "\\Fonts\\";
    for (const char* name : {"arialbd.ttf", "segoeuib.ttf"}) {
      std::ifstream file(fonts + name, std::ios::binary);
      if (!file) {
        continue;
      }
      g_gameData.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
      const int offset = stbtt_GetFontOffsetForIndex(g_gameData.data(), 0);
      if (offset >= 0 && stbtt_InitFont(&g_gameFont, g_gameData.data(), offset)) {
        g_gameOk = true;
        return;
      }
    }
  });
}

const stbtt_fontinfo& activeFont() {
  if (g_gameLabels) {
    loadGameFont();
    if (g_gameOk) {
      return g_gameFont;
    }
  }
  if (g_typeLabels) {
    loadTypeFont();
    if (g_typeOk) {
      return g_typeFont;
    }
  }
  return g_font;
}

// The label's width in pixels at a pixel height.
float textWidth(const std::string& text, float pixels) {
  const float scale = stbtt_ScaleForPixelHeight(&activeFont(), pixels);
  float width = 0.0f;
  for (size_t i = 0; i < text.size(); ++i) {
    int advance = 0, bearing = 0;
    stbtt_GetCodepointHMetrics(&activeFont(), static_cast<unsigned char>(text[i]), &advance, &bearing);
    width += advance * scale;
    if (i + 1 < text.size()) {
      width += scale * stbtt_GetCodepointKernAdvance(&activeFont(), static_cast<unsigned char>(text[i]),
                                                     static_cast<unsigned char>(text[i + 1]));
    }
  }
  return width;
}

// Draws text in the box, as large as fits (capital height at most `maxCap` of the box's height), placed across it by
// `align` (0 at its left, 0.5 centred, 1 at its right).
void drawText(Canvas& c, const std::string& text, const Rect& box, float maxCap, Color color, float align = 0.5f) {
  loadFont();
  if (!g_fontOk || text.empty()) {
    return;
  }
  int ascent = 0, descent = 0, gap = 0;
  stbtt_GetFontVMetrics(&activeFont(), &ascent, &descent, &gap);
  int capX0 = 0, capY0 = 0, capX1 = 0, capY1 = 0;
  stbtt_GetCodepointBox(&activeFont(), 'H', &capX0, &capY0, &capX1, &capY1);
  const float capPerPixel = static_cast<float>(capY1) / static_cast<float>(ascent - descent);  // cap height per px
  const float boxW = box.x1 - box.x0;
  const float boxH = box.y1 - box.y0;
  float pixels = boxH * maxCap / capPerPixel;
  const float width = textWidth(text, pixels);
  if (width > boxW) {
    pixels *= boxW / width;
  }
  const float scale = stbtt_ScaleForPixelHeight(&activeFont(), pixels);
  const float cap = capY1 * scale;
  const float totalW = textWidth(text, pixels);
  float penX = box.x0 + (boxW - totalW) * align;
  const float baseline = box.y0 + (boxH + cap) * 0.5f;
  // Thicker strokes for the light-on-dark labels at small sizes: draw twice, a third of a pixel apart.
  const float spread = pixels < 40.0f ? 0.35f : 0.0f;
  for (size_t i = 0; i < text.size(); ++i) {
    const int code = static_cast<unsigned char>(text[i]);
    int advance = 0, bearing = 0;
    stbtt_GetCodepointHMetrics(&activeFont(), code, &advance, &bearing);
    const int passes = spread > 0.0f ? 2 : 1;
    for (int pass = 0; pass < passes; ++pass) {
      const float x = penX + pass * spread;
      const float fx = x - std::floor(x);
      int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
      stbtt_GetCodepointBitmapBoxSubpixel(&activeFont(), code, scale, scale, fx, 0.0f, &x0, &y0, &x1, &y1);
      const int bw = x1 - x0, bh = y1 - y0;
      if (bw > 0 && bh > 0) {
        std::vector<unsigned char> bitmap(static_cast<size_t>(bw) * bh);
        stbtt_MakeCodepointBitmapSubpixel(&activeFont(), bitmap.data(), bw, bh, bw, scale, scale, fx, 0.0f, code);
        const int ox = static_cast<int>(std::floor(x)) + x0;
        const int oy = static_cast<int>(std::lround(baseline)) + y0;
        for (int y = 0; y < bh; ++y) {
          for (int xx = 0; xx < bw; ++xx) {
            c.blend(ox + xx, oy + y, color, bitmap[static_cast<size_t>(y) * bw + xx] / 255.0f);
          }
        }
      }
    }
    penX += advance * scale;
    if (i + 1 < text.size()) {
      penX += scale * stbtt_GetCodepointKernAdvance(&activeFont(), code, static_cast<unsigned char>(text[i + 1]));
    }
  }
}

Color labelColor(const Face& face, Color own) {
  return face.tinted ? rgb(face.tint[0], face.tint[1], face.tint[2]) : own;
}

// Flat, worn colours: an old machine's keys are dull black with a plain nickel rim, not polished.
constexpr Color kRimTop = rgb(150, 146, 134);
constexpr Color kRimBottom = rgb(132, 128, 117);
constexpr Color kInkTop = rgb(30, 29, 27);
constexpr Color kInkBottom = rgb(24, 23, 21);
constexpr Color kTypeLabel = rgb(222, 214, 192);

// A typewriter key, as an old machine has them: a round (or, wide, a rounded bar) matte black key in a thin, dull
// metal rim, its label in a typewriter's slab serif. No gloss or shine.
void drawTypewriterKeyIn(Canvas& c, const Face& face, const Rect& box) {
  const float size = std::min(box.x1 - box.x0, box.y1 - box.y0);
  const float radius = size * 0.5f;
  const float ring = std::max(1.0f, size * 0.055f);
  const float outline = std::max(1.0f, size * 0.03f);
  fillRounded(c, box, radius, kOutline, kOutline);
  const Rect chrome{box.x0 + outline, box.y0 + outline, box.x1 - outline, box.y1 - outline};
  fillRounded(c, chrome, radius - outline, face.lit ? kLitTop : kRimTop, face.lit ? kLitBottom : kRimBottom);
  const Rect top{chrome.x0 + ring, chrome.y0 + ring, chrome.x1 - ring, chrome.y1 - ring};
  fillRounded(c, top, radius - outline - ring, kInkTop, kInkBottom);
  const float padX = (top.x1 - top.x0) * 0.09f;
  const Rect label{top.x0 + padX, top.y0, top.x1 - padX, top.y1};
  if (face.arrow != kNoArrow) {
    fillArrow(c, (label.x0 + label.x1) * 0.5f, (label.y0 + label.y1) * 0.5f, (top.y1 - top.y0) * 0.42f, face.arrow,
              kTypeLabel);
  } else {
    g_typeLabels = true;
    drawText(c, face.label, label, face.label.size() <= 2 ? 0.5f : 0.42f, labelColor(face, kTypeLabel));
    g_typeLabels = false;
  }
}

// The game's own key (setGameKeyArt): its picture, scaled to the box's height; a wider box keeps the round ends and
// repeats the key's middle column between them (a nine-slice across), so nothing is squashed.
std::mutex g_artLock;
GameKeyArt g_art;

// Catmull-Rom sampling of straight RGBA, premultiplied while filtering.
void sampleArt(const Image& art, float x, float y, float out[4]) {
  const auto weights = [](float t, float w[4]) {
    const float t2 = t * t, t3 = t2 * t;
    w[0] = 0.5f * (-t3 + 2 * t2 - t);
    w[1] = 0.5f * (3 * t3 - 5 * t2 + 2);
    w[2] = 0.5f * (-3 * t3 + 4 * t2 + t);
    w[3] = 0.5f * (t3 - t2);
  };
  x -= 0.5f;
  y -= 0.5f;
  const int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
  float wx[4], wy[4];
  weights(x - x0, wx);
  weights(y - y0, wy);
  float sum[4]{};
  for (int j = 0; j < 4; ++j) {
    const int yy = std::clamp(y0 - 1 + j, 0, art.height - 1);
    for (int i = 0; i < 4; ++i) {
      const int xx = std::clamp(x0 - 1 + i, 0, art.width - 1);
      const uint8_t* p = &art.rgba[(static_cast<size_t>(yy) * art.width + xx) * 4];
      const float w = wx[i] * wy[j];
      const float a = p[3] / 255.0f;
      sum[0] += p[0] / 255.0f * a * w;
      sum[1] += p[1] / 255.0f * a * w;
      sum[2] += p[2] / 255.0f * a * w;
      sum[3] += a * w;
    }
  }
  const float a = std::clamp(sum[3], 0.0f, 1.0f);
  for (int k = 0; k < 3; ++k) {
    out[k] = a > 0.0f ? std::clamp(sum[k] / sum[3], 0.0f, 1.0f) : 0.0f;
  }
  out[3] = a;
}

void drawGameKeyIn(Canvas& c, const Face& face, const Rect& box) {
  const Image& art = face.lit && !g_art.lit.rgba.empty() ? g_art.lit : g_art.key;
  const float h = box.y1 - box.y0, w = box.x1 - box.x0;
  const float scale = h / static_cast<float>(art.height);
  const float half = h * 0.5f;
  for (int y = std::max(0, static_cast<int>(box.y0)); y < std::min(c.h, static_cast<int>(std::ceil(box.y1))); ++y) {
    for (int x = std::max(0, static_cast<int>(box.x0)); x < std::min(c.w, static_cast<int>(std::ceil(box.x1))); ++x) {
      const float u = x + 0.5f - box.x0, v = y + 0.5f - box.y0;
      float ax;
      if (u < half || w <= h) {
        ax = u / scale + (w < h ? (h - w) * 0.5f / scale : 0.0f);
      } else if (u > w - half) {
        ax = art.width - (w - u) / scale;
      } else {
        ax = art.width * 0.5f;
      }
      float p[4];
      sampleArt(art, ax, v / scale, p);
      c.blend(x, y, {p[0], p[1], p[2], 1.0f}, p[3]);
    }
  }
  const uint8_t* ink = face.lit ? g_art.litLabel : g_art.label;
  const Color color = labelColor(face, rgb(ink[0], ink[1], ink[2]));
  const float face_ = g_art.face * h;  // the face's radius
  const float inset = half - face_ * 0.92f;
  const float insetX = w > h * 1.1f ? half - face_ + h * 0.1f : inset;  // a wide key: clear of its round ends
  const Rect label{box.x0 + insetX, box.y0 + inset, box.x1 - insetX, box.y1 - inset};
  if (face.arrow != kNoArrow) {
    fillArrow(c, (label.x0 + label.x1) * 0.5f, (label.y0 + label.y1) * 0.5f, (label.y1 - label.y0) * 0.5f, face.arrow,
              color);
  } else {
    g_gameLabels = true;
    drawText(c, face.label, label, face.label.size() <= 2 ? 0.52f : 0.42f, color);
    g_gameLabels = false;
  }
}

// One keycap in the box: an outline, the darker skirt below, the face with a rim of light along its top, and the
// label or arrow.
void drawKeyIn(Canvas& c, const Face& face, const Rect& box) {
  if (g_style.load() == Style::GameKey && !g_art.key.rgba.empty()) {
    drawGameKeyIn(c, face, box);
    return;
  }
  if (g_style.load() == Style::Typewriter || g_style.load() == Style::GameKey) {
    drawTypewriterKeyIn(c, face, box);
    return;
  }
  const float size = std::min(box.x1 - box.x0, box.y1 - box.y0);
  const float radius = size * 0.16f;
  const float border = std::max(1.0f, size * 0.035f);
  const float skirt = std::max(2.0f, size * 0.08f);
  fillRounded(c, box, radius, kOutline, kOutline);
  const Rect inner{box.x0 + border, box.y0 + border, box.x1 - border, box.y1 - border};
  fillRounded(c, inner, radius - border, kSkirt, kSkirt);
  const float press = face.lit ? skirt * 0.5f : 0.0f;  // a lit key sits lower
  const Rect top{inner.x0 + border * 0.5f, inner.y0 + press, inner.x1 - border * 0.5f, inner.y1 - skirt + press};
  fillRounded(c, top, radius - border, face.lit ? kLitTop : kFaceTop, face.lit ? kLitBottom : kFaceBottom);
  const Rect rim{top.x0 + radius * 0.4f, top.y0 + border * 0.6f, top.x1 - radius * 0.4f,
                 top.y0 + border * 0.6f + std::max(1.0f, size * 0.02f)};
  fillRounded(c, rim, (rim.y1 - rim.y0) * 0.5f, kRim, kRim);
  const Color ink = labelColor(face, face.lit ? kLitLabel : kLabel);
  const float padX = (top.x1 - top.x0) * 0.14f;
  const Rect label{top.x0 + padX, top.y0, top.x1 - padX, top.y1};
  if (face.arrow != kNoArrow) {
    fillArrow(c, (label.x0 + label.x1) * 0.5f, (label.y0 + label.y1) * 0.5f, (top.y1 - top.y0) * 0.42f, face.arrow,
              ink);
  } else {
    // Short labels large; longer ones shrink to fit the width.
    drawText(c, face.label, label, face.label.size() <= 2 ? 0.46f : 0.34f, ink);
  }
}

}  // namespace

Image drawKey(const Face& face, int width, int height) {
  Canvas c(width, height);
  const float pad = std::min(width, height) * 0.03f;
  drawKeyIn(c, face, {pad, pad, width - pad, height - pad});
  return c.image();
}

Image drawCluster(const Face keys[4], int width, int height) {
  Canvas c(width, height);
  const float gap = std::min(width, height) * 0.035f;
  const float key = std::min((width - 2 * gap) / 3.0f, (height - gap) / 2.0f);
  const float x0 = (width - (3 * key + 2 * gap)) * 0.5f;
  const float y0 = (height - (2 * key + gap)) * 0.5f;
  const auto cell = [&](int col, int row) {
    const float x = x0 + col * (key + gap);
    const float y = y0 + row * (key + gap);
    return Rect{x, y, x + key, y + key};
  };
  drawKeyIn(c, keys[0], cell(1, 0));
  drawKeyIn(c, keys[1], cell(0, 1));
  drawKeyIn(c, keys[2], cell(1, 1));
  drawKeyIn(c, keys[3], cell(2, 1));
  return c.image();
}

// A pixel of the game key's art, at a share of its size from its centre (straight colour).
Color artAt(const Image& art, float dx, float dy) {
  const int x = std::clamp(static_cast<int>(art.width * (0.5f + dx)), 0, art.width - 1);
  const int y = std::clamp(static_cast<int>(art.height * (0.5f + dy)), 0, art.height - 1);
  const uint8_t* p = &art.rgba[(static_cast<size_t>(y) * art.width + x) * 4];
  return rgb(p[0], p[1], p[2]);
}

// The mouse beside the game's keys: the port's own mouse shape, in their colours. A metal rim, lit from above and
// darker below as the keys' rims are, round a black face; the button meant (or the wheel) is filled in the keys'
// label colour, and the side buttons' number and the wheel's direction are written in it.
Image drawGameMouse(int button, int width, int height) {
  const GameKeyArt& art = g_art;
  const float face = art.face;
  const float rimAt = std::min(0.48f, face + (0.5f - face) * 0.45f);
  // The rim's lightest and darkest metal, round the ring.
  Color rimTop = artAt(art.key, 0.0f, -rimAt), rimBottom = rimTop;
  const auto lum = [](Color c) { return c.r + c.g + c.b; };
  for (int i = 0; i < 32; ++i) {
    const float angle = i * 6.2831853f / 32.0f;
    const Color at = artAt(art.key, std::cos(angle) * rimAt, std::sin(angle) * rimAt);
    if (lum(at) > lum(rimTop)) {
      rimTop = at;
    }
    if (lum(at) < lum(rimBottom)) {
      rimBottom = at;
    }
  }
  rimBottom = mix(rimBottom, rimTop, 0.35f);
  const Color faceTop = artAt(art.key, -face * 0.55f, -face * 0.55f);
  const Color faceBottom = artAt(art.key, face * 0.55f, face * 0.55f);
  const Color ink = rgb(art.label[0], art.label[1], art.label[2]);
  const Color dark = rgb(8, 8, 8);
  Canvas c(width, height);
  const float h = height * 0.94f;
  const float w = std::min(width * 0.92f, h * 0.7f);
  const Rect body{(width - w) * 0.5f, (height - h) * 0.5f, (width + w) * 0.5f, (height + h) * 0.5f};
  const float radius = w * 0.5f;
  const float edge = std::max(1.0f, height * 0.025f);
  fillRounded(c, body, radius, dark, dark);
  const Rect rim{body.x0 + edge, body.y0 + edge, body.x1 - edge, body.y1 - edge};
  fillRounded(c, rim, radius - edge, rimTop, rimBottom);
  const float rimW = std::max(2.0f, w * 0.12f);
  const Rect inner{rim.x0 + rimW, rim.y0 + rimW, rim.x1 - rimW, rim.y1 - rimW};
  const float innerR = radius - edge - rimW;
  fillRounded(c, {inner.x0 - edge, inner.y0 - edge, inner.x1 + edge, inner.y1 + edge}, innerR + edge, dark, dark);
  fillRounded(c, inner, innerR, faceTop, faceBottom);
  // The buttons: the top 42% of the face, split down the middle.
  const float split = inner.y0 + (inner.y1 - inner.y0) * 0.42f;
  const float midX = (inner.x0 + inner.x1) * 0.5f;
  const float line = std::max(1.0f, height * 0.03f);
  const auto fill = [&](float x0, float x1) {
    for (int y = static_cast<int>(inner.y0); y < static_cast<int>(std::ceil(split)); ++y) {
      for (int x = static_cast<int>(x0); x < static_cast<int>(std::ceil(x1)); ++x) {
        const float d = roundedDistance(inner, innerR, x + 0.5f, y + 0.5f);
        const float cover = std::clamp(0.5f - d, 0.0f, 1.0f) * std::clamp(split - y, 0.0f, 1.0f) *
                            std::clamp(std::min(x + 1.0f - x0, x1 - x), 0.0f, 1.0f);
        c.blend(x, y, ink, cover);
      }
    }
  };
  if (button == 1) {
    fill(inner.x0, midX - line * 0.5f);
  } else if (button == 2) {
    fill(midX + line * 0.5f, inner.x1);
  }
  fillRounded(c, {inner.x0, split - line * 0.5f, inner.x1, split + line * 0.5f}, 0.0f, rimBottom, rimBottom);
  fillRounded(c, {midX - line * 0.5f, inner.y0, midX + line * 0.5f, split}, 0.0f, rimBottom, rimBottom);
  // The wheel: a slot of the rim's metal down the split, filled in the ink when it's meant.
  const float wheelW = w * 0.26f;
  const Rect wheel{midX - wheelW * 0.5f, inner.y0 + (split - inner.y0) * 0.18f, midX + wheelW * 0.5f,
                   split - (split - inner.y0) * 0.12f};
  const bool wheelMeant = button == 3 || button == 6 || button == 7;
  fillRounded(c, wheel, wheelW * 0.5f, rimTop, rimBottom);
  const Rect wheelFace{wheel.x0 + line, wheel.y0 + line, wheel.x1 - line, wheel.y1 - line};
  fillRounded(c, wheelFace, wheelW * 0.5f - line, wheelMeant ? ink : dark, wheelMeant ? ink : dark);
  // Below the buttons: the side button's number, or the wheel's direction.
  const Rect lower{inner.x0, split + (inner.y1 - split) * 0.14f, inner.x1, inner.y1 - (inner.y1 - split) * 0.2f};
  if (button == 4 || button == 5) {
    g_gameLabels = true;
    drawText(c, button == 4 ? "4" : "5", lower, 0.55f, ink);
    g_gameLabels = false;
  } else if (button == 6 || button == 7) {
    fillArrow(c, midX, (lower.y0 + lower.y1) * 0.5f, (lower.y1 - lower.y0) * 0.6f, button == 6 ? kUp : kDown, ink);
  }
  return c.image();
}

Image drawMouse(int button, int width, int height) {
  if (g_style.load() == Style::GameKey && !g_art.key.rgba.empty()) {
    return drawGameMouse(button, width, height);
  }
  Canvas c(width, height);
  const float h = height * 0.94f;
  const float w = std::min(width * 0.9f, h * 0.62f);
  const Rect body{(width - w) * 0.5f, (height - h) * 0.5f, (width + w) * 0.5f, (height + h) * 0.5f};
  const float border = std::max(1.0f, height * 0.035f);
  const float radius = w * 0.5f;
  fillRounded(c, body, radius, kOutline, kOutline);
  const Rect face{body.x0 + border, body.y0 + border, body.x1 - border, body.y1 - border};
  fillRounded(c, face, radius - border, kFaceTop, kFaceBottom);
  // The buttons: the top 42% of the body, split down the middle.
  const float split = face.y0 + (face.y1 - face.y0) * 0.42f;
  const float midX = (face.x0 + face.x1) * 0.5f;
  const auto lit = [&](float x0, float x1) {
    // Clip a lit button to the body's shape: fill the body's rounded top, then the button's half of it.
    for (int y = static_cast<int>(face.y0); y < static_cast<int>(split); ++y) {
      for (int x = static_cast<int>(x0); x < static_cast<int>(std::ceil(x1)); ++x) {
        const float d = roundedDistance(face, radius - border, x + 0.5f, y + 0.5f);
        const float t = (y - face.y0) / std::max(1.0f, split - face.y0);
        c.blend(x, y, mix(kLitTop, kLitBottom, t), std::clamp(0.5f - d, 0.0f, 1.0f));
      }
    }
  };
  if (button == 1) {
    lit(face.x0, midX);
  } else if (button == 2) {
    lit(midX, face.x1);
  }
  const float line = std::max(1.0f, height * 0.025f);
  fillRounded(c, {face.x0, split - line * 0.5f, face.x1, split + line * 0.5f}, 0.0f, kOutline, kOutline);
  fillRounded(c, {midX - line * 0.5f, face.y0, midX + line * 0.5f, split}, 0.0f, kOutline, kOutline);
  // The wheel.
  const float wheelW = w * 0.2f;
  const Rect wheel{midX - wheelW * 0.5f, face.y0 + (split - face.y0) * 0.22f, midX + wheelW * 0.5f,
                   split - (split - face.y0) * 0.18f};
  const bool wheelLit = button == 3 || button == 6 || button == 7;
  fillRounded(c, wheel, wheelW * 0.5f, kOutline, kOutline);
  const Rect wheelFace{wheel.x0 + line, wheel.y0 + line, wheel.x1 - line, wheel.y1 - line};
  fillRounded(c, wheelFace, wheelW * 0.5f - line, wheelLit ? kLitTop : kSkirt, wheelLit ? kLitBottom : kSkirt);
  // Below the buttons: the side button's number, or the wheel's direction.
  const Rect lower{face.x0, split + (face.y1 - split) * 0.12f, face.x1, face.y1 - (face.y1 - split) * 0.18f};
  if (button == 4 || button == 5) {
    drawText(c, button == 4 ? "4" : "5", lower, 0.5f, kLabel);
  } else if (button == 6 || button == 7) {
    fillArrow(c, midX, (lower.y0 + lower.y1) * 0.5f, (lower.y1 - lower.y0) * 0.55f, button == 6 ? kUp : kDown,
              kLitTop);
  }
  return c.image();
}

Image drawCaption(const std::string& text, int width, int height, float align, bool outline) {
  Canvas c(width, height);
  const float o = outline ? std::max(1.0f, height * 0.06f) : 0.0f;
  const Rect box{o, o, width - o, height - o};
  if (outline) {
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        if (dx != 0 || dy != 0) {
          drawText(c, text, {box.x0 + dx * o, box.y0 + dy * o, box.x1 + dx * o, box.y1 + dy * o}, 0.72f,
                   rgb(20, 18, 14, 200), align);
        }
      }
    }
  }
  drawText(c, text, box, 0.72f, rgb(246, 244, 236), align);
  return c.image();
}

void blit(Image& dst, const Image& src, int x, int y, float opacity) {
  for (int sy = 0; sy < src.height; ++sy) {
    const int dy = y + sy;
    if (dy < 0 || dy >= dst.height) {
      continue;
    }
    for (int sx = 0; sx < src.width; ++sx) {
      const int dx = x + sx;
      if (dx < 0 || dx >= dst.width) {
        continue;
      }
      const uint8_t* s = &src.rgba[(static_cast<size_t>(sy) * src.width + sx) * 4];
      uint8_t* d = &dst.rgba[(static_cast<size_t>(dy) * dst.width + dx) * 4];
      const float a = s[3] / 255.0f * opacity;
      const float da = d[3] / 255.0f;
      const float outA = a + da * (1 - a);
      for (int k = 0; k < 3; ++k) {
        const float v = outA > 0 ? (s[k] * a + d[k] * da * (1 - a)) / outA : 0.0f;
        d[k] = static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 255.0f)));
      }
      d[3] = static_cast<uint8_t>(std::lround(outA * 255));
    }
  }
}

void setStyle(Style style) { g_style = style; }

void setGameKeyArt(const GameKeyArt& art) {
  std::lock_guard lock{g_artLock};
  g_art = art;
}

Style style() { return g_style.load(); }

bool haveFont() {
  loadFont();
  return g_fontOk;
}

std::vector<uint8_t> encodePng(const Image& image) {
  // Uncompressed (stored) deflate blocks: no zlib needed, and these are small.
  std::vector<uint8_t> raw;
  for (int y = 0; y < image.height; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), image.rgba.begin() + static_cast<size_t>(y) * image.width * 4,
               image.rgba.begin() + static_cast<size_t>(y + 1) * image.width * 4);
  }
  std::vector<uint8_t> z = {0x78, 0x01};
  for (size_t at = 0; at < raw.size() || at == 0;) {
    const size_t n = std::min<size_t>(65535, raw.size() - at);
    const bool last = at + n >= raw.size();
    z.push_back(last ? 1 : 0);
    z.push_back(n & 0xff);
    z.push_back(n >> 8);
    z.push_back(~n & 0xff);
    z.push_back((~n >> 8) & 0xff);
    z.insert(z.end(), raw.begin() + at, raw.begin() + at + n);
    at += n;
    if (last) {
      break;
    }
  }
  uint32_t a = 1, b = 0;
  for (uint8_t v : raw) {
    a = (a + v) % 65521;
    b = (b + a) % 65521;
  }
  const uint32_t adler = (b << 16) | a;
  for (int s = 24; s >= 0; s -= 8) {
    z.push_back((adler >> s) & 0xff);
  }
  const auto crc = [](const uint8_t* p, size_t n) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; ++i) {
      c ^= p[i];
      for (int k = 0; k < 8; ++k) {
        c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
      }
    }
    return ~c;
  };
  std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  const auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
    const uint32_t n = static_cast<uint32_t>(data.size());
    for (int s = 24; s >= 0; s -= 8) {
      png.push_back((n >> s) & 0xff);
    }
    std::vector<uint8_t> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    png.insert(png.end(), body.begin(), body.end());
    const uint32_t c = crc(body.data(), body.size());
    for (int s = 24; s >= 0; s -= 8) {
      png.push_back((c >> s) & 0xff);
    }
  };
  std::vector<uint8_t> ihdr;
  for (uint32_t v : {static_cast<uint32_t>(image.width), static_cast<uint32_t>(image.height)}) {
    for (int s = 24; s >= 0; s -= 8) {
      ihdr.push_back((v >> s) & 0xff);
    }
  }
  ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
  chunk("IHDR", ihdr);
  chunk("IDAT", z);
  chunk("IEND", {});
  return png;
}

}  // namespace pc::keycaps
