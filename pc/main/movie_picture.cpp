// The movies' picture, scaled smoothly (pc/movie.h): up to three times the size, as far as a texture goes, with a
// Catmull-Rom filter, which keeps edges crisper than the graphics card's own filter would from a small picture; the
// card's filter does the rest.
#include "mouse.hpp"

#include <pc/movie.h>

#include <dolphin/gx.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// Aurora's (lib/gx/gx.hpp): texture objects made while it is on get numbers of their own, each used once. So the game's
// objects are numbered as without this, and none is taken for one of these after the restart at a level's end.
namespace aurora::gx {
void set_object_id_sandbox(bool sandbox) noexcept;
}

namespace {

constexpr int kMostScale = 3;
constexpr int kLargest = 1024;  // a GX texture's

// Where each pixel of a scaled line comes from: four pixels of the original and their weights.
struct Tap {
  int from[4];
  float weight[4];
};

std::vector<Tap> taps(int from, int to) {
  std::vector<Tap> out(static_cast<size_t>(to));
  for (int i = 0; i < to; ++i) {
    const float x = (static_cast<float>(i) + 0.5f) * static_cast<float>(from) / static_cast<float>(to) - 0.5f;
    const float whole = std::floor(x), t = x - whole, t2 = t * t, t3 = t2 * t;
    Tap& tap = out[static_cast<size_t>(i)];
    const float weights[4] = {0.5f * (-t3 + 2 * t2 - t), 0.5f * (3 * t3 - 5 * t2 + 2), 0.5f * (-3 * t3 + 4 * t2 + t),
                              0.5f * (t3 - t2)};
    for (int k = 0; k < 4; ++k) {
      tap.from[k] = std::clamp(static_cast<int>(whole) - 1 + k, 0, from - 1);
      tap.weight[k] = weights[k];
    }
  }
  return out;
}

struct Scaler {
  int w = 0, h = 0, outW = 0, outH = 0;
  std::vector<Tap> across, down;
  std::vector<float> lines;  // scaled across, not yet down

  void set(int newW, int newH, int newOutW, int newOutH) {
    if (w == newW && h == newH && outW == newOutW && outH == newOutH) {
      return;
    }
    w = newW, h = newH, outW = newOutW, outH = newOutH;
    across = taps(w, outW);
    down = taps(h, outH);
    lines.resize(static_cast<size_t>(outW) * h);
  }
  void begin(const u8* plane) {
    for (int y = 0; y < h; ++y) {
      const u8* in = plane + static_cast<size_t>(y) * w;
      float* out = &lines[static_cast<size_t>(y) * outW];
      for (int x = 0; x < outW; ++x) {
        const Tap& tap = across[static_cast<size_t>(x)];
        out[x] = in[tap.from[0]] * tap.weight[0] + in[tap.from[1]] * tap.weight[1] + in[tap.from[2]] * tap.weight[2] +
                 in[tap.from[3]] * tap.weight[3];
      }
    }
  }
  void line(int y, float* out) const {
    const Tap& tap = down[static_cast<size_t>(y)];
    const float* in[4];
    for (int k = 0; k < 4; ++k) {
      in[k] = &lines[static_cast<size_t>(tap.from[k]) * outW];
    }
    for (int x = 0; x < outW; ++x) {
      out[x] = in[0][x] * tap.weight[0] + in[1][x] * tap.weight[1] + in[2][x] * tap.weight[2] + in[3][x] * tap.weight[3];
    }
  }
};

Scaler g_luma, g_blue, g_red;
// The graphics card reads a picture after this returns: the last few are kept.
struct Texture {
  std::vector<u8> data;
  int w = 0, h = 0;
  GXTexObj obj{};
};
Texture g_textures[4];
int g_next = 0;

u8 channel(float v) { return static_cast<u8>(std::clamp(v + 0.5f, 0.0f, 255.0f)); }

}  // namespace

extern "C" BOOL pcMoviePicture(const u8* luma, const u8* blue, const u8* red, int w, int h) {
  pc::noteMovieFrame();
  if (w <= 0 || h <= 0 || w % 4 != 0 || h % 4 != 0 || w > kLargest || h > kLargest) {
    return FALSE;
  }
  const int scale = std::min(kMostScale, kLargest / std::max(w, h));
  const int outW = w * scale, outH = h * scale;
  g_luma.set(w, h, outW, outH);
  g_blue.set(w / 2, h / 2, outW, outH);
  g_red.set(w / 2, h / 2, outW, outH);
  g_luma.begin(luma);
  g_blue.begin(blue);
  g_red.begin(red);
  Texture& texture = g_textures[g_next];
  g_next = (g_next + 1) % 4;
  texture.data.resize(static_cast<size_t>(outW) * outH * 4);
  static std::vector<float> y1, cb, cr;
  y1.resize(static_cast<size_t>(outW));
  cb.resize(static_cast<size_t>(outW));
  cr.resize(static_cast<size_t>(outW));
  for (int y = 0; y < outH; ++y) {
    g_luma.line(y, y1.data());
    g_blue.line(y, cb.data());
    g_red.line(y, cr.data());
    // GX_TF_RGBA8: 4x4 tiles of 64 bytes, the 16 AR pairs, then the 16 GB pairs.
    u8* row = &texture.data[static_cast<size_t>(y / 4) * outW * 16 + static_cast<size_t>(y % 4) * 8];
    for (int x = 0; x < outW; ++x) {
      const float b = cb[x] - 128.0f, r = cr[x] - 128.0f;
      u8* out = row + x / 4 * 64 + x % 4 * 2;  // the game's own conversion (bigyuvswizzler.cpp's tables)
      out[0] = 255;
      out[1] = channel(y1[x] + 1.402f * r);
      out[32] = channel(y1[x] - 0.7141f * r - 0.3441f * b);
      out[33] = channel(y1[x] + 1.772f * b);
    }
  }
  if (texture.w != outW || texture.h != outH) {
    texture.w = outW, texture.h = outH;
    aurora::gx::set_object_id_sandbox(true);
    GXInitTexObj(&texture.obj, texture.data.data(), static_cast<u16>(outW), static_cast<u16>(outH), GX_TF_RGBA8,
                 GX_CLAMP, GX_CLAMP, GX_FALSE);
    aurora::gx::set_object_id_sandbox(false);
    GXInitTexObjLOD(&texture.obj, GX_LINEAR, GX_LINEAR, 0.0f, 0.0f, 0.0f, GX_FALSE, GX_FALSE, GX_ANISO_1);
  } else {
    GXInitTexObjData(&texture.obj, texture.data.data());  // the same GPU texture, with a new picture
  }
  GXLoadTexObj(&texture.obj, GX_TEXMAP0);
  return TRUE;
}
