// Calls between PC SDK modules.
#pragma once

#include <chrono>

namespace pc::os {
// Sleeps for `d`, to within a fraction of a millisecond, without spinning (os/host_timers.cpp).
// std::this_thread::sleep_for rounds down to whole milliseconds on Windows, and sleeps of less don't sleep.
void sleepPrecise(std::chrono::nanoseconds d);
}

namespace pc::si {
void retrace();  // si/si.cpp: a retrace happened; poll the controllers after it
}
