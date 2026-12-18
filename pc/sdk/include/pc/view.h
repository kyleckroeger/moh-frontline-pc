#ifndef PC_VIEW_H
#define PC_VIEW_H

/* PC-only: turning the view between game updates.
 *
 * The game updates 59.94 times a second. To present more often, pc/main
 * redraws the last frame with the view turned by the stick and mouse input
 * that has arrived since (pc/main/smooth_view.cpp). The game's own turning is left
 * alone: the next update turns by exactly what it always would, and the
 * redrawn frames only show it sooner.
 *
 * CPlayerObject::BeginUpdate (a PC patch) reports how this update turned. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* An analog input as the game's input manager reads it (input.cpp). */
typedef struct PCLookKey {
  u8 input;    /* the pad's analog byte (CDeviceManager's state), 0-9 */
  u8 deadZone;
  u16 flags;   /* 1 analog, 4 signed, 8 cubic response */
} PCLookKey;

typedef struct PCLook {
  BOOL active;      /* the stick turned the player's own view this update */
  s32 port;         /* controller */
  f32 yawScale;     /* radians per update for each unit of the yaw key's value */
  f32 pitchScale;   /* the same for pitch, inverted look included */
  f32 pitch;        /* the player's pitch after the update */
  f32 yaw;          /* and yaw */
  f32 mouseYawScale;   /* what the mouse's yaw (pcTakeMouseLook) is multiplied by: 0 if it doesn't turn the view */
  f32 mousePitchScale; /* the same for pitch, inverted look included */
  PCLookKey yawKey;
  PCLookKey pitchKey;
} PCLook;

/* Called by the game once per update, from the player's update. */
void pcReportLook(const PCLook* look);

/* Called by the player's update once per update: the mouse motion that has
 * arrived since the last call, in radians (yaw grows turning left, pitch grows
 * looking down), for the update to scale and add to its yaw and pitch. Zero
 * for every port but the first. PC-only: the GameCube had no mouse. */
void pcTakeMouseLook(s32 port, f32* yaw, f32* pitch);

/* Called by the game as it draws the scene: the world-to-eye matrix GX gets. */
void pcReportView(const f32 view[3][4]);

/* The input manager's settings for a key: false if no analog input drives it. */
BOOL pcInputLookKey(u32 player, u32 key, PCLookKey* out);

#ifdef __cplusplus
}
#endif

#endif
