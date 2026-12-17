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

#ifdef __cplusplus
}
#endif

#endif
