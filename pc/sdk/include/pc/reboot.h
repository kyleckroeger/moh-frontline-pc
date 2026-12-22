#ifndef PC_REBOOT_H
#define PC_REBOOT_H

/* The in-place restart (pc/main/inplace_restart.cpp): at a level's end the game's program starts again in the same
 * process, as it would in a new one. Each part of the PC SDK goes back to how a new process has it when the game's
 * main() starts. Called on the main thread, outside game code, with every other game thread waiting; pcOSReboot
 * first. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The scheduler: the game's other threads are abandoned (their host threads end as they wake), its queues, mutexes,
 * alarms and pending interrupts are dropped, the calling thread is again the only one, running at priority 16 with
 * interrupts on. Lockstep: game time goes back to its start and the clocks are forgotten, each registered again on
 * the game's first use, in the same order as in a new process. */
void pcOSReboot(void);
/* Whether pcOSReboot may be called from here: on the thread that runs main(), holding the baton, outside an interrupt
 * handler. */
BOOL pcOSRebootReady(void);
void pcVIReboot(void);
void pcAXReboot(void);
void pcDVDReboot(void);
void pcARQReboot(void);
void pcSIReboot(void);
void pcGXReboot(void);

#ifdef __cplusplus
}
#endif

#endif
