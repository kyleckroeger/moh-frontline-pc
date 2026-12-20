// --audio-probe: the delay from AX's mix to Windows' mixer's output, measured with a loopback capture.
#pragma once

#include <dolphin/types.h>

#include <string>

namespace pc::probe {

// tone: play a steady tone and count the gaps in it, instead of timing clicks.
void start(bool tone);
bool on();
// AX's frame, before it goes out: replaced by silence with a click now and then, and where a voice starts
// (voiceStart: when it was started, steady_clock ns, or 0).
void mark(s16* samples, u32 count, long long voiceStart);
// The clicks heard since the last call.
std::string report();

}  // namespace pc::probe
