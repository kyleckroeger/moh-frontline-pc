// Sound output straight to WASAPI, Windows' audio API, for a short delay (audio_output.cpp uses it).
#pragma once

#include <dolphin/types.h>

#include <string>

namespace pc::wasapi {

enum class Mode {
  Shared,     // with the other programs' sound, at the shortest period the driver offers (IAudioClient3)
  Exclusive,  // the device to itself, at its shortest period: other programs go quiet while the game runs
};

// Opens the default output device and starts its thread. False, with the reason, if it can't.
bool open(Mode mode, std::string* why);

// Takes 32 kHz stereo from AX: from any thread.
void write(const s16* samples, u32 count);

// How long until the device runs out of what it was given, in 32 kHz samples: AX mixes its next frame when this drops
// below its target. The device takes sound a period at a time, so this counts the time until the next period that
// would find too little. -1 if no device is open (it was lost and isn't back yet). forMixing: AX asks, to decide
// whether to mix now (not for statistics).
int slack(bool forMixing);

// After the game's mix: 0 to 1.
void setGain(float gain);

struct Stats {
  u32 periods;          // device periods since the last call
  u32 underruns;        // periods that found too little
  double missingMs;     // and the time they played silence for
  double periodMs;      // the device's period
  double bufferMs;      // the device buffer
  double streamLatencyMs;  // what the device says it adds after the buffer
  int rate;             // its sample rate
  int channels;
  u32 reopens;          // the device was lost or the default changed, since the start
  u32 drops;            // frames left out, to start the pairs with the sound driver's frame
  u32 shortReads;        // the converter gave less than it said it had
  double lateWakeMs;     // the device thread woke this late for a period, at most
  double marginMs;       // shared mode: how long before the device takes its period each frame was ready, on average
  double leastMarginMs;  // and the least
  const char* mode;     // "shared", "shared, low-latency" or "exclusive"
};
Stats takeStats();

// The last underrun's time, steady_clock ticks; 0 if none yet.
long long lastUnderrun();

// Shared mode: how long before the device takes it the last frame written was ready (negative: too late).
double lastMarginMs();

}  // namespace pc::wasapi
