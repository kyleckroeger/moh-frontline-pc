#include "page_prompts.hpp"

#include <algorithm>
#include <cmath>

namespace pc::pages {
namespace {

using keycaps::Image;

uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }

void expand565(uint16_t c, int out[3]) {
  const int r = c >> 11 & 31, g = c >> 5 & 63, b = c & 31;
  out[0] = r << 3 | r >> 2;
  out[1] = g << 2 | g >> 4;
  out[2] = b << 3 | b >> 2;
}

uint8_t* at(Image& image, int x, int y) { return &image.rgba[(static_cast<size_t>(y) * image.width + x) * 4]; }
const uint8_t* at(const Image& image, int x, int y) {
  return &image.rgba[(static_cast<size_t>(y) * image.width + x) * 4];
}

// The journal's buttons, in page pixels: every page has them here (checked against the disc's 52 pages).
struct Button {
  float cx, cy, radius;
  bool (*colour)(const uint8_t* p);
};
bool teal(const uint8_t* p) { return p[1] > 90 && p[2] > 80 && p[0] < 80 && p[1] - p[0] > 60; }
bool red(const uint8_t* p) { return p[0] > 140 && p[1] < 90 && p[2] < 90 && p[0] - p[1] > 80; }
constexpr Button kA{201.5f, 397.5f, 16.0f, teal};
constexpr Button kB{372.5f, 397.5f, 15.5f, red};

bool found(const Image& page, const Button& button) {
  int hits = 0;
  for (int y = static_cast<int>(button.cy - button.radius); y <= static_cast<int>(button.cy + button.radius); ++y) {
    for (int x = static_cast<int>(button.cx - button.radius); x <= static_cast<int>(button.cx + button.radius); ++x) {
      hits += button.colour(at(page, x, y));
    }
  }
  return hits > 400;  // a page has 580 to 680
}

// Paints the button out: each row across it runs from the paper on its left to the paper on its right.
void paintOut(Image& page, const Button& button) {
  const float r = button.radius + 2.5f;
  const int left = static_cast<int>(std::floor(button.cx - r)) - 1;
  const int right = static_cast<int>(std::ceil(button.cx + r)) + 1;
  for (int y = static_cast<int>(button.cy - r); y <= static_cast<int>(button.cy + r); ++y) {
    const uint8_t* l = at(page, left, y);
    const uint8_t* rr = at(page, right, y);
    for (int x = left + 1; x < right; ++x) {
      const float dx = x + 0.5f - button.cx, dy = y + 0.5f - button.cy;
      const float d = std::sqrt(dx * dx + dy * dy);
      if (d > r) {
        continue;
      }
      const float t = static_cast<float>(x - left) / static_cast<float>(right - left);
      const float edge = std::clamp(r - d, 0.0f, 1.0f);  // soft at the rim
      uint8_t* p = at(page, x, y);
      for (int k = 0; k < 4; ++k) {
        const float paper = l[k] + (rr[k] - l[k]) * t;
        p[k] = static_cast<uint8_t>(std::lround(p[k] + (paper - p[k]) * edge));
      }
    }
  }
}

}  // namespace

bool decodeShape(const uint8_t* file, size_t size, Image* out) {
  if (size < 0x40 || file[0] != 'S' || file[1] != 'H' || file[2] != 'P' || file[3] != 'G' || file[0x30] != 0x1e) {
    return false;
  }
  const int width = be16(file + 0x34), height = be16(file + 0x36);
  if (width <= 0 || height <= 0 || width % 8 != 0 || height % 8 != 0 ||
      size < 0x40 + static_cast<size_t>(width) * height / 2) {
    return false;
  }
  out->width = width;
  out->height = height;
  out->rgba.assign(static_cast<size_t>(width) * height * 4, 0);
  const uint8_t* p = file + 0x40;
  for (int ty = 0; ty < height; ty += 8) {
    for (int tx = 0; tx < width; tx += 8) {
      for (int sub = 0; sub < 4; ++sub, p += 8) {
        const int sx = tx + (sub % 2) * 4, sy = ty + (sub / 2) * 4;
        const uint16_t c0 = be16(p), c1 = be16(p + 2);
        int pal[4][4];
        expand565(c0, pal[0]);
        expand565(c1, pal[1]);
        pal[0][3] = pal[1][3] = 255;
        for (int k = 0; k < 3; ++k) {
          if (c0 > c1) {
            pal[2][k] = (2 * pal[0][k] + pal[1][k]) / 3;
            pal[3][k] = (pal[0][k] + 2 * pal[1][k]) / 3;
          } else {
            pal[2][k] = (pal[0][k] + pal[1][k]) / 2;
            pal[3][k] = 0;
          }
        }
        pal[2][3] = 255;
        pal[3][3] = c0 > c1 ? 255 : 0;
        const uint32_t bits = static_cast<uint32_t>(p[4]) << 24 | p[5] << 16 | p[6] << 8 | p[7];
        for (int i = 0; i < 16; ++i) {
          const int v = bits >> (30 - 2 * i) & 3;
          uint8_t* o = at(*out, sx + i % 4, sy + i / 4);
          for (int k = 0; k < 4; ++k) {
            o[k] = static_cast<uint8_t>(pal[v][k]);
          }
        }
      }
    }
  }
  return true;
}

