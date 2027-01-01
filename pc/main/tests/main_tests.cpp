// Tests of the host's own parts that need no game: the settings model, key bindings, button prompt text and the
// keycap art. pc_main_tests NAME runs one; pc_main_tests --pictures DIR writes the prompt pictures, --page-pictures
// DIR FILE.gsh... the journal pages and controller layouts as the keyboard shows them, and --typewriter first draws
// those with typewriter keys, --game-keys SAVE_MASTER.gsh I_HL.gsh with the game's own keys cut from the disc's
// name-entry screen.
#include "../bindings.hpp"
#include "../cheat_list.hpp"
#include "../name_entry.hpp"
#include "../keycaps.hpp"
#include "../loading_text.hpp"
#include "../mission_names.hpp"
#include "../pad_devices.hpp"
#include "../pad_glyphs.hpp"
#include "../pad_play.hpp"
#include "../mouse.hpp"
#include "../prompts.hpp"
#include "../quit_game.hpp"
#include "../screen_skip.hpp"

#include <pc/input.h>
#include <pc/pad.h>
#include <dolphin/pad.h>
#include <pc/screen_skip.h>
#include "../page_prompts.hpp"
#include "../settings.hpp"
#include "../user_settings.hpp"

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_scancode.h>
#include <algorithm>

#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <sstream>
#include <string>

#include <windows.h>

// parity.cpp's, which needs the game: no route script here. game_keys.cpp's, which needs the disc: no disc here.
// settings_legend.cpp's, which draws in the game's window: no F1 SETTINGS legend here.
namespace pc {
bool parityInput() { return false; }
bool readShellFile(const char*, std::vector<uint8_t>*) { return false; }
bool clickSettingsLegend(float, float, int) { return false; }
// quit_game.cpp's, which quits the game: no question here.
bool quitConfirmInput(int, const QuitConfirmKeys&) { return false; }
bool quitConfirmOpen() { return false; }
void noteMenuFrame() {}
// mouse.cpp's, focus_pause.cpp's, first_start.cpp's and settings_overlay.cpp's, which need the window.
StickLook g_stickSeen;
void setStickLook(const StickLook& look) { g_stickSeen = look; }
void owePause() {}
bool firstStartOpen() { return false; }
bool overlayOpen() { return false; }
void pickOriginalPadLayout() {}
void overlayPadButton(int) {}
}  // namespace pc
// game_options.cpp's, which needs the game.
static int g_multiplayer = 0;
extern "C" int pcGameMultiplayer(void) { return g_multiplayer; }
// IStudio.cpp's, which needs the game: no studio here.
extern "C" const void* pcMenuStudioControl(const void*, unsigned int) { return nullptr; }

