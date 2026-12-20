// --perf-log: CPU time per thread for each game update and each presented frame, and each frame's GPU time, for
// benchmarks (tools/bench.py reads it).
#pragma once

#include <string>

namespace pc {

// Main thread, after Aurora has started.
void initPerfLog(const std::string& path);
// Game thread, at the end of each game update (the frame handed to Aurora).
void perfLogUpdate(int frame);
// At exit.
void finishPerfLog();

}  // namespace pc
