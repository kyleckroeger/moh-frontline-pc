#ifndef PC_VI_H
#define PC_VI_H

/* PC-only additions to the video interface (pc/sdk/vi). */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Called on the game thread when the game hands VI a finished frame
 * (VISetNextFrameBuffer) or turns the picture black or back (VISetBlack).
 * pc/main presents from here: the game has just copied the frame
 * out with GXCopyDisp and waited for GXDrawDone. */
typedef void (*PCVIFrameHook)(void* frameBuffer, BOOL black);
PCVIFrameHook pcVISetFrameHook(PCVIFrameHook hook);

/* The loading screen's progress frames: the next frame the game hands VI is followed at once by a retrace, instead
 * of at the next of the retrace clock's, so a load that is done waits for no retrace. On the GameCube each progress
 * step waited for the disc and a retrace was never far; here a step takes a fraction of a millisecond, and a load
 * would take as many retraces as it has steps (about 100: 1.7 s). Real-time play only: in lockstep every wait
 * already ends at the next retrace at once, so this changes nothing there. */
void pcVIHurryNextRetrace(void);
/* --loading-waits, for comparison: progress frames wait for the retrace clock as before. */
void pcVIAllowHurry(BOOL allow);
/* Whether the last frame handed to VI was one of those (for presenting). */
BOOL pcVIFrameHurried(void);

/* For the parity trace's timing (--trace-timing): the retraces so far and the game time of the last. */
void pcVIRetraceStamp(u32* count, s64* at);

#ifdef __cplusplus
}
#endif

#endif
