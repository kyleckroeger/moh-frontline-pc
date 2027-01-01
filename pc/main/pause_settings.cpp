// The pause screen's F1 SETTINGS (pc/pause_settings.h).

#include "pause_settings.hpp"

#include "menu_mouse.hpp"
#include "settings_legend.hpp"

#include <pc/pause_settings.h>

#include <cstdio>
#include <cstdlib>

namespace pc {
namespace {

bool g_enabled = false;
int g_sound = -1;  // to play at the next input update, or -1

// The row at the screen's foot is below this; the legends in the Abort Mission? box (the same control, moved up) are
// above it and stay where they are.
constexpr float kRowTop = 380.0f;

}  // namespace

void initPauseSettings(bool scripted) {
  const char* on = std::getenv("PC_PAUSE_SETTINGS");
  g_enabled = !scripted || (on != nullptr && on[0] == '1');
}

void rebootPauseSettings() { g_sound = -1; }

void playPauseScreenSound(int sound) { g_sound = sound; }

}  // namespace pc

using namespace pc;

extern "C" f32 pcPauseLegendShift(f32 y) {
  if (!g_enabled || y < kRowTop || !drawingPauseLegends()) {
    return 0.0f;
  }
  const float shift = pauseLegendShift();
  if (shift != 0.0f) {
    notePauseRow();
  }
  return shift;
}

extern "C" int pcPauseSettingsSound(void) {
  const int sound = g_sound;
  g_sound = -1;
  if (sound >= 0 && std::getenv("PC_MENU_MOUSE_LOG") != nullptr) {
    std::fprintf(stderr, "menu sound: %d\n", sound);
  }
  return sound;
}
