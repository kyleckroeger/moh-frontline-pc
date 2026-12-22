#include "user_settings.hpp"

#include "settings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace pc {
namespace {

const std::vector<SettingChoice> kOnOff = {{"on", "On"}, {"off", "Off"}};

bool validHeight(const std::string& text) {
  char* end = nullptr;
  const long n = std::strtol(text.c_str(), &end, 10);
  return !text.empty() && *end == '\0' && n >= 448 && n <= 4320;
}

bool validFps(const std::string& text) {
  char* end = nullptr;
  const long n = std::strtol(text.c_str(), &end, 10);
  return !text.empty() && *end == '\0' && n >= 30 && n <= 1000;
}

std::vector<SettingInfo> makeInfos() {
  std::vector<SettingInfo> list;
  const auto add = [&](SettingInfo info) { list.push_back(std::move(info)); };
  // Video
  add({.key = "pause_on_focus_loss", .section = "Video", .label = "Pause when the window loses focus",
       .help = "Alt+Tab or a click on another window opens the game's pause screen.", .type = SettingType::Toggle,
       .choices = kOnOff, .fallback = "on"});
  // Not kept in settings.ini: it shows which preset the settings it sets match, else Custom (kPresets).
  add({.key = "preset", .section = "Video", .label = "Preset",
       .help = "Sets the picture settings at once. Modern: the sharpest picture, filling the screen, smooth at "
               "your display's rate, the frame rate shown. GameCube: as the original drew it: 640x448, 4:3, no "
               "anti-aliasing, the textures filtered as the game asks, 60 frames a second, softened as the "
               "GameCube softened each frame, no frame rate shown. Changing any of them afterwards shows Custom.",
       .type = SettingType::Choice, .choices = {{"modern", "Modern (recommended)"}, {"gamecube", "GameCube"}},
       .fallback = "modern"});
  // The labels here are for a 16:9 screen; the overlay names each with the picture's own shape (resolutionLabel).
  add({.key = "resolution", .section = "Video", .label = "Resolution",
       .help = "How sharp the 3D picture is drawn, then scaled to the window without blurring its pixels. Native "
               "draws at the window's or screen's own resolution. 640x448 is the GameCube's own picture, and 2x "
               "to 4x are whole multiples of it. Above the screen's own, the picture is drawn bigger and shrunk "
               "to fit, smoothing edges (and costing more).",
       .type = SettingType::Choice,
       .choices = {{"window", "Native (recommended)"}, {"original", "640x448 (original)"}, {"896", "2x original"},
                   {"1344", "3x original"}, {"1792", "4x original"}, {"720", "1280x720"}, {"1080", "1920x1080"},
                   {"1440", "2560x1440"}, {"2160", "3840x2160"}},
       .fallback = "window", .valid = validHeight});
  add({.key = "fullscreen", .section = "Video", .label = "Full screen",
       .help = "Borderless, on the monitor the window is on. Alt+Enter switches too.", .type = SettingType::Toggle,
       .choices = kOnOff, .fallback = "on"});
  add({.key = "vsync", .section = "Video", .label = "VSync",
       .help = "Wait for the display, so the picture never tears. Off shows frames as soon as they're drawn.",
       .type = SettingType::Toggle, .choices = kOnOff, .fallback = "on"});
  add({.key = "fps", .section = "Video", .label = "Frame limit",
       .help = "Frames a second at most. Above 60, frames between the game's 60 updates turn the view with fresh "
               "mouse input. Unlimited goes past the display's rate only with VSync off.",
       .type = SettingType::Choice,
       .choices = {{"display", "The display's refresh rate"}, {"60", "60 (the game's own frames)"}, {"120", "120"},
                   {"144", "144"}, {"165", "165"}, {"240", "240"}, {"360", "360"}, {"max", "Unlimited"}},
       .fallback = "display", .valid = validFps});
  add({.key = "smooth_motion", .section = "Video", .label = "Smooth motion",
       .help = "Above 60 frames a second, draw soldiers, vehicles and props moving smoothly between the game's "
               "updates (up to 16.7 ms late). Off: they move 60 times a second.",
       .type = SettingType::Toggle, .choices = kOnOff, .fallback = "on", .restart = true});
  add({.key = "motion_blur", .section = "Video", .label = "Motion blur",
       .help = "Blurs the view as it turns or moves, as a film camera would; the same at any frame rate. The weapon "
               "in hand and the HUD stay sharp.",
       .type = SettingType::Choice, .choices = {{"off", "Off"}, {"low", "Low"}, {"high", "High"}},
       .fallback = "off"});
  add({.key = "fps_counter", .section = "Video", .label = "Show frame rate",
       .help = "Frames a second, in the top right corner.", .type = SettingType::Toggle, .choices = kOnOff,
       .fallback = "on"});
  add({.key = "msaa", .section = "Video", .label = "Anti-aliasing (MSAA)",
       .help = "Smooths jagged edges. Off draws as the GameCube did.", .type = SettingType::Choice,
       .choices = {{"1", "Off"}, {"4", "4x"}}, .fallback = "4", .restart = true});
  add({.key = "aniso", .section = "Video", .label = "Anisotropic filtering",
       .help = "Keeps textures seen at a slant (floors, roads) sharp. Off filters as the game asks.",
       .type = SettingType::Choice, .choices = {{"1", "Off"}, {"2", "2x"}, {"4", "4x"}, {"8", "8x"}, {"16", "16x"}},
       .fallback = "16", .restart = true});
  add({.key = "backend", .section = "Video", .label = "Graphics API",
       .help = "Automatic takes Direct3D 12 and falls back to Vulkan. Change it if one misbehaves on your PC.",
       .type = SettingType::Choice,
       .choices = {{"auto", "Automatic"}, {"d3d12", "Direct3D 12"}, {"vulkan", "Vulkan"}}, .fallback = "auto",
       .restart = true});
  add({.key = "aspect", .section = "Video", .label = "Picture shape",
       .help = "Widescreen uses the whole screen: the 3D view sees more at the sides, everything there drawn in "
               "full (or more above and below on a narrower screen); menus and movies keep their shape. Original "
               "keeps the game's 4:3 shape with black bars. Never stretched.",
       .type = SettingType::Choice, .choices = {{"fill", "Widescreen"}, {"original", "Original (4:3)"}},
       .fallback = "fill"});
  add({.key = "deflicker", .section = "Video", .label = "Deflicker filter",
       .help = "The GameCube's own softening: each frame it copied out blended every line with the ones above and "
               "below, with the weights the game set, so interlaced TVs didn't flicker. On: softer, as the "
               "original looked.",
       .type = SettingType::Toggle, .choices = kOnOff, .fallback = "off"});
  add({.key = "sharpen", .section = "Video", .label = "Sharpening",
       .help = "Brings out detail in the textures, more where they're soft, without haloes round edges. 0 is off.",
       .type = SettingType::Number, .min = 0, .max = 1, .step = 0.05, .fallback = "0"});
  add({.key = "brightness", .section = "Video", .label = "Brightness",
       .help = "Lifts the dark and middle tones (above 1) or deepens them (below 1); black stays black and white "
               "white. 1 shows the game's own. For dark levels on a dark screen.",
       .type = SettingType::Number, .min = 0.5, .max = 2, .step = 0.05, .fallback = "1"});
  add({.key = "look", .section = "Video", .label = "Look",
       .help = "A look over the whole picture, menus and HUD too. Newsreel: black and white film, with grain, "
               "flicker, scratches and dust. 1940s print: warm, faded colour. War film: drained colour, hard "
               "contrast, deep blacks. Vivid: cleaner, richer colour. TV (2002): the GameCube on a TV of its day, "
               "with scan lines, a soft picture and the deflicker filter. Off: the game's own colours.",
       .type = SettingType::Choice,
       .choices = {{"off", "Off (the game's own)"}, {"newsreel", "Newsreel"}, {"sepia", "1940s print"},
                   {"warfilm", "War film"}, {"vivid", "Vivid"}, {"tv", "TV (2002)"}},
       .fallback = "off"});
  add({.key = "look_strength", .section = "Video", .label = "Look strength",
       .help = "How strongly the look shows, from none to all of it.", .type = SettingType::Number, .min = 0,
       .max = 100, .step = 5, .suffix = "%%", .fallback = "100"});
  add({.key = "hud", .section = "Video", .label = "HUD placement",
       .help = "With Widescreen on a wider screen: the compass at the left edge and the ammo at the right, or where "
               "they are in the game's 4:3 shape.",
       .type = SettingType::Choice, .choices = {{"edges", "At the screen's edges"}, {"center", "As in 4:3"}},
       .fallback = "edges"});
  // Sound
  add({.key = "master_volume", .section = "Sound", .label = "Master volume",
       .help = "All of the sound, after the game's mix: the effects and music volumes above are the game's own, "
               "and this turns the result down. The PC's own setting; the game's menus don't have it.",
       .type = SettingType::Number, .min = 0, .max = 100, .step = 1, .fallback = "25"});
  // Controls
  add({.key = "mouse_sensitivity", .section = "Controls", .label = "Mouse sensitivity",
       .help = "0.022 degrees a count for each unit, as in Quake and Source games, so the same number turns the same.",
       .type = SettingType::Number, .min = 0.1, .max = 20, .step = 0.05, .fallback = "1.5"});
  add({.key = "aim_sensitivity", .section = "Controls", .label = "Aim sensitivity",
       .help = "How far the mouse turns while aiming, times its turn when not aiming: 1x turns the same. The game "
               "slows aiming for the controller's stick, not for the mouse.",
       .type = SettingType::Number, .min = 0.05, .max = 2, .step = 0.05, .fallback = "0.75", .suffix = "x"});
  add({.key = "scope_sensitivity", .section = "Controls", .label = "Scope sensitivity",
       .help = "The same through a sniper scope, at any zoom: 1x turns as far as when not aiming.",
       .type = SettingType::Number, .min = 0.05, .max = 2, .step = 0.05, .fallback = "0.75", .suffix = "x"});
  add({.key = "invert_mouse", .section = "Controls", .label = "Invert mouse",
       .help = "Moving the mouse forward looks down. The PC's own setting, for the mouse alone. The game's own "
               "Invert look (its Options, controller settings) turns the controller's look and the mouse over "
               "too, from the next level it loads: with both on, they cancel out and the mouse looks as normal.",
       .type = SettingType::Toggle, .choices = kOnOff, .fallback = "off"});
  add({.key = "button_prompts", .section = "Controls", .label = "Button prompts",
       .help = "What the menus and hints show for buttons. Automatic follows what you use: keys while you use the "
               "keyboard and mouse, the GameCube's buttons once you use a controller.",
       .type = SettingType::Choice,
       .choices = {{"auto", "Automatic"}, {"keyboard", "Keyboard and mouse"}, {"gamecube", "GameCube buttons"}},
       .fallback = "auto"});
  // settings.ini's keyboard_layout: lean (the Lean keys layout, removed) is read as classic (main.cpp moves its keys
  // back).
  add({.key = "keyboard_layout", .section = "Layout", .label = "Lean",
       .help = "What moving while aiming does. Lean (classic): as on the GameCube, strafing leans round a corner, the "
               "player held where aiming began. No lean: you walk forward, back and to the sides as when not "
               "aiming, and nothing leans.",
       .type = SettingType::Choice, .choices = {{"classic", "Lean (classic)"}, {"nolean", "No lean"}},
       .fallback = "classic"});
  add({.key = "crouch_mode", .section = "Layout", .label = "Crouch",
       .help = "Toggle: as on the GameCube, a press crouches and the next stands. Hold: crouched while the key is "
               "held; let go and you stand as soon as there's room.",
       .type = SettingType::Choice, .choices = {{"toggle", "Toggle (original)"}, {"hold", "Hold"}},
       .fallback = "toggle"});
  return list;
}

// The presets: the settings each sets. "preset" shows the first whose settings all have its values, else Custom.
struct Preset {
  const char* name;
  std::vector<std::pair<const char*, const char*>> values;
};
const std::vector<Preset>& presets() {
  static const std::vector<Preset> list = {
      {"modern",
       {{"resolution", "window"}, {"msaa", "4"}, {"aniso", "16"}, {"aspect", "fill"}, {"fps", "display"},
        {"smooth_motion", "on"}, {"deflicker", "off"}, {"fps_counter", "on"}}},
      {"gamecube",
       {{"resolution", "original"}, {"msaa", "1"}, {"aniso", "1"}, {"aspect", "original"}, {"fps", "60"},
        {"smooth_motion", "off"}, {"deflicker", "on"}, {"fps_counter", "off"}}},
  };
  return list;
}

std::string formatNumber(double n, double step) {
  char text[32];
  if (step >= 1.0) {
    std::snprintf(text, sizeof(text), "%.0f", n);
  } else {
    std::snprintf(text, sizeof(text), "%.2f", n);
    std::string s = text;  // 2.50 -> 2.5, 3.00 -> 3
    while (!s.empty() && s.back() == '0') {
      s.pop_back();
    }
    if (!s.empty() && s.back() == '.') {
      s.pop_back();
    }
    return s;
  }
  return text;
}

}  // namespace

