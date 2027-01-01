#include "settings_overlay.hpp"

#include "pad_devices.hpp"
#include "pad_play.hpp"

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_timer.h>

#include "bindings.hpp"
#include "cheats.hpp"
#include "focus_pause.hpp"
#include "game_layer.hpp"
#include "keycaps.hpp"
#include "menu_mouse.hpp"
#include "mouse.hpp"
#include "overlay_theme.hpp"
#include "prompts.hpp"
#include "quit_game.hpp"
#include "first_start.hpp"
#include "settings_legend.hpp"
#include "user_settings.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_scancode.h>
#include <aurora/gfx.h>  // aurora_get_fps
#include <aurora/imgui.h>  // aurora_imgui_add_texture
#include <imgui.h>
#include <imgui_internal.h>  // ImGui::ClearActiveID
#include <pc/game_options.h>
#include <pc/input.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace pc {
namespace {

using namespace theme;  // the colours and fonts: overlay_theme.hpp

// The pages, in the order a controller's LB and RB go through them. Controls holds two, each a tab inside it.
enum Page { kVideo, kSound, kKeyboardMouse, kController, kCheats, kPageCount };
struct Tab {
  const char* label;
  int first, last;  // its pages
};
constexpr Tab kTabs[] = {{"Video", kVideo, kVideo},
                         {"Sound", kSound, kSound},
                         {"Controls", kKeyboardMouse, kController},
                         {"Cheats", kCheats, kCheats}};
constexpr Tab kControlsTabs[] = {{"Keyboard and mouse", kKeyboardMouse, kKeyboardMouse},
                                 {"Controller", kController, kController}};

// Font sizes built into the atlas (pixels); the overlay picks the one nearest its scale.
constexpr float kFontSizes[] = {15, 18, 22, 27, 33, 40, 48};
constexpr int kFontCount = sizeof(kFontSizes) / sizeof(kFontSizes[0]);
ImFont* g_fonts[kFontCount]{};
ImFont* g_titleFonts[kFontCount]{};
ImFont* g_typeFonts[kFontCount]{};
int g_fontIndex = 0;  // the sizes in use

SDL_Window* g_window = nullptr;
OverlayOptions g_options;
std::atomic_bool g_toggle{false};  // F1
std::atomic_bool g_escape{false};  // Escape, to close
std::atomic_bool g_open{false};
int g_page = kVideo;       // the page shown
int g_wantPage = -1;       // the page to open
int g_wantControls = -1;   // the same for the tabs inside Controls, which are only drawn once Controls is open
std::atomic_bool g_originalPicked{false};
int g_focusPage = -1;  // the page whose first setting a controller is to start from, once it shows
bool g_pausedForIt = false;

// Rebinding. The key watch reads it: Escape then cancels the rebinding rather than closing the overlay.
std::atomic_int g_listenAction{-1};
int g_listenSlot = -1;
bool g_listenPad = false;   // for a controller's button
Uint64 g_listenUntil = 0;   // when listening for one gives up: a controller has no Esc
constexpr Uint64 kListenPadMs = 6000;
std::atomic_int g_padPressed{0};  // bits: 1 back, 2 the tab before, 4 the tab after, 8 remove
bool g_padRemove = false;         // this frame: the binding stood on is to go
bool g_uiBusy = false;            // a list was open or a widget held, as last drawn: B is for that
std::string g_note;  // the last thing done, shown at the bottom
// A mouse button was just bound: the overlay ignores that click (its release would press the button under the
// cursor, which is the one just bound: it would listen again, or a right-click remove the new binding) until every
// mouse button is up again.
bool g_swallowMouse = false;

// Tests (--ui-dump): an ImGui context of our own, drawn in software.
ImGuiContext* g_testContext = nullptr;
std::vector<unsigned char> g_atlas;  // RGBA
int g_atlasW = 0, g_atlasH = 0;
struct TestTexture {
  int width = 0, height = 0;
  std::vector<unsigned char> rgba;
};
std::vector<TestTexture> g_testTextures;  // overlayTexture's, from ImTextureID 2 on (1 is the font atlas)
struct Picture {
  int width = 0, height = 0;
  std::vector<float> rgba;  // premultiplied
  bool any = false;
  bool wanted = false;  // open, or asked for (ui=dump)
};
Picture g_lastPicture;
struct ScriptItem {
  int frame;
  std::string action;
};
std::vector<ScriptItem> g_script;
struct Click {
  float x;
  float y;
  int button;  // ImGui's: 0 left, 1 right; -1 only moves the pointer there (hover:X/Y)
};
std::vector<Click> g_clicks;  // pending scripted clicks, in picture pixels
int g_clickPhase = 0;
bool g_dumpNow = false;
bool g_askQuit = false;  // the Quit game button's question is up
int g_dumpEvery = 60;

// --- fonts and style ---

template <size_t N>
std::string fontPath(const char* const (&names)[N]) {
  const char* windir = std::getenv("WINDIR");
  const std::string fonts = std::string(windir != nullptr ? windir : "C:\\Windows") + "\\Fonts\\";
  for (const char* name : names) {
    std::error_code ec;
    if (std::filesystem::exists(fonts + name, ec)) {
      return fonts + name;
    }
  }
  return {};
}

void addFonts(ImGuiIO& io) {
  const std::string path = fontPath(kBodyFonts);
  const std::string typePath = fontPath(kTypeFonts);
  for (int i = 0; i < kFontCount; ++i) {
    // Latin-1 and the em dash (the Cheats page's level names).
    static const ImWchar kRanges[] = {0x0020, 0x00ff, 0x2014, 0x2014, 0};
    ImFontConfig config;
    config.OversampleH = 2;
    config.OversampleV = 1;
    config.GlyphRanges = kRanges;
    g_fonts[i] = path.empty() ? nullptr : io.Fonts->AddFontFromFileTTF(path.c_str(), kFontSizes[i], &config);
    if (g_fonts[i] == nullptr) {
      config.SizePixels = kFontSizes[i];
      g_fonts[i] = io.Fonts->AddFontDefault(&config);
    }
    g_typeFonts[i] =
        typePath.empty() ? nullptr : io.Fonts->AddFontFromFileTTF(typePath.c_str(), kFontSizes[i] * kTypeScale, &config);
    if (g_typeFonts[i] == nullptr) {
      g_typeFonts[i] = g_fonts[i];
    }
    const std::string& titlePath = typePath.empty() ? path : typePath;
    g_titleFonts[i] = titlePath.empty() ? g_fonts[i]
                                        : io.Fonts->AddFontFromFileTTF(titlePath.c_str(), kFontSizes[i] * kTitleScale,
                                                                       &config);
    if (g_titleFonts[i] == nullptr) {
      g_titleFonts[i] = g_fonts[i];
    }
  }
}

// How big the overlay is drawn: 1 at 1080 lines, 2 at 2160.
float uiScale() {
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  return std::clamp(std::min(size.y / 1080.0f, size.x / 1600.0f), 0.6f, 4.0f);
}

}  // namespace

ImFont* theme::typeFont() { return g_typeFonts[g_fontIndex]; }

void theme::heading(const char* text) {
  ImGui::Spacing();
  ImGui::PushFont(theme::typeFont());
  ImGui::PushStyleColor(ImGuiCol_Text, kInkBright);
  ImGui::TextUnformatted(text);
  ImGui::PopStyleColor();
  ImGui::PopFont();
  ImGui::Separator();
}

