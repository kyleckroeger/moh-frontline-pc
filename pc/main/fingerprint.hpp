// A per-frame fingerprint of game memory, for checking that runs match (--fingerprint).
#pragma once

#include <string>

namespace pc {

// Starts writing to path; append continues a run that restarted itself. dump, FRAME+FRAME...,PREFIX, also writes
// those frames' game memory, normalized as the fingerprint sees it, to PREFIX<frame>.bin, to find what differs.
void initFingerprint(const std::string& path, bool append, const std::string& dump);

// Writes the frame's line: the frame number, a hash of all of game memory, and a hash of each 4 MB block of it,
// which shows where two runs differ.
void writeFingerprint(int frame);

}  // namespace pc
