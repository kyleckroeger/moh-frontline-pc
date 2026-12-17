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

#ifdef __cplusplus
}
#endif

#endif
