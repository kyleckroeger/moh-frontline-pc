#ifndef PC_WIDESCREEN_H
#define PC_WIDESCREEN_H

/* PC-only: the picture's shape (aspect = fill, pc/main/widescreen.cpp).
 *
 * The game draws for 640x448. With aspect = fill, Aurora gives the picture the
 * window's shape and rescales every projection on its way to the GPU, so 3D sees
 * more to the sides at the same vertical field of view and 2D keeps the game's
 * shape in the middle (AuroraSetWidescreen). The game itself is not told: its
 * camera, projection and culling in game memory stay the GameCube's.
 *
 * Nothing here writes game memory, and the game runs the same code with either
 * shape: the calls below only tell Aurora (through the host's GX FIFO) or the
 * host's own tables where 2D goes. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* How 2D is placed on a wider screen. The first four are AuroraWideAnchor's. */
#define PC_WIDE_CENTER 0  /* the game's layout, centred */
#define PC_WIDE_STRETCH 1 /* the whole screen: full-screen fills */
#define PC_WIDE_LEFT 2    /* the game's layout against the left edge */
#define PC_WIDE_RIGHT 3   /* against the right edge */
#define PC_WIDE_PILLAR 4  /* centred, with black filling the screen around it (CSprite only): the loading
                             picture, the sniper scope's mask */

/* The 2D drawn next, at once (not through the render list): the fader. */
void pcWideAnchor(s32 anchor);

/* Render-list entries queued from now on are placed with `anchor` when their
 * bin draws them (pcWideTagAnchor). Returns the anchor before, to put back. */
s32 pcWideQueueAnchor(s32 anchor);

/* The HUD's place on a wider screen: `edge` (PC_WIDE_LEFT or PC_WIDE_RIGHT)
 * with hud = edges, the default, else PC_WIDE_CENTER as on the GameCube. */
s32 pcWideHud(s32 edge);

/* The render list notes each entry it keeps (CRenderList::Render). */
extern s32 pcWideQueued;
void pcWideNoteTagImpl(const void* tag);
static inline void pcWideNoteTag(const void* tag) {
  if (pcWideQueued != PC_WIDE_CENTER)
    pcWideNoteTagImpl(tag);
}

/* A 2D bin's Link, before drawing an entry: places what follows as the entry
 * was queued, and returns how. pcWideLinkEnd after the bin's last entry puts
 * the default back. */
s32 pcWideTagAnchor(const void* tag);
void pcWideLinkEnd(void);

/* CSprite::Link, after its entries: black around the PC_WIDE_PILLAR entries'
 * bounds (in the game's 640x448), with the sprite's own state put back. */
void pcWidePillarFill(f32 left, f32 top, f32 right, f32 bottom);

/* The render list has been drawn and is reused: the notes are for the next frame. */
void pcWideListKicked(void);

#ifdef __cplusplus
}
#endif

#endif
