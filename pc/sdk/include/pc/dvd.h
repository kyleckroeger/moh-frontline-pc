#ifndef PC_DVD_H
#define PC_DVD_H

/* PC-only additions to the disc interface (pc/sdk/dvd). */

#include <dolphin/types.h>
#include <dolphin/os/OSTime.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Parity runs (pc/main/parity.cpp). `ended` is called on the game thread as each
 * DVDReadAsyncPrio read's callback is about to run. In lockstep, if `due` is given,
 * a finished read's interrupt waits until the game time due(n) answers, n counting the
 * reads that have ended since boot (0: at once; -1: not yet, ask again): it is asked
 * whenever the game waits, so a read can end at the same point in the game's updates
 * as it did in Dolphin. Either may be NULL. */
void pcDVDSetParityHooks(OSTime (*due)(u32 read), void (*ended)(void));

/* For the parity trace's R lines: called as the game issues each DVDReadAsyncPrio read, with
 * where it starts on the disc and its length. NULL: none. */
void pcDVDSetIssueHook(void (*issued)(u32 offset, u32 length));

/* Called when a read fails or brings less than the file has there (the disc image is cut short or damaged): where
 * it was in the file, its length and Aurora's result. On Aurora's disc thread; the game's callback runs after it
 * returns. NULL: none. */
void pcDVDSetReadFailedHook(void (*failed)(u32 offset, s32 length, s32 result));

/* For tests (--check-disc-reads): each read's bytes are kept as Aurora brought them, and when its interrupt runs,
 * before the game's callback, game memory must still hold them: nothing may change a read's bytes before the game
 * has seen it end. A read whose bytes changed is logged, and counted (pcDVDChangedReads). */
void pcDVDSetCheckReads(BOOL on);
u32 pcDVDChangedReads(void);

/* Posts the interrupts of the held reads whose time has come, oldest first. */
void pcDVDReleaseHeld(void);

#ifdef __cplusplus
}
#endif

#endif
