// What the DSP does for AX: plays the voices from ARAM and mixes 5 ms at a time.
#pragma once

#include <dolphin/ax.h>

#include <array>

namespace pc::ax {

constexpr u32 kFrameSamples = 160;  // 5 ms at 32 kHz

enum Bus { kLeft, kRight, kSurround, kAuxALeft, kAuxARight, kAuxASurround, kAuxBLeft, kAuxBRight, kAuxBSurround, kBuses };

using Samples = std::array<s32, kFrameSamples>;

class Mixer {
 public:
  // Clears the buses and puts out what is left of the voices that were cut off.
  void beginFrame();

  // Adds a playing voice's next 5 ms to the buses and moves its parameter
  // block on: its address, decoder, volumes, and its state if it ends.
  // aram may be null (silence).
  void addVoice(AXVPB& voice, const u8* aram, u32 aramSize);

  // The voice is being cut off. Its last level fades out instead of jumping to
  // zero, which would click.
  void cutOff(const AXVPB& voice);

  Samples& bus(int i) { return buses_[i]; }

 private:
  std::array<Samples, kBuses> buses_;
  std::array<std::array<s32, kBuses>, AX_MAX_VOICES> last_{};  // each voice's share of the last sample
  std::array<s32, kBuses> fading_{};
};

}  // namespace pc::ax
