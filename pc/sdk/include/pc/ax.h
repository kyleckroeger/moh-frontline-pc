#ifndef PC_AX_H
#define PC_AX_H

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Where AX's sound goes. Both are called from any host thread. */
typedef struct pcAXOutput {
  /* How long, in samples, until the device runs out of what it was given (for a
   * queue, the samples written but not played yet), or -1 if nothing is playing
   * them (no sound device). AX mixes when this drops below its target, so the
   * device's clock paces it; without one it runs every 5 ms. */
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

/* AX's target for the output's queued(): it mixes a frame when that drops
 * below it. At least 1. From any host thread, at any time. */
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

/* From the output's write: when the earliest voice this frame is the first to
 * mix was started (steady_clock nanoseconds), or 0 if it mixes none for the
 * first time. For measuring. */
long long pcAXFrameFirstStart(void);

/* Frames mixed so far, from any thread. */
u32 pcAXFramesMixed(void);

/* Whether the game starts its voices after an even (0) or odd (1) number of
 * frames mixed, lately, or -1 if neither stands out. Frontline's sound driver
 * starts them from its 100 Hz server, after every other frame: an output that
 * asks for frames two at a time does best to make that frame the first of the
 * two, so a new voice is mixed straight after, in the second. From any thread. */
int pcAXStartPhase(void);

/* Lockstep, for parity runs: AX's next frame comes a frame after lastFrame (game time), as it did in Dolphin, and
 * the frames after it a frame apart. */
void pcAXLockstepAlign(s64 lastFrame);

/* For the parity trace's timing (--trace-timing): the frames mixed so far and the game time of the last. */
void pcAXFrameStamp(u32* count, s64* at);

#ifdef __cplusplus
}
#endif

#endif