namespace {

int fontIndex(float scale) {
  const float want = 22.0f * scale;
  int best = 0;
  for (int i = 1; i < kFontCount; ++i) {
    if (std::fabs(kFontSizes[i] - want) < std::fabs(kFontSizes[best] - want)) {
      best = i;
    }
  }
  return best;
}

void applyStyle(float scale) {
  ImGuiStyle style;
  ImGui::StyleColorsDark(&style);
  style.WindowRounding = 4;
  style.FrameRounding = 3;
  style.GrabRounding = 3;
  style.TabRounding = 3;
  style.ChildRounding = 3;
  style.PopupRounding = 3;
  style.ScrollbarRounding = 3;
  style.WindowBorderSize = 1;
  style.FrameBorderSize = 1;  // the keys' thin metal rim round every field and button
  style.PopupBorderSize = 1;
  style.TabBorderSize = 0;
  style.TabBarBorderSize = 1;
  style.TabBarOverlineSize = 0;
  style.WindowPadding = {22, 18};
  style.FramePadding = {10, 6};
  style.ItemSpacing = {12, 9};
  style.ItemInnerSpacing = {8, 6};
  style.CellPadding = {8, 5};
  style.ScrollbarSize = 14;
  style.GrabMinSize = 9;  // narrow, so the cream grab hides little of the value under it
  style.WindowTitleAlign = {0.5f, 0.5f};
  ImVec4* c = style.Colors;
  c[ImGuiCol_Text] = kInk;
  c[ImGuiCol_TextDisabled] = kInkFaint;
  c[ImGuiCol_WindowBg] = kBack;
  c[ImGuiCol_ChildBg] = rgba(0, 0, 0, 0);
  c[ImGuiCol_PopupBg] = kPopup;
  c[ImGuiCol_Border] = kRimDim;
  c[ImGuiCol_BorderShadow] = rgba(0, 0, 0, 0);
  c[ImGuiCol_FrameBg] = kPanel;
  c[ImGuiCol_FrameBgHovered] = kPanelHover;
  c[ImGuiCol_FrameBgActive] = kPanelActive;
  c[ImGuiCol_TitleBg] = kBack;
  c[ImGuiCol_TitleBgActive] = kBack;
  c[ImGuiCol_CheckMark] = kCream;
  c[ImGuiCol_SliderGrab] = kInkDim;
  c[ImGuiCol_SliderGrabActive] = kCreamBright;
  c[ImGuiCol_Button] = kPanel;
  c[ImGuiCol_ButtonHovered] = kPanelHover;
  c[ImGuiCol_ButtonActive] = kPanelActive;
  c[ImGuiCol_Header] = kHeader;
  c[ImGuiCol_HeaderHovered] = kHeaderHover;
  c[ImGuiCol_HeaderActive] = kHeaderHover;
  c[ImGuiCol_Separator] = kLine;
  c[ImGuiCol_SeparatorHovered] = kRimDim;
  c[ImGuiCol_SeparatorActive] = kRim;
  c[ImGuiCol_Tab] = rgba(0, 0, 0, 0);  // a tab is a typed word; the open one is inverted, cream with black type
  c[ImGuiCol_TabHovered] = kPanelHover;
  c[ImGuiCol_TabSelected] = kCream;
  c[ImGuiCol_TabSelectedOverline] = kCream;
  c[ImGuiCol_TabDimmed] = rgba(0, 0, 0, 0);
  c[ImGuiCol_TabDimmedSelected] = kCream;
  c[ImGuiCol_TableHeaderBg] = kPanel;
  c[ImGuiCol_TableRowBg] = rgba(0, 0, 0, 0);
  c[ImGuiCol_TableRowBgAlt] = rgba(255, 255, 255, 0.025f);
  c[ImGuiCol_TableBorderLight] = kLine;
  c[ImGuiCol_TableBorderStrong] = kRimDim;
  c[ImGuiCol_ScrollbarBg] = rgba(0, 0, 0, 0.2f);
  c[ImGuiCol_ScrollbarGrab] = kRimDim;
  c[ImGuiCol_ScrollbarGrabHovered] = kRim;
  c[ImGuiCol_ScrollbarGrabActive] = kCream;
  c[ImGuiCol_NavCursor] = kCreamBright;
  c[ImGuiCol_TextSelectedBg] = rgba(222, 214, 192, 0.3f);
  c[ImGuiCol_ModalWindowDimBg] = rgba(0, 0, 0, 0.45f);
  style.ScaleAllSizes(scale);
  ImGui::GetStyle() = style;
}

// A key as the prompts draw the game's typewriter keys: a matte black face, round-ended, in a thin dull metal rim
// with a dark edge, its label in cream; lit (listened for), the face is cream and the label black.
void drawKey(ImDrawList* draw, ImVec2 min, ImVec2 max, const char* label, bool lit, bool hovered, bool dim = false) {
  const float h = max.y - min.y;
  const float edge = std::max(1.0f, h * 0.04f);
  const float ring = std::max(1.5f, h * 0.11f);
  const auto inset = [](ImVec2 a, float d) { return ImVec2{a.x + d, a.y + d}; };
  draw->AddRectFilled({min.x - edge, min.y - edge}, {max.x + edge, max.y + edge}, ImGui::GetColorU32(kKeyOutline),
                      h * 0.5f + edge);
  draw->AddRectFilled(min, max, ImGui::GetColorU32(lit ? kCreamBright : hovered ? kInkDim : kRim), h * 0.5f);
  const ImVec4 face = lit ? kCream : hovered ? kPanelHover : kPanel;
  draw->AddRectFilled(inset(min, ring), inset(max, -ring), ImGui::GetColorU32(face), h * 0.5f - ring);
  const ImVec2 size = ImGui::CalcTextSize(label);
  const ImVec4 ink = lit ? kInkOnCream : dim ? kInkDim : kInk;
  draw->AddText({std::floor((min.x + max.x - size.x) * 0.5f), std::floor((min.y + max.y - size.y) * 0.5f)},
                ImGui::GetColorU32(ink), label);
}

// --- opening and closing ---

void setOpen(bool open) {
  if (open == g_open) {
    return;
  }
  g_open = open;
  setBindingsBlocked(open);
  setMouseFreed(open);
  if (open) {
    // In play, the game's own pause screen opens, as when the window loses focus.
    g_pausedForIt = bindingsContext() == PC_INPUT_PLAY;
    if (g_pausedForIt) {
      owePause();
    }
    g_note.clear();
    g_focusPage = padInUse() ? g_page : -1;
  } else {
    if (g_pausedForIt) {
      cancelPause();  // if the game hadn't paused yet, it needn't now
    }
    g_pausedForIt = false;
    listenForInput(false);
    g_listenSlot = -1;
    g_listenAction = -1;
    cheatsPageHidden();  // cheats.cpp: Start's first click is forgotten
    g_askQuit = false;
  }
}

bool SDLCALL watchKeys(void*, SDL_Event* event) {
  if (event->type == SDL_EVENT_KEY_DOWN && !event->key.repeat) {
    if (event->key.scancode == SDL_SCANCODE_F1) {
      g_toggle = true;
    } else if (event->key.scancode == SDL_SCANCODE_ESCAPE && g_open && g_listenAction < 0) {
      g_escape = true;
    }
  }
  return true;
}

// --- settings widgets ---

// The last item's tooltip: what a setting is (over its name or its control), or one choice in an open list.
void helpTooltip(const char* help) {
  if (help != nullptr && help[0] != '\0' && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::BeginTooltip();  // as wide as the text, wrapping at 20 font heights
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 20);
    ImGui::TextUnformatted(help);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }
}

void helpMarker(const SettingInfo& info) { helpTooltip(info.help); }

void change(const SettingInfo& info, const std::string& value) {
  std::string why;
  if (!userSettings().set(info.key, value, &why)) {
    g_note = why;
  } else if (userSettings().restartNeeded(info.key)) {
    g_note = std::string(info.label) + ": takes effect when the game starts again.";
  } else {
    g_note.clear();
  }
}

std::string choiceLabel(const SettingInfo& info, const std::string& value) {
  if (std::string(info.key) == "resolution") {
    // Named with the picture's shape: the window's with Widescreen, else 4:3.
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    return resolutionLabel(value, size.y > 0 ? size.x / size.y : 0.0, userSettings().get("aspect") == "fill");
  }
  for (const SettingChoice& choice : info.choices) {
    if (value == choice.value) {
      return choice.label;
    }
  }
  if (std::string(info.key) == "preset" && value == "custom") {
    return "Custom";  // the settings match no preset
  }
  return value;
}

