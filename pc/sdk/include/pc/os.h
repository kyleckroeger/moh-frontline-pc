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
#include <dolphin/os/OSTime.h>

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
/* Called on the game thread as it starts waiting in pcOSWaitForInterrupt, before it takes the OS lock: an interrupt
 * it posts (pcOSPostInterrupt) ends the wait at once. For the VI's hurried retraces (pc/vi.h). */
void pcOSSetWaitHook(void (*hook)(void));

/* For the body of a loop that polls for something an interrupt or another
 * thread brings (a file read, the timer): sleeps until the next interrupt, 5 ms
 * at most, instead of spinning. Returns at once if there is something else to
 * run or nothing could arrive. */
void pcOSIdle(void);

/* Host work, such as reading Windows input, that the calling host thread does
 * about once a millisecond while its game thread waits in pcOSWaitForInterrupt
 * or pcOSIdle. It runs without the OS lock and must not touch game state. */
void pcOSSetHostIdle(void (*idle)(void));

/* A throw-away pass of game code (the wide pass, pc/main/wide_pass.cpp),
 * whose writes to game memory the caller rolls back: from pcOSSandboxBegin
 * to pcOSSandboxEnd, on the calling game thread, no interrupt is delivered and
 * no other thread runs, lockstep's count of calls without a wait stands
 * still, interrupts it posts are dropped at the end, and the interrupt-enable
 * flag is put back. OS calls it makes that would change the OS's own state
 * (threads, queues, mutexes, alarms) can't be rolled back: they're counted,
 * and pcOSSandboxEnd returns how many, naming each kind once on stderr. */
void pcOSSandboxBegin(void);
int pcOSSandboxEnd(void);
/* For PC SDK code outside the OS (DVD, ARQ): in the sandbox, report `what` as
 * a call that can't be rolled back. */
void pcOSSandboxViolation(const char* what);

/* Lockstep: for reproducible test runs, game time stands still while game code
 * runs and moves only when every game thread waits. Then it jumps to the next
 * moment a clock is due (the retrace, the sound frame, an alarm), and that
 * clock's interrupt is posted. The same inputs then give the same game, run
 * after run, as fast as the host can go. Call before any game code runs. */
void pcOSSetLockstep(void);
BOOL pcOSIsLockstep(void);

/* A clock for lockstep, instead of a host timer thread. due() answers the game
 * time (OSGetTime ticks) when it next fires, or -1 for not now; fire() posts
 * its interrupt for that time. Both are called on the lockstep thread with no
 * OS lock held, only while every game thread waits. */
void pcOSAddLockstepClock(OSTime (*due)(void), void (*fire)(void));

/* Lockstep reports a game thread that runs for 5 s of real time without
 * waiting, since game time can't move until it does. The hook is then given
 * that thread's host thread id, to print where it is. */
void pcOSSetStallHook(void (*hook)(unsigned long hostThreadId));

/* No more stall reports: the game thread has left the game for good (a test
 * run's first process waiting for the next one, pc/main/restart.cpp). */
void pcOSStopStallReports(void);

/* What OSResetSystem does: the GameCube goes back to boot (the reset button,
 * B+X+START, the memory card screen's "manage the card" choice), so the host
 * starts the game again from nothing. Without a hook, the process exits. The
 * hook must not return. */
void pcOSSetResetHook(void (*reset)(void));

/* Names the calling host thread, for debuggers and --profile. */
void pcNameHostThread(const char* name);

#ifdef __cplusplus
}
#endif

#endif
