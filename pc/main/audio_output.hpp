// Plays what AX mixes on the default sound device.
#pragma once

#include <string>

namespace pc {

// Before the game starts. play: use a sound device. dumpPath: also write a .wav, unless empty.
void initAudio(bool play, const std::string& dumpPath);

}  // namespace pc
