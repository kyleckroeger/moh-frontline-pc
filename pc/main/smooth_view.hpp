// Frames between game updates: the last frame drawn again, with the view
// turned by the stick input that has arrived since (pc/view.h).
#pragma once

namespace pc {

// fps: how many frames a second to present at most; 0 means as many as the
// GPU can draw. At 60 or fewer, only the game's own frames are shown.
// latency: print input-to-present times every few seconds.
void initSmoothView(int fps, bool latency);

// Game thread, just before the frame is handed to Aurora: attaches what this
// update reported (pcReportLook, pcReportView) to the frame.
void attachFrameView();

// Main thread, while the game waits: reads the controllers.
void readFreshInput();

}  // namespace pc