const std::vector<SettingInfo>& SettingsModel::infos() {
  static const std::vector<SettingInfo> list = makeInfos();
  return list;
}

const SettingInfo* SettingsModel::info(const std::string& key) {
  for (const SettingInfo& i : infos()) {
    if (key == i.key) {
      return &i;
    }
  }
  return nullptr;
}

std::string SettingsModel::normalize(const SettingInfo& info, const std::string& value) {
  std::string text = value;
  text.erase(0, text.find_first_not_of(" \t"));
  text.erase(text.find_last_not_of(" \t") + 1);
  switch (info.type) {
  case SettingType::Toggle:
    if (text == "on" || text == "1" || text == "true" || text == "yes") {
      return "on";
    }
    if (text == "off" || text == "0" || text == "false" || text == "no") {
      return "off";
    }
    return {};
  case SettingType::Number: {
    char* end = nullptr;
    const double n = std::strtod(text.c_str(), &end);
    if (text.empty() || *end != '\0' || !std::isfinite(n) || n < info.min || n > info.max) {
      return {};
    }
    return formatNumber(n, info.step);
  }
  case SettingType::Choice:
    for (const SettingChoice& choice : info.choices) {
      if (text == choice.value) {
        return text;
      }
    }
    if (std::string(info.key) == "msaa" && text == "off") {
      return "1";
    }
    if (std::string(info.key) == "aniso" && text == "off") {
      return "1";
    }
    if (std::string(info.key) == "fps" && text == "0") {
      return "max";
    }
    if (std::string(info.key) == "keyboard_layout" && text == "lean") {
      return "classic";  // the Lean keys layout, removed
    }
    return info.valid != nullptr && info.valid(text) ? text : std::string();
  }
  return {};
}

