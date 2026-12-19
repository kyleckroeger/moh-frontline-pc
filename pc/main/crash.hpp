// Crash reports: a backtrace in the log, a minidump beside it, and a message for the player (crash.cpp).
#pragma once

#include <filesystem>

namespace pc {

// Crash dumps go in dir (the log's folder). dialog: on a crash, tell the player where the log and dump are and how
// to report it (not in test runs, which nobody watches).
void setCrashReport(const std::filesystem::path& dir, bool dialog);

// The game window, minimised out of the message's way on a crash.
void setCrashWindow(void* hwnd);

}  // namespace pc
