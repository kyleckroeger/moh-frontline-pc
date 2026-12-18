// Command line of the game executable.
#pragma once

#include <string>

namespace pc {

struct Options {
  std::string disc;          // the player's disc image
  std::string userPath;      // saves and settings; empty: under %APPDATA%
  std::string dumpDir;       // write frames here as .ppm
  std::string dumpAudio;     // write the sound here as a .wav
  std::string restartState;  // the block the last run left (restart.cpp)
  std::string presses;       // scripted input (keyboard.hpp)
  int dumpEvery = 60;
  int exitAfter = 0;  // frames; 0 runs until the window closes
  bool headless = false;
  bool fullscreen = false;
  bool vsync = true;
  bool verbose = false;
  int fps = -1;  // -1: the display's refresh rate; 0: no limit
  bool latency = false;
  bool lockstep = false;    // reproducible runs (pcOSSetLockstep); no sound output
  std::string fingerprint;  // write a hash of game memory here every frame
  std::string dumpMemory;   // FRAME+FRAME...,PREFIX: write those frames' game memory (fingerprint.hpp)
};

// Fills options from the command line, then MOH_FRONTLINE_DISC. Prints a
// message and exits if it can't.
Options parseOptions(int argc, char** argv);

}  // namespace pc