namespace {

std::map<std::string, std::function<void()>>& tests() {
  static std::map<std::string, std::function<void()>> list;
  return list;
}

struct Register {
  Register(const char* name, std::function<void()> run) { tests()[name] = std::move(run); }
};

#define TEST(name) \
  void name##_run(); \
  const Register name##_registered{#name, name##_run}; \
  void name##_run()

#define TEST_NAMED(id, name) \
  void id##_run(); \
  const Register id##_registered{name, id##_run}; \
  void id##_run()

#define CHECK(condition) \
  do { \
    if (!(condition)) { \
      std::fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #condition); \
      std::exit(1); \
    } \
  } while (0)

#define CHECK_EQ(a, b) \
  do { \
    const auto& left_ = (a); \
    const auto& right_ = (b); \
    if (!(left_ == right_)) { \
      std::ostringstream out_; \
      out_ << left_ << " != " << right_; \
      std::fprintf(stderr, "%s:%d: failed: %s == %s (%s)\n", __FILE__, __LINE__, #a, #b, out_.str().c_str()); \
      std::exit(1); \
    } \
  } while (0)

std::filesystem::path freshDir(const char* name) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "pc_main_tests" / name;
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  return dir;
}

std::string readFile(const std::filesystem::path& path) {
  std::ifstream file{path};
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

TEST_NAMED(settings_values, "settings.values_are_checked") {
  using pc::SettingsModel;
  const auto norm = [](const char* key, const char* value) {
    return SettingsModel::normalize(*SettingsModel::info(key), value);
  };
  CHECK_EQ(norm("vsync", "on"), std::string("on"));
  CHECK_EQ(norm("vsync", "0"), std::string("off"));
  CHECK_EQ(norm("vsync", "maybe"), std::string());
  CHECK_EQ(norm("mouse_sensitivity", "2.50"), std::string("2.5"));
  CHECK_EQ(norm("mouse_sensitivity", "0"), std::string());
  CHECK_EQ(norm("mouse_sensitivity", "nan"), std::string());
  CHECK_EQ(norm("aim_sensitivity", "1.00"), std::string("1"));
  CHECK_EQ(norm("aim_sensitivity", "0.05"), std::string("0.05"));
  CHECK_EQ(norm("aim_sensitivity", "0"), std::string());
  CHECK_EQ(norm("crouch_mode", "hold"), std::string("hold"));
  CHECK_EQ(norm("crouch_mode", "press"), std::string());
  CHECK_EQ(std::string(SettingsModel::info("crouch_mode")->fallback), std::string("toggle"));
  CHECK_EQ(norm("crosshair", "always"), std::string("always"));
  CHECK_EQ(norm("crosshair", "sometimes"), std::string());
  CHECK_EQ(std::string(SettingsModel::info("crosshair")->fallback), std::string("original"));
  for (const auto& [key, value] : std::vector<std::pair<const char*, const char*>>{
           {"bug_fixes", "off"}, {"subtitle_language", "english"}}) {
    CHECK_EQ(std::string(SettingsModel::info(key)->fallback), std::string(value));  // the game as it was
  }
  CHECK_EQ(norm("subtitle_language", "french"), std::string("french"));
  CHECK_EQ(norm("subtitle_language", "german"), std::string());  // not on the disc
  CHECK_EQ(norm("scope_sensitivity", "2.5"), std::string());
  CHECK_EQ(std::string(SettingsModel::info("scope_sensitivity")->fallback), std::string("0.75"));
  CHECK_EQ(norm("master_volume", "40"), std::string("40"));
  CHECK_EQ(norm("master_volume", "101"), std::string());
  CHECK_EQ(norm("resolution", "900"), std::string("900"));
  CHECK_EQ(norm("resolution", "100"), std::string());
  CHECK_EQ(norm("fps", "144"), std::string("144"));
  CHECK_EQ(norm("fps", "5"), std::string());
  CHECK_EQ(norm("fps", "0"), std::string("max"));
  CHECK_EQ(norm("msaa", "off"), std::string("1"));
  CHECK_EQ(norm("msaa", "8"), std::string());
  CHECK_EQ(norm("backend", "metal"), std::string());
  CHECK_EQ(norm("button_prompts", "off"), std::string("off"));
  for (const char* old : {"auto", "keyboard", "gamecube"}) {
    CHECK_EQ(norm("button_prompts", old), std::string("on"));  // what it was before it was a switch
  }
  CHECK_EQ(norm("keyboard_layout", "nolean"), std::string("nolean"));
  CHECK_EQ(norm("keyboard_layout", "lean"), std::string("classic"));  // the Lean keys layout, removed
  CHECK_EQ(std::string(SettingsModel::info("keyboard_layout")->section), std::string("Layout"));
  CHECK_EQ(std::string(SettingsModel::info("pause_on_focus_loss")->section), std::string("Video"));
  CHECK_EQ(std::string(SettingsModel::infos().front().key), std::string("pause_on_focus_loss"));
  // The defaults on first start.
  for (const auto& [key, value] : std::vector<std::pair<const char*, const char*>>{
           {"resolution", "window"}, {"fullscreen", "on"}, {"vsync", "on"}, {"fps", "display"},
           {"smooth_motion", "on"}, {"fps_counter", "on"}, {"msaa", "4"}, {"aniso", "16"}, {"backend", "auto"},
           {"aspect", "fill"}, {"deflicker", "off"}, {"sharpen", "0"}, {"brightness", "1"},
           {"keyboard_layout", "classic"}, {"crouch_mode", "toggle"}}) {
    CHECK_EQ(std::string(SettingsModel::info(key)->fallback), std::string(value));
  }
  CHECK(SettingsModel::info("wide_pass") == nullptr);  // the sides are always drawn in full: no setting

  // Resolutions are named with the picture's shape: the window's with Widescreen, else 4:3.
  const double wide = 16.0 / 9.0;
  CHECK_EQ(pc::resolutionLabel("window", wide, true), std::string("Native (recommended)"));
  CHECK_EQ(pc::resolutionLabel("original", wide, false), std::string("640x448 (original)"));
  CHECK_EQ(pc::resolutionLabel("original", wide, true), std::string("796x448 (original)"));
  CHECK_EQ(pc::resolutionLabel("1080", wide, true), std::string("1920x1080"));
  CHECK_EQ(pc::resolutionLabel("720", wide, false), std::string("960x720"));
  CHECK_EQ(pc::resolutionLabel("1440", 21.0 / 9.0, true), std::string("3360x1440"));
  CHECK_EQ(pc::resolutionLabel("900", 16.0 / 10.0, true), std::string("1440x900"));  // a height settings.ini may hold
  CHECK_EQ(pc::resolutionLabel("original", 4.0 / 3.0, true), std::string("640x448 (original)"));
  CHECK_EQ(pc::resolutionLabel("896", 4.0 / 3.0, false), std::string("1280x896 (2x original)"));
  CHECK_EQ(pc::resolutionLabel("1792", wide, false), std::string("2560x1792 (4x original)"));
  CHECK_EQ(pc::resolutionLabel("1344", wide, true), std::string("2389x1344 (3x original)"));
  CHECK_EQ(norm("look", "newsreel"), std::string("newsreel"));
  CHECK_EQ(norm("look", "sepia"), std::string("sepia"));
  CHECK_EQ(norm("look", "dlss"), std::string());
  CHECK_EQ(norm("brightness", "1.30"), std::string("1.3"));
  CHECK_EQ(norm("brightness", "3"), std::string());
  CHECK_EQ(norm("sharpen", "0.5"), std::string("0.5"));
  CHECK_EQ(norm("look_strength", "50"), std::string("50"));
  CHECK_EQ(norm("preset", "custom"), std::string());  // shown, never chosen
  CHECK_EQ(norm("motion_blur", "high"), std::string("high"));
  CHECK_EQ(norm("motion_blur", "medium"), std::string());
  CHECK_EQ(std::string(SettingsModel::info("motion_blur")->fallback), std::string("off"));  // off by default
  CHECK(!SettingsModel::info("motion_blur")->restart);  // applied at once
}

// The overlay's texts: a setting's help says what it is, briefly, and each choice that needs it has its own.
TEST_NAMED(settings_help, "settings.help_is_short_and_per_choice") {
  using pc::SettingsModel;
  const auto sentences = [](const std::string& text) {
    return static_cast<int>(std::count(text.begin(), text.end(), '.'));
  };
  for (const pc::SettingInfo& info : SettingsModel::infos()) {
    const std::string help = info.help;
    CHECK(!help.empty());
    CHECK(help.size() <= 130);
    CHECK(sentences(help) <= 2);
    for (const pc::SettingChoice& choice : info.choices) {
      const std::string text = choice.help;
      CHECK(text.size() <= 130);
      CHECK(text.empty() || sentences(text) <= 2);
    }
  }
  const auto choiceHelp = [](const char* key, const char* value) {
    for (const pc::SettingChoice& choice : SettingsModel::info(key)->choices) {
      if (std::string(choice.value) == value) {
        return std::string(choice.help);
      }
    }
    return std::string("?");
  };
  // The preset's help is general; GameCube and Modern each describe themselves.
  CHECK(std::string(SettingsModel::info("preset")->help).find("GameCube") == std::string::npos);
  CHECK(choiceHelp("preset", "gamecube").find("640x448") != std::string::npos);
  CHECK(!choiceHelp("preset", "modern").empty());
  CHECK(choiceHelp("aniso", "16").empty());  // nothing to add to 16x
}

// The Cheats page's switches: short help as the settings', one switch for each g_cheats flag, and the password of
// each GameCube secret, which the game checks by its CRC-32 (CShellMenu::CheckIfValidPassword).
TEST_NAMED(cheats_help, "cheats.one_switch_per_flag_with_short_help") {
  unsigned bits = 0;
  int passwords = 0;
  for (const pc::CheatSwitch& cheat : pc::kCheatSwitches) {
    const std::string help = cheat.help;
    CHECK(help.size() <= 130);
    CHECK(std::count(help.begin(), help.end(), '.') <= 2);
    CHECK((bits & cheat.bit) == 0);
    bits |= cheat.bit;
    const size_t at = help.find("Password: ");
    if (at != std::string::npos) {
      // zlib's crc32 of the word, as the game's CCrcModel(32, 0x04c11db7, ~0, reflected, ~0) computes it.
      unsigned crc = 0xffffffffu;
      for (size_t i = at + 10; i < help.size() && help[i] != '.'; ++i) {
        crc ^= static_cast<unsigned char>(help[i]);
        for (int k = 0; k < 8; ++k) {
          crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
      }
      crc ^= 0xffffffffu;
      static constexpr unsigned kSecrets[] = {0x8a7e1481, 0x5c3f5629, 0x0412fe17, 0x832b676b, 0x7e6a8cd5,
                                              0x06a5a920, 0x72c433df, 0x3d8e0f1e, 0x3255c06f};
      CHECK(std::find(std::begin(kSecrets), std::end(kSecrets), crc) != std::end(kSecrets));
      ++passwords;
    }
  }
  CHECK_EQ(bits, (PC_CHEAT_INVISIBLE_SOLDIERS << 1) - 1u);
  CHECK_EQ(passwords, 9);
}

TEST_NAMED(settings_presets, "settings.presets_set_and_show") {
  const std::filesystem::path dir = freshDir("settings_presets");
  pc::Settings ini;
  ini.load(dir / "settings.ini");
  pc::SettingsModel model;
  model.load(&ini);
  std::string applied;
  model.setApplier([&](const std::string& key, const std::string& value) {
    applied += key + "=" + value + ";";
    return true;
  });
  CHECK_EQ(model.get("preset"), std::string("modern"));  // the defaults
  CHECK_EQ(model.get("fps_counter"), std::string("on"));
  CHECK_EQ(model.get("pause_on_focus_loss"), std::string("on"));
  CHECK(model.set("preset", "gamecube"));
  CHECK_EQ(model.get("preset"), std::string("gamecube"));
  CHECK_EQ(model.get("resolution"), std::string("original"));
  CHECK_EQ(model.get("msaa"), std::string("1"));
  CHECK_EQ(model.get("aniso"), std::string("1"));
  CHECK_EQ(model.get("aspect"), std::string("original"));
  CHECK_EQ(model.get("fps"), std::string("60"));
  CHECK_EQ(model.get("smooth_motion"), std::string("off"));
  CHECK_EQ(model.get("deflicker"), std::string("on"));
  CHECK_EQ(model.get("fps_counter"), std::string("off"));
  CHECK(model.restartNeeded("msaa"));  // MSAA, filtering and smooth motion at the next start, as ever
  CHECK(!model.restartNeeded("preset"));
  CHECK_EQ(applied, std::string("resolution=original;aspect=original;fps=60;deflicker=on;fps_counter=off;"));
  CHECK(model.set("look", "newsreel"));  // not one of the presets' settings
  CHECK_EQ(model.get("preset"), std::string("gamecube"));
  CHECK(model.set("msaa", "4"));
  CHECK_EQ(model.get("preset"), std::string("custom"));
  CHECK(model.set("preset", "modern"));
  CHECK_EQ(model.get("preset"), std::string("modern"));
  CHECK_EQ(model.get("look"), std::string("newsreel"));
  CHECK(readFile(dir / "settings.ini").find("preset") == std::string::npos);  // derived, never kept
  CHECK(model.set("preset", "gamecube"));
  model.resetAll();
  CHECK_EQ(model.get("preset"), std::string("modern"));
  CHECK_EQ(model.get("look"), std::string("off"));
}

// The first start asks until a choice is made, once: the choice sets its settings and is kept in settings.ini.
TEST_NAMED(settings_first_start, "settings.first_start_asks_once_and_sets_the_choice") {
  for (const pc::Experience experience : {pc::Experience::Modern, pc::Experience::Classic}) {
    const bool modern = experience == pc::Experience::Modern;
    const std::filesystem::path dir = freshDir(modern ? "first_start_modern" : "first_start_classic");
    {
      pc::Settings ini;
      ini.load(dir / "settings.ini");
      pc::SettingsModel model;
      model.load(&ini);
      CHECK(!pc::experienceChosen(ini));  // a first start: asked
      CHECK_EQ(model.get("crouch_mode"), std::string("toggle"));  // the defaults until then
      CHECK_EQ(model.get("keyboard_layout"), std::string("classic"));
      CHECK_EQ(model.get("crosshair"), std::string("original"));
      pc::chooseExperience(model, ini, experience);
      CHECK(pc::experienceChosen(ini));
    }
    pc::Settings ini;
    ini.load(dir / "settings.ini");  // the next start: not asked again, the choice's settings kept
    CHECK(pc::experienceChosen(ini));
    CHECK_EQ(ini.get("experience"), std::string(modern ? "modern" : "classic"));
    pc::SettingsModel model;
    model.load(&ini);
    CHECK_EQ(model.get("preset"), std::string(modern ? "modern" : "gamecube"));
    CHECK_EQ(model.get("msaa"), std::string(modern ? "4" : "1"));
    CHECK_EQ(model.get("smooth_motion"), std::string(modern ? "on" : "off"));
    CHECK_EQ(model.get("aspect"), std::string(modern ? "fill" : "original"));
    CHECK_EQ(model.get("fps_counter"), std::string(modern ? "on" : "off"));
    CHECK_EQ(model.get("hud"), std::string(modern ? "edges" : "center"));
    CHECK_EQ(model.get("crouch_mode"), std::string(modern ? "hold" : "toggle"));
    CHECK_EQ(model.get("keyboard_layout"), std::string(modern ? "nolean" : "classic"));
    CHECK_EQ(model.get("crosshair"), std::string(modern ? "always" : "original"));
    CHECK_EQ(model.get("bug_fixes"), std::string(modern ? "on" : "off"));
    CHECK_EQ(model.get("pad_layout"), std::string(modern ? "modern" : "original"));
  }
}

// A settings.ini from before the Bug fixes setting: Modern gets it on, Classic and a test's empty one don't, and a
// player's own choice stays.
TEST_NAMED(settings_new_modern, "settings.modern_from_an_older_version_gets_bug_fixes") {
  const std::filesystem::path dir = freshDir("settings_new_modern");
  for (const auto& [text, value] : std::vector<std::pair<const char*, const char*>>{
           {"experience = modern\n", "on"}, {"experience = classic\n", "off"}, {"", "off"},
           {"experience = modern\nbug_fixes = off\n", "off"}}) {
    {
      std::ofstream file{dir / "settings.ini"};
      file << text;
    }
    pc::Settings ini;
    ini.load(dir / "settings.ini");
    pc::SettingsModel model;
    model.load(&ini);
    pc::addNewModernSettings(model, ini);
    CHECK_EQ(model.get("bug_fixes"), std::string(value));
  }
}

TEST_NAMED(settings_round_trip, "settings.round_trip_through_settings_ini") {
  const std::filesystem::path dir = freshDir("settings");
  {
    std::ofstream file{dir / "settings.ini"};
    file << "# kept\nvsync = sometimes\nbackend = vulkan\n";
  }
  pc::Settings ini;
  ini.load(dir / "settings.ini");
  pc::SettingsModel model;
  model.load(&ini);
  CHECK_EQ(model.get("vsync"), std::string("on"));  // not a value: the default
  CHECK_EQ(model.get("backend"), std::string("vulkan"));
  std::string applied;
  model.setApplier([&](const std::string& key, const std::string& value) {
    applied += key + "=" + value + ";";
    return key != "fps";  // as if the frame limit couldn't change live
  });
  std::string why;
  CHECK(model.set("mouse_sensitivity", "3.75", &why));
  CHECK(model.set("master_volume", "40"));
  CHECK(model.set("msaa", "1"));  // not the default, 4
  CHECK(model.set("fps", "144"));
  CHECK(!model.set("fps", "5", &why));
  CHECK(!why.empty());
  CHECK(model.set("aspect", "original"));  // not the default, fill
  CHECK(!model.set("hud", "middle"));
  CHECK(!model.set("nonsense", "1"));
  CHECK_EQ(applied, std::string("mouse_sensitivity=3.75;master_volume=40;fps=144;aspect=original;"));  // msaa: at the next start
  CHECK(model.restartNeeded("msaa"));
  CHECK(model.restartNeeded("fps"));
  CHECK(!model.restartNeeded("mouse_sensitivity"));
  CHECK(model.set("msaa", "4"));  // back to what runs
  CHECK(!model.restartNeeded("msaa"));
  CHECK(model.set("msaa", "1"));

  // As at the next start.
  pc::Settings again;
  again.load(dir / "settings.ini");
  pc::SettingsModel next;
  next.load(&again);
  CHECK_EQ(next.get("mouse_sensitivity"), std::string("3.75"));
  CHECK_EQ(next.get("master_volume"), std::string("40"));
  CHECK_EQ(next.get("msaa"), std::string("1"));
  CHECK_EQ(next.get("fps"), std::string("144"));
  CHECK_EQ(next.get("aspect"), std::string("original"));
  CHECK_EQ(next.get("hud"), std::string("edges"));
  CHECK(!next.anyRestartNeeded());
  CHECK(readFile(dir / "settings.ini").rfind("# kept\n", 0) == 0);  // comments stay

  next.resetAll();
  CHECK_EQ(next.get("mouse_sensitivity"), std::string("1.5"));
  CHECK_EQ(next.get("backend"), std::string("auto"));
}

// A file's bytes as they are (readFile reads text: line ends become \n).
std::string readBytes(const std::filesystem::path& path) {
  std::ifstream file{path, std::ios::binary};
  std::stringstream bytes;
  bytes << file.rdbuf();
  return bytes.str();
}

// ASCII text as UTF-16.
std::string utf16(const char* text, bool bigEndian) {
  std::string out;
  for (const char* c = text; *c != '\0'; ++c) {
    out += bigEndian ? std::string{'\0', *c} : std::string{*c, '\0'};
  }
  return out;
}

// Files written by hand: Notepad's byte order marks and UTF-16, and a file that can't be read is never written over.
TEST_NAMED(settings_encodings, "settings.read_any_encoding_and_never_overwrite_unreadable") {
  const std::filesystem::path dir = freshDir("settings_encodings");
  const auto write = [&](const std::string& bytes) {
    std::ofstream file{dir / "settings.ini", std::ios::binary | std::ios::trunc};
    file << bytes;
  };
  const auto backend = [&] {
    pc::Settings ini;
    ini.load(dir / "settings.ini");
    return ini.get("backend");
  };
  write("\xef\xbb\xbf" "backend = vulkan\r\nfps = 144\r\n");  // UTF-8 with a byte order mark
  CHECK_EQ(backend(), std::string("vulkan"));
  write("\xff\xfe" + utf16("backend=d3d12\r\n", false));  // UTF-16LE
  CHECK_EQ(backend(), std::string("d3d12"));
  write("\xfe\xff" + utf16("backend=vulkan", true));  // UTF-16BE, no line end
  CHECK_EQ(backend(), std::string("vulkan"));
  write("\xff\xfe" + utf16("disc=", false) + std::string("\xe9\0\x3d\xd8\x00\xde", 6));  // e acute and an emoji
  {
    pc::Settings ini;
    ini.load(dir / "settings.ini");
    CHECK_EQ(ini.get("disc"), std::string("\xc3\xa9\xf0\x9f\x98\x80"));
    ini.set("fps", "60");
    CHECK(ini.save());  // written back as UTF-8
  }
  CHECK_EQ(readBytes(dir / "settings.ini"), std::string("disc=\xc3\xa9\xf0\x9f\x98\x80\r\nfps = 60\r\n"));

  // Locked by another program: read as nothing, and not written over by a change.
  write("backend = vulkan\r\n");
  HANDLE lock = CreateFileW((dir / "settings.ini").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  CHECK(lock != INVALID_HANDLE_VALUE);
  pc::Settings ini;
  ini.load(dir / "settings.ini");
  pc::SettingsModel model;
  model.load(&ini);
  CHECK_EQ(model.get("backend"), std::string("auto"));
  CHECK(model.set("backend", "d3d12"));
  CHECK(!ini.save());
  CloseHandle(lock);
  CHECK_EQ(readBytes(dir / "settings.ini"), std::string("backend = vulkan\r\n"));

  // A folder where the file should be.
  std::filesystem::remove(dir / "settings.ini");
  std::filesystem::create_directory(dir / "settings.ini");
  pc::Settings folder;
  folder.load(dir / "settings.ini");
  folder.set("fps", "60");
  CHECK(!folder.save());
  CHECK(std::filesystem::is_directory(dir / "settings.ini"));
}

TEST_NAMED(bindings_encodings, "bindings.read_any_encoding_and_never_overwrite_unreadable") {
  const std::filesystem::path dir = freshDir("bindings_encodings");
  const int reload = pc::findBinding("reload", true);
  {
    std::ofstream file{dir / "bindings.ini", std::ios::binary};
    file << "\xef\xbb\xbf[play]\r\nreload = T\r\n";
  }
  pc::loadBindings(dir.string());
  CHECK(pc::boundInputs(reload) == std::vector<int>{pc::inputFromName("T")});
  {
    std::ofstream file{dir / "bindings.ini", std::ios::binary | std::ios::trunc};
    file << "\xff\xfe" + utf16("[play]\nreload=G", false);
  }
  pc::loadBindings(dir.string());
  CHECK(pc::boundInputs(reload) == std::vector<int>{pc::inputFromName("G")});

  // Locked by another program: the defaults for now, and the player's keys are kept in the file.
  const std::string mine = "[play]\r\nreload = Y\r\n";
  {
    std::ofstream file{dir / "bindings.ini", std::ios::binary | std::ios::trunc};
    file << mine;
  }
  HANDLE lock = CreateFileW((dir / "bindings.ini").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  CHECK(lock != INVALID_HANDLE_VALUE);
  pc::loadBindings(dir.string());
  CHECK(pc::boundInputs(reload) == pc::defaultInputs(reload));
  pc::setBoundInputs(reload, {pc::inputFromName("H")});
  CHECK(!pc::saveBindings());
  CloseHandle(lock);
  CHECK_EQ(readBytes(dir / "bindings.ini"), mine);
  pc::loadBindings(dir.string());
  CHECK(pc::boundInputs(reload) == std::vector<int>{pc::inputFromName("Y")});
  pc::resetBindings();
}

TEST_NAMED(bindings_round_trip, "bindings.rebinding_round_trips_through_bindings_ini") {
  const std::filesystem::path dir = freshDir("bindings");
  pc::loadBindings(dir.string());  // writes the defaults
  const int reload = pc::findBinding("reload", true);
  const int melee = pc::findBinding("melee", true);
  CHECK(reload >= 0 && melee >= 0);
  const unsigned version = pc::bindingsVersion();
  pc::setBoundInputs(reload, {pc::inputFromName("T")});
  pc::setBoundInputs(melee, {pc::inputFromName("Q"), pc::inputFromName("Mouse4")});
  pc::setBoundInputs(pc::findBinding("use", true), {pc::kOverlayKey});  // F1 is the settings': refused
  CHECK(pc::bindingsVersion() != version);
  pc::loadBindings(dir.string());
  CHECK(pc::boundInputs(reload) == std::vector<int>{pc::inputFromName("T")});
  CHECK(pc::boundInputs(melee) == (std::vector<int>{pc::inputFromName("Q"), pc::inputFromName("Mouse4")}));
  CHECK(pc::boundInputs(pc::findBinding("use", true)).empty());
  pc::resetBindings();
  pc::loadBindings(dir.string());
  CHECK(pc::boundInputs(reload) == pc::defaultInputs(reload));
  CHECK_EQ(pc::inputLabel(pc::inputFromName("Return")), std::string("Enter"));
  CHECK_EQ(pc::inputLabel(pc::inputFromName("Mouse1")), std::string("Left Mouse Button"));
}

// settings.ini's lean (the Lean keys layout, removed): the keys it moved that are still at its defaults go back to
// the defaults, the player's own stay, and its lean keys' lines are dropped. No lean keeps the default keys.
// The grenade key was removed: a bindings.ini with it loads (its line dropped, the rest kept) and is written again
// without it; F, its default, is no action's now.
TEST_NAMED(bindings_no_grenade, "bindings.removed_grenade_key_is_dropped") {
  const std::filesystem::path dir = freshDir("bindings_no_grenade");
  {
    std::ofstream file{dir / "bindings.ini"};
    file << "[play]\ngrenade = F, Mouse4\nreload = T\n";
  }
  pc::loadBindings(dir.string());
  CHECK(pc::findBinding("grenade", true) < 0);
  CHECK(pc::boundInputs(pc::findBinding("reload", true)) == std::vector<int>{pc::inputFromName("T")});
  const std::string written = readFile(dir / "bindings.ini");
  CHECK(written.find("\ngrenade") == std::string::npos);  // (the comments name grenades)
  CHECK(written.find("reload = T") != std::string::npos);
  pc::loadBindings("");  // the defaults: nothing on F
  for (const char* action : {"fire", "use", "melee", "reload", "weapon_4", "jump", "crouch", "center_view"}) {
    for (int input : pc::boundInputs(pc::findBinding(action, true))) {
      CHECK(input != pc::inputFromName("F"));
    }
  }
}

TEST_NAMED(bindings_layouts, "bindings.lean_keys_layout_migrates_to_classic") {
  const std::filesystem::path dir = freshDir("bindings_layouts");
  {
    std::ofstream file{dir / "bindings.ini"};
    file << "[play]\nuse = F\nmelee = V\ncenter_view =\nlean_left = Q\nlean_right = E\nreload = T\n";
  }
  pc::setKeyboardLayout(PC_LAYOUT_CLASSIC);
  pc::loadBindings(dir.string());
  const auto keys = [](const char* action) { return pc::boundInputs(pc::findBinding(action, true)); };
  const auto one = [](const char* name) { return std::vector<int>{pc::inputFromName(name)}; };
  CHECK(keys("use") == one("F"));
  CHECK(pc::findBinding("lean_left", true) < 0);
  pc::migrateLeanKeys();
  CHECK(keys("use") == one("E"));
  CHECK(keys("melee") == one("Q"));
  CHECK(keys("center_view") == one("V"));
  CHECK(keys("reload") == one("T"));  // the player's own
  CHECK(readFile(dir / "bindings.ini").find("lean_left") == std::string::npos);
  pc::loadBindings(dir.string());  // written to bindings.ini
  CHECK(keys("use") == one("E"));
  CHECK(keys("reload") == one("T"));
  pc::setKeyboardLayout(PC_LAYOUT_NO_LEAN);
  CHECK_EQ(pc::keyboardLayout(), PC_LAYOUT_NO_LEAN);
  CHECK(keys("use") == one("E"));
  int layout = -1;
  CHECK(pc::parseKeyboardLayout("nolean", &layout) && layout == PC_LAYOUT_NO_LEAN);
  CHECK(!pc::parseKeyboardLayout("lean", &layout));
  CHECK(!pc::parseKeyboardLayout("sideways", &layout));
  CHECK_EQ(std::string(pc::keyboardLayoutName(PC_LAYOUT_NO_LEAN)), std::string("nolean"));
  pc::setKeyboardLayout(PC_LAYOUT_CLASSIC);
  pc::resetBindings();
}

// The name entry screens' typewriter: each letter's key, and the control pad reaches every key from every key, by
// the scripts' own moves.
TEST_NAMED(name_entry_keys, "name_entry.every_key_reached_as_the_script_moves") {
  CHECK_EQ(pc::nameKeyOf('Q'), 0);
  CHECK_EQ(pc::nameKeyOf('a'), 9);
  CHECK_EQ(pc::nameKeyOf('P'), 19);
  CHECK_EQ(pc::nameKeyOf('M'), 26);
  CHECK_EQ(pc::nameKeyOf('1'), -1);
  CHECK_EQ(pc::nameLetterOfKey('t'), 'T');  // the letter the layout gives, whichever key it's on
  CHECK_EQ(pc::nameLetterOfKey('z'), 'Z');
  CHECK_EQ(pc::nameLetterOfKey('1'), 0);
  CHECK_EQ(pc::nameLetterOfKey(0xe9), 0);    // é: not on the screens' keyboard
  CHECK_EQ(pc::nameLetterOfKey(';'), 0);
  CHECK_EQ(pc::nameKeyMove(0, 2), 8);     // Q left wraps to O
  CHECK_EQ(pc::nameKeyMove(18, 2), 27);   // delete left wraps to SEND
  CHECK_EQ(pc::nameKeyMove(27, 3), 18);
  CHECK_EQ(pc::nameKeyMove(0, 0), 18);    // Q up to delete
  CHECK_EQ(pc::nameKeyMove(26, 1), 8);    // M down to O
  CHECK_EQ(pc::nameKeyMove(27, 0), 17);   // SEND up to L
  for (int from = 0; from < pc::kNameKeys; ++from) {
    for (int to = 0; to < pc::kNameKeys; ++to) {
      int at = from;
      int steps = 0;
      for (; steps < 12; ++steps) {
        const int key = pc::nameKeyStep(at, to);
        CHECK(key >= 123 && key <= 128 && key != 127);
        if (key == 128) {
          break;
        }
        at = pc::nameKeyMove(at, key - 123);
      }
      CHECK(at == to && steps < 12);
    }
  }
}

// The typewriter keys the mouse points at: in rows left to right as the scripts index them, no two areas touching.
TEST_NAMED(name_entry_caps, "name_entry.key_caps_in_rows_apart") {
  for (int key = 0; key < pc::kNameKeys; ++key) {
    const pc::NameKeyCap a = pc::nameKeyCap(key);
    CHECK(a.r >= 15.0f && a.x > 0.0f && a.x < 640.0f && a.y > 0.0f && a.y < 448.0f);
    if (key != 9 && key != 18 && key > 0) {
      CHECK(pc::nameKeyCap(key - 1).x < a.x);
      CHECK_EQ(pc::nameKeyCap(key - 1).y, a.y);
    }
    for (int other = key + 1; other < pc::kNameKeys; ++other) {
      const pc::NameKeyCap b = pc::nameKeyCap(other);
      CHECK(std::hypot(a.x - b.x, a.y - b.y) > a.r + b.r + 6.0f);  // the areas' 3-pixel margins included
    }
  }
}

// "Loading..." on the port's black screens: a font as the game's files hold one (a 4-bit picture with an
// intensity-alpha palette, 12-byte glyphs, a kerning table), read and laid out as FONT_drawtexta places it.
TEST_NAMED(loading_text_font, "loading_text.reads_and_lays_out_a_game_font") {
  std::vector<uint8_t> file(0x200, 0);
  const auto be16 = [&](size_t at, int v) {
    file[at] = static_cast<uint8_t>(v >> 8);
    file[at + 1] = static_cast<uint8_t>(v);
  };
  const auto be32 = [&](size_t at, int v) {
    be16(at, v >> 16);
    be16(at + 2, v & 0xffff);
  };
  be16(0x0a, 2);      // glyphs
  be32(0x14, 0x80);   // the glyph table
  be32(0x18, 0x98);   // kerning
  be32(0x1c, 0xa0);   // the picture
  const uint8_t glyphs[2][12] = {{0, 'L', 4, 6, 0, 0, 0, 0, 5, 1, 2, 0},   // L: 4x6 at (0,0), advance 5
                                 {0, '.', 2, 2, 0, 4, 0, 6, 3, 0, 6, 1}};  // .: kerns after L
  std::copy(&glyphs[0][0], &glyphs[0][0] + 24, file.begin() + 0x80);
  be32(0x98, 1);
  const uint8_t pair[4] = {0, 'L', static_cast<uint8_t>(-2), '.'};  // the next (the one before), amount, first
  std::copy(pair, pair + 4, file.begin() + 0x9c);
  file[0xa0] = 24;            // C4
  file[0xa3] = 0x30;          // the palette, 0x30 on
  be16(0xa4, 8);              // 8x8
  be16(0xa6, 8);
  file[0xb0] = 0xf0;          // pixel (0,0) index 15, (1,0) index 0
  file[0xd0] = '0';           // IA8
  for (int i = 0; i < 16; ++i) {
    file[0xe0 + i * 2] = static_cast<uint8_t>(i * 17);  // alpha
    file[0xe0 + i * 2 + 1] = 255;                       // intensity
  }
  pc::GameFont font;
  CHECK(pc::parseGameFont(file.data(), file.size(), &font));
  CHECK_EQ(font.width, 8);
  CHECK_EQ(font.rgba[3], 255);
  CHECK_EQ(font.rgba[4 + 3], 0);
  CHECK_EQ(font.rgba[0], 255);
  float width = 0.0f;
  const auto placed = pc::layoutText(font, "L.?", &width);  // ? isn't in the font: left out
  CHECK_EQ(placed.size(), 2u);
  CHECK_EQ(placed[0].x, 1.0f);
  CHECK_EQ(placed[1].x, 3.0f);  // 5 on, 2 back for the pair
  CHECK_EQ(placed[1].y, 6.0f);
  CHECK_EQ(width, 5.0f);
  file[0xd0] = '1';  // an RGB565 palette: not a text font
  CHECK(!pc::parseGameFont(file.data(), file.size(), &font));
  CHECK_EQ(pc::loadingText(0.3), std::string("Loading."));
  CHECK_EQ(pc::loadingText(0.7), std::string("Loading.."));
  CHECK_EQ(pc::loadingText(1.1), std::string("Loading..."));
  CHECK_EQ(pc::loadingText(1.5), std::string("Loading."));
}

// Two keys an action; left and right Ctrl (Shift, Alt) are one key, as are Enter and the keypad's Enter.
TEST_NAMED(bindings_two_keys, "bindings.two_keys_and_one_ctrl") {
  const std::filesystem::path dir = freshDir("bindings_two_keys");
  const int crouch = pc::findBinding("crouch", true);
  const int accept = pc::findBinding("accept", false);
  const int ctrl = pc::inputFromName("Ctrl");
  const int enter = pc::inputFromName("Enter");
  CHECK(ctrl >= 0 && enter >= 0);
  CHECK_EQ(pc::inputFromName("Left Ctrl"), ctrl);
  CHECK_EQ(pc::inputFromName("Right Ctrl"), ctrl);
  CHECK_EQ(pc::inputFromName("Right Shift"), pc::inputFromName("Shift"));
  CHECK_EQ(pc::inputFromName("Right Alt"), pc::inputFromName("Alt"));
  CHECK_EQ(pc::inputFromName("Return"), enter);
  CHECK_EQ(pc::inputFromName("Keypad Enter"), enter);
  CHECK_EQ(pc::inputName(ctrl), std::string("Ctrl"));
  CHECK_EQ(pc::inputName(enter), std::string("Enter"));
  CHECK_EQ(pc::inputLabel(ctrl), std::string("Ctrl"));
  CHECK(pc::defaultInputs(crouch) == (std::vector<int>{ctrl, pc::inputFromName("C")}));
  CHECK(pc::defaultInputs(accept) == (std::vector<int>{enter, pc::inputFromName("Space")}));
  for (int action = 0; action < pc::bindingCount(); ++action) {
    CHECK(static_cast<int>(pc::defaultInputs(action).size()) <= pc::kBindingSlots);
  }
  // An older file: three keys, left and right Ctrl apart.
  {
    std::ofstream file{dir / "bindings.ini", std::ios::binary};
    file << "[play]\ncrouch = Left Ctrl, Right Ctrl, C\nreload = R, T, Y\n[menu]\naccept = Return, Keypad Enter, Space\n";
  }
  pc::loadBindings(dir.string());
  CHECK(pc::boundInputs(crouch) == (std::vector<int>{ctrl, pc::inputFromName("C")}));
  CHECK(pc::boundInputs(accept) == (std::vector<int>{enter, pc::inputFromName("Space")}));
  const int reload = pc::findBinding("reload", true);
  CHECK(pc::boundInputs(reload) == (std::vector<int>{pc::inputFromName("R"), pc::inputFromName("T")}));
  pc::setBoundInputs(reload, {pc::inputFromName("A"), pc::inputFromName("B"), pc::inputFromName("C")});
  CHECK_EQ(pc::boundInputs(reload).size(), size_t{2});
  CHECK(readFile(dir / "bindings.ini").find("crouch = Ctrl, C\n") != std::string::npos);
  pc::resetBindings();
}

// SDL numbers the mouse buttons left, middle, right; bindings.ini, the labels and games left, right, middle. The right
// button must be Mouse2, the default aim (found by tools/monkey.py: it was the middle button).
TEST_NAMED(bindings_mouse_buttons, "bindings.mouse_buttons_as_named") {
  CHECK_EQ(pc::mouseInput(SDL_BUTTON_LEFT), pc::inputFromName("Mouse1"));
  CHECK_EQ(pc::mouseInput(SDL_BUTTON_RIGHT), pc::inputFromName("Mouse2"));
  CHECK_EQ(pc::mouseInput(SDL_BUTTON_MIDDLE), pc::inputFromName("Mouse3"));
  CHECK_EQ(pc::mouseInput(SDL_BUTTON_X1), pc::inputFromName("Mouse4"));
  CHECK_EQ(pc::mouseInput(SDL_BUTTON_X2), pc::inputFromName("Mouse5"));
  CHECK_EQ(pc::mouseInput(0), pc::kNoInput);
  CHECK_EQ(pc::mouseInput(6), pc::kNoInput);
  CHECK_EQ(pc::inputLabel(pc::mouseInput(SDL_BUTTON_RIGHT)), std::string("Right Mouse Button"));
  CHECK_EQ(pc::inputLabel(pc::mouseInput(SDL_BUTTON_MIDDLE)), std::string("Middle Mouse Button"));
  const int aim = pc::findBinding("aim", true);
  CHECK(pc::defaultInputs(aim) == std::vector<int>{pc::mouseInput(SDL_BUTTON_RIGHT)});
}

TEST_NAMED(prompt_text, "prompts.text_names_the_bound_keys") {
  const std::filesystem::path dir = freshDir("prompts");
  pc::loadBindings(dir.string());
  CHECK_EQ(pc::promptTextFor("Press ACTION to Open Door"), std::string("Press E to Open Door"));
  CHECK_EQ(pc::promptTextFor("Press START to View Objectives"), std::string("Press Esc to View Objectives"));
  CHECK_EQ(pc::promptTextFor("Press CROUCH to Get under Barrier"), std::string("Press Ctrl to Get under Barrier"));
  CHECK_EQ(pc::promptTextFor("Press +Control Pad Right to call HQ for hints"),
           std::string("Press Tab to call HQ for hints"));
  CHECK_EQ(pc::promptTextFor("Press the A Button to continue."), std::string("Press Enter to continue."));
  CHECK_EQ(pc::promptTextFor("Press the B Button to manage the Memory Card"),
           std::string("Press Esc to manage the Memory Card"));
  // A message split after "press the": the next line starts with the button, so "press Esc", not "press the Esc".
  CHECK_EQ(pc::promptTextFor("Please insert a Memory Card or press the"),
           std::string("Please insert a Memory Card or press"));
  CHECK_EQ(pc::promptTextFor("A Button to continue without saving."), std::string("Enter to continue without saving."));
  CHECK_EQ(pc::promptTextFor("B Button to delete this file."), std::string("Esc to delete this file."));
  CHECK_EQ(pc::promptTextFor("HQ: Shoot the fuel barrels"), std::string());
  CHECK_EQ(pc::promptTextFor("Use +Control Pad to Zoom"), std::string("Use the Mouse Wheel to Zoom"));
  // Rebinding changes them.
  pc::setBoundInputs(pc::findBinding("use", true), {pc::inputFromName("G")});
  CHECK_EQ(pc::promptTextFor("Press ACTION to Open Door"), std::string("Press G to Open Door"));
  pc::resetBindings();
}

TEST_NAMED(pad_prompts, "prompts.follow_the_controller_in_use") {
  const std::filesystem::path dir = freshDir("pad_prompts");
  pc::loadBindings(dir.string());
  pc::setPromptStyle(pc::PromptStyle::Automatic);
  pc::setPadButtons(pc::PadButtons::Automatic);
  // The keyboard's keys until a controller is used.
  CHECK(pc::keyboardPrompts());
  CHECK_EQ(pc::promptTextFor("Press the A Button to continue."), std::string("Press Enter to continue."));
  const unsigned before = pc::padDevicesVersion();
  pc::notePadEventForTest(true, SDL_GAMEPAD_TYPE_XBOXONE);
  CHECK(!pc::keyboardPrompts());
  CHECK(pc::padDevicesVersion() != before);  // the pictures are made again
  CHECK(pc::padFamily() == pc::PadFamily::Xbox);
  CHECK_EQ(pc::promptTextFor("Press the A Button to continue."), std::string());  // an Xbox pad's A is A
  CHECK_EQ(pc::promptTextFor("Press START to View Objectives"), std::string("Press Menu to View Objectives"));
  CHECK_EQ(pc::promptTextFor("Press ACTION to Open Door"), std::string("Press Y to Open Door"));
  CHECK_EQ(pc::promptTextFor("Use +Control Pad to Zoom"), std::string("Use D-pad Up and D-pad Down to Zoom"));
  CHECK_EQ(pc::promptTextFor("Press +Control Pad Right to call HQ for hints"),
           std::string("Press View to call HQ for hints"));
  pc::PadSettings original;
  original.modern = false;
  pc::setPadSettings(original);
  CHECK_EQ(pc::promptTextFor("Press ACTION to Open Door"), std::string());  // the game's layouts' job stays
  CHECK_EQ(pc::promptTextFor("Press +Control Pad Right to call HQ for hints"),
           std::string("Press D-pad Right to call HQ for hints"));
  pc::setPadSettings({});
  pc::notePadEventForTest(true, SDL_GAMEPAD_TYPE_PS5);
  CHECK(pc::padFamily() == pc::PadFamily::PlayStation);
  CHECK_EQ(pc::promptTextFor("Press ACTION to Open Door"), std::string("Press Triangle to Open Door"));
  CHECK_EQ(pc::promptTextFor("Press the A Button to continue."), std::string("Press the Cross Button to continue."));
  CHECK_EQ(pc::promptTextFor("B Button to delete this file."), std::string("Circle Button to delete this file."));
  CHECK_EQ(pc::promptTextFor("Please insert a Memory Card or press the A"),
           std::string("Please insert a Memory Card or press the Cross"));
  // A Nintendo pad's bottom button, the GameCube's A, is labelled B, and the right one A.
  pc::notePadEventForTest(true, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO);
  CHECK_EQ(pc::promptTextFor("Press the A Button, or the B Button."),
           std::string("Press the B Button, or the A Button."));
  // The setting overrides the controller's kind; GameCube is the game's own text.
  pc::setPadButtons(pc::PadButtons::GameCube);
  CHECK(pc::padFamily() == pc::PadFamily::GameCube);
  CHECK_EQ(pc::promptTextFor("Press the A Button to continue."), std::string());
  pc::setPadButtons(pc::PadButtons::Automatic);
  // The keyboard again.
  pc::notePadEventForTest(false, 0);
  CHECK(pc::keyboardPrompts());
  CHECK_EQ(pc::promptTextFor("Press the A Button to continue."), std::string("Press Enter to continue."));
  // The pictures: every button of every kind, at the prompts' sizes, drawn and not empty.
  for (const pc::PadFamily family : {pc::PadFamily::Xbox, pc::PadFamily::PlayStation, pc::PadFamily::Nintendo}) {
    for (int glyph = 0; glyph < pc::padglyphs::kGlyphs; ++glyph) {
      const auto g = static_cast<pc::padglyphs::Glyph>(glyph);
      const pc::keycaps::Image image = pc::padglyphs::draw(family, g, pc::padglyphs::wide(g) ? 176 : 128, 128);
      CHECK(image.width > 0 && image.rgba.size() == static_cast<size_t>(image.width) * image.height * 4);
      size_t opaque = 0;
      for (size_t i = 3; i < image.rgba.size(); i += 4) {
        opaque += image.rgba[i] > 128;
      }
      CHECK(opaque > image.rgba.size() / 4 / 8);
    }
  }
  bool known = false;
  pc::PadButtons buttons;
  known = pc::parsePadButtons("playstation", &buttons);
  CHECK(known && buttons == pc::PadButtons::PlayStation);
  CHECK(!pc::parsePadButtons("ps2", &buttons));
  pc::resetBindings();
}

TEST_NAMED(pad_sticks, "pad.sticks_shape_evenly") {
  const auto length = [](const pc::Stick& s) { return std::hypot(s.x, s.y); };
  // Drift inside the dead zone is nothing, whatever its direction; just past it starts from nothing, not with a jump.
  for (int degrees = 0; degrees < 360; degrees += 15) {
    const double x = std::cos(degrees * M_PI / 180), y = std::sin(degrees * M_PI / 180);
    const auto at = [&](double reach) {
      return pc::shapeStick(static_cast<int>(std::lround(x * reach * 32767)),
                            static_cast<int>(std::lround(y * reach * 32767)), 0.12);
    };
    CHECK(length(at(0.11)) == 0.0);
    CHECK(length(at(0.13)) > 0.0 && length(at(0.13)) < 0.02);
    CHECK(std::fabs(length(at(0.96)) - 1.0) < 1e-3);
    CHECK(std::fabs(std::atan2(at(0.5).y, at(0.5).x) - std::atan2(y, x)) < 1e-3 || degrees == 180);
  }
  CHECK(length(pc::shapeStick(-32768, -32768, 0.12)) <= 1.0 + 1e-9);
  CHECK(length(pc::shapeStick(0, 0, 0.0)) == 0.0);
  // The turn: the GameCube's top speed at 1x, in proportion to the sensitivity, slower up and down, inverted if asked.
  pc::PadSettings settings;
  settings.sensitivity = 1.0;
  CHECK(std::fabs(pc::lookRate({1.0, 0.0}, settings).x * 180 / M_PI - 153.3) < 0.2);
  settings.sensitivity = 2.0;
  CHECK(std::fabs(pc::lookRate({1.0, 0.0}, settings).x * 180 / M_PI - 306.7) < 0.4);
  CHECK(pc::lookRate({0.5, 0.0}, settings).x < 0.3 * pc::lookRate({1.0, 0.0}, settings).x);
  const double down = pc::lookRate({0.0, 1.0}, settings).y;
  CHECK(down > 0.0 && down < pc::lookRate({1.0, 0.0}, settings).x);
  settings.invert = true;
  CHECK(pc::lookRate({0.0, 1.0}, settings).y == -down);
}

TEST_NAMED(pad_bindings, "pad.buttons_drive_the_game_and_rebind") {
  const std::filesystem::path dir = freshDir("pad_bindings");
  pc::loadBindings(dir.string());
  pc::setPadSettings({});
  g_multiplayer = 0;
  pc::notePadEventForTest(true, SDL_GAMEPAD_TYPE_XBOXONE);
  const int south = pc::inputFromName("Pad South"), north = pc::inputFromName("Pad North");
  PCInputKeys keys;
  const auto update = [&](int context) { return pcInputKeys(context, &keys) != FALSE; };
  update(PC_INPUT_MENU);
  // Every input has a name that reads back.
  for (int input = pc::kInputPad0; input < pc::kInputPadEnd; ++input) {
    CHECK_EQ(pc::inputFromName(pc::inputName(input)), input);
    CHECK(!pc::inputLabel(input).empty());
  }
  // The menus read the controller itself: nothing through the bindings, which would press everything twice. In play
  // south jumps; held across the change it does nothing until it is let go.
  pc::holdPadInput(south, true);
  CHECK(!update(PC_INPUT_MENU));
  PADStatus pads[4]{};
  const auto filtered = [&](int context) {
    update(context);
    pads[0] = {};
    pads[0].button = PAD_BUTTON_A;
    pads[0].stickX = 50;
    pcFilterPads(pads);
    return pads[0].button != 0;
  };
  pc::setPadReachesGame(true);
  CHECK(!filtered(PC_INPUT_PLAY) && pads[0].stickX == 0);
  CHECK(!filtered(PC_INPUT_PAUSE) && pads[0].stickX == 50);  // held since play: not a press in the menu
  pads[0] = {};
  pcFilterPads(pads);
  CHECK(filtered(PC_INPUT_PAUSE) && filtered(PC_INPUT_MENU));
  pc::setPadReachesGame(false);
  CHECK_EQ(pc::padBindable(pc::findBinding("accept", false)), false);
  CHECK(!update(PC_INPUT_PLAY));
  pc::holdPadInput(south, false);
  CHECK(!update(PC_INPUT_PLAY));
  pc::holdPadInput(south, true);
  pc::holdPadInput(south, false);  // a tap shorter than an update still counts
  CHECK(update(PC_INPUT_PLAY) && keys.down[11] == 1);
  CHECK(!update(PC_INPUT_PLAY));
  // The moving stick: all the way forward is what the keyboard's forward gives; rest is nothing.
  pc::notePadAxis(SDL_GAMEPAD_AXIS_LEFTY, -32768);
  CHECK(update(PC_INPUT_PLAY) && keys.analog[7] != 0 && keys.analog[7] < 20 && keys.analog[8] == 128);
  pc::notePadAxis(SDL_GAMEPAD_AXIS_LEFTY, -2500);
  CHECK(!update(PC_INPUT_PLAY));
  // The turning stick turns at a rate; southpaw swaps the two.
  pc::notePadAxis(SDL_GAMEPAD_AXIS_RIGHTX, 32767);
  CHECK(pc::g_stickSeen.yawRate > 3.0);
  pc::PadSettings settings;
  settings.southpaw = true;
  pc::setPadSettings(settings);
  CHECK(pc::g_stickSeen.yawRate == 0.0);
  CHECK(update(PC_INPUT_PLAY) && keys.analog[8] > 220);
  // The Original layout, a GameCube controller and multiplayer leave the game's own mapping alone.
  settings.southpaw = false;
  settings.modern = false;
  pc::setPadSettings(settings);
  CHECK(pc::g_stickSeen.yawRate == 0.0 && !pc::padModern());
  pc::holdPadInput(south, true);
  CHECK(!update(PC_INPUT_PLAY));
  pc::holdPadInput(south, false);
  settings.modern = true;
  pc::setPadSettings(settings);
  g_multiplayer = 1;
  CHECK(!pc::padModern());
  g_multiplayer = 0;
  pc::notePadEventForTest(true, SDL_GAMEPAD_TYPE_GAMECUBE);
  CHECK(!pc::padModern());
  pc::notePadEventForTest(true, SDL_GAMEPAD_TYPE_XBOXONE);
  CHECK(pc::padModern());
  pc::resetPadAxes();
  // Crouch: one setting for the keys and the controller; the game's own controller layouts toggle.
  pc::setCrouchHold(true);
  const int east = pc::inputFromName("Pad East"), crouchKey = pc::boundInputs(pc::findBinding("crouch", true))[0];
  // Keys held as --press holds them.
  int frame = 100;
  const auto hold = [&](int input, int frames) {
    if (frames != 0) {
      pc::addScriptedKey(frame, frames, pc::inputName(input));
    } else {
      frame += 10;
    }
    pc::setBindingsFrame(frame);
  };
  const auto tap = [&](int input, bool pad) {
    pad ? (void)pc::holdPadInput(input, true) : hold(input, 1);
    update(PC_INPUT_PLAY);
    pad ? (void)pc::holdPadInput(input, false) : hold(input, 0);
    update(PC_INPUT_PLAY);
  };
  tap(crouchKey, false);
  CHECK_EQ(pcCrouchHold(), 1);
  tap(east, true);
  CHECK_EQ(pcCrouchHold(), 1);
  settings.modern = false;
  pc::setPadSettings(settings);
  CHECK_EQ(pcCrouchHold(), 0);
  settings.modern = true;
  pc::setPadSettings(settings);
  pc::setCrouchHold(false);
  // Keys and the stick at once: forward from one, sideways from the other.
  const int forwardKey = pc::boundInputs(pc::findBinding("forward", true))[0];
  hold(forwardKey, 1000);
  pc::notePadAxis(SDL_GAMEPAD_AXIS_LEFTX, 32767);
  CHECK(update(PC_INPUT_PLAY) && keys.analog[7] < 20 && keys.analog[8] > 220);
  pc::notePadAxis(SDL_GAMEPAD_AXIS_LEFTX, 9000);  // a little stick doesn't slow the key
  pc::notePadAxis(SDL_GAMEPAD_AXIS_LEFTY, -9000);
  CHECK(update(PC_INPUT_PLAY) && keys.analog[7] < 20);
  pc::setBindingsFrame(1000000);
  pc::resetPadAxes();
  // Rebinding: only a controller's button is heard, never the stick; the file keeps it apart from the keys.
  const int jump = pc::findBinding("jump", true);
  const std::vector<int> jumpKeys = pc::boundInputs(jump);
  pc::listenForInput(true, true);
  CHECK(pc::holdPadInput(pc::kInputPadStickUp, true));
  CHECK_EQ(pc::takeHeardInput(), pc::kNoInput);
  CHECK(pc::holdPadInput(north, true));
  CHECK_EQ(pc::takeHeardInput(), north);
  pc::holdPadInput(north, false);
  pc::setBoundPadInputs(jump, {north, SDL_SCANCODE_A});
  CHECK(pc::boundPadInputs(jump) == std::vector<int>{north});
  CHECK(pc::boundInputs(jump) == jumpKeys);
  pc::setBoundPadInputs(pc::findBinding("forward", true), {north});
  CHECK(pc::boundPadInputs(pc::findBinding("forward", true)).empty());
  pc::resetPadBindings();
  pc::setBoundPadInputs(jump, {north});
  pc::loadBindings(dir.string());
  CHECK(pc::boundPadInputs(jump) == std::vector<int>{north});
  CHECK(pc::boundInputs(jump) == jumpKeys);
  pc::resetBindings();  // the keys' reset leaves the controller's buttons
  CHECK(pc::boundPadInputs(jump) == std::vector<int>{north});
  pc::resetPadBindings();
  CHECK(pc::boundPadInputs(jump) == std::vector<int>{south});
  // A file from before controllers had bindings: their defaults.
  {
    std::ofstream file(dir / "bindings.ini", std::ios::trunc);
    file << "[play]\njump = J\nfire = Pad RT\n";
  }
  pc::loadBindings(dir.string());
  CHECK(pc::boundPadInputs(jump) == std::vector<int>{south});
  CHECK(pc::boundInputs(jump) == std::vector<int>{SDL_SCANCODE_J});
  CHECK(pc::boundInputs(pc::findBinding("fire", true)) == pc::defaultInputs(pc::findBinding("fire", true)));
  pc::resetBindings();
}

TEST_NAMED(page_prompts, "prompts.journal_buttons_painted_over") {
  // A page as the journal's are: paper, with the round A (teal) and B (red) buttons where every page has them.
  pc::keycaps::Image page;
  page.width = 640;
  page.height = 448;
  page.rgba.assign(640u * 448 * 4, 255);
  for (size_t i = 0; i < page.rgba.size(); i += 4) {
    page.rgba[i] = 150, page.rgba[i + 1] = 146, page.rgba[i + 2] = 136;
  }
  const auto disc = [&](float cx, float cy, float r, uint8_t red, uint8_t green, uint8_t blue) {
    for (int y = 0; y < 448; ++y) {
      for (int x = 0; x < 640; ++x) {
        if ((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy) <= r * r) {
          uint8_t* p = &page.rgba[(static_cast<size_t>(y) * 640 + x) * 4];
          p[0] = red, p[1] = green, p[2] = blue;
        }
      }
    }
  };
  pc::keycaps::Image out;
  const auto picture = [](int, int w, int h) { return pc::keycaps::drawKey({"K", 0, false}, w, h); };
  const auto narrow = [](int) { return false; };
  CHECK(!pc::pages::journalPage(page, 0, 0, picture, narrow, &out));  // no buttons: left alone
  disc(201.5f, 397.5f, 15.5f, 0, 135, 125);
  disc(372.5f, 397.5f, 15.0f, 210, 40, 38);
  CHECK(pc::pages::journalPage(page, 0, 0, picture, narrow, &out));
  CHECK(out.width == 1280 && out.height == 896);
  int coloured = 0;
  for (size_t i = 0; i < out.rgba.size(); i += 4) {
    const uint8_t* p = &out.rgba[i];
    coloured += (p[1] > 90 && p[0] < 80) || (p[0] > 140 && p[1] < 90);
  }
  CHECK_EQ(coloured, 0);  // the buttons are gone, under keys
  int dark = 0;  // a dark keycap where A was
  for (int y = 770; y < 820; ++y) {
    for (int x = 378; x < 428; ++x) {
      dark += out.rgba[(static_cast<size_t>(y) * 1280 + x) * 4] < 100;
    }
  }
  CHECK(dark > 1500);
}

TEST_NAMED(screen_skip, "screen_skip.presses_a_through_the_new_game_layout_pick") {
  pc::setPromptStyle(pc::PromptStyle::Keyboard);
  pc::setScreenSkip(true);
  const auto taps = [](int updates, int context) {
    std::vector<int> at;
    for (int i = 1; i <= updates; ++i) {
      if (pc::screenSkipKey(context) == 128) {
        at.push_back(i);
      }
    }
    return at;
  };
  CHECK(taps(20, PC_INPUT_MENU).empty());  // no screen to skip
  pcScreenActivated(0, 39);
  CHECK((taps(10, PC_INPUT_MENU) == std::vector<int>{3, 7}));  // pick, then confirm
  pcScreenActivated(0, 10);  // it moved on: no more presses
  CHECK(taps(100, PC_INPUT_MENU).empty());
  pcScreenActivated(0, 39);
  CHECK((taps(40, PC_INPUT_MENU) == std::vector<int>{3, 7, 37}));  // still there: once more, later
  pcScreenActivated(0, 38);
  // A controller player sees the screen in the game's own layouts; the Modern one has nothing to pick.
  pc::PadSettings original;
  original.modern = false;
  pc::setPadSettings(original);
  pc::setPromptStyle(pc::PromptStyle::GameCube);  // a controller player sees the screen
  pcScreenActivated(0, 39);
  CHECK(taps(40, PC_INPUT_MENU).empty());
  pcScreenActivated(0, 38);
  pc::setPadSettings({});
  pc::setPromptStyle(pc::PromptStyle::Keyboard);
  pc::setScreenSkip(false);  // scripted runs
  pcScreenActivated(0, 39);
  CHECK(taps(40, PC_INPUT_MENU).empty());
  pcScreenActivated(0, 38);
  pc::setPromptStyle(pc::PromptStyle::Automatic);
}

TEST_NAMED(game_key_cut, "prompts.game_key_cut_from_a_picture") {
  // A key as the name-entry keyboard draws them: a dark face with a light letter, in a bright rim, on dark metal.
  pc::keycaps::Image picture;
  picture.width = picture.height = 64;
  picture.rgba.assign(64u * 64 * 4, 255);
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 64; ++x) {
      const float d = std::hypot(x + 0.5f - 32.0f, y + 0.5f - 32.0f);
      const bool letter = x >= 30 && x < 34 && y >= 25 && y < 39;
      const uint8_t v = d >= 12.0f && d < 15.0f ? 200 : letter && d < 10.0f ? 220 : d < 12.0f ? 20 : 30;
      uint8_t* p = &picture.rgba[(static_cast<size_t>(y) * 64 + x) * 4];
      p[0] = p[1] = p[2] = v;
    }
  }
  pc::keycaps::Image key;
  uint8_t label[3];
  float face = 0.0f;
  CHECK(pc::pages::cutKey(picture, 31.0f, 33.0f, &key, label, &face));
  CHECK(key.width == key.height && key.width >= 30 && key.width <= 36);
  CHECK(key.rgba[3] == 0);  // clear outside the rim
  const int c = key.width / 2;
  CHECK(key.rgba[(static_cast<size_t>(c) * key.width + c) * 4] < 40);  // the letter is gone from the face
  CHECK(label[0] > 180);                                                // and its colour kept for the labels
  CHECK(face > 0.2f && face < 0.45f);
}

TEST_NAMED(mission_names, "mission_names.read_from_the_mission_log") {
  // missionlog.scr's text as the screen lays it out: each string from a 4-byte boundary, its 0 and one to four bytes
  // of 0xff; other data around it. The names are made up, but laid out as the disc's: D-Day (its title, its opening,
  // two levels), then missions 1-5 (a title, the briefing, the levels).
  std::vector<uint8_t> file(64, 0x3c);
  const auto add = [&](const std::string& text) {
    file.insert(file.end(), text.begin(), text.end());
    file.push_back(0);
    do {
      file.push_back(0xff);
    } while (file.size() % 4 != 0);
  };
  add("Medal Awarded!");
  add(" ");
  add("Beach");
  add("Beach opening");
  add("Sand");
  add("Dunes\xe9");  // Latin-1, as the game's text is
  const int stages[] = {4, 3, 3, 3, 4};
  for (int m = 1; m <= 5; ++m) {
    add("Mission " + std::to_string(m));
    add("Orders");
    for (int k = 1; k <= stages[m - 1]; ++k) {
      add("Level " + std::to_string(m) + "." + std::to_string(k));
    }
  }
  add("Matt E rules!");
  file.insert(file.end(), {1, 2, 3, 0, 0, 0, 0, 0});
  pc::MissionNames names;
  CHECK(pc::parseMissionLog(file.data(), file.size(), &names));
  CHECK(names.mission[6] == "Beach");
  CHECK(names.stage[6][0] == "Sand");
  CHECK(names.stage[6][1] == "Dunes\xc3\xa9");  // in UTF-8
  CHECK(names.mission[1] == "Mission 1" && names.stage[1][3] == "Level 1.4");
  CHECK(names.mission[5] == "Mission 5" && names.stage[5][3] == "Level 5.4");
  CHECK(names.stage[2][3].empty());
  // A mission whose second string isn't the briefing the others have: not the mission list.
  file.assign(64, 0x3c);
  add("Beach");
  add("Beach opening");
  add("Sand");
  add("Dunes");
  for (int m = 1; m <= 5; ++m) {
    add("Mission " + std::to_string(m));
    add(m == 3 ? "Other" : "Orders");
    for (int k = 1; k <= stages[m - 1]; ++k) {
      add("Level");
    }
  }
  CHECK(!pc::parseMissionLog(file.data(), file.size(), &names));
}

TEST_NAMED(keycaps_draw, "keycaps.draw_and_encode") {
  const pc::keycaps::Image key = pc::keycaps::drawKey({"Esc", 0, false}, 128, 128);
  CHECK(key.width == 128 && key.height == 128 && key.rgba.size() == 128u * 128 * 4);
  int opaque = 0;
  for (size_t i = 3; i < key.rgba.size(); i += 4) {
    opaque += key.rgba[i] == 255;
  }
  CHECK(opaque > 128 * 128 / 3);  // a keycap, not an empty picture
  CHECK(key.rgba[3] == 0);         // with a clear corner
  const std::vector<uint8_t> png = pc::keycaps::encodePng(key);
  CHECK(png.size() > 8 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G');
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 4 && std::string(argv[1]) == "--game-keys") {  // SAVE_MASTER.gsh I_HL.gsh: the game's own keys
    const auto read = [](const char* path, pc::keycaps::Image* image) {
      std::ifstream in(path, std::ios::binary);
      const std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      return pc::pages::decodeShape(data.data(), data.size(), image);
    };
    pc::keycaps::Image master, lit;
    pc::keycaps::GameKeyArt art;
    if (!read(argv[2], &master) || !read(argv[3], &lit) || !pc::pages::gameKeyArt(master, lit, &art)) {
      std::fprintf(stderr, "no game keys in %s and %s\n", argv[2], argv[3]);
      return 1;
    }
    pc::keycaps::setGameKeyArt(art);
    pc::keycaps::setStyle(pc::keycaps::Style::GameKey);
    argc -= 3;
    argv += 3;
  }
  if (argc >= 3 && std::string(argv[1]) == "--pad") {  // KIND: the pictures below as that controller shows them
    pc::PadButtons buttons;
    if (!pc::parsePadButtons(argv[2], &buttons)) {
      std::fprintf(stderr, "--pad: xbox, playstation, nintendo or gamecube, not %s\n", argv[2]);
      return 1;
    }
    pc::setPadButtons(buttons);
    pc::notePadEventForTest(true, SDL_GAMEPAD_TYPE_XBOXONE);
    argc -= 2;
    argv += 2;
  }
  if (argc >= 2 && std::string(argv[1]) == "--typewriter") {  // the pictures below with typewriter keys
    pc::keycaps::setStyle(pc::keycaps::Style::Typewriter);
    --argc;
    ++argv;
  }
  if (argc == 3 && std::string(argv[1]) == "--key-sheet") {  // FILE.png: keys and mouse buttons on the menus' paper
    using namespace pc::keycaps;
    const int size = 64, gap = 10, wide = 132;
    struct Item {
      Image picture;
    };
    std::vector<Image> row1, row2;
    for (const char* label : {"W", "A", "S", "D", "E", "R", "Q", "F", "G", "V", "1", "4"}) {
      row1.push_back(drawKey({label}, size, size));
    }
    row1.push_back(drawKey({"W", kNoArrow, true}, size, size));
    for (const char* label : {"SPACE", "CTRL", "ENTER"}) {
      row2.push_back(drawKey({label}, wide, size));
    }
    for (const char* label : {"ESC", "TAB"}) {
      row2.push_back(drawKey({label}, size, size));
    }
    for (int arrow : {kUp, kLeft, kDown, kRight}) {
      row2.push_back(drawKey({"", arrow}, size, size));
    }
    std::vector<Image> row3;
    for (int button = 0; button <= 7; ++button) {
      row3.push_back(drawMouse(button, size, size));
    }
    Face cluster[4] = {{"W"}, {"A"}, {"S"}, {"D"}};
    row3.push_back(drawCluster(cluster, size * 3 / 2, size));
    const auto rowWidth = [&](const std::vector<Image>& row) {
      int w = gap;
      for (const Image& i : row) {
        w += i.width + gap;
      }
      return w;
    };
    Image sheet;
    sheet.width = std::max({rowWidth(row1), rowWidth(row2), rowWidth(row3)});
    sheet.height = gap + 3 * (size + gap);
    sheet.rgba.resize(static_cast<size_t>(sheet.width) * sheet.height * 4);
    for (size_t i = 0; i < sheet.rgba.size(); i += 4) {  // the menus' paper
      sheet.rgba[i] = 150;
      sheet.rgba[i + 1] = 146;
      sheet.rgba[i + 2] = 136;
      sheet.rgba[i + 3] = 255;
    }
    int y = gap;
    for (const auto* row : {&row1, &row2, &row3}) {
      int x = gap;
      for (const Image& i : *row) {
        blit(sheet, i, x, y);
        x += i.width + gap;
      }
      y += size + gap;
    }
    const std::vector<uint8_t> bytes = encodePng(sheet);
    std::ofstream file(argv[2], std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return file ? 0 : 1;
  }
  if (argc == 3 && std::string(argv[1]) == "--pad-sheet") {  // FILE.png: every controller button, a row a kind
    using namespace pc::keycaps;
    const int size = 64, gap = 10;
    const pc::PadFamily families[] = {pc::PadFamily::Xbox, pc::PadFamily::PlayStation, pc::PadFamily::Nintendo};
    std::vector<std::vector<Image>> rows;
    for (const pc::PadFamily family : families) {
      std::vector<Image> row;
      for (int glyph = 0; glyph < pc::padglyphs::kGlyphs; ++glyph) {
        const auto g = static_cast<pc::padglyphs::Glyph>(glyph);
        row.push_back(pc::padglyphs::draw(family, g, pc::padglyphs::wide(g) ? size * 3 / 2 : size, size,
                                          g == pc::padglyphs::kDPad ? kUp : kNoArrow));
      }
      rows.push_back(std::move(row));
    }
    Image sheet;
    for (const auto& row : rows) {
      int w = gap;
      for (const Image& i : row) {
        w += i.width + gap;
      }
      sheet.width = std::max(sheet.width, w);
    }
    sheet.height = gap + static_cast<int>(rows.size()) * (size + gap);
    sheet.rgba.resize(static_cast<size_t>(sheet.width) * sheet.height * 4);
    for (size_t i = 0; i < sheet.rgba.size(); i += 4) {  // the menus' paper
      sheet.rgba[i] = 150;
      sheet.rgba[i + 1] = 146;
      sheet.rgba[i + 2] = 136;
      sheet.rgba[i + 3] = 255;
    }
    int y = gap;
    for (const auto& row : rows) {
      int x = gap;
      for (const Image& i : row) {
        blit(sheet, i, x, y);
        x += i.width + gap;
      }
      y += size + gap;
    }
    const std::vector<uint8_t> bytes = encodePng(sheet);
    std::ofstream file(argv[2], std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return file ? 0 : 1;
  }
  if (argc == 3 && std::string(argv[1]) == "--pictures") {
    pc::loadBindings("");
    pc::writePromptPictures(argv[2]);
    return 0;
  }
  if (argc >= 4 && std::string(argv[1]) == "--page-pictures") {  // DIR [--layout L] FILE.gsh...: journal pages, layouts
    int first = 3;
    int layout = PC_LAYOUT_CLASSIC;
    if (argc >= 6 && std::string(argv[3]) == "--layout" && pc::parseKeyboardLayout(argv[4], &layout)) {
      first = 5;
    }
    pc::setKeyboardLayout(layout);
    pc::loadBindings("");
    int bad = 0;
    for (int i = first; i < argc; ++i) {
      const std::filesystem::path in{argv[i]};
      const std::filesystem::path out = std::filesystem::path(argv[2]) / (in.stem().string() + ".png");
      if (!pc::writePagePicture(in.string(), out.string())) {
        std::fprintf(stderr, "not a journal page or layout: %s\n", argv[i]);
        ++bad;
      }
    }
    return bad == 0 ? 0 : 1;
  }
  if (argc == 2 && std::string(argv[1]) == "--list") {
    for (const auto& [name, run] : tests()) {
      std::printf("%s\n", name.c_str());
    }
    return 0;
  }
  int ran = 0;
  for (const auto& [name, run] : tests()) {
    if (argc < 2 || name == argv[1]) {
      run();
      ++ran;
    }
  }
  if (ran == 0) {
    std::fprintf(stderr, "no such test\n");
    return 1;
  }
  return 0;
}