Image upscale2(const Image& in) {
  Image out;
  out.width = in.width * 2;
  out.height = in.height * 2;
  out.rgba.resize(static_cast<size_t>(out.width) * out.height * 4);
  for (int y = 0; y < out.height; ++y) {
    const float fy = std::clamp((y + 0.5f) / 2.0f - 0.5f, 0.0f, static_cast<float>(in.height - 1));
    const int y0 = static_cast<int>(fy), y1 = std::min(y0 + 1, in.height - 1);
    const float ty = fy - y0;
    for (int x = 0; x < out.width; ++x) {
      const float fx = std::clamp((x + 0.5f) / 2.0f - 0.5f, 0.0f, static_cast<float>(in.width - 1));
      const int x0 = static_cast<int>(fx), x1 = std::min(x0 + 1, in.width - 1);
      const float tx = fx - x0;
      uint8_t* o = at(out, x, y);
      for (int k = 0; k < 4; ++k) {
        const float top = at(in, x0, y0)[k] + (at(in, x1, y0)[k] - at(in, x0, y0)[k]) * tx;
        const float bottom = at(in, x0, y1)[k] + (at(in, x1, y1)[k] - at(in, x0, y1)[k]) * tx;
        o[k] = static_cast<uint8_t>(std::lround(top + (bottom - top) * ty));
      }
    }
  }
  return out;
}

bool journalPage(const Image& page, int accept, int back, const InputPicture& picture,
                 const std::function<bool(int)>& wide, Image* out) {
  if (page.width != 640 || page.height != 448 || !found(page, kA) || !found(page, kB)) {
    return false;
  }
  Image work = page;
  paintOut(work, kA);
  paintOut(work, kB);
  *out = upscale2(work);
  for (const auto& [button, input] : {std::pair{kA, accept}, std::pair{kB, back}}) {
    // A key as tall as the button was across; a wider cap for a long name, growing left, away from the words.
    const int height = static_cast<int>(std::lround(button.radius * 4 + 2));
    const int width = wide(input) ? height * 3 / 2 : height;
    const int right = static_cast<int>(std::lround((button.cx + button.radius) * 2 + 1));
    const int x = width == height ? static_cast<int>(std::lround(button.cx * 2 - width / 2.0f)) : right - width;
    const int y = static_cast<int>(std::lround(button.cy * 2 - height / 2.0f));
    keycaps::blit(*out, picture(input, width, height), x, y);
  }
  return true;
}

