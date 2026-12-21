// The game's own options for the settings overlay (pc/game_options.h): read from g_Shell, and changed only as the
// game's Options screen changes them, through CShellMenu::SetupAudioSettings (GameMessage.cpp's message 90), so game
// memory holds nothing the player couldn't have set in the game's own menus. Built as game code, outside the game's
// sections (PC_NOT_GAME_STATE), with the parity trace.
#include "game/CShellMenu.h"

#include <pc/game_options.h>

extern "C" int pcGameOption(int option) {
  switch (option) {
  case PC_GAME_EFFECTS_VOLUME:
  case PC_GAME_MUSIC_VOLUME:
  case PC_GAME_SOUND_MODE:
    return g_Shell.m_audio.m_settings[option];
  case PC_GAME_INVERT_LOOK:
    return g_Shell.m_options.m_settings[0];
  default:
    return -1;
  }
}

extern "C" BOOL pcSetGameOption(int option, int value) {
  const bool volume = option == PC_GAME_EFFECTS_VOLUME || option == PC_GAME_MUSIC_VOLUME;
  if (volume ? value < 1 || value > 7 : option != PC_GAME_SOUND_MODE || value < 0 || value > 2) {
    return FALSE;
  }
  pc::BE<int> settings[3];
  g_Shell.PassAudioSettingToIStudio(settings);
  settings[option] = value;
  g_Shell.SetupAudioSettings(settings);
  return TRUE;
}
