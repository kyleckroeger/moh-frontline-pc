#include "loading_text.hpp"

#include "game_keys.hpp"
#include "game_layer.hpp"

#include <aurora/imgui.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace pc {
namespace {

constexpr const char* kFontFile = "savecontreplay.gfn";  // in shell.viv: the bytes of the levels' PauseScreenFont.gfn
constexpr float kGameWidth = 640.0f, kGameHeight = 448.0f;
// In the game's 640x448: the text's right edge and its pen's top, inside the corner the menus keep clear (the pause
// screen's QUIT ends at 570, the legends' row runs from 390 to 414).
constexpr float kRight = 592.0f;
constexpr float kTop = 390.0f;
// Shorter blacks (a few frames) show no text. PC_LOADING_TEXT_MS changes it, for tests (0: at once).
const double kDueSeconds = [] {
  const char* text = std::getenv("PC_LOADING_TEXT_MS");
  return text != nullptr ? std::atof(text) / 1000.0 : 0.25;
}();
constexpr double kDotSeconds = 0.4;

int be16(const uint8_t* p) { return p[0] << 8 | p[1]; }
int be32(const uint8_t* p) { return static_cast<int>(static_cast<uint32_t>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]); }

GameFont g_font;
bool g_loaded = false;
ImTextureID g_texture{};
bool g_textureMade = false;

using Clock = std::chrono::steady_clock;
bool g_hidden = false;
Clock::time_point g_since;
bool g_shown = false;  // the text showed during this screen (for the log)
int g_frames = 0;      // frames handed over during it
bool g_dumped = false; // its first frame with the text was dumped

std::filesystem::path g_dumpDir;
int g_dumpEvery = 0;

}  // namespace

bool parseGameFont(const uint8_t* file, size_t size, GameFont* out) {
  *out = {};
  if (size < 0x80) {
    return false;
  }
  const int count = be16(file + 0x0a);
  const uint32_t flags = static_cast<uint32_t>(be32(file + 0x0c));
  const int table = be32(file + 0x14), kern = be32(file + 0x18), shape = be32(file + 0x1c);
  const int glyphSize = flags & 0x40000 ? 16 : 12;
  if (table < 0 || static_cast<size_t>(table) + static_cast<size_t>(count) * glyphSize > size || shape < 0 ||
      static_cast<size_t>(shape) + 0x10 > size) {
    return false;
  }
  // The picture: a shape (ShapeFile.h), 4-bit (format 24) or 8-bit (25) indices into an IA8 palette (type '0').
  const uint8_t* s = file + shape;
  const int format = s[0];
  const int paletteOffset = static_cast<int>(static_cast<uint32_t>(s[1]) << 24 | s[2] << 16 | s[3] << 8) >> 8;
  const int width = be16(s + 4), height = be16(s + 6);
  const int bits = format == 24 ? 4 : format == 25 ? 8 : 0;
  if (bits == 0 || width <= 0 || height <= 0 || width % 8 != 0 || height % (bits == 4 ? 8 : 4) != 0 ||
      paletteOffset <= 0 || static_cast<size_t>(shape) + 0x10 + static_cast<size_t>(width) * height * bits / 8 > size ||
      static_cast<size_t>(shape) + paletteOffset + 0x10 + (bits == 4 ? 16 : 256) * 2 > size) {
    return false;
  }
  const uint8_t* palette = s + paletteOffset;
  if (palette[0] != '0') {
    return false;
  }
  out->width = width;
  out->height = height;
  out->rgba.assign(static_cast<size_t>(width) * height * 4, 0);
  const uint8_t* p = s + 0x10;
  const int tileH = bits == 4 ? 8 : 4;  // GX's tiles: 8x8 for C4, 8x4 for C8, 32 bytes each
  for (int ty = 0; ty < height; ty += tileH) {
    for (int tx = 0; tx < width; tx += 8) {
      for (int y = 0; y < tileH; ++y) {
        for (int x = 0; x < 8; ++x) {
          int index;
          if (bits == 4) {
            const uint8_t b = p[(y * 8 + x) / 2];
            index = x % 2 == 0 ? b >> 4 : b & 15;
          } else {
            index = p[y * 8 + x];
          }
          // IA8: alpha in the first byte, intensity in the second; the text's colour is the vertex colour times it.
          const uint8_t* entry = palette + 0x10 + index * 2;
          uint8_t* o = &out->rgba[(static_cast<size_t>(ty + y) * width + tx + x) * 4];
          o[0] = o[1] = o[2] = entry[1];
          o[3] = entry[0];
        }
      }
      p += 32;
    }
  }
  out->glyphs.assign(256, {});
  out->present.assign(256, false);
  for (int i = 0; i < count; ++i) {
    const uint8_t* g = file + table + i * glyphSize;
    const int code = be16(g);
    if (code >= 256) {
      continue;
    }
    GameFont::Glyph glyph;
    glyph.width = g[2];
    glyph.height = g[3];
    glyph.u = be16(g + 4);
    glyph.v = be16(g + 6);
    glyph.advance = glyphSize == 16 ? static_cast<int16_t>(be16(g + 14)) : static_cast<int8_t>(g[8]);
    glyph.xOffset = static_cast<int8_t>(g[9]);
    glyph.yOffset = static_cast<int8_t>(g[10]);
    glyph.kerns = g[11] != 0;
    if (glyph.u + glyph.width > width || glyph.v + glyph.height > height) {
      return false;
    }
    out->glyphs[code] = glyph;
    out->present[code] = true;
  }
  // Kerning (fontkern.cpp's table form, for 12-byte glyphs): a count, then pairs of the next character, the amount
  // and the first.
  if (glyphSize == 12 && kern > 0 && static_cast<size_t>(kern) + 4 <= size) {
    const int pairs = be32(file + kern);
    for (int i = 0; i < pairs && static_cast<size_t>(kern) + 8 + i * 4 <= size; ++i) {
      const uint8_t* k = file + kern + 4 + i * 4;
      out->kerns.push_back({k[3], be16(k), static_cast<int8_t>(k[2])});
    }
  }
  return true;
}

