// OS calls with no PC hardware behind them: reset (a host hook), the sound-mode setting in
// SRAM, the boot ROM's font, and the PowerPC sync instruction.

#include "os_internal.hpp"

#include <dolphin/os.h>
#include <pc/os.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace {
std::atomic<u32> g_soundMode{OS_SOUND_MODE_STEREO};  // the GameCube's default
void (*g_resetHook)(void) = nullptr;
}  // namespace

void pc::os::rebootSystem() { g_soundMode = OS_SOUND_MODE_STEREO; }

extern "C" {

// --- Reset ------------------------------------------------------------------

// There is no reset button.
BOOL OSGetResetButtonState(void) { return FALSE; }

// The code a reset passed on; a PC run always starts cold.
u32 OSGetResetCode(void) { return 0; }

void pcOSSetResetHook(void (*reset)(void)) { g_resetHook = reset; }

// The game is started again from boot. There is no IPL menu to go to, so
// forceMenu (the memory card manager) starts the game too.
void OSResetSystem(int reset, u32 resetCode, BOOL forceMenu) {
  void (*hook)(void) = g_resetHook;
  std::fprintf(stderr, "OSResetSystem(%d, %u, %d): %s\n", reset, resetCode, forceMenu,
               hook != nullptr ? "starting the game again" : "exiting");
  std::fflush(nullptr);
  if (hook != nullptr) {
    hook();
  }
  std::_Exit(0);  // game threads may be parked mid-call; nothing to unwind
}

// --- Sound mode ---------------------------------------------------------------

// Stereo or mono, kept in SRAM on the GameCube. The game reads it for its
// audio menu and writes it from the save file.
u32 OSGetSoundMode(void) { return g_soundMode; }

void OSSetSoundMode(u32 mode) { g_soundMode = mode == OS_SOUND_MODE_MONO ? OS_SOUND_MODE_MONO : OS_SOUND_MODE_STEREO; }

// --- Boot ROM font ------------------------------------------------------------

// The font is in the GameCube's boot ROM, not on the disc. Frontline only uses
// it for the disc-error screen (dvdStatus_check.cpp), which finds the font's
// buffer from a raw GameCube address and can't run on PC. Disc errors can't
// happen reading an image, so a port hook skips that screen; these calls say
// so loudly if anything reaches them anyway.
BOOL OSInitFont(OSFontHeader*) { pc::os::fatal("OSInitFont: the boot ROM font isn't available on PC"); }

char* OSGetFontTexture(const char*, void**, s32*, s32*, s32*) {
  pc::os::fatal("OSGetFontTexture: the boot ROM font isn't available on PC");
}

char* OSGetFontWidth(const char*, s32*) { pc::os::fatal("OSGetFontWidth: the boot ROM font isn't available on PC"); }

// --- Console output -----------------------------------------------------------

// Aurora declares OSReport and leaves the definition to the game.
void OSReport(const char* format, ...) {
  va_list args;
  va_start(args, format);
  std::vfprintf(stderr, format, args);
  va_end(args);
}

// --- PowerPC ------------------------------------------------------------------

// sync: complete every earlier memory access before any later one.
void PPCSync(void) { std::atomic_thread_fence(std::memory_order_seq_cst); }

}  // extern "C"
