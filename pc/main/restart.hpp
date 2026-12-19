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

// Reads the block the last run left, if this process was started by one.
void loadRestartState(const Options& options);

void setRestartArguments(int argc, char** argv, const char* userPath);

// OSResetSystem's hook: the game goes back to boot, as after the GameCube's
// reset. The process starts itself again with an empty block, so nothing is
// carried over and --level isn't applied again.
[[noreturn]] void resetGame();

}  // namespace pc