std::vector<PlacedGlyph> layoutText(const GameFont& font, const std::string& text, float* width) {
  std::vector<PlacedGlyph> placed;
  float pen = 0.0f, right = 0.0f;
  int previous = 0;
  for (const char ch : text) {
    const int code = static_cast<unsigned char>(ch);
    if (code >= static_cast<int>(font.present.size()) || !font.present[code]) {
      continue;
    }
    const GameFont::Glyph& g = font.glyphs[code];
    if (g.kerns) {
      for (const GameFont::Kern& k : font.kerns) {
        if (k.first == code && k.next == previous) {
          pen += static_cast<float>(k.amount);
          break;
        }
      }
    }
    placed.push_back({code, pen + g.xOffset, static_cast<float>(g.yOffset)});
    right = std::max(right, pen + g.xOffset + g.width);
    pen += static_cast<float>(g.advance);
    previous = code;
  }
  if (width != nullptr) {
    *width = right;
  }
  return placed;
}

std::string loadingText(double seconds) {
  const int dots = 1 + static_cast<int>(std::max(0.0, seconds - kDueSeconds) / kDotSeconds) % 3;
  return "Loading" + std::string(static_cast<size_t>(dots), '.');
}

bool loadLoadingFont() {
  std::vector<uint8_t> bytes;
  if (!readShellFile(kFontFile, &bytes)) {
    std::fprintf(stderr, "loading text: %s couldn't be read from shell.viv: the black screens stay plain\n", kFontFile);
    return false;
  }
  if (!parseGameFont(bytes.data(), bytes.size(), &g_font)) {
    std::fprintf(stderr, "loading text: %s isn't a font the port reads: the black screens stay plain\n", kFontFile);
    return false;
  }
  g_loaded = true;
  return true;
}

bool loadingTextDue(bool hidden) {
  const Clock::time_point now = Clock::now();
  if (hidden != g_hidden) {
    if (hidden) {
      g_since = now;
      g_shown = false;
      g_frames = 0;
      g_dumped = false;
    } else {
      std::fprintf(stderr, "loading text: the port's screen lasted %.0f ms, %d frames%s\n",
                   std::chrono::duration<double, std::milli>(now - g_since).count(), g_frames,
                   g_shown ? ", the text showed" : "");
    }
    g_hidden = hidden;
  }
  if (!hidden) {
    return false;
  }
  ++g_frames;
  const bool due = g_loaded && std::chrono::duration<double>(now - g_since).count() >= kDueSeconds;
  g_shown |= due;
  return due;
}

// Where the text goes in a picture `width` x `height`: the scale of the game's 640x448 in it (the largest centred
// rectangle of that shape, as the menus are) and the text's left and top.
static void place(float width, float height, float* scale, float* left, float* top) {
  float textWidth = 0.0f;
  layoutText(g_font, "Loading...", &textWidth);  // the dots come one at a time; "Loading" stays put
  *scale = std::min(width / kGameWidth, height / kGameHeight);
  const float x0 = 0.5f * (width - kGameWidth * *scale), y0 = 0.5f * (height - kGameHeight * *scale);
  *left = x0 + (kRight - textWidth) * *scale;
  *top = y0 + kTop * *scale;
}

