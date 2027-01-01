#include "screen_skip.hpp"

#include "pad_play.hpp"
#include "prompts.hpp"

#include <pc/input.h>
#include <pc/screen_skip.h>

#include <atomic>
#include <cstdio>

namespace pc {
namespace {

constexpr unsigned kShell = 0;
constexpr unsigned kConfigPick = 39;  // ConfigPick_NewGame.SCR (isShellGroup.cpp's list)
constexpr int kAcceptKey = 128;       // the input manager's A in menus (bindings.cpp's [menu] accept)

// The input updates after the screen became current at which A is pressed: the pick, then the confirmation, each a
// single update's tap with updates between, as a quick player gives them. If the screen is still current after
// them (a press the screen wasn't ready for), one more tap now and then until it moves on.
constexpr int kTaps[] = {3, 7};
constexpr int kRetryEvery = 30;
constexpr int kRetriesMost = 6;

std::atomic_bool g_on{false};
std::atomic_bool g_activated{false};  // the screen was made current since the last input update
std::atomic_bool g_current{false};    // and is still the current screen
std::atomic_bool g_loaded{false};     // it was loaded, and no other screen has become current since
int g_heldUpdates = 0;                // input updates the picture has been held for (input thread)
constexpr int kHoldMost = 600;        // never longer than 10 seconds
int g_updates = -1;                   // input updates since, while it is current (input thread)
bool g_holdingLogged = false;         // what the log last said: holding or not

// The pick changes nothing for the keys, nor for a controller in the Modern layout.
bool pickIsMoot() { return keyboardPrompts() || padModern(); }

}  // namespace

void setScreenSkip(bool on) { g_on = on; }

bool newGamePickShown() { return g_current.load(); }

void rebootScreenSkip() {
  g_activated = false;
  g_current = false;
  g_loaded = false;
  g_heldUpdates = 0;
  g_updates = -1;
  g_holdingLogged = false;
}

bool screenSkipHolding() {
  const int last = kTaps[sizeof(kTaps) / sizeof(kTaps[0]) - 1];
  const bool holding = g_on.load() && pickIsMoot() && (g_loaded.load() || g_current.load()) &&
                       g_heldUpdates < kHoldMost &&
                       (g_activated.load() || g_updates < 0 || g_updates <= last + kRetryEvery * kRetriesMost);
  if (holding != g_holdingLogged) {
    std::fprintf(stderr, "screen skip: %s the picture\n", holding ? "holding" : "showing again");
    g_holdingLogged = holding;
  }
  return holding;
}

int screenSkipKey(int context) {
  if (g_loaded.load() || g_current.load()) {
    ++g_heldUpdates;
  }
  if (g_activated.exchange(false)) {
    g_updates = 0;
  }
  if (!g_current.load() || g_updates < 0) {
    g_updates = -1;
    return -1;
  }
  const int at = ++g_updates;
  if (!g_on.load() || context != PC_INPUT_MENU || !pickIsMoot()) {
    return -1;
  }
  for (int tap : kTaps) {
    if (at == tap) {
      return kAcceptKey;
    }
  }
  const int last = kTaps[sizeof(kTaps) / sizeof(kTaps[0]) - 1];
  if (at > last && (at - last) % kRetryEvery == 0 && (at - last) / kRetryEvery <= kRetriesMost) {
    return kAcceptKey;
  }
  return -1;
}

}  // namespace pc

extern "C" void pcScreenLoaded(u32 group, u32 id) {
  if (group == pc::kShell && id == pc::kConfigPick) {
    pc::g_loaded = true;
    pc::g_heldUpdates = 0;
  }
}

extern "C" void pcScreenActivated(u32 group, u32 id) {
  const bool pick = group == pc::kShell && id == pc::kConfigPick;
  pc::g_current = pick;
  if (!pick) {
    pc::g_loaded = false;
  }
  if (pick) {
    pc::g_activated = true;
  }
}