SettingsModel::Entry* SettingsModel::entry(const std::string& key) {
  const auto& list = infos();
  for (size_t i = 0; i < list.size(); ++i) {
    if (key == list[i].key) {
      return i < m_entries.size() ? &m_entries[i] : nullptr;
    }
  }
  return nullptr;
}

const SettingsModel::Entry* SettingsModel::entry(const std::string& key) const {
  return const_cast<SettingsModel*>(this)->entry(key);
}

void SettingsModel::load(Settings* ini) {
  m_ini = ini;
  m_entries.assign(infos().size(), {});
  for (size_t i = 0; i < infos().size(); ++i) {
    const SettingInfo& info = infos()[i];
    Entry& e = m_entries[i];
    const std::string stored =
        ini != nullptr && std::string(info.key) != "preset" ? ini->get(info.key) : std::string();
    e.value = stored.empty() ? std::string() : normalize(info, stored);
    if (!stored.empty() && e.value.empty()) {
      std::fprintf(stderr, "settings.ini: %s can't be %s; using %s\n", info.key, stored.c_str(), info.fallback);
    }
    if (e.value.empty() || !info.enabled) {
      e.value = info.fallback;
    }
    e.running = e.value;
  }
}

void SettingsModel::setRunning(const std::string& key, const std::string& value) {
  if (Entry* e = entry(key)) {
    e->running = value;
  }
}