// One setting's row: its label on the left, its control on the right.
void settingRow(const SettingInfo& info, float labelWidth) {
  SettingsModel& model = userSettings();
  const std::string value = model.get(info.key);
  ImGui::PushID(info.key);
  ImGui::AlignTextToFramePadding();
  if (!info.enabled) {
    ImGui::TextDisabled("%s", info.label);
  } else {
    ImGui::TextUnformatted(info.label);
  }
  helpMarker(info);
  ImGui::SameLine(labelWidth);
  ImGui::BeginDisabled(!info.enabled);
  const float width = ImGui::GetFontSize() * 15;
  ImGui::SetNextItemWidth(width);
  switch (info.type) {
  case SettingType::Toggle: {
    bool on = value == "on";
    if (ImGui::Checkbox("##v", &on)) {
      change(info, on ? "on" : "off");
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(on ? "On" : "Off");
    break;
  }
  case SettingType::Number: {
    float n = static_cast<float>(model.number(info.key));
    const bool whole = info.step >= 1.0;
    const std::string format = std::string(whole ? "%.0f" : "%.2f") + info.suffix;
    if (ImGui::SliderFloat("##v", &n, static_cast<float>(info.min), static_cast<float>(info.max), format.c_str(),
                           ImGuiSliderFlags_AlwaysClamp)) {
      const double stepped = std::round(n / info.step) * info.step;
      char text[32];
      std::snprintf(text, sizeof text, whole ? "%.0f" : "%.2f", stepped);
      change(info, text);
    }
    break;
  }
  case SettingType::Choice: {
    const std::string current = choiceLabel(info, value);
    if (ImGui::BeginCombo("##v", current.c_str())) {
      bool listed = false;
      for (const SettingChoice& choice : info.choices) {
        const bool selected = value == choice.value;
        listed |= selected;
        if (ImGui::Selectable(choiceLabel(info, choice.value).c_str(), selected)) {
          change(info, choice.value);
        }
        helpTooltip(choice.help);
        if (selected) {
          ImGui::SetItemDefaultFocus();
        }
      }
      if (!listed) {
        ImGui::Selectable(current.c_str(), true);  // a value settings.ini has that isn't one of the choices
      }
      ImGui::EndCombo();
    }
    break;
  }
  }
  ImGui::EndDisabled();
  helpMarker(info);
  if (!info.enabled) {
    ImGui::SameLine();
    ImGui::TextDisabled("%s", info.disabledWhy);
  } else if (model.restartNeeded(info.key)) {
    ImGui::SameLine();
    ImGui::TextColored(kWarn, "Restart to apply");
  }
  ImGui::PopID();
}

// The game's own sound settings, as its Options screen has them: read from the game each frame and changed as that
// screen changes them (pc/game_options.h), so the two always agree.
struct GameSetting {
  int option;
  const char* label;
  const char* help;
};
constexpr GameSetting kGameSound[] = {
    {PC_GAME_EFFECTS_VOLUME, "Sound effects volume",
     "The game's own setting, the same as in its Options screen. Saved on its memory card."},
    {PC_GAME_MUSIC_VOLUME, "Music volume",
     "The game's own setting, the same as in its Options screen. Saved on its memory card."},
    {PC_GAME_SOUND_MODE, "Sound mode",
     "How the sound reaches your speakers. The game's own setting, the same as in its Options screen."},
};

constexpr GameSetting kGameSubtitles = {
    PC_GAME_SUBTITLES, "Subtitles",
    "The game's own setting, the same as in its Options screen. Saved on its memory card. When off, the game still shows "
    "some lines."};

// The game's Subtitles screen keeps its own copy of the switch while it is open (menu_mouse.hpp).
int gameOption(int option) {
  bool on = false;
  return option == PC_GAME_SUBTITLES && menuSubtitles(&on) ? on : pcGameOption(option);
}

bool setGameOption(int option, int value) {
  if (pcSetGameOption(option, value) == FALSE) {
    return false;
  }
  if (option == PC_GAME_SUBTITLES) {
    setMenuSubtitles(value != 0);
  }
  return true;
}

float sectionLabelWidth(const char* section) {
  float labelWidth = 0;
  for (const SettingInfo& info : SettingsModel::infos()) {
    if (std::strcmp(info.section, section) == 0) {
      labelWidth = std::max(labelWidth, ImGui::CalcTextSize(info.label).x);
    }
  }
  if (std::strcmp(section, "Sound") == 0) {
    for (const GameSetting& setting : kGameSound) {
      labelWidth = std::max(labelWidth, ImGui::CalcTextSize(setting.label).x);
    }
  }
  return labelWidth + ImGui::GetStyle().ItemSpacing.x * 3 + ImGui::GetStyle().WindowPadding.x;
}

void settingsSection(const char* section) {
  const float labelWidth = sectionLabelWidth(section);
  for (const SettingInfo& info : SettingsModel::infos()) {
    if (std::strcmp(info.section, section) == 0) {
      settingRow(info, labelWidth);
    }
  }
}

void gameSoundSection() {
  const float labelWidth = sectionLabelWidth("Sound");
  static const char* const kModes[] = {"Stereo", "Surround", "Mono"};
  static const char* const kModeHelp[] = {"", "Surround sound carried in two channels, for a receiver that decodes it.",
                                          ""};
  for (const GameSetting& setting : kGameSound) {
    const int value = pcGameOption(setting.option);
    if (value < 0) {
      continue;
    }
    ImGui::PushID(setting.option);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(setting.label);
    const auto help = [&] { helpTooltip(setting.help); };
    help();
    ImGui::SameLine(labelWidth);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 15);
    if (setting.option == PC_GAME_SOUND_MODE) {
      if (ImGui::BeginCombo("##v", value <= 2 ? kModes[value] : "?")) {
        for (int mode = 0; mode < 3; ++mode) {
          if (ImGui::Selectable(kModes[mode], mode == value) && mode != value) {
            pcSetGameOption(setting.option, mode);
          }
          helpTooltip(kModeHelp[mode]);
        }
        ImGui::EndCombo();
      }
    } else {
      // The game keeps 1 (silent) to 7 (full): six steps, shown as a share.
      int step = std::clamp(value, 1, 7) - 1;
      char format[16];
      std::snprintf(format, sizeof format, "%d%%%%", static_cast<int>(std::lround(step * 100.0 / 6.0)));
      if (ImGui::SliderInt("##v", &step, 0, 6, format, ImGuiSliderFlags_AlwaysClamp) && step + 1 != value) {
        pcSetGameOption(setting.option, step + 1);
      }
    }
    help();
    ImGui::PopID();
  }
}

// The game's own subtitles switch, then their language, the port's.
void subtitlesSection() {
  const float labelWidth = sectionLabelWidth("Subtitles");
  ImGui::PushID("game_subtitles");
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(kGameSubtitles.label);
  helpTooltip(kGameSubtitles.help);
  ImGui::SameLine(labelWidth);
  bool on = gameOption(kGameSubtitles.option) == 1;
  if (ImGui::Checkbox("##v", &on)) {
    setGameOption(kGameSubtitles.option, on ? 1 : 0);
  }
  helpTooltip(kGameSubtitles.help);
  ImGui::SameLine();
  ImGui::TextUnformatted(on ? "On" : "Off");
  ImGui::PopID();
  settingsSection("Subtitles");
}

// --- key bindings ---

constexpr int kSlots = kBindingSlots;

std::string actionKey(int action) {
  const BindingAction a = bindingAction(action);
  return std::string(a.play ? "play." : "menu.") + a.name;
}

void startListening(int action, int slot, bool pad = false) {
  g_listenAction = action;
  g_listenSlot = slot;
  g_listenPad = pad;
  listenForInput(true, pad);
  g_listenUntil = SDL_GetTicks() + kListenPadMs;
  g_note = pad ? std::string("Press a controller button for ") + bindingAction(action).label + ". Esc or a wait cancels."
               : std::string("Press a key or mouse button for ") + bindingAction(action).label + ". Esc cancels.";
}

void bindHeard(int input) {
  const int action = g_listenAction;
  const int slot = g_listenSlot;
  g_listenSlot = -1;
  g_listenAction = -1;
  if (action < 0) {
    return;
  }
  if (input == kCancelled) {
    g_note = "Not changed.";
    return;
  }
  if (input == kOverlayKey) {
    g_note = "F1 opens the settings: it can't be bound.";
    return;
  }
  if (input >= kInputMouse1 && input < kInputWheelUp) {
    g_swallowMouse = true;
  }
  std::vector<int> inputs = g_listenPad ? boundPadInputs(action) : boundInputs(action);
  inputs.erase(std::remove(inputs.begin(), inputs.end(), input), inputs.end());
  if (slot < static_cast<int>(inputs.size())) {
    inputs[slot] = input;
  } else {
    inputs.push_back(input);
  }
  (g_listenPad ? setBoundPadInputs : setBoundInputs)(action, inputs);
  g_note = bindingAction(action).label + std::string(": ") + inputLabel(input) + ".";
}

