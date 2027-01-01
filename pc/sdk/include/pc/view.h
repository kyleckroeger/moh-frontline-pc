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
  f32 turnYaw;      /* how far the stick and the mouse turned the view this update, its limits kept: the rest of its */
  f32 turnPitch;    /* turn (recoil, a shake, a script, a vehicle) is shown evenly over the frames between updates */
  BOOL mounted;     /* on a mounted gun: yaw and pitch are the gun's, and it turns no further than these from them */
  f32 yawRoom;      /* to either side of straight ahead, yaw 0 */
  f32 pitchRoom;
  f32 axis[3];      /* what the gun turns about, in the world: it tilts with what it stands on */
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

/* Called by the player's update while aiming, for the mouse only: what the
 * mouse's turn is multiplied by, in place of gameScale, the game's own
 * slow-down for the stick (the scope's by its zoom, the sights' m_zoomTurnScale,
 * doubled in super aim). The port's aim and scope sensitivity settings, as
 * multiples of the turn when not aiming; with the original scaling, gameScale.
 * PC-only: the GameCube had no mouse. */
#define PC_AIM_SIGHTS 0 /* aiming, not through a sniper scope */
#define PC_AIM_SCOPE 1  /* looking through a sniper scope (zoom type 3) */
f32 pcAimMouseScale(s32 kind, f32 gameScale);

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

/* Called by the scene's draw just after pcReportView and pcReportCarried, with
 * --smooth-motion: on foot, frames between updates move the camera's position
 * towards where the next update will put it (nextEye), and the host asks here for
 * lines to test against the level (CAIFilterGlobal::
 * GetCollisionDistLineToEnvironment: the world and static objects), so that the
 * prediction never shows the eye in or past a wall. The game fills in each
 * line's distance to its first hit (-1 for none) and hands them back. The tests
 * only read the level. nextEye: where the next update's camera will be, if the
 * frame is drawn from the player's own camera (the game sets the camera from
 * the player before it moves him, so the camera follows him an update late:
 * this is his camera matrix and place as this update left them); else null. */
#define PC_CAMERA_PROBES 2
typedef struct PCCameraProbe {
  f32 from[3];
  f32 to[3];
  f32 distance;
} PCCameraProbe;
int pcCameraProbes(PCCameraProbe* probes, const f32* nextEye);
void pcCameraProbesDone(const PCCameraProbe* probes, int count);

/* Called with pcReportView when the frame is drawn from the player's camera: the
 * direction the next update's camera will look in, the player's as this update
 * left him. The frame's own view is an update behind it (the game sets the
 * camera before it turns the player), so redrawn frames start from this one. */
void pcReportNextView(const f32 forward[3]);

/* Called with pcReportView: half the view's width as an angle, in radians, that the frame is drawn with and that the
 * next update's will have (the player aiming zooms it in steps, which frames between updates smooth out), and what the
 * weapon in hand's own view multiplies them by, 0 without one. */
void pcReportZoom(f32 drawn, f32 next, f32 weapon);

/* The wide pass's culling: how much further, in radians to each side and up and
 * down, frames between updates may turn than the view being drawn. 0 if there
 * are none. */
void pcTurnMargin(f32* yaw, f32* pitch);

/* Called as the player's weapon takes its direction from the camera: turns
 * `direction` to where the view on screen looks now. The camera lacks the motion
 * that has arrived since the last update, which redrawn frames have shown, and a
 * shot must go where the player sees the crosshair. Nothing changes without
 * redrawn frames (60 a second, lockstep, headless). */
void pcShownAim(s32 port, f32 direction[3]);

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
