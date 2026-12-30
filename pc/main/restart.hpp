// The game's hand-off between modules.
//
// On the GameCube the game ends a level by saving the shell's state in a block
// at 0x80003100, loading the next ELF from the disc over itself and jumping to
// it: the program starts from nothing and finds the block. Here the block is
// kept in a file and the process starts itself again, which gives the same
// clean start.
#pragma once

#include "options.hpp"

namespace pc {

// What a test run counts across restarts, so that frame numbers (--exit-after, --press, --frame-log,
// --fingerprint, --dump-frames) and the level updates go on from where the last process stopped.
struct RestartCounters {
  int frames = 0;
  int levelUpdates = 0;
  double logWallMs = 0.0;  // --frame-log's last time and CPU time, which the next process's go on from
  double logCpuMs = 0.0;
};

// Reads the block the last run left, if this process was started by one.
void loadRestartState(const Options& options);

// The counters the last process left (zero in a first process).
RestartCounters restartCounters();

// The campaign level (1-19) the last process's level select asked for, or 0 (cheats.hpp).
int restartLevel();

// supervise: a test run, where something waits for this process and reads its output. The process that
// starts it (the first) then stays and waits for the next one, starts each one after it in turn, and ends
// with the last one's exit code, so a harness sees one process from start to end, with all the output.
// supervised: this process is one of those. counters: what to carry over.
void setRestartArguments(int argc, char** argv, const char* userPath, bool supervise, bool supervised,
                         RestartCounters (*counters)());

// A player's level end (not a test run): the process before keeps its window, with the last picture, over this
// one's until this one has shown its first frames, so the screen never shows the desktop or an empty window between
// the two. setRestartHandover takes --restart-handover's event at start; restartFramePresented, after each frame
// presented, tells the process before to close once there have been a few.
void setRestartHandover(unsigned long long event);
void restartFramePresented(void* window);

// OSResetSystem's hook: the game goes back to boot, as after the GameCube's
// reset. The process starts itself again with an empty block, so nothing is
// carried over and --level isn't applied again.
[[noreturn]] void resetGame();

// The settings overlay's level select: the game starts again as resetGame does, and then starts campaign level n
// (1-19) as --level does. The cheats on stay on, and the game's options (pc/game_options.h) stay as they are.
[[noreturn]] void restartIntoLevel(int n);

}  // namespace pc