// Other actions in the same set the input is bound to.
std::string sharedWith(int action, int input, bool pad) {
  std::string names;
  const bool play = bindingAction(action).play;
  for (int other = 0; other < bindingCount(); ++other) {
    if (other == action || bindingAction(other).play != play) {
      continue;
    }
    const std::vector<int> inputs = pad ? boundPadInputs(other) : boundInputs(other);
    if (std::find(inputs.begin(), inputs.end(), input) != inputs.end()) {
      names += (names.empty() ? "" : ", ") + std::string(bindingAction(other).label);
    }
  }
  return names;
}

// pad: the controller's buttons (the Modern layout's), not the keys.
void bindingsTable(bool play, bool pad = false) {
  const auto boundNow = pad ? boundPadInputs : boundInputs;
  const auto defaultsOf = pad ? defaultPadInputs : defaultInputs;
  const auto bindTo = pad ? setBoundPadInputs : setBoundInputs;
  const float unit = ImGui::GetFontSize();
  const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit;
  if (!ImGui::BeginTable(pad ? (play ? "padplay" : "padmenu") : play ? "play" : "menu", kSlots + 2, flags)) {
    return;
  }
  ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, unit * 11);
  for (int slot = 0; slot < kSlots; ++slot) {
    ImGui::TableSetupColumn(slot == 0 ? (pad ? "Button" : "Key") : pad ? "Second button" : "Second key", ImGuiTableColumnFlags_WidthFixed,
                            unit * 9);
  }
  ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableHeadersRow();
  for (int action = 0; action < bindingCount(); ++action) {
    const BindingAction a = bindingAction(action);
    if (a.play != play || (pad && !padBindable(action))) {
      continue;
    }
    ImGui::PushID(action);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(a.label);
    if (a.help[0] != '\0' && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("%s", a.help);
    }
    const std::vector<int> inputs = boundNow(action);
    std::string shared;  // "Left Mouse Button also Fire; ..."
    std::string sharedShort;  // "also Fire", when one key is shared
    int sharedKeys = 0;
    for (int slot = 0; slot < kSlots; ++slot) {
      ImGui::TableNextColumn();
      ImGui::PushID(slot);
      const bool listening = g_listenAction == action && g_listenSlot == slot && g_listenPad == pad;
      const bool bound = slot < static_cast<int>(inputs.size());
      const bool addable = slot == static_cast<int>(inputs.size());
      std::string text = listening ? pad ? "Press a button..." : "Press a key..." : bound ? inputLabel(inputs[slot]) : addable ? "+" : "";
      if (!bound && !addable && !listening) {
        ImGui::PopID();
        continue;
      }
      // A name too long for the button loses its "Button": "Middle Mouse", "Mouse 4". The tooltip has it whole.
      const float width = unit * 8.5f;
      const bool shortened = bound && ImGui::CalcTextSize(text.c_str()).x > width - ImGui::GetStyle().FramePadding.x * 2;
      if (shortened) {
        for (const char* word : {" Button", "Button "}) {
          const size_t at = text.find(word);
          if (at != std::string::npos) {
            text.erase(at, std::strlen(word));
          }
        }
      }
      // Drawn as the prompts' keys; the one listened for is lit.
      const bool pressed = ImGui::InvisibleButton("##key", {width, ImGui::GetFrameHeight()}, ImGuiButtonFlags_EnableNav);
      drawKey(ImGui::GetWindowDrawList(), ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), text.c_str(), listening,
              ImGui::IsItemHovered() || ImGui::IsItemActive(), !bound && !listening);
      if (pressed && !listening) {
        startListening(action, slot, pad);
      }
      if (bound && ImGui::IsItemHovered()) {
        const std::string how = padInUse() ? padInputLabel(kInputPad0 + SDL_GAMEPAD_BUTTON_SOUTH) + " to change, " +
                                                 padInputLabel(kInputPad0 + SDL_GAMEPAD_BUTTON_WEST) + " to remove"
                                           : std::string("Click to change, right-click to remove");
        ImGui::SetTooltip("%s%s%s", shortened ? inputLabel(inputs[slot]).c_str() : "", shortened ? "\n" : "",
                          how.c_str());
      }
      if (bound && ((ImGui::IsItemClicked(ImGuiMouseButton_Right) && !g_swallowMouse) ||
                    (g_padRemove && ImGui::IsItemFocused()))) {
        g_padRemove = false;
        std::vector<int> kept = inputs;
        kept.erase(kept.begin() + slot);
        bindTo(action, kept);
        g_note = std::string(a.label) + ": removed " + inputLabel(inputs[slot]) + ".";
      }
      if (bound) {
        const std::string with = sharedWith(action, inputs[slot], pad);
        if (!with.empty()) {
          shared += (shared.empty() ? "" : "; ") + inputLabel(inputs[slot]) + " also " + with;
          sharedShort = "also " + with;
          ++sharedKeys;
        }
      }
      ImGui::PopID();
    }
    ImGui::TableNextColumn();
    if (inputs != defaultsOf(action)) {
      if (ImGui::SmallButton("Default")) {
        bindTo(action, defaultsOf(action));
        g_note = std::string(a.label) + ": back to its default.";
      }
      ImGui::SameLine();
    }
    if (!shared.empty()) {
      // The column is what's left of the window: one shared key says only "also Fire" (the tooltip says which key),
      // and a longer note wraps.
      ImGui::AlignTextToFramePadding();
      ImGui::PushStyleColor(ImGuiCol_Text, kInkDim);
      ImGui::TextWrapped("%s", sharedKeys == 1 ? sharedShort.c_str() : shared.c_str());
      ImGui::PopStyleColor();
      if (sharedKeys == 1 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("%s", shared.c_str());
      }
    }
    ImGui::PopID();
  }
  ImGui::EndTable();
}

// --- the window ---