bool layoutPage(const Image& page, const std::vector<CardRow>& rows, const std::string& heading,
                const std::string& footer, Image* out) {
  if (page.width != 640 || page.height != 448) {
    return false;
  }
  *out = upscale2(page);
  // The card covers the controller and its labels, under the layout's title.
  const int x0 = 58, y0 = 138, x1 = 1228, y1 = 800;  // the labels reach from 96 to 1216, down to 752
  // Its paper: the panel's own tone, from the panel's pixels around the controller (grey, not the controller's blue
  // or the labels' white).
  double sum[3]{};
  int count = 0;
  for (int y = y0; y < y1; y += 2) {
    for (int x = x0; x < x1; x += 2) {
      const uint8_t* p = at(*out, x, y);
      const int hi = std::max({p[0], p[1], p[2]}), lo = std::min({p[0], p[1], p[2]});
      if (hi - lo < 24 && hi > 70 && hi < 200) {
        for (int k = 0; k < 3; ++k) {
          sum[k] += p[k];
        }
        ++count;
      }
    }
  }
  const float paper[3] = {count ? static_cast<float>(sum[0] / count) : 150.0f,
                          count ? static_cast<float>(sum[1] / count) : 146.0f,
                          count ? static_cast<float>(sum[2] / count) : 136.0f};
  const float radius = 18.0f;
  for (int y = y0 - 4; y < y1 + 4; ++y) {
    for (int x = x0 - 4; x < x1 + 4; ++x) {
      // Distance outside the rounded card (negative inside).
      const float qx = std::max({static_cast<float>(x0) + radius - (x + 0.5f), (x + 0.5f) - (x1 - radius), 0.0f});
      const float qy = std::max({static_cast<float>(y0) + radius - (y + 0.5f), (y + 0.5f) - (y1 - radius), 0.0f});
      const float d = std::sqrt(qx * qx + qy * qy) - radius;
      uint8_t* p = at(*out, x, y);
      // An ink line around a sheet of the panel's paper.
      const float inside = std::clamp(0.5f - d, 0.0f, 1.0f);
      const float line = std::clamp(1.0f - std::fabs(d + 3.0f) / 2.5f, 0.0f, 1.0f);
      // The paper's own grain where the panel is bare; none where the controller or its labels were, so they don't
      // show through.
      const float lum = (p[0] + p[1] + p[2]) / 3.0f - (paper[0] + paper[1] + paper[2]) / 3.0f;
      const float grain = std::fabs(lum) < 7.0f ? lum * 0.6f : 0.0f;
      for (int k = 0; k < 3; ++k) {
        float v = p[k] + (paper[k] + grain - p[k]) * inside;
        v += (48.0f - v) * line * 0.75f;
        p[k] = static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 255.0f)));
      }
    }
  }
  const int pad = 28;
  const int headH = 56, footH = 44;
  keycaps::blit(*out, keycaps::drawCaption(heading, x1 - x0 - 2 * pad, headH, 0.5f), x0 + pad, y0 + 14);
  const int top = y0 + 14 + headH + 8, bottom = y1 - footH - 14;
  const int perColumn = static_cast<int>((rows.size() + 1) / 2);
  const int rowH = perColumn > 0 ? (bottom - top) / perColumn : 0;
  const int colW = (x1 - x0 - 3 * pad) / 2;
  for (size_t i = 0; i < rows.size(); ++i) {
    const int col = static_cast<int>(i) / perColumn, row = static_cast<int>(i) % perColumn;
    const int cx = x0 + pad + col * (colW + pad);
    const int cy = top + row * rowH;
    const Image& key = rows[i].picture;
    keycaps::blit(*out, key, cx + (kCardKeyWidth - key.width) / 2, cy + (rowH - key.height) / 2);
    const int labelX = cx + kCardKeyWidth + 18;
    keycaps::blit(*out, keycaps::drawCaption(rows[i].label, colW - (labelX - cx), 36, 0.0f), labelX,
                  cy + (rowH - 36) / 2);
  }
  keycaps::blit(*out, keycaps::drawCaption(footer, x1 - x0 - 2 * pad, footH - 10, 0.5f), x0 + pad, y1 - footH - 6);
  return true;
}

