#ifndef PC_DRAW_TAG_H
#define PC_DRAW_TAG_H

/* PC-only, with --smooth-motion: which object each draw is, so that frames
 * between game updates can move objects as well as the camera.
 *
 * Aurora sees only GX: matrices, arrays and vertices. The game knows which
 * scene node is drawing, but its GX calls come later, from each render bin's
 * Link, long after the node's Draw queued them (renderlist.cpp). So:
 * - the scene loop says which node is drawing (pcDrawNode);
 * - the bins' Render, which copy a node's matrix into the render list, note the
 *   packet they write: node, bin and how many times that node has used that
 *   bin this frame (pcDrawRecord);
 * - the bins' Link look the packet up and tag the draws that follow with it
 *   (pcDrawLink, AuroraSetDrawTag), and untag when they're done.
 * Draws without an object of their own (the world, decals) are tagged with
 * their kind only (pcDrawKind), to count them apart.
 *
 * Everything is kept in a table on the host (pc/main/draw_tags.cpp): nothing
 * here writes game memory, and with the option off every hook is one test of
 * pcDrawTagsOn. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What a tag's draws are, kept in its top byte. */
enum {
  PC_DRAW_UNTAGGED = 0,
  PC_DRAW_STATIC = 1,    /* static meshes: props, doors, vehicles' parts (CMSHMatBin) */
  PC_DRAW_SKINNED = 2,   /* skinned meshes: soldiers, the weapon in hand (CPartBin) */
  PC_DRAW_SKY = 3,       /* CSkyBoxRenderBin */
  PC_DRAW_PARTICLES = 4, /* CPropertyParticleSystem */
  PC_DRAW_TRACER = 5,    /* CProjectileBulletRenderBin */
  PC_DRAW_WORLD = 6,     /* compartments (CCPTMatBin): kind only */
  PC_DRAW_DECAL = 7,     /* bullet decals (CBulletDecalTextureBin): kind only */
  PC_DRAW_KINDS = 8
};

extern BOOL pcDrawTagsOn;

/* The mounted gun the player holds, or null. It turns with his view, so like the weapon in hand it is drawn locked to
 * the view (AuroraSetViewLockedInWorld); blended in the world, it shook against the view in frames between updates.
 * Around the Draws of the gun and its flash, pcDrawingHeldGun marks the packets they write. */
extern const void* pcHeldGun;
extern BOOL pcDrawingHeldGun;

void pcDrawBeginImpl(void);
void pcDrawNodeImpl(const void* node);
void pcDrawRecordImpl(const void* packet, u32 kind, u32 meshAddress, u32 part);
void pcDrawSkinImpl(const void* object, const void* matrices);
void pcDrawSkinCacheImpl(const void* object, const void* matrices);
void pcDrawLinkImpl(const void* packet);
void pcDrawObjectImpl(const void* object, u32 kind, u32 meshAddress);
void pcDrawKindImpl(u32 kind);

/* The scene starts drawing a frame: forget the last frame's packets. */
static inline void pcDrawBegin(void) { if (pcDrawTagsOn) pcDrawBeginImpl(); }
/* The scene node whose Draw runs next, or null once the scene loop is done. */
static inline void pcDrawNode(const void* node) { if (pcDrawTagsOn) pcDrawNodeImpl(node); }
/* A bin's Render writes a packet at `packet` for the current node. meshAddress
 * and part tell apart what is drawn: a reused pool address drawing another mesh
 * gets another tag. meshAddress is a pointer's pc::stableAddr32. */
static inline void pcDrawRecord(const void* packet, u32 kind, u32 meshAddress, u32 part) {
  if (pcDrawTagsOn) pcDrawRecordImpl(packet, kind, meshAddress, part);
}
/* A skinned object's packet reads its bones from `matrices` (a matrix cache
 * entry) when linked: counted, to see whether two objects share one. */
static inline void pcDrawSkin(const void* object, const void* matrices) {
  if (pcDrawTagsOn) pcDrawSkinImpl(object, matrices);
}
/* A skinned object takes its entry in the 16-entry matrix cache
 * (CAnimSkinned::Draw): counted, to see whether more than 16 in a frame take
 * entries from objects drawn earlier in it, whose packets then read the wrong
 * bones when linked. */
static inline void pcDrawSkinCache(const void* object, const void* matrices) {
  if (pcDrawTagsOn) pcDrawSkinCacheImpl(object, matrices);
}
/* A bin's Link draws the packet at `packet`: tag what follows with it. */
static inline void pcDrawLink(const void* packet) { if (pcDrawTagsOn) pcDrawLinkImpl(packet); }
/* A bin that is its own object (a particle system) draws: tag what follows with it. */
static inline void pcDrawObject(const void* object, u32 kind, u32 meshAddress) {
  if (pcDrawTagsOn) pcDrawObjectImpl(object, kind, meshAddress);
}
/* Draws without an object of their own: tag what follows with their kind only. */
static inline void pcDrawKind(u32 kind) { if (pcDrawTagsOn) pcDrawKindImpl(kind); }
/* Done: what follows is untagged. */
static inline void pcDrawUntag(void) { if (pcDrawTagsOn) pcDrawKindImpl(PC_DRAW_UNTAGGED); }

/* Vertices that move between updates (pc/main/vertex_blend.cpp): particles hand over where each of their corners was
 * at the update before, worked out alike, after each generation's draw. All of it writes only the host's tables. */
extern BOOL pcVertexFromOn;
/* The particle manager's step this update (CParticleSystemManager::BeginUpdate), in its ticks. */
void pcParticleUpdate(float dt);
/* The step back to the update before for a draw at `now`: 0 when there is none (paused). */
float pcParticleStep(float now);
/* A particle's four corners at the update before, 12 floats, in the order the draw gives them. */
void pcVertexFromQuad(const float* corners);
/* The draw just made had `count` vertices: hand the corners given since the last flush to it, keyed by `key`. */
void pcVertexFromFlush(u32 count, u32 key);
/* --block-log: a light the world is lit by this frame, its place in the world and colour, to measure how lights
 * change from one update to the next. */
void pcLightSeenImpl(const void* light, const float* position, const float* color);
static inline void pcLightSeen(const void* light, const float* position, const float* color) {
  if (pcVertexFromOn) pcLightSeenImpl(light, position, color);
}
/* A float's bits, for tags. */
static inline u32 pcFloatBits(float f) {
  union {
    float f;
    u32 u;
  } v;
  v.f = f;
  return v.u;
}

#ifdef __cplusplus
}
#endif

#endif
