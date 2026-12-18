// --profile FILE: a sampling profiler for finding where the game's threads
// spend CPU time. tools/profile_report.py reads the file.
#pragma once

#include <string>

namespace pc {

// Starts sampling every thread of the process about once a millisecond.
void startProfiler(const std::string& path);

// Stops sampling and writes the file. Does nothing if the profiler isn't running.
void stopProfiler();

}  // namespace pc