// The Quit game button's question: YES quits as closing the window does (quit_game.hpp), NO (or Esc) goes back.
void quitQuestion() {
  constexpr const char* kId = "##quitgame";
  if (g_askQuit && !ImGui::IsPopupOpen(kId)) {
    ImGui::OpenPopup(kId);
  }
  const ImVec2 centre{ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f};
  ImGui::SetNextWindowPos(centre, ImGuiCond_Always, {0.5f, 0.5f});
  if (!ImGui::BeginPopupModal(kId, nullptr,
                              ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                                  ImGuiWindowFlags_NoSavedSettings)) {
    return;
  }
  if (!g_askQuit) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  ImGui::PushFont(typeFont());
  ImGui::TextColored(kInkBright, "QUIT THE GAME?");
  ImGui::PopFont();
  const int context = bindingsContext();
  if (context == PC_INPUT_PLAY || context == PC_INPUT_PAUSE) {
    ImGui::TextColored(kInk, "Progress since your last save is lost.");
  }
  ImGui::Spacing();
  ImGui::Spacing();
  const float w = ImGui::GetFontSize() * 6;
  ImGui::PushFont(typeFont());
  if (ImGui::Button("YES", {w, 0})) {
    g_askQuit = false;
    requestQuit("the settings");
  }
  ImGui::SameLine();
  if (ImGui::Button("NO", {w, 0})) {
    g_askQuit = false;
  }
  ImGui::SetItemDefaultFocus();
  ImGui::PopFont();
  if (!g_askQuit) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

// One page of settings, down to the footer.
void drawPage(int page, float footer) {
  g_page = page;
  // Flattened: the D-pad goes on from the page's last setting to the buttons under it, and back.
  ImGui::BeginChild("page", {0, -footer}, ImGuiChildFlags_NavFlattened);
  if (g_focusPage == page) {
    // SetKeyboardFocusHere, but only to stand on the setting: that would open a slider for typing.
    g_focusPage = -1;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    ImGui::SetNavWindow(g.CurrentWindow);
    ImGui::NavMoveRequestSubmit(ImGuiDir_None, ImGuiDir_Down,
                                ImGuiNavMoveFlags_IsTabbing | ImGuiNavMoveFlags_FocusApi,
                                ImGuiScrollFlags_KeepVisibleEdgeY);
    g.NavTabbingDir = 1;
    g.NavTabbingCounter = 1;
  }
  ImGui::Spacing();
  switch (page) {
  case kVideo:
    settingsSection("Video");
    break;
  case kSound:
    theme::heading("The game's sound (also in its Options screen)");
    gameSoundSection();
    theme::heading("After the game's mix");
    settingsSection("Sound");
    theme::heading("Subtitles");
    subtitlesSection();
    break;
  case kKeyboardMouse:
    theme::heading("Mouse");
    settingsSection("Controls");
    if (pcGameOption(PC_GAME_INVERT_LOOK) == 1) {
      ImGui::TextColored(kInkDim, "The game's own Invert look is on too: it turns the mouse over as well.");
    }
    theme::heading("Keys while playing");
    bindingsTable(true);
    theme::heading("Keys in the menus and on the pause screen");
    ImGui::TextColored(kInkDim, "These stand for the GameCube buttons the screens name.");
    bindingsTable(false);
    ImGui::Spacing();
    if (ImGui::Button("Reset all keys to their defaults")) {
      resetBindings();
      g_note = "Every key is back to its default.";
    }
    break;
  case kController: {
    const std::string name = padName(), unknown = unknownPadName();
    theme::heading("Your controller");
    ImGui::TextColored(name.empty() ? kInkDim : kInk, "%s",
                       name.empty() ? "No controller found: plug one in, or pair it with Windows." : name.c_str());
    if (!unknown.empty()) {
      ImGui::TextColored(kWarn, "%s isn't recognised. docs/SETTINGS.md says how to add it.", unknown.c_str());
    }
    settingsSection("Controller");
    if (userSettings().get("pad_layout") != "modern" || gameCubePad()) {
      ImGui::Spacing();
      ImGui::TextColored(kInkDim, "The buttons are the game's own: Options, Controller in its menus.");
      break;
    }
    theme::heading("Sticks and aiming");
    settingsSection("ControllerModern");
    if (pcGameOption(PC_GAME_INVERT_LOOK) == 1) {
      ImGui::TextColored(kInkDim, "The game's own Invert look is on too: it turns the stick over as well.");
    }
    theme::heading("Buttons while playing");
    bindingsTable(true, true);
    ImGui::Spacing();
    ImGui::TextColored(kInkDim, "The menus and the pause screen use the buttons they show.");
    ImGui::Spacing();
    if (ImGui::Button("Reset all buttons to their defaults")) {
      resetPadBindings();
      g_note = "Every button is back to its default.";
    }
    break;
  }
  case kCheats:
    drawCheatsPage();  // cheats.cpp
    break;
  }
  ImGui::EndChild();
}

// A row of tabs: typed words, the open one inverted, black type on cream. drawTab draws the open one's inside; `want` is
// a page whose tab to open, or -1.
template <size_t N, typename DrawTab>
void tabRow(const char* id, const Tab (&tabs)[N], int want, DrawTab drawTab) {
  ImGui::PushFont(typeFont());
  const bool tabBar = ImGui::BeginTabBar(id);
  ImGui::PopFont();
  if (!tabBar) {
    return;
  }
  // The tab ImGui draws as open this frame: its choice made last frame, taken when the first tab is laid out.
  const ImGuiTabBar* bar = ImGui::GetCurrentTabBar();
  const ImGuiID openId = bar->NextSelectedTabId != 0 ? bar->NextSelectedTabId : bar->SelectedTabId;
  for (const Tab& tab : tabs) {
    const bool wanted = want >= tab.first && want <= tab.last;
    const bool open = openId != 0 ? ImGui::GetID(tab.label) == openId : &tab == tabs;
    ImGui::PushFont(typeFont());
    ImGui::PushStyleColor(ImGuiCol_Text, open ? kInkOnCream : kInkDim);
    const bool selected = ImGui::BeginTabItem(tab.label, nullptr, wanted ? ImGuiTabItemFlags_SetSelected : 0);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    if (selected) {
      drawTab(tab);
      ImGui::EndTabItem();
    }
  }
  ImGui::EndTabBar();
}

void drawWindow(float scale) {
  ImGuiIO& io = ImGui::GetIO();
  const ImVec2 size{std::min(io.DisplaySize.x * 0.92f, 1180 * scale), std::min(io.DisplaySize.y * 0.9f, 820 * scale)};
  ImGui::SetNextWindowSize(size, ImGuiCond_Always);
  ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
  ImGui::SetNextWindowBgAlpha(kBack.w);
  // Darken the game behind it.
  ImGui::GetBackgroundDrawList()->AddRectFilled({0, 0}, io.DisplaySize, kDimBehind);
  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar;
  if (!ImGui::Begin("Settings##pc", nullptr, flags)) {
    ImGui::End();
    return;
  }
  ImGui::PushFont(g_titleFonts[g_fontIndex]);
  ImGui::PushStyleColor(ImGuiCol_Text, kInkBright);
  ImGui::TextUnformatted("SETTINGS");
  ImGui::PopStyleColor();
  ImGui::PopFont();
  ImGui::SameLine();
  {
    const std::string closes =
        padInUse() ? padInputLabel(kInputPad0 + SDL_GAMEPAD_BUTTON_EAST) + " closes, " +
                         padInputLabel(kInputPad0 + SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) + " and " +
                         padInputLabel(kInputPad0 + SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) + " change tab"
                   : std::string("F1 or Esc closes");
    const std::string hintText = closes + "  -  changes are saved at once";
    const char* hint = hintText.c_str();
    const float w = ImGui::CalcTextSize(hint).x;
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - w);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ImGui::GetTextLineHeight() * 0.6f));
    ImGui::TextColored(kInkDim, "%s", hint);
  }
  ImGui::Spacing();
  const float footer = ImGui::GetFrameHeightWithSpacing() * 1.6f;
  if (g_wantPage >= 0) {
    g_wantControls = g_wantPage;
  }
  tabRow("tabs", kTabs, g_wantPage, [&](const Tab& tab) {
    if (tab.first == tab.last) {
      drawPage(tab.first, footer);
      return;
    }
    // What the keyboard and mouse and the controller share, above their tabs.
    ImGui::Spacing();
    settingsSection("Layout");
    ImGui::Spacing();
    const int want = g_wantControls;
    g_wantControls = -1;
    tabRow("controls", kControlsTabs, want, [&](const Tab& inner) { drawPage(inner.first, footer); });
  });
  g_wantPage = -1;
  ImGui::Separator();
  if (!g_note.empty()) {
    ImGui::TextColored(listeningForInput() ? kInkBright : kInk, "%s", g_note.c_str());
  } else if (userSettings().anyRestartNeeded()) {
    ImGui::TextColored(kWarn, "Some changes take effect when the game starts again.");
  } else {
    ImGui::TextColored(kInkDim, padInUse() ? "Move to a setting to see what it does."
                                                           : "Hover over a setting or a choice to see what it does.");
  }
  {
    const char* label = "Close";
    const char* quitLabel = "Quit game";
    const float pad = ImGui::GetStyle().FramePadding.x * 4;
    const float w = ImGui::CalcTextSize(label).x + pad;
    const float qw = ImGui::CalcTextSize(quitLabel).x + pad;
    // Bug fixes, on every tab: one switch for all of them.
    const SettingInfo& fixes = *SettingsModel::info("bug_fixes");
    const float quitX = ImGui::GetWindowContentRegionMax().x - w - ImGui::GetStyle().ItemSpacing.x - qw;
    const float fixesWidth =
        ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(fixes.label).x;
    ImGui::SameLine(quitX - fixesWidth - ImGui::GetStyle().ItemSpacing.x * 3);
    bool fixesOn = userSettings().on(fixes.key);
    if (ImGui::Checkbox(fixes.label, &fixesOn)) {
      change(fixes, fixesOn ? "on" : "off");
    }
    helpMarker(fixes);
    ImGui::SameLine(quitX);
    if (ImGui::Button(quitLabel, {qw, 0})) {
      g_askQuit = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(label, {w, 0})) {
      g_toggle = true;
    }
  }
  quitQuestion();
  ImGui::End();
}

