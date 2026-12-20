#ifndef PC_PARITY_H
#define PC_PARITY_H

/* The parity test mode (pc/main/parity.cpp): the port replays the decomp's
 * route scripts under the same conditions as the decomp's probes in Dolphin
 * (research/probes in the decomp), so the two can be compared update by update.
 *
 * - --input-script: the input probe's ScriptPad. iPAD_update gives controller 1
 *   the script's step for this pad update, keeps the script's other controllers
 *   connected and idle and the rest unplugged, and skips the real pad.
 * - --frame-vsyncs: the clock probe's CScreen::Wait. Every frame lasts exactly N
 *   retraces, and Wait reports N.
 * - --seed: the clock probe's MathFunSRandom, srand(seed) whatever the game passes.
 *   The game's rand is MSL's, as on the GameCube, with or without it.
 * - --route-level: the level probes' CShellMenu::Get_currentMission and
 *   Get_currentStage.
 * - --dvd-schedule: each disc read ends at the update it ended at in Dolphin
 *   (pc/dvd.h), where it takes time; lockstep's reads take none.
 * - --trace: the decomp's parity trace (research/probes/parity_trace.cpp, a copy in
 *   pc/parity), called after every pad update.
 *
 * With none of them given, every hook leaves the game as it is. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

struct PADStatus;

/* From iPAD_update: TRUE if --input-script filled the four controllers' status
 * for this update, so the real pad is skipped. */
BOOL pcParityPad(struct PADStatus* status);

/* From PAD_update, before iPAD_update: with --dvd-schedule, ends the disc reads that
 * had ended before this pad read in Dolphin. */
void pcParityBeforePad(void);

/* From PAD_update, after iPAD_update: writes the trace for this update and counts it. */
void pcParityUpdate(void);

/* --frame-vsyncs N, or 0 to leave CScreen::Wait's count as it is. */
u32 pcParityFrameVsyncs(void);

/* How many retraces CScreen::Wait holds frame `frame` to: the fixed length, or as many as the frame
 * took in the reference of --dvd-schedule (its SLIP line), when that is more. */
u32 pcParityFrameHold(u32 frame);

/* From CScreen::Wait with a fixed frame length: a frame took `vsyncs` retraces,
 * more than the fixed length (the clock probe's SLIP line). */
void pcParitySlip(u32 frame, u32 vsyncs);

/* --seed: TRUE and the seed to use instead of the game's. */
BOOL pcParitySeed(u32* seed);

/* The game's rand and srand (the prelude renames the game's calls): MSL's
 * generator (src/prime/runtime/rand.c), always. */
int pcGameRand(void);
void pcGameSRand(unsigned int seed);

/* rand's state for the trace: MSL's `next` and how many numbers it has given.
 * Always TRUE. */
BOOL pcParityRandState(u32* next, u32* draws);

/* --route-level: the level probe to apply. kind is 0 (none), 1 (a single-player
 * level), 2 (1_3 with 1_2's results carried over) or 3 (a two-player match). */
int pcParityRouteLevel(int* mission, int* stage);

/* The game is about to enter the sound system (SNDI_mutexlock). On the main thread, in a parity run whose
 * --dvd-schedule has the reference's timing, it waits for the game time of the same call there (K lines); with
 * --trace-timing it logs the call. */
void pcParitySoundLock(void);
/* The game reads the time and then enters the sound system: as pcParitySoundLock, but waits for the next call's time
 * without counting a call (avplayer.cpp's IsTimeForDecode, whose time decides a movie's frames). */
void pcParitySoundLockNext(void);
/* systask.cpp, for the trace's Y lines (--trace-timing): SYNCTASK_run starts (the game time since the pad read), and
 * it ran these tasks (a bit per slot of its table) on the thread that reads the pad. */
unsigned int pcParitySyncTask(void);
void pcParitySyncTaskRan(unsigned int entry, unsigned int tasks);
/* sstrstat.c: the game read a stream request's state (Q lines, with --trace-timing). */
void pcParityStreamStatus(unsigned int done, unsigned int total, unsigned int left);

/* The REAL timer's 100 Hz tick (inittmr.cpp's ttDoTimerMsg) is running, for the trace's timing (X and T lines). */
void pcParityTimerTick(void);
/* inittmr.cpp: the timer's next tick comes a period after lastTick (game time), and the ticks after it a period
 * apart, as in Dolphin. */
void pcTimerAlign(long long lastTick);
/* inittmr.cpp: the timer's tick count (libticks), read and set (ticks moves with it). */
int pcTimerTicks(void);
void pcTimerSetTicks(int count);
/* snddrv.c: the sound driver's frame count (everyother; the 100 Hz server runs on odd ones), read and set. */
int pcSNDFrames(void);
void pcSNDSetFrames(int frames);

/* A line of the trace (printf format), for the trace source's PC output. */
void pcParityTrace(const char* format, ...);

/* The trace itself, in the game's code (pc/parity/parity_trace.cpp): a record of the
 * game's state every `every` updates, and events as they happen. */
void ParityTraceSetEvery(unsigned int every);
void ParityTraceSetSound(int on);  // the trace prints the sound system's voices (N lines)
void ParityTraceSetTiming(int on);  // and the retraces' and AX frames' timing (X lines)
/* For the X lines (pc/main): the retraces and AX frames since the first call, and the game time since the last of each. */
void ParityTimingNow(unsigned int* vi, unsigned int* viAgo, unsigned int* ax, unsigned int* axAgo,
                     unsigned int* timerAgo, unsigned int* soundFrames);
void ParityTraceUpdate(unsigned int update);
/* A disc read has ended (its callback is about to run), and the retraces since the
 * last pad read, for --dvd-schedule. */
void ParityTraceDvd(unsigned int update);
/* A disc read is issued (R lines, with --trace-timing): where on the disc, and its length. */
void ParityTraceRead(unsigned int update, unsigned int offset, unsigned int length);
/* The main thread enters the sound system (K lines, with --trace-timing). */
void ParityTraceSoundCall(void);
void ParityTraceStream(unsigned int done, unsigned int total, unsigned int left);
/* The main thread's SYNCTASK_run ran tasks (Y lines, with --trace-timing): when (since the pad read), and which (a bit
 * per slot), and the game time since the pad read. */
void ParityTraceSyncTasks(unsigned int ticks, unsigned int tasks);
void ParityTraceTimerTick(void);
unsigned int ParityTraceTicksSincePad(void);
unsigned int ParityTraceVsyncsSincePad(void);

#ifdef __cplusplus
}
#endif

#endif
