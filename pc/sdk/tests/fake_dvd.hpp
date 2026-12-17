#pragma once

namespace fake_dvd {
void setDelayMs(int ms);  // how long each read takes
int completed();          // reads the worker has finished, callback included
}  // namespace fake_dvd