std::string SettingsModel::get(const std::string& key) const {
  if (key == "preset") {
    for (const Preset& preset : presets()) {
      if (std::all_of(preset.values.begin(), preset.values.end(),
                      [&](const auto& kv) { return get(kv.first) == kv.second; })) {
        return preset.name;
      }
    }
    return "custom";
  }
  const Entry* e = entry(key);
  if (e != nullptr) {
    return e->value;
  }
  const SettingInfo* i = info(key);
  return i != nullptr ? i->fallback : std::string();
}

double SettingsModel::number(const std::string& key) const { return std::strtod(get(key).c_str(), nullptr); }

bool SettingsModel::on(const std::string& key) const { return get(key) == "on"; }

bool SettingsModel::set(const std::string& key, const std::string& value, std::string* why) {
  const SettingInfo* i = info(key);
  Entry* e = entry(key);
  if (i == nullptr || e == nullptr) {
    if (why != nullptr) {
      *why = "no such setting: " + key;
    }
    return false;
  }
  if (!i->enabled) {
    if (why != nullptr) {
      *why = std::string(i->label) + ": " + i->disabledWhy;
    }
    return false;
  }
  const std::string normal = normalize(*i, value);
  if (normal.empty()) {
    if (why != nullptr) {
      *why = std::string(i->label) + " can't be " + value;
    }
    return false;
  }
  if (key == "preset") {  // sets the preset's settings; nothing of its own to keep
    for (const Preset& preset : presets()) {
      if (normal == preset.name) {
        for (const auto& [k, v] : preset.values) {
          set(k, v);
        }
      }
    }
    return true;
  }
  const bool changed = normal != e->value;
  e->value = normal;
  if (m_ini != nullptr) {
    m_ini->set(i->key, normal);
    m_ini->save();
  }
  if (changed || e->liveFailed) {
    if (i->restart) {
      e->liveFailed = false;
    } else if (m_applier) {
      e->liveFailed = !m_applier(key, normal);
      if (!e->liveFailed) {
        e->running = normal;
      }
    } else {
      e->running = normal;
    }
  }
  return true;
}

