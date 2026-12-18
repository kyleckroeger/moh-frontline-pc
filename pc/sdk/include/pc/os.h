#ifndef PC_OS_H
#define PC_OS_H

/* PC-only additions to the Dolphin OS threading layer (pc/sdk/os).
 *
 * The GameCube runs one CPU. Game threads take turns, and interrupt handlers
 * (DVD completion, retrace, alarms, audio DMA) never run alongside game code.
 * On PC every game thread is a host thread, but only one of them runs game
 * code at a time, and host events reach the game as interrupts through
 * pcOSPostInterrupt. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Run fn(arg) as a GameCube interrupt handler. Safe to call from any host
 * thread, including ones that never run game code (Aurora's DVD worker, an
 * audio callback, a timer).
 *
 * The handler runs with interrupts disabled, never at the same time as game
 * code, and only once interrupts are enabled: immediately if every game thread
 * is waiting, otherwise at the running thread's next safe point. A thread it
 * wakes runs after it, as it would after an interrupt on the GameCube. */
void pcOSPostInterrupt(void (*fn)(void* arg), void* arg);

/* Run any interrupts that are due, if the calling game thread has interrupts
 * enabled. Every OS call ends with one; PC SDK code that game code polls
 * (status queries, retrace counters) calls it too, because a GameCube loop
 * spinning on a flag an interrupt sets would otherwise never see it change. */
void pcOSSafePoint(void);

/* Wait for the next interrupt, as a GameCube thread spinning on a flag that
 * an interrupt handler sets. The caller keeps the CPU, so no other thread runs
 * meanwhile; it returns once at least one handler has run. Port hooks put it
 * in the body of such loops (CScreen::Wait spins on g_bSwap until the retrace
 * callback clears it), which would otherwise never see the handler. If the
 * caller has interrupts disabled, nothing can arrive: that is a game bug on
 * the GameCube too, and it aborts here. */
void pcOSWaitForInterrupt(void);

/* For the body of a loop that polls for something an interrupt or another
 * thread brings (a file read, the timer): sleeps until the next interrupt, 5 ms
 * at most, instead of spinning. Returns at once if there is something else to
 * run or nothing could arrive. */
void pcOSIdle(void);

/* Host work, such as reading Windows input, that the calling host thread does
 * about once a millisecond while its game thread waits in pcOSWaitForInterrupt
 * or pcOSIdle. It runs without the OS lock and must not touch game state. */
void pcOSSetHostIdle(void (*idle)(void));

#ifdef __cplusplus
}
#endif

#endif
