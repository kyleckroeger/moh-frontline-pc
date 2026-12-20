// Plays what AX mixes on the default sound device.
#pragma once

#include <string>

namespace pc {

struct AudioSettings {
  int masterVolume = 100;  // 0 to 100, after the game's mix: settings.ini master_volume
  int bufferMs = 20;       // kept queued on the device at least: --audio-buffer
  bool stats = false;      // --audio-stats
};

// Before the game starts. play: use a sound device. dumpPath: also write a .wav, unless empty.
void initAudio(bool play, const std::string& dumpPath, const AudioSettings& settings);

// The master volume, 0 to 100, from now on.
void setMasterVolume(int volume);

}  // namespace pc
