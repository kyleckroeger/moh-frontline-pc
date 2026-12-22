// Controller sampling. On the GameCube the serial interface polls the
// controllers on a schedule tied to the video field, and the PAD library calls
// the sampling callback from the SI interrupt after each poll. EA's input layer
// (src/ea/ipad_vbl.cpp) reads the pads there, at rate 0: one poll per field.
//
// Here each retrace (pc/sdk/vi) is followed by an interrupt that
// calls the callback. Rates other than 0, which poll several
// times a field, aren't modelled: Frontline doesn't use them.

#include "../internal.hpp"

#include <dolphin/os.h>
#include <pc/os.h>
#include <pc/reboot.h>
#include <pc/si.h>

#include <atomic>

namespace {
std::atomic<PADSamplingCallback> g_callback;

void poll(void*) {
  if (PADSamplingCallback cb = g_callback.load()) {
    cb();
  }
}
}  // namespace

namespace pc::si {
// Called from the retrace interrupt; the poll runs once it returns.
void retrace() {
  if (g_callback.load() != nullptr) {
    pcOSPostInterrupt(poll, nullptr);
  }
}
}  // namespace pc::si

extern "C" {

// pc/reboot.h: no sampling callback, as in a new process.
void pcSIReboot(void) { g_callback = nullptr; }

PADSamplingCallback PADSetSamplingCallback(PADSamplingCallback callback) { return g_callback.exchange(callback); }

void SISetSamplingRate(u32) {}

}  // extern "C"
