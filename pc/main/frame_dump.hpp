// Writes frames to disk as .ppm, for checking the picture without a window.
#pragma once

#include <string>

namespace pc {
void initFrameDump(const std::string& directory, int every);
void dumpFrame(int frame);  // on the game thread, with the whole frame in the EFB
bool frameDumpPending();    // a capture hasn't been written yet
}  // namespace pc