// A note on the controller layout screens.
void drawHints(float scale) {
  ImGuiIO& io = ImGui::GetIO();
  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
                                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_AlwaysAutoResize;
  if (controllerScreenShown() && keyboardPrompts()) {
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.035f}, ImGuiCond_Always, {0.5f, 0.0f});
    ImGui::SetNextWindowBgAlpha(0.88f);
    if (ImGui::Begin("##controllernote", nullptr, flags)) {
      ImGui::PushFont(typeFont());
      ImGui::TextColored(kInkBright, "These layouts are for a controller.");
      ImGui::PopFont();
      ImGui::TextUnformatted("Your keyboard and mouse keys are in Settings (F1) > Controls.");
    }
    ImGui::End();
  }
  // The first start's question (first_start.hpp), before the game starts.
}

std::atomic_bool g_fpsCounter = false;

// The frame rate, small in the top right corner, where the game draws nothing. Aurora counts the frames presented in
// the last second (redrawn ones too); the number changes twice a second, so it can be read.
void drawFpsCounter(float scale) {
  if (!g_fpsCounter.load(std::memory_order_relaxed)) {
    return;
  }
  static auto last = std::chrono::steady_clock::time_point{};
  static int shown = 0;
  const auto now = std::chrono::steady_clock::now();
  if (now - last >= std::chrono::milliseconds(500)) {
    shown = static_cast<int>(std::lround(aurora_get_fps()));
    last = now;
  }
  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
                                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_AlwaysAutoResize;
  ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x - 10 * scale, 8 * scale}, ImGuiCond_Always, {1.0f, 0.0f});
  ImGui::SetNextWindowBgAlpha(0.55f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8 * scale, 3 * scale});
  if (ImGui::Begin("##fps", nullptr, flags)) {
    ImGui::PushFont(typeFont());
    ImGui::TextColored(kInkBright, "%d", shown);
    ImGui::SameLine();
    ImGui::TextColored(kInkDim, "FPS");
    ImGui::PopFont();
  }
  ImGui::End();
  ImGui::PopStyleVar();
}

void buildUi() {
  // ImGui's own use of a controller's X, its window menu, would take the focus from the setting stood on.
  if (ImGuiContext& g = *ImGui::GetCurrentContext(); g.NavWindowingTarget != nullptr && g.NavWindowingToggleLayer) {
    g.NavWindowingTarget = g.NavWindowingTargetAnim = nullptr;
    g.NavWindowingToggleLayer = false;
  }
  const float scale = uiScale();
  static float lastScale = 0;
  if (scale != lastScale) {
    applyStyle(scale);
    lastScale = scale;
  }
  ImGuiIO& io = ImGui::GetIO();
  // While listening for a key, Space and Enter mustn't press the button that has the keyboard's focus.
  if (listeningForInput()) {
    io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
  } else {
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  }
  if (g_swallowMouse) {
    ImGui::ClearActiveID();  // the press began on a button: its release mustn't press it
  }
  g_fontIndex = fontIndex(scale);
  ImGui::PushFont(g_fonts[g_fontIndex]);
  if (g_open) {
    drawWindow(scale);
  } else {
    drawHints(scale);
  }
  g_uiBusy = g_open && (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) ||
                        ImGui::IsAnyItemActive());
  drawFpsCounter(scale);
  ImGui::PopFont();
  if (g_swallowMouse && !ImGui::IsAnyMouseDown()) {
    g_swallowMouse = false;
  }
}

// --- tests: the script and the software drawing ---

bool parseAction(const std::string& text, int* action, int* slot) {
  // SET.ACTION[:SLOT]
  const size_t dot = text.find('.');
  if (dot == std::string::npos) {
    return false;
  }
  const std::string set = text.substr(0, dot);
  std::string name = text.substr(dot + 1);
  *slot = 0;
  const size_t colon = name.find(':');
  if (colon != std::string::npos) {
    *slot = std::atoi(name.c_str() + colon + 1);
    name.resize(colon);
  }
  if (set != "play" && set != "menu") {
    return false;
  }
  *action = findBinding(name.c_str(), set == "play");
  return *action >= 0 && *slot >= 0 && *slot < kSlots;
}

void runScript(const std::string& item) {
  std::fprintf(stderr, "ui: %s\n", item.c_str());
  if (item == "open") {
    setOpen(true);
  } else if (item == "close") {
    setOpen(false);
  } else if (item.rfind("tab:", 0) == 0) {
    const auto find = [&](const auto& tabs) {
      for (const Tab& tab : tabs) {
        if (item.substr(4) == tab.label) {
          g_wantPage = tab.first;
        }
      }
    };
    find(kTabs);
    find(kControlsTabs);
  } else if (item.rfind("click:", 0) == 0 || item.rfind("rclick:", 0) == 0 || item.rfind("hover:", 0) == 0) {
    const bool right = item[0] == 'r';
    const bool hover = item[0] == 'h';
    float x = 0, y = 0;
    if (std::sscanf(item.c_str() + (right ? 7 : 6), "%f/%f", &x, &y) == 2) {
      g_clicks.push_back({x, y, hover ? -1 : right ? 1 : 0});
    }
  } else if (item.rfind("set:", 0) == 0) {
    const size_t eq = item.find('=');
    const SettingInfo* info = eq == std::string::npos ? nullptr : SettingsModel::info(item.substr(4, eq - 4));
    if (info != nullptr) {
      change(*info, item.substr(eq + 1));
      std::fprintf(stderr, "ui: %s is %s%s\n", info->key, userSettings().get(info->key).c_str(),
                   g_note.empty() ? "" : (" (" + g_note + ")").c_str());
    }
  } else if (item.rfind("game:", 0) == 0) {
    // game:OPTION=VALUE, OPTION 0 effects, 1 music, 2 sound mode, 4 subtitles (pc/game_options.h), as the overlay changes it
    int option = -1, value = -1;
    if (std::sscanf(item.c_str() + 5, "%d=%d", &option, &value) == 2) {
      const bool ok = setGameOption(option, value);
      std::fprintf(stderr, "ui: game option %d is %d%s\n", option, pcGameOption(option), ok ? "" : " (refused)");
    }
  } else if (item.rfind("rebind:", 0) == 0) {
    int action = 0, slot = 0;
    if (parseAction(item.substr(7), &action, &slot)) {
      startListening(action, slot);
    }
  } else if (item.rfind("hear:", 0) == 0) {
    hearInput(inputFromName(item.substr(5)));
  } else if (item.rfind("clear:", 0) == 0) {
    int action = 0, slot = 0;
    if (parseAction(item.substr(6), &action, &slot)) {
      std::vector<int> inputs = boundInputs(action);
      if (slot < static_cast<int>(inputs.size())) {
        inputs.erase(inputs.begin() + slot);
        setBoundInputs(action, inputs);
      }
    }
  } else if (item == "reset-keys") {
    resetBindings();
  } else if (item == "reset-settings") {
    userSettings().resetAll();
  } else if (item == "dump") {
    g_dumpNow = true;
  } else if (item == "quit") {
    g_askQuit = g_open;  // the Quit game button
  } else if (item == "quit:no" || item == "quit:yes") {
    if (g_askQuit) {
      g_askQuit = false;
      if (item == "quit:yes") {
        requestQuit("the settings");
      }
    }
  }
}