void SettingsModel::resetAll() {
  for (const SettingInfo& i : infos()) {
    if (i.enabled && std::string(i.key) != "preset") {
      set(i.key, i.fallback);
    }
  }
}

void SettingsModel::observe(const std::string& key, const std::string& value) {
  if (Entry* e = entry(key)) {
    e->value = value;
    e->running = value;
  }
}

bool SettingsModel::restartNeeded(const std::string& key) const {
  const SettingInfo* i = info(key);
  const Entry* e = entry(key);
  if (i == nullptr || e == nullptr) {
    return false;
  }
  return (i->restart || e->liveFailed) && e->value != e->running;
}

bool SettingsModel::anyRestartNeeded() const {
  for (const SettingInfo& i : infos()) {
    if (restartNeeded(i.key)) {
      return true;
    }
  }
  return false;
}

bool experienceChosen(const Settings& ini) {
  const std::string value = ini.get("experience");
  return value == "modern" || value == "classic";
}

const std::vector<std::pair<const char*, const char*>>& experienceSettings(Experience experience) {
  static const std::vector<std::pair<const char*, const char*>> modern = {
      {"preset", "modern"}, {"hud", "edges"}, {"crouch_mode", "hold"}, {"keyboard_layout", "nolean"}};
  static const std::vector<std::pair<const char*, const char*>> classic = {
      {"preset", "gamecube"}, {"hud", "center"}, {"crouch_mode", "toggle"}, {"keyboard_layout", "classic"}};
  return experience == Experience::Modern ? modern : classic;
}

void chooseExperience(SettingsModel& model, Settings& ini, Experience experience) {
  for (const auto& [key, value] : experienceSettings(experience)) {
    model.set(key, value);
  }
  ini.set("experience", experience == Experience::Modern ? "modern" : "classic");
  ini.save();
}

SettingsModel& userSettings() {
  static SettingsModel model;
  return model;
}

std::string resolutionLabel(const std::string& value, double displayAspect, bool fill) {
  if (value == "window") {
    return "Native (recommended)";
  }
  const bool original = value == "original";
  const long height = original ? 448 : std::strtol(value.c_str(), nullptr, 10);
  const double aspect = fill && displayAspect > 0.0 && std::isfinite(displayAspect) ? displayAspect : 4.0 / 3.0;
  if (height <= 0) {
    return value;
  }
  // The GameCube draws 640x448 and shows it as 4:3: in that shape the original is named by its own width.
  const bool fourByThree = std::fabs(aspect - 4.0 / 3.0) < 0.005;
  const long multiple = height % 448 == 0 ? height / 448 : 0;  // a whole multiple of the original's 448 lines
  const long width = multiple > 0 && fourByThree ? 640 * multiple : std::lround(static_cast<double>(height) * aspect);
  const std::string size = std::to_string(width) + "x" + std::to_string(height);
  if (original || multiple == 1) {
    return size + " (original)";
  }
  return multiple > 1 ? size + " (" + std::to_string(multiple) + "x original)" : size;
}

}  // namespace pc