void drawLoadingText() {
  // Into the game's picture (game_layer.hpp), in the game's 640x448, as the game's own text is drawn.
  ImDrawList* list = &gameLayer();
  const ImVec2 size(kLayerWidth, kLayerHeight);
  list->AddRectFilled(kLayerAllMin, kLayerAllMax, IM_COL32(0, 0, 0, 255));
  if (!g_loaded) {
    return;
  }
  if (!g_textureMade) {
    g_texture = aurora_imgui_add_texture(static_cast<uint32_t>(g_font.width), static_cast<uint32_t>(g_font.height),
                                         g_font.rgba.data());
    g_textureMade = true;
  }
  const std::string text = loadingText(std::chrono::duration<double>(Clock::now() - g_since).count());
  float scale, left, top;
  place(size.x, size.y, &scale, &left, &top);
  const float iw = 1.0f / g_font.width, ih = 1.0f / g_font.height;
  for (const PlacedGlyph& p : layoutText(g_font, text, nullptr)) {
    const GameFont::Glyph& g = g_font.glyphs[p.code];
    if (g.width == 0 || g.height == 0) {
      continue;
    }
    const ImVec2 a(left + p.x * scale, top + p.y * scale);
    const ImVec2 b(a.x + g.width * scale, a.y + g.height * scale);
    list->AddImage(g_texture, a, b, ImVec2(g.u * iw, g.v * ih), ImVec2((g.u + g.width) * iw, (g.v + g.height) * ih),
                   IM_COL32(255, 255, 255, 255));
  }
}

void drawLoadingTextOn(uint8_t* rgba, int width, int height, const std::string& text) {
  if (!g_loaded) {
    return;
  }
  float scale, left, top;
  place(static_cast<float>(width), static_cast<float>(height), &scale, &left, &top);
  for (const PlacedGlyph& p : layoutText(g_font, text, nullptr)) {
    const GameFont::Glyph& g = g_font.glyphs[p.code];
    const float x0 = left + p.x * scale, y0 = top + p.y * scale;
    const int px0 = static_cast<int>(std::floor(x0)), px1 = static_cast<int>(std::ceil(x0 + g.width * scale));
    const int py0 = static_cast<int>(std::floor(y0)), py1 = static_cast<int>(std::ceil(y0 + g.height * scale));
    for (int y = std::max(0, py0); y < std::min(height, py1); ++y) {
      for (int x = std::max(0, px0); x < std::min(width, px1); ++x) {
        // The glyph's texel under the pixel's centre, bilinear, as the GPU samples it.
        const float u = (x + 0.5f - x0) / scale - 0.5f, v = (y + 0.5f - y0) / scale - 0.5f;
        float alpha = 0.0f;
        const int iu = static_cast<int>(std::floor(u)), iv = static_cast<int>(std::floor(v));
        const float fu = u - iu, fv = v - iv;
        for (int k = 0; k < 4; ++k) {
          const int tu = std::clamp(iu + (k & 1), 0, g.width - 1), tv = std::clamp(iv + (k >> 1), 0, g.height - 1);
          const float w = (k & 1 ? fu : 1.0f - fu) * (k >> 1 ? fv : 1.0f - fv);
          alpha += w * g_font.rgba[(static_cast<size_t>(g.v + tv) * g_font.width + g.u + tu) * 4 + 3];
        }
        if (u < -0.5f || v < -0.5f || u > g.width - 0.5f || v > g.height - 0.5f) {
          continue;
        }
        uint8_t* o = rgba + (static_cast<size_t>(y) * width + x) * 4;
        for (int c = 0; c < 3; ++c) {
          o[c] = static_cast<uint8_t>(std::lround(o[c] + (255.0f - o[c]) * alpha / 255.0f));
        }
      }
    }
  }
}

void initLoadingTextDump(const std::string& directory, int every) {
  g_dumpDir = directory;
  g_dumpEvery = every;
}

void dumpLoadingText(int frame) {
  if (g_dumpDir.empty() || g_dumpEvery <= 0 || (g_dumped && frame % g_dumpEvery != 0)) {
    return;  // the first frame with the text, then as --dump-every says
  }
  g_dumped = true;
  constexpr int kWidth = 1280, kHeight = 720;  // a widescreen window, to see where the text goes there
  std::vector<uint8_t> rgba(static_cast<size_t>(kWidth) * kHeight * 4, 0);
  drawLoadingTextOn(rgba.data(), kWidth, kHeight,
                    loadingText(std::chrono::duration<double>(Clock::now() - g_since).count()));
  char name[40];
  std::snprintf(name, sizeof name, "loading_%06d.ppm", frame);
  std::FILE* f = std::fopen((g_dumpDir / name).string().c_str(), "wb");
  if (f == nullptr) {
    return;
  }
  std::fprintf(f, "P6\n%d %d\n255\n", kWidth, kHeight);
  for (size_t i = 0; i < rgba.size(); i += 4) {
    std::fwrite(&rgba[i], 1, 3, f);
  }
  std::fclose(f);
}

}  // namespace pc
