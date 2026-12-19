#ifndef PC_DVD_H
#define PC_DVD_H

/* PC-only additions to the disc interface (pc/sdk/dvd). */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Parity runs (pc/main/parity.cpp). `ended` is called on the game thread as each
 * DVDReadAsyncPrio read's callback is about to run. In lockstep, if `ready` is given,
 * a finished read's interrupt waits until ready(n) is TRUE, n counting the reads that
 * have ended since boot: it is asked whenever the game waits, so a read can end at
 * the same point in the game's updates as it did in Dolphin. Either may be NULL. */
void pcDVDSetParityHooks(BOOL (*ready)(u32 read), void (*ended)(void));

/* Posts the interrupts of the held reads that ready() now allows, oldest first. */
void pcDVDReleaseHeld(void);

#ifdef __cplusplus
}
#endif

#endif
