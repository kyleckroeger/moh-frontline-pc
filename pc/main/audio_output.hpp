// Plays what AX mixes on the default sound device.
#pragma once

#include <string>

namespace pc {

// Where the sound goes: --audio-output.
enum class AudioOutput {
  Shared,     // WASAPI in shared mode, frames mixed just in time for the device's periods (the default)
  Exclusive,  // WASAPI with the device to itself, at its shortest period
  Sdl,        // SDL's output with a queue, as before; also the fallback if WASAPI can't open
};
bool parseAudioOutput(const std::string& text, AudioOutput* out);

constexpr int kDefaultLeadMs = 4;     // WASAPI: AX starts mixing this long before the device's next period
constexpr int kDefaultBufferMs = 20;  // SDL: kept queued

struct AudioSettings {
  int masterVolume = 100;  // 0 to 100, after the game's mix: settings.ini master_volume
  int bufferMs = -1;       // --audio-buffer: the least lead (WASAPI) or queue (SDL); -1: the defaults above
  bool stats = false;      // --audio-stats
  int probe = 0;           // --audio-probe: 1 delay, 2 gaps
  AudioOutput output = AudioOutput::Shared;
};

// Before the game starts. play: use a sound device. dumpPath: also write a .wav, unless empty.
void initAudio(bool play, const std::string& dumpPath, const AudioSettings& settings);

// The master volume, 0 to 100, from now on.
void setMasterVolume(int volume);

}  // namespace pc
