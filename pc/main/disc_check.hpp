// Finding and checking the player's disc image: the command line's, the one settings.ini remembers, or one the
// player picks in a file dialog; then its game ID, revision and a hash of the game's files.
#pragma once

#include <string>

namespace pc {

struct DiscChoice {
  std::string path;  // empty: don't start (exitCode says why)
  int exitCode = 0;  // 0: the player cancelled; 2: no usable disc
};

// given: the command line's disc image, or empty. interactive: dialogs may be shown (a player's run, not a test).
// fullCheck: hash the game's files too (once per image: settings.ini keeps the result by size and time).
DiscChoice findDisc(const std::string& given, bool interactive, bool fullCheck);

// Hashes the disc image's game files now and prints what it finds, for --verify-disc. Returns 0 if it's good.
int verifyDisc(const std::string& path);

}  // namespace pc
