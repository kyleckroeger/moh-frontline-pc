// The picture's shape (aspect = original | fill), and where 2D goes when it fills the window (pc/widescreen.h).
#include "widescreen.hpp"

#include <dolphin/gx.h>
#include <dolphin/gx/GXAurora.h>
#include <pc/widescreen.h>

#include <unordered_map>

namespace {

// Render-list entries queued with an anchor other than the centre, by their tag's address, for this frame.
std::unordered_map<const void*, s32> g_tags;
s32 g_sent = PC_WIDE_CENTER;  // the anchor Aurora was last sent
bool g_hudEdges = true;
bool g_fill = false;  // aspect = fill

void send(s32 anchor) {
  const s32 aurora = anchor == PC_WIDE_PILLAR ? PC_WIDE_CENTER : anchor;
  if (aurora != g_sent) {
    g_sent = aurora;
    AuroraSetWideAnchor(static_cast<AuroraWideAnchor>(aurora));
  }
}

}  // namespace

namespace pc {

void setAspect(bool fill) {
  g_fill = fill;
  AuroraSetViewportPolicy(fill ? AURORA_VIEWPORT_STRETCH : AURORA_VIEWPORT_FIT);
  AuroraSetWidescreen(fill);
}

void setHudEdges(bool edges) { g_hudEdges = edges; }

std::unordered_map<const void*, int> wideTags() {
  return {g_tags.begin(), g_tags.end()};
}

void setWideTags(const std::unordered_map<const void*, int>& tags) {
  g_tags.clear();
  g_tags.insert(tags.begin(), tags.end());
}

}  // namespace pc

extern "C" {

s32 pcWideQueued = PC_WIDE_CENTER;

}  // extern "C"

namespace pc {

void rebootWidescreen() {
  g_tags.clear();
  pcWideQueued = PC_WIDE_CENTER;
  // Aurora's anchor goes back to the centre a new process starts with; g_sent keeps saying what Aurora has.
  send(PC_WIDE_CENTER);
}

}  // namespace pc

extern "C" {

// Sent whether the picture fills the window or not: the command goes through Aurora's GX FIFO, in host memory, and
// Aurora ignores it when widescreen is off.
void pcWideAnchor(s32 anchor) { send(anchor); }

s32 pcWideQueueAnchor(s32 anchor) {
  const s32 before = pcWideQueued;
  pcWideQueued = anchor;
  return before;
}

s32 pcWideHud(s32 edge) { return g_hudEdges ? edge : PC_WIDE_CENTER; }

void pcWideNoteTagImpl(const void* tag) { g_tags[tag] = pcWideQueued; }

s32 pcWideTagAnchor(const void* tag) {
  s32 anchor = PC_WIDE_CENTER;
  if (!g_tags.empty()) {
    if (const auto it = g_tags.find(tag); it != g_tags.end()) {
      anchor = it->second;
    }
  }
  send(anchor);
  return anchor;
}

void pcWideLinkEnd(void) { send(PC_WIDE_CENTER); }

// CSprite::Link's state (sprite.cpp) is a texture modulated by the vertex colour, blended by its alpha, with direct
// s16 positions, RGBA8 colours and f32 texture coordinates. For the fill the stage gives black and blending is off;
// then both are put back as the Link set them.
void pcWidePillarFill(f32 left, f32 top, f32 right, f32 bottom) {
  constexpr s16 kFar = 8192;  // well past any screen's edge in the game's 640x448
  GXSetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO);
  GXSetTevAlphaIn(GX_TEVSTAGE0, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO);
  GXSetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_NOOP);
  const s16 l = static_cast<s16>(left);
  const s16 t = static_cast<s16>(top);
  const s16 r = static_cast<s16>(right);
  const s16 b = static_cast<s16>(bottom);
  const s16 rects[4][4] = {
      {-kFar, -kFar, l, kFar},  // left of it, top to bottom
      {r, -kFar, kFar, kFar},   // right of it
      {l, -kFar, r, t},         // above
      {l, b, r, kFar},          // below
  };
  GXBegin(GX_QUADS, GX_VTXFMT0, 16);
  for (const auto& q : rects) {
    const s16 xs[4] = {q[0], q[2], q[2], q[0]};
    const s16 ys[4] = {q[1], q[1], q[3], q[3]};
    for (int i = 0; i < 4; ++i) {
      GXPosition3s16(xs[i], ys[i], 0);
      GXColor4u8(0, 0, 0, 255);
      GXTexCoord2f32(0.f, 0.f);
    }
  }
  GXEnd();
  GXSetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_TEXC, GX_CC_RASC, GX_CC_ZERO);
  GXSetTevAlphaIn(GX_TEVSTAGE0, GX_CA_ZERO, GX_CA_TEXA, GX_CA_RASA, GX_CA_ZERO);
  GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_NOOP);
}

void pcWideClearColor(u8 rgb[3], const u8 fog[3]) {
  const bool magenta = rgb[0] >= 0xE0 && rgb[1] <= 0x20 && rgb[2] >= 0xE0;
  if (g_fill && magenta) {
    rgb[0] = fog[0];
    rgb[1] = fog[1];
    rgb[2] = fog[2];
  }
}

void pcWideListKicked(void) { g_tags.clear(); }

}  // extern "C"