// Draws ImGui's triangles into the picture: bilinear-free (nearest) texture lookups are enough for its font atlas.
void rasterize(const ImDrawData* data, Picture& pic) {
  pic.width = static_cast<int>(data->DisplaySize.x);
  pic.height = static_cast<int>(data->DisplaySize.y);
  pic.rgba.assign(static_cast<size_t>(pic.width) * pic.height * 4, 0.0f);
  pic.any = data->CmdListsCount > 0;
  for (int l = 0; l < data->CmdListsCount; ++l) {
    const ImDrawList* list = data->CmdLists[l];
    for (const ImDrawCmd& cmd : list->CmdBuffer) {
      if (cmd.UserCallback != nullptr) {
        continue;
      }
      // The font atlas (nearest) or one of overlayTexture's pictures (bilinear, as the GPU draws them).
      const TestTexture* picture = nullptr;
      if (const auto id = static_cast<size_t>(cmd.GetTexID()); id >= 2 && id - 2 < g_testTextures.size()) {
        picture = &g_testTextures[id - 2];
      }
      const int cx0 = std::max(0, static_cast<int>(cmd.ClipRect.x));
      const int cy0 = std::max(0, static_cast<int>(cmd.ClipRect.y));
      const int cx1 = std::min(pic.width, static_cast<int>(std::ceil(cmd.ClipRect.z)));
      const int cy1 = std::min(pic.height, static_cast<int>(std::ceil(cmd.ClipRect.w)));
      for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
        const ImDrawVert* v[3];
        for (int k = 0; k < 3; ++k) {
          v[k] = &list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[cmd.IdxOffset + i + k]];
        }
        const float area = (v[1]->pos.x - v[0]->pos.x) * (v[2]->pos.y - v[0]->pos.y) -
                           (v[1]->pos.y - v[0]->pos.y) * (v[2]->pos.x - v[0]->pos.x);
        if (std::fabs(area) < 1e-6f) {
          continue;
        }
        const int x0 = std::max(cx0, static_cast<int>(std::floor(std::min({v[0]->pos.x, v[1]->pos.x, v[2]->pos.x}))));
        const int x1 = std::min(cx1, static_cast<int>(std::ceil(std::max({v[0]->pos.x, v[1]->pos.x, v[2]->pos.x}))));
        const int y0 = std::max(cy0, static_cast<int>(std::floor(std::min({v[0]->pos.y, v[1]->pos.y, v[2]->pos.y}))));
        const int y1 = std::min(cy1, static_cast<int>(std::ceil(std::max({v[0]->pos.y, v[1]->pos.y, v[2]->pos.y}))));
        for (int y = y0; y < y1; ++y) {
          for (int x = x0; x < x1; ++x) {
            const float px = x + 0.5f, py = y + 0.5f;
            float w[3];
            for (int k = 0; k < 3; ++k) {
              const ImDrawVert* a = v[(k + 1) % 3];
              const ImDrawVert* b = v[(k + 2) % 3];
              w[k] = ((b->pos.x - a->pos.x) * (py - a->pos.y) - (b->pos.y - a->pos.y) * (px - a->pos.x)) / area;
            }
            if (w[0] < 0 || w[1] < 0 || w[2] < 0) {
              continue;
            }
            float color[4] = {0, 0, 0, 0};
            float u = 0, t = 0;
            for (int k = 0; k < 3; ++k) {
              const ImU32 c = v[k]->col;
              color[0] += w[k] * ((c >> IM_COL32_R_SHIFT) & 0xff) / 255.0f;
              color[1] += w[k] * ((c >> IM_COL32_G_SHIFT) & 0xff) / 255.0f;
              color[2] += w[k] * ((c >> IM_COL32_B_SHIFT) & 0xff) / 255.0f;
              color[3] += w[k] * ((c >> IM_COL32_A_SHIFT) & 0xff) / 255.0f;
              u += w[k] * v[k]->uv.x;
              t += w[k] * v[k]->uv.y;
            }
            if (picture != nullptr) {
              const float fu = u * picture->width - 0.5f, fv = t * picture->height - 0.5f;
              const int iu = static_cast<int>(std::floor(fu)), iv = static_cast<int>(std::floor(fv));
              float texel[4]{};
              for (int k = 0; k < 4; ++k) {
                const int tu = std::clamp(iu + (k & 1), 0, picture->width - 1);
                const int tv = std::clamp(iv + (k >> 1), 0, picture->height - 1);
                const float w = (k & 1 ? fu - iu : 1.0f - (fu - iu)) * (k >> 1 ? fv - iv : 1.0f - (fv - iv));
                for (int c = 0; c < 4; ++c) {
                  texel[c] += w * picture->rgba[(static_cast<size_t>(tv) * picture->width + tu) * 4 + c];
                }
              }
              for (int c = 0; c < 4; ++c) {
                color[c] *= texel[c] / 255.0f;
              }
            } else {
              const int tx = std::clamp(static_cast<int>(u * g_atlasW), 0, g_atlasW - 1);
              const int ty = std::clamp(static_cast<int>(t * g_atlasH), 0, g_atlasH - 1);
              const unsigned char* texel = &g_atlas[(static_cast<size_t>(ty) * g_atlasW + tx) * 4];
              for (int c = 0; c < 4; ++c) {
                color[c] *= texel[c] / 255.0f;
              }
            }
            float* p = &pic.rgba[(static_cast<size_t>(y) * pic.width + x) * 4];
            const float a = color[3];
            for (int c = 0; c < 3; ++c) {
              p[c] = color[c] * a + p[c] * (1 - a);
            }
            p[3] = a + p[3] * (1 - a);
          }
        }
      }
    }
  }
}

void testFrame(int frame) {
  ImGui::SetCurrentContext(g_testContext);
  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = {static_cast<float>(g_options.dumpWidth), static_cast<float>(g_options.dumpHeight)};
  io.DeltaTime = 1.0f / 60.0f;
  // A scripted click: move there, press, release, over three frames.
  if (!g_clicks.empty()) {
    const Click click = g_clicks.front();
    io.AddMousePosEvent(click.x, click.y);
    if (click.button < 0) {
      g_clickPhase = 2;  // a hover: the pointer stays there, nothing pressed
    } else if (g_clickPhase == 1) {
      io.AddMouseButtonEvent(click.button, true);
    } else if (g_clickPhase == 2) {
      io.AddMouseButtonEvent(click.button, false);
    }
    if (++g_clickPhase == 3) {
      g_clickPhase = 0;
      g_clicks.erase(g_clicks.begin());
    }
  }
  // The script's virtual controller, as ImGui's SDL backend would hand over a real one.
  if (virtualPadAttached()) {
    static const struct {
      int button;
      ImGuiKey key;
    } kNav[] = {{SDL_GAMEPAD_BUTTON_SOUTH, ImGuiKey_GamepadFaceDown},
                {SDL_GAMEPAD_BUTTON_EAST, ImGuiKey_GamepadFaceRight},
                {SDL_GAMEPAD_BUTTON_WEST, ImGuiKey_GamepadFaceLeft},
                {SDL_GAMEPAD_BUTTON_NORTH, ImGuiKey_GamepadFaceUp},
                {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, ImGuiKey_GamepadL1},
                {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, ImGuiKey_GamepadR1},
                {SDL_GAMEPAD_BUTTON_DPAD_UP, ImGuiKey_GamepadDpadUp},
                {SDL_GAMEPAD_BUTTON_DPAD_DOWN, ImGuiKey_GamepadDpadDown},
                {SDL_GAMEPAD_BUTTON_DPAD_LEFT, ImGuiKey_GamepadDpadLeft},
                {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, ImGuiKey_GamepadDpadRight}};
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    for (const auto& nav : kNav) {
      io.AddKeyEvent(nav.key, padNavigates() && virtualPadHolds(nav.button));
    }
  }
  ImGui::NewFrame();
  buildUi();
  ImGui::Render();
  if (frame % g_dumpEvery == 0) {
    g_lastPicture.wanted = g_open || g_dumpNow || firstStartOpen();
    if (g_lastPicture.wanted) {
      rasterize(ImGui::GetDrawData(), g_lastPicture);
    }
    g_dumpNow = false;
  }
  ImGui::SetCurrentContext(nullptr);
}

