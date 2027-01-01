// The game's own options for the settings overlay (pc/game_options.h): read from g_Shell, and changed only as the
// game's Options screen changes them, through CShellMenu::SetupAudioSettings (GameMessage.cpp's message 90) and message 65's subtitle flag, so game
// memory holds nothing the player couldn't have set in the game's own menus. Built as game code, outside the game's
// sections (PC_NOT_GAME_STATE), with the parity trace.
#include "game/CShellMenu.h"

#include <pc/game_options.h>

extern bool g_bInMultiplayerMode;
extern "C" int pcGameMultiplayer(void) { return g_bInMultiplayerMode ? 1 : 0; }

extern "C" int pcGameOption(int option) {
  switch (option) {
  case PC_GAME_EFFECTS_VOLUME:
  case PC_GAME_MUSIC_VOLUME:
  case PC_GAME_SOUND_MODE:
    return g_Shell.m_audio.m_settings[option];
  case PC_GAME_INVERT_LOOK:
    return g_Shell.m_options.m_settings[0];
  case PC_GAME_SUBTITLES:
    return g_Shell.m_subtitles;
  case PC_GAME_CROSSHAIR:
  case PC_GAME_VIBRATION:
  case PC_GAME_COOK_GRENADES:
    return g_Shell.m_options.m_settings[option - PC_GAME_CROSSHAIR + 1];
  case PC_GAME_LAYOUT:
    return g_Shell.m_currentControllerSetting;
  default:
    return -1;
  }
}

extern "C" BOOL pcSetGameOption(int option, int value) {
  if (option == PC_GAME_SUBTITLES) {
    if (value != 0 && value != 1) {
      return FALSE;
    }
    g_Shell.m_subtitles = value;
    pcKeepGameOptions();
    return TRUE;
  }
  const bool volume = option == PC_GAME_EFFECTS_VOLUME || option == PC_GAME_MUSIC_VOLUME;
  if (volume ? value < 1 || value > 7 : option != PC_GAME_SOUND_MODE || value < 0 || value > 2) {
    return FALSE;
  }
  pc::BE<int> settings[3];
  g_Shell.PassAudioSettingToIStudio(settings);
  settings[option] = value;
  g_Shell.SetupAudioSettings(settings);
  pcKeepGameOptions();
  return TRUE;
}

// Their values when last restored or kept.
static int s_known[PC_GAME_OPTION_COUNT];
static s8 s_knownButtons[PC_GAME_BUTTONS];

static s8 button(int i) { return g_Shell.m_buttons[i / 13][i % 13]; }

static void noteKnown() {
  for (int i = 0; i < PC_GAME_OPTION_COUNT; i++) {
    s_known[i] = pcGameOption(i);
  }
  for (int i = 0; i < PC_GAME_BUTTONS; i++) {
    s_knownButtons[i] = button(i);
  }
}

extern "C" void pcRestoreGameOptions(void) {
  pc::BE<int> settings[3];
  g_Shell.PassAudioSettingToIStudio(settings);
  bool sound = false;
  for (int i = 0; i < PC_GAME_OPTION_COUNT; i++) {
    const int value = pcStoredGameOption(i);
    if (value < 0 || value == pcGameOption(i)) {
      continue;
    }
    if (i <= PC_GAME_SOUND_MODE) {
      settings[i] = value;
      sound = true;
    } else if (i == PC_GAME_INVERT_LOOK) {
      g_Shell.m_options.m_settings[0] = value;
    } else if (i == PC_GAME_SUBTITLES) {
      g_Shell.m_subtitles = value;
    } else if (i == PC_GAME_LAYOUT) {
      g_Shell.m_currentControllerSetting = value;
    } else {
      g_Shell.m_options.m_settings[i - PC_GAME_CROSSHAIR + 1] = value;
    }
  }
  if (sound) {
    g_Shell.SetupAudioSettings(settings);
  }
  s8 buttons[PC_GAME_BUTTONS];
  if (pcStoredGameButtons(buttons)) {
    for (int i = 0; i < PC_GAME_BUTTONS; i++) {
      g_Shell.m_buttons[i / 13][i % 13] = buttons[i];
    }
  }
  noteKnown();
}

extern "C" void pcKeepGameOptions(void) {
  for (int i = 0; i < PC_GAME_OPTION_COUNT; i++) {
    if (pcGameOption(i) != s_known[i]) {
      pcStoreGameOption(i, pcGameOption(i));
    }
  }
  s8 buttons[PC_GAME_BUTTONS];
  bool changed = false;
  for (int i = 0; i < PC_GAME_BUTTONS; i++) {
    buttons[i] = button(i);
    changed = changed || buttons[i] != s_knownButtons[i];
  }
  if (changed) {
    pcStoreGameButtons(buttons);
  }
  noteKnown();
}

extern "C" void pcGetGameOptions(PCGameOptions* options) {
  options->valid = 1;
  options->difficulty = g_Shell.m_currentDifficulty;
  options->difficultyChosen = g_Shell.m_difficultyLocked;
  options->controllerLayout = g_Shell.m_currentControllerSetting;
  for (int i = 0; i < 4; i++) {
    for (int b = 0; b < 13; b++) {
      options->buttons[i][b] = g_Shell.m_buttons[i][b];
    }
    options->controller[i] = g_Shell.m_options.m_settings[i];
  }
  for (int i = 0; i < 3; i++) {
    options->sound[i] = g_Shell.m_audio.m_settings[i];
  }
  options->subtitles = g_Shell.m_subtitles;
}

extern "C" void OSReport(const char*, ...);

extern "C" void pcApplyCarriedGameOptions(void) {
  const PCGameOptions* options = pcCarriedGameOptions();
  if (options == 0) {
    return;
  }
  g_Shell.m_currentDifficulty = options->difficulty;
  g_Shell.m_difficultyLocked = options->difficultyChosen;
  g_Shell.m_currentControllerSetting = options->controllerLayout;
  pc::BE<int> sound[3];
  for (int i = 0; i < 4; i++) {
    for (int b = 0; b < 13; b++) {
      g_Shell.m_buttons[i][b] = options->buttons[i][b];
    }
    g_Shell.m_options.m_settings[i] = options->controller[i];
  }
  for (int i = 0; i < 3; i++) {
    sound[i] = options->sound[i];
  }
  g_Shell.SetupAudioSettings(sound);
  g_Shell.m_subtitles = options->subtitles;
  noteKnown();
  OSReport("level select: the game's options go with it: difficulty %d, controller layout %d, invert look %d, "
           "crosshair %d, vibration %d, sound %d %d %d, subtitles %d\n",
           options->difficulty, options->controllerLayout, options->controller[0], options->controller[1],
           options->controller[2], options->sound[0], options->sound[1], options->sound[2], options->subtitles);
}
