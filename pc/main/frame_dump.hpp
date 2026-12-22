// Writes frames to disk as .ppm, for checking the picture without a window.
#pragma once

#include <string>
#include <vector>

namespace pc {
void initFrameDump(const std::string& directory, int every);
void dumpFrame(int frame);  // on the game thread, with the whole frame in the EFB
bool frameDumpPending();    // a capture hasn't been written yet

// --picture-updates: the frame shown at the pad read after each of `updates` (written to the
// --dump-frames directory as pic_BOOT_UPDATE.ppm).
void initPictureDump(const std::string& directory, const std::vector<unsigned>& updates);
void picturePadRead(unsigned boot, unsigned update);  // before the pad read of `update`
void pictureCopy();  // at every display copy, with the whole frame in the EFB
// An in-place restart (inplace_restart.hpp): the window of the boot that ended closes, its capture still read back,
// so no picture of the new boot goes under the old boot's name. --dump-frames counts host frames, which go on: it
// needs nothing.
void rebootPictureDump();
}  // namespace pc
