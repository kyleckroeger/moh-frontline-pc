#ifndef PC_VIEW_H
#define PC_VIEW_H

/* PC-only: turning, and with --smooth-motion moving, the view between game
 * updates.
 *
 * The game updates 59.94 times a second. To present more often, pc/main
 * redraws the last frame with the view turned by the stick and mouse input
 * that has arrived since (pc/main/smooth_view.cpp). The game's own turning is left
 * alone: the next update turns by exactly what it always would, and the
 * redrawn frames only show it sooner. With --smooth-motion, redrawn frames
 * also show the camera's position partway between the last two updates.
 *
 * CPlayerObject::BeginUpdate (a PC patch) reports how this update turned.
 * Everything here only reports to the host: none of it changes the game. */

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

/* Called by the game as it draws the scene: the world-to-eye matrix GX gets,
 * and the camera it is drawn from (CScene's m_camera), to notice a switch. */
void pcReportView(const f32 view[3][4], const void* camera);

/* Called with pcReportView: whether something carries the player's camera, so
 * that it moves with it. Then --smooth-motion moves the camera's position
 * between updates as it does the objects, and what carries it stays still in
 * the view. 0 if the frame isn't drawn from the player's camera. */
#define PC_CARRIED_ATTACHED 1u /* attached to a prop (CAttachableObject::AttachObject): the landing craft, vehicles */
#define PC_CARRIED_MOUNTED 2u  /* on a mounted gun that is part of a hierarchy (CHierObject), which can move */
void pcReportCarried(u32 how);

/* The view jumped this update, so it isn't blended from the last one. */
#define PC_VIEW_CUT_RESPAWN 1u /* CPlayerObject::Respawn */
#define PC_VIEW_CUT_PLACE 2u   /* the player placed at a start: objcreate.cpp, propdat.cpp */
#define PC_VIEW_CUT_MOUNT 4u   /* a mounted gun taken or left: CPlayerObject::SetUsingMountedMachineGun */
#define PC_VIEW_CUT_RESTART 8u /* Gameloop_Restart */
void pcReportViewCut(u32 reason);

/* Called once per update, before it runs: how many 59.94 Hz steps it takes
 * (g_frameDel, Moh2.cpp's WaitScreen). */
void pcReportUpdateStep(f32 step);

/* The input manager's settings for a key: false if no analog input drives it. */
BOOL pcInputLookKey(u32 player, u32 key, PCLookKey* out);

#ifdef __cplusplus
}
#endif

#endif
