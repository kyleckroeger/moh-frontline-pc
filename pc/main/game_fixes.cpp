// The settings behind pc/game_fixes.h, and the log's notes of what the fixes did.
#include "game_fixes.hpp"

#include "settings.hpp"

#include <pc/game_fixes.h>
#include <pc/game_options.h>

#include <atomic>
#include <cstdio>
#include <sstream>
#include <string>

namespace pc {
namespace {
std::atomic_bool g_bugFixes{false};
std::atomic_int g_subtitleLanguage{0};
constexpr int kMaxNotes = 200;  // a run's, of each kind: they would fill the log
int g_contactNotes = 0;                // game thread
}  // namespace

void setBugFixes(bool on) { g_bugFixes = on; }
void setSubtitleLanguage(const std::string& language) {
  g_subtitleLanguage = language == "spanish" ? 1 : language == "italian" ? 2 : language == "french" ? 3 : 0;
}
}  // namespace pc

extern "C" int pcBugFixes(void) { return pc::g_bugFixes.load() ? 1 : 0; }
extern "C" int pcSubtitleLanguage(void) { return pc::g_subtitleLanguage.load(); }

namespace {
constexpr const char* kSoundModes[] = {"stereo", "surround", "mono"};
// By the numbers in pc/game_options.h. The game's own have "game_" where the port has a setting of that sort too.
constexpr const char* kOptionKeys[PC_GAME_OPTION_COUNT] = {
    "effects_volume", "music_volume",   "sound_mode",         "game_invert_look", "subtitles",
    "game_crosshair", "game_vibration", "game_cook_grenades", "game_controller_layout"};
constexpr const char* kButtonsKey = "game_controller_buttons";

// A number of one digit from 1 to most, or -1.
int digit(const std::string& value, int most) {
  return value.size() == 1 && value[0] >= '1' && value[0] <= '0' + most ? value[0] - '0' : -1;
}
}  // namespace

extern "C" int pcStoredGameOption(int option) {
  const std::string value = pc::settings().get(kOptionKeys[option]);
  switch (option) {
  case PC_GAME_EFFECTS_VOLUME:
  case PC_GAME_MUSIC_VOLUME:
    return digit(value, 7);
  case PC_GAME_LAYOUT:
    return digit(value, 9);
  case PC_GAME_SOUND_MODE:
    for (int i = 0; i < 3; ++i) {
      if (value == kSoundModes[i]) {
        return i;
      }
    }
    return -1;
  default:
    return value == "on" ? 1 : value == "off" ? 0 : -1;
  }
}

extern "C" void pcStoreGameOption(int option, int value) {
  std::string text = value != 0 ? "on" : "off";
  if (option == PC_GAME_SOUND_MODE) {
    text = kSoundModes[value];
  } else if (option == PC_GAME_EFFECTS_VOLUME || option == PC_GAME_MUSIC_VOLUME || option == PC_GAME_LAYOUT) {
    text = std::to_string(value);
  }
  if (pc::settings().get(kOptionKeys[option]) != text) {
    pc::settings().set(kOptionKeys[option], text);
    pc::settings().save();
  }
}

extern "C" BOOL pcStoredGameButtons(s8* buttons) {
  std::istringstream text(pc::settings().get(kButtonsKey));
  for (int i = 0; i < PC_GAME_BUTTONS; ++i) {
    int value = -1;
    if (!(text >> value) || value < 0 || value > 14) {
      return FALSE;
    }
    buttons[i] = static_cast<s8>(value);
  }
  return TRUE;
}

extern "C" void pcStoreGameButtons(const s8* buttons) {
  std::string text;
  for (int i = 0; i < PC_GAME_BUTTONS; ++i) {
    text += (i == 0 ? "" : " ") + std::to_string(buttons[i]);
  }
  pc::settings().set(kButtonsKey, text);
  pc::settings().save();
}

extern "C" void pcNoteFix(const char* what) {
  static int notes = 0;  // game thread
  if (notes < pc::kMaxNotes) {
    ++notes;
    std::fprintf(stderr, "bug fix: %s%s\n", what, notes == pc::kMaxNotes ? " (not logged again in this run)" : "");
  }
}

extern "C" void pcNoteContactFailure(int world, float x, float y, float z) {
  // Once for each metre or so the player is in: held in one spot, it fails again and again.
  static float last[2][3] = {{1e9f, 0, 0}, {1e9f, 0, 0}};
  float* at = last[world != 0 ? 1 : 0];
  const float dx = x - at[0], dy = y - at[1], dz = z - at[2];
  if (dx * dx + dy * dy + dz * dz < 1.0f || pc::g_contactNotes >= pc::kMaxNotes) {
    return;
  }
  at[0] = x;
  at[1] = y;
  at[2] = z;
  ++pc::g_contactNotes;
  std::fprintf(stderr, "collision: no contact found between the player at (%.2f, %.2f, %.2f) and %s; the game ignores "
                       "the pair for a moment%s\n",
               x, y, z, world != 0 ? "the level" : "an object",
               pc::g_contactNotes == pc::kMaxNotes ? " (not logged again in this run)" : "");
}
