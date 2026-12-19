// The log file: everything the port writes to stderr also goes to logs\moh_frontline.log in the user folder.
// The last few runs' logs are kept as moh_frontline.1.log (the run before) to moh_frontline.4.log.
#pragma once

#include <filesystem>

namespace pc {

// Starts the log in DIR\logs. append: carry on the log of the run that restarted this one.
void startLog(const std::filesystem::path& userDir, bool append);

// The folder holding the log and crash dumps, or empty before startLog.
const std::filesystem::path& logDir();

// Writes a line to the log file only, not stderr: details a player's report needs that a console needn't show.
void logOnly(const char* format, ...) __attribute__((format(printf, 1, 2)));

// Waits until everything written to stderr so far is in the log and on the console. Safe in a crash handler: takes
// no locks and gives up after timeoutMs.
void flushLog(unsigned timeoutMs = 1000);

}  // namespace pc