bool cutKey(const Image& picture, float cx, float cy, Image* key, uint8_t label[3], float* face) {
  const auto lum = [&](int x, int y) {
    const uint8_t* p = at(picture, x, y);
    return (p[0] + p[1] + p[2]) / 3;
  };
  // The rim: the bright pixels 10 to 19 pixels out, its bounds giving the centre and radius (twice, from the better
  // centre the second time). The letter lies inside 10.
  float radius = 0.0f;
  for (int pass = 0; pass < 2; ++pass) {
    int x0 = 1 << 20, y0 = 1 << 20, x1 = -1, y1 = -1;
    for (int y = static_cast<int>(cy) - 20; y <= static_cast<int>(cy) + 20; ++y) {
      for (int x = static_cast<int>(cx) - 20; x <= static_cast<int>(cx) + 20; ++x) {
        if (x < 0 || y < 0 || x >= picture.width || y >= picture.height) {
          continue;
        }
        const float d = std::hypot(x + 0.5f - cx, y + 0.5f - cy);
        if (d >= 10.0f && d <= 19.0f && lum(x, y) > 100) {
          x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        }
      }
    }
    if (x1 < 0 || x1 - x0 < 20 || y1 - y0 < 20) {
      return false;
    }
    cx = (x0 + x1 + 1) * 0.5f;
    cy = (y0 + y1 + 1) * 0.5f;
    radius = (x1 - x0 + 1 + y1 - y0 + 1) * 0.25f;
  }
  const float outer = radius + 0.8f;  // the rim's soft outer edge
  const float inner = radius - 3.2f;  // the face, inside the rim
  // The face's colour: its pixels' median; the letter is what differs from it.
  std::vector<int> faceLums;
  for (int y = static_cast<int>(cy - inner); y <= static_cast<int>(cy + inner); ++y) {
    for (int x = static_cast<int>(cx - inner); x <= static_cast<int>(cx + inner); ++x) {
      if (std::hypot(x + 0.5f - cx, y + 0.5f - cy) < inner) {
        faceLums.push_back(lum(x, y));
      }
    }
  }
  if (faceLums.empty()) {
    return false;
  }
  std::nth_element(faceLums.begin(), faceLums.begin() + faceLums.size() / 2, faceLums.end());
  const int median = faceLums[faceLums.size() / 2];
  double faceSum[3]{}, inkSum[3]{};
  int faceCount = 0, inkCount = 0;
  int inkMost = 0;
  for (int y = static_cast<int>(cy - inner); y <= static_cast<int>(cy + inner); ++y) {
    for (int x = static_cast<int>(cx - inner); x <= static_cast<int>(cx + inner); ++x) {
      if (std::hypot(x + 0.5f - cx, y + 0.5f - cy) < inner) {
        inkMost = std::max(inkMost, std::abs(lum(x, y) - median));
      }
    }
  }
  for (int y = static_cast<int>(cy - inner); y <= static_cast<int>(cy + inner); ++y) {
    for (int x = static_cast<int>(cx - inner); x <= static_cast<int>(cx + inner); ++x) {
      if (std::hypot(x + 0.5f - cx, y + 0.5f - cy) >= inner) {
        continue;
      }
      const uint8_t* p = at(picture, x, y);
      const int off = std::abs(lum(x, y) - median);
      if (off < 22) {
        for (int k = 0; k < 3; ++k) faceSum[k] += p[k];
        ++faceCount;
      } else if (off > inkMost * 3 / 4) {  // the letter's solid strokes, not their edges
        for (int k = 0; k < 3; ++k) inkSum[k] += p[k];
        ++inkCount;
      }
    }
  }
  if (faceCount == 0) {
    return false;
  }
  for (int k = 0; k < 3; ++k) {
    label[k] = static_cast<uint8_t>(inkCount ? inkSum[k] / inkCount : (median > 128 ? 24 : 220));
  }
  const int size = static_cast<int>(std::ceil(outer)) * 2 + 2;
  const float left = cx - size * 0.5f, top = cy - size * 0.5f;
  key->width = key->height = size;
  key->rgba.assign(static_cast<size_t>(size) * size * 4, 0);
  for (int j = 0; j < size; ++j) {
    for (int i = 0; i < size; ++i) {
      // The cut is on whole pixels of the picture: the centre's half pixel is kept in the alpha's circle.
      const int x = static_cast<int>(std::floor(left + i + 0.5f)), y = static_cast<int>(std::floor(top + j + 0.5f));
      if (x < 0 || y < 0 || x >= picture.width || y >= picture.height) {
        continue;
      }
      const float d = std::hypot(x + 0.5f - cx, y + 0.5f - cy);
      uint8_t* o = at(*key, i, j);
      const uint8_t* p = at(picture, x, y);
      // The face is laid flat in its own colour, the letter and the picture's compression blocks around it gone,
      // easing into the picture at the rim.
      const float letter = std::clamp(inner - d, 0.0f, 1.0f);
      for (int k = 0; k < 3; ++k) {
        const float flat = static_cast<float>(faceSum[k] / faceCount);
        o[k] = static_cast<uint8_t>(std::lround(p[k] + (flat - p[k]) * letter));
      }
      o[3] = static_cast<uint8_t>(std::lround(std::clamp(outer - d + 0.5f, 0.0f, 1.0f) * 255));
    }
  }
  *face = inner / static_cast<float>(size);
  return true;
}

bool gameKeyArt(const Image& saveMaster, const Image& highlighted, keycaps::GameKeyArt* art) {
  if (saveMaster.width != 640 || saveMaster.height != 448) {
    return false;
  }
  float face = 0.0f;
  if (!cutKey(saveMaster, 480.0f, 275.0f, &art->key, art->label, &art->face)) {  // the I key
    return false;
  }
  if (highlighted.width > 0 &&
      !cutKey(highlighted, highlighted.width * 0.5f, highlighted.height * 0.5f, &art->lit, art->litLabel, &face)) {
    art->lit = {};
  }
  return true;
}

}  // namespace pc::pages
