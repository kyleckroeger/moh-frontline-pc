// Windows rounds sleeps and timed waits up to its timer period, about 15.6 ms by
// default. The retrace, alarm and 5 ms sound clocks need 1 ms.

#define _WIN32_WINNT 0x0A00  // SetProcessInformation
#include <windows.h>

#include <timeapi.h>

#include <pc/os.h>

namespace pc::os {

unsigned long hostThreadId() { return GetCurrentThreadId(); }

void useFineTimers() {
  timeBeginPeriod(1);
  // Windows 11 drops the request while the window is minimised or covered,
  // unless the process says not to.
  PROCESS_POWER_THROTTLING_STATE state{};
  state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof state);
}

}  // namespace pc::os

extern "C" void pcNameHostThread(const char* name) {
  wchar_t wide[64];
  if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 64) > 0) {
    SetThreadDescription(GetCurrentThread(), wide);
  }
}