void writePicture(int frame, const unsigned char* game, unsigned gw, unsigned gh) {
  Picture& ui = g_lastPicture;
  if (ui.width == 0 || !ui.wanted) {
    return;
  }
  ui.wanted = false;
  keycaps::Image out;
  out.width = ui.width;
  out.height = ui.height;
  out.rgba.resize(static_cast<size_t>(out.width) * out.height * 4);
  // The game's picture as the window shows it: its shape kept, black bars around.
  const float s = std::min(static_cast<float>(out.width) / gw, static_cast<float>(out.height) / gh);
  const float ox = (out.width - gw * s) * 0.5f;
  const float oy = (out.height - gh * s) * 0.5f;
  for (int y = 0; y < out.height; ++y) {
    for (int x = 0; x < out.width; ++x) {
      float base[3] = {0, 0, 0};
      const float fx = (x + 0.5f - ox) / s - 0.5f;
      const float fy = (y + 0.5f - oy) / s - 0.5f;
      if (fx >= -0.5f && fy >= -0.5f && fx < gw - 0.5f && fy < gh - 0.5f) {
        const int ix = std::clamp(static_cast<int>(std::floor(fx)), 0, static_cast<int>(gw) - 1);
        const int iy = std::clamp(static_cast<int>(std::floor(fy)), 0, static_cast<int>(gh) - 1);
        const int jx = std::min(ix + 1, static_cast<int>(gw) - 1);
        const int jy = std::min(iy + 1, static_cast<int>(gh) - 1);
        const float ax = std::clamp(fx - ix, 0.0f, 1.0f), ay = std::clamp(fy - iy, 0.0f, 1.0f);
        for (int c = 0; c < 3; ++c) {
          const auto at = [&](int px, int py) { return game[(static_cast<size_t>(py) * gw + px) * 4 + c] / 255.0f; };
          base[c] = (at(ix, iy) * (1 - ax) + at(jx, iy) * ax) * (1 - ay) + (at(ix, jy) * (1 - ax) + at(jx, jy) * ax) * ay;
        }
      }
      const float* p = &ui.rgba[(static_cast<size_t>(y) * ui.width + x) * 4];
      unsigned char* o = &out.rgba[(static_cast<size_t>(y) * out.width + x) * 4];
      for (int c = 0; c < 3; ++c) {
        o[c] = static_cast<unsigned char>(std::clamp(p[c] + base[c] * (1 - p[3]), 0.0f, 1.0f) * 255 + 0.5f);
      }
      o[3] = 255;
    }
  }
  const std::vector<uint8_t> png = keycaps::encodePng(out);
  char name[40];
  std::snprintf(name, sizeof name, "ui_%06d.png", frame);
  std::ofstream file(std::filesystem::path(g_options.dumpDir) / name, std::ios::binary);
  file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
}

}  // namespace

void addOverlayFonts() {
  ImGuiIO& io = ImGui::GetIO();
  addFonts(io);
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  io.IniFilename = nullptr;  // nothing of the overlay's to remember: its window has a fixed place
}

void initOverlay(SDL_Window* window, const OverlayOptions& options) {
  g_window = window;
  g_options = options;
  g_dumpEvery = std::max(1, options.dumpEvery);
  if (window != nullptr) {
    SDL_AddEventWatch(watchKeys, nullptr);
  }
  if (!options.dumpDir.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(options.dumpDir, ec);  // not a crash if it can't be made: no pictures then
    ImGuiContext* previous = ImGui::GetCurrentContext();
    g_testContext = ImGui::CreateContext();
    ImGui::SetCurrentContext(g_testContext);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    addFonts(io);
    unsigned char* pixels = nullptr;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &g_atlasW, &g_atlasH);
    g_atlas.assign(pixels, pixels + static_cast<size_t>(g_atlasW) * g_atlasH * 4);
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));
    ImGui::SetCurrentContext(previous);
  }
}

void overlayFrame(int frame) {
  if (g_originalPicked.exchange(false) && userSettings().get("pad_layout") == "modern") {
    change(*SettingsModel::info("pad_layout"), "original");
    g_note.clear();
  }
  for (auto it = g_script.begin(); it != g_script.end();) {
    if (it->frame <= frame) {
      runScript(it->action);
      it = g_script.erase(it);
    } else {
      ++it;
    }
  }
  if (g_toggle.exchange(false) && !firstStartOpen()) {  // not over the first start's question
    setOpen(!g_open);
  }
  if (g_escape.exchange(false) && g_open) {
    if (g_askQuit) {
      g_askQuit = false;  // Esc answers the quit question NO
    } else {
      setOpen(false);
    }
  }
  // A scripted click's press is heard as the real one is: by the event watch (bindings.cpp), in the same frame as
  // the overlay sees it.
  if (g_testContext != nullptr && !g_clicks.empty() && g_clickPhase == 1) {
    hearInput(mouseInput(g_clicks.front().button == 1 ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT));
  }
  g_padRemove = false;
  if (const int pressed = g_padPressed.exchange(0); g_open && pressed != 0 && !listeningForInput()) {
    g_padRemove = (pressed & 8) != 0;
    if ((pressed & 1) != 0) {
      if (g_askQuit) {
        g_askQuit = false;
      } else if (!g_uiBusy) {
        setOpen(false);
      }
    } else if (!g_uiBusy && !g_askQuit && (pressed & 6) != 0) {
      g_wantPage = (g_page + ((pressed & 2) != 0 ? kPageCount - 1 : 1)) % kPageCount;
      g_focusPage = g_wantPage;
    }
  }
  if (g_listenAction >= 0 && g_listenPad && SDL_GetTicks() > g_listenUntil) {
    listenForInput(false);
    bindHeard(kCancelled);
  }
  if (g_listenAction >= 0) {
    const int heard = takeHeardInput();
    if (heard != kNoInput) {
      bindHeard(heard);
    }
  }
  if (g_testContext != nullptr) {
    testFrame(frame);
    return;
  }
  ImGuiContext* context = ImGui::GetCurrentContext();
  if (context != nullptr && context->WithinFrameScope && g_fonts[0] != nullptr) {
    buildUi();
  }
}

void overlayDumpedFrame(int frame, const unsigned char* rgba, unsigned width, unsigned height) {
  if (g_testContext != nullptr) {
    writePicture(frame, rgba, width, height);
  }
}

bool overlayOpen() { return g_open; }

void drawGameLayerItems() {
  if (g_open) {
    return;  // (as the hints: not under the settings)
  }
  ImDrawList& layer = gameLayer();
  // F1 SETTINGS as one of the game's own legends (settings_legend.hpp): in the front end's menus (the results and
  // after-mission screens are the front end's too), in the picture's bottom right, and in a level on the pause screen,
  // in its row (not in its Abort Mission? box, which has no room for it).
  const int context = bindingsContext();
  if (context == PC_INPUT_MENU || (context == PC_INPUT_PAUSE && menuLayout().pauseRow)) {
    drawSettingsLegend(&layer, kLayerWidth, kLayerHeight);
  }
  // The main menu's quit question (quit_game.hpp), over the legends.
  drawQuitConfirm(&layer, kLayerWidth, kLayerHeight);
  // The first start's question (first_start.hpp), over everything.
  drawFirstStart(&layer, kLayerWidth, kLayerHeight);
}

ImTextureID overlayTexture(int width, int height, const unsigned char* rgba) {
  if (g_testContext != nullptr && ImGui::GetCurrentContext() == g_testContext) {
    g_testTextures.push_back({width, height, std::vector<unsigned char>(rgba, rgba + static_cast<size_t>(width) * height * 4)});
    return static_cast<ImTextureID>(g_testTextures.size() + 1);
  }
  return aurora_imgui_add_texture(static_cast<uint32_t>(width), static_cast<uint32_t>(height), rgba);
}

void openOverlay() {
  if (!g_open) {
    g_toggle = true;
  }
}

void toggleOverlay() { g_toggle = true; }

void pickOriginalPadLayout() { g_originalPicked = true; }

void overlayPadButton(int button) {
  g_padPressed |= button == SDL_GAMEPAD_BUTTON_EAST             ? 1
                  : button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER  ? 2
                  : button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER ? 4
                  : button == SDL_GAMEPAD_BUTTON_WEST           ? 8
                                                                : 0;
}

void setFpsCounter(bool on) { g_fpsCounter.store(on, std::memory_order_relaxed); }

bool addOverlayScript(int frame, const std::string& action) {
  static const char* const kKnown[] = {"open", "close", "tab:", "click:", "rclick:", "hover:", "set:", "game:", "rebind:", "hear:", "clear:",
                                       "reset-keys", "reset-settings", "dump", "quit"};
  for (const char* known : kKnown) {
    if (action.rfind(known, 0) == 0) {
      g_script.push_back({frame, action});
      return true;
    }
  }
  return false;
}

}  // namespace pc
