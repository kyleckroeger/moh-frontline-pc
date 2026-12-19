// --frame-log: a line per presented frame with the time, the CPU time and the memory
// the process has used, for tests (tools/level_smoke.py reads it).
#pragma once

#include <string>

namespace pc {

void initFrameLog(const std::string& path);

void logFrame(int frame);

}  // namespace pc
