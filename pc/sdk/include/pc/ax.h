#ifndef PC_AX_H
#define PC_AX_H

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Where AX's sound goes. Both are called from any host thread. */
typedef struct pcAXOutput {
  /* Samples written but not played yet, or -1 if nothing is playing them (no
   * sound device). AX keeps a little queued, so the device's clock paces it;
   * without one it runs every 5 ms. */
  int (*queued)(void);
  /* Takes 32 kHz stereo, left first. */
  void (*write)(const s16* samples, u32 count);
} pcAXOutput;

/* The sound driver's thread has finished what the last aux A callback woke it
 * for. Call it with interrupts disabled, just before sleeping again: a late
 * frame may already be due, and its callback must find the thread asleep. */
void pcAXMixDone(void);

/* Set before AXInit. NULL: no sound. */
void pcAXSetOutput(const pcAXOutput* output);

/* How many samples AX keeps queued on the device, at least 160 (one frame).
 * From any host thread, at any time. */
void pcAXSetQueueTarget(int samples);

/* For --audio-stats: AX frames mixed, voices started (AXSetVoiceState 1), the
 * time from each start to the frame that first mixed it, and how long the frames
 * waited for game code to take their interrupt, since the last call.
 * Call it from the output's write. */
typedef struct pcAXStats {
  u32 frames;
  u32 starts;
  double startToMixMs;     /* summed over the starts */
  double maxStartToMixMs;
  double postToRunMs;      /* from posting each frame to its interrupt running, summed */
  double maxPostToRunMs;
  u32 waitsOver10Ms;       /* frames that waited longer than 10 ms */
} pcAXStats;
void pcAXTakeStats(pcAXStats* stats);

/* Lockstep, for parity runs: AX's next frame comes a frame after lastFrame (game time), as it did in Dolphin, and
 * the frames after it a frame apart. */
void pcAXLockstepAlign(s64 lastFrame);

/* For the parity trace's timing (--trace-timing): the frames mixed so far and the game time of the last. */
void pcAXFrameStamp(u32* count, s64* at);

#ifdef __cplusplus
}
#endif

#endif
