// The keys the prompts draw: the game's own typewriter key, cut at start-up from the player's disc (the name-entry
// screen's pictures in data/shell/shell.viv, read through the game's disc access), so the port ships no art. If the
// pictures can't be read or cut, the port's own keycaps show instead, and the log says why.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pc {

// After the disc is open, before the prompts are made. True if the game's keys are in use.
bool loadGameKeys();

// The files of a C0FB archive (a .viv), from its first bytes: each name (lower case) with its offset and size.
struct VivEntry {
  std::string name;
  uint32_t offset = 0;
  uint32_t size = 0;
};
bool readVivDirectory(const uint8_t* data, size_t size, std::vector<VivEntry>* out);

// One file of data/shell/shell.viv (its name in lower case), read through the game's disc access. False if it can't
// be.
bool readShellFile(const char* name, std::vector<uint8_t>* out);

}  // namespace pc
