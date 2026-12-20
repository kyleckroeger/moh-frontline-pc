// --frame-log: a line per presented frame with the time, the CPU time and the memory
// the process has used, for tests (tools/level_smoke.py reads it).
#pragma once

#include <string>

namespace pc {

// append: this process goes on from one a level's end restarted (restart.hpp), whose last line's time
// and CPU time the times go on from.
void initFrameLog(const std::string& path, bool append, double wallMs, double cpuMs);

// The last line's time and CPU time, for the next process after a level's end.
void lastFrameLogTimes(double* wallMs, double* cpuMs);

void logFrame(int frame);

}  // namespace pc
