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
  add({.key = "pause_on_focus_loss", .section = "Video", .label = "Pause when you switch away",
       .help = "On: Alt+Tab or a click on another window pauses the game while you play.",
       .type = SettingType::Toggle, .choices = kOnOff, .fallback = "on"});
  // Not kept in settings.ini: it shows which preset the settings it sets match, else Custom (kPresets).
  add({.key = "preset", .section = "Video", .label = "Preset",
       .help = "Sets several picture settings at once. Change one of them afterwards and this shows Custom.",
       .type = SettingType::Choice,
       .choices = {{"modern", "Modern (recommended)",
                    "The sharpest picture, filling the screen, as smooth as your display allows."},
                   {"gamecube", "GameCube",
                    "The picture as the GameCube drew it: 640x448, 4:3, 60 frames a second, softened slightly and "
                    "with no anti-aliasing."}},
       .fallback = "modern"});
  // The labels here are for a 16:9 screen; the overlay names each with the picture's own shape (resolutionLabel).
  add({.key = "resolution", .section = "Video", .label = "Resolution",
       .help = "How sharp the game is drawn. Above your screen's own, edges come out smoother, but it costs more.",
       .type = SettingType::Choice,
       .choices = {{"window", "Native (recommended)", "Your screen's or window's own resolution."},
                   {"original", "640x448 (original)", "The GameCube's own picture, scaled up with crisp pixels."},
                   {"896", "2x original"}, {"1344", "3x original"}, {"1792", "4x original"}, {"720", "1280x720"},
                   {"1080", "1920x1080"}, {"1440", "2560x1440"}, {"2160", "3840x2160"}},
       .fallback = "window", .valid = validHeight});
  add({.key = "fullscreen", .section = "Video", .label = "Full screen",
       .help = "On: fills the monitor the window is on, with no border. Alt+Enter switches too.",
       .type = SettingType::Toggle, .choices = kOnOff, .fallback = "on"});
  add({.key = "vsync", .section = "Video", .label = "VSync",
       .help = "On: each frame waits for the display, so the picture never tears.", .type = SettingType::Toggle,
       .choices = kOnOff, .fallback = "on"});
  add({.key = "fps", .section = "Video", .label = "Frame limit",
       .help = "The most frames drawn each second. Above 60, turning with the mouse is smoother too.",
       .type = SettingType::Choice,
       .choices = {{"display", "The display's refresh rate"},
                   {"60", "60 (original)", "One frame for each of the game's 60 updates a second."},
                   {"120", "120"}, {"144", "144"}, {"165", "165"}, {"240", "240"}, {"360", "360"},
                   {"max", "Unlimited",
                    "As many as your PC can draw. With VSync on, the display's rate still caps it."}},
       .fallback = "display", .valid = validFps});
  add({.key = "smooth_motion", .section = "Video", .label = "Smooth motion",
       .help = "On: above 60 frames a second, soldiers, vehicles and objects move smoothly between the game's "
               "updates.",
       .type = SettingType::Toggle, .choices = kOnOff, .fallback = "on", .restart = true});
  add({.key = "motion_blur", .section = "Video", .label = "Motion blur",
       .help = "Blurs the view as you turn and move, as a film camera would. Your weapon and the HUD stay sharp.",
       .type = SettingType::Choice, .choices = {{"off", "Off"}, {"low", "Low"}, {"high", "High"}},
       .fallback = "off"});
  add({.key = "fps_counter", .section = "Video", .label = "Show frame rate",
       .help = "On: frames a second, in the top right corner.", .type = SettingType::Toggle, .choices = kOnOff,
       .fallback = "on"});
  add({.key = "msaa", .section = "Video", .label = "Anti-aliasing (MSAA)",
       .help = "Smooths jagged edges. Off draws them as the GameCube did.", .type = SettingType::Choice,
       .choices = {{"1", "Off"}, {"4", "4x"}}, .fallback = "4", .restart = true});
  add({.key = "aniso", .section = "Video", .label = "Anisotropic filtering",
       .help = "Keeps floors, roads and walls sharp where you see them at a slant. Off looks as the GameCube did.",
       .type = SettingType::Choice, .choices = {{"1", "Off"}, {"2", "2x"}, {"4", "4x"}, {"8", "8x"}, {"16", "16x"}},
       .fallback = "16", .restart = true});
  add({.key = "backend", .section = "Video", .label = "Graphics API",
       .help = "How the game talks to your graphics card. Change it only if the game misbehaves on your PC.",
       .type = SettingType::Choice,
       .choices = {{"auto", "Automatic", "Direct3D 12, or Vulkan if Direct3D 12 doesn't work."},
                   {"d3d12", "Direct3D 12"}, {"vulkan", "Vulkan"}},
       .fallback = "auto", .restart = true});
  add({.key = "aspect", .section = "Video", .label = "Picture shape",
       .help = "The shape of the picture. It is never stretched.", .type = SettingType::Choice,
       .choices = {{"fill", "Widescreen",
                    "Fills the whole screen and shows more of the world. Menus and movies keep their shape."},
                   {"original", "Original (4:3)", "The game's own shape, with black bars."}},
       .fallback = "fill"});
  add({.key = "deflicker", .section = "Video", .label = "Deflicker filter",
       .help = "On: softens the picture slightly, as the GameCube did so that TVs wouldn't flicker.",
       .type = SettingType::Toggle, .choices = kOnOff, .fallback = "off"});
  add({.key = "sharpen", .section = "Video", .label = "Sharpening",
       .help = "Brings out detail in soft textures, without haloes round edges. 0 is off.",
       .type = SettingType::Number, .min = 0, .max = 1, .step = 0.05, .fallback = "0"});
  add({.key = "brightness", .section = "Video", .label = "Brightness",
       .help = "Lifts or deepens the dark and middle tones; black and white stay as they are. 1 is the game's own.",
       .type = SettingType::Number, .min = 0.5, .max = 2, .step = 0.05, .fallback = "1"});
  add({.key = "look", .section = "Video", .label = "Look",
       .help = "A style laid over the whole picture, menus and HUD too.", .type = SettingType::Choice,
       .choices = {{"off", "Off (the game's own)"},
                   {"newsreel", "Newsreel", "Black and white film, with grain, flicker, scratches and dust."},
                   {"sepia", "1940s print", "Warm, faded colour."},
                   {"warfilm", "War film", "Drained colour, hard contrast and deep blacks."},
                   {"vivid", "Vivid", "A touch more colour and contrast."},
                   {"tv", "TV (2002)", "The GameCube on a TV of its day: scan lines and a soft picture."}},
       .fallback = "off"});
  add({.key = "look_strength", .section = "Video", .label = "Look strength",
       .help = "How strongly the look shows.", .type = SettingType::Number, .min = 0, .max = 100, .step = 5,
       .suffix = "%%", .fallback = "100"});
  add({.key = "hud", .section = "Video", .label = "HUD placement",
       .help = "Where the compass and the ammo sit when the picture is wider than 4:3.", .type = SettingType::Choice,
       .choices = {{"edges", "At the screen's edges"}, {"center", "As in 4:3"}}, .fallback = "edges"});
  // Sound
  add({.key = "master_volume", .section = "Sound", .label = "Master volume",
       .help = "The volume of all the sound, on top of the effects and music volumes above.",
       .type = SettingType::Number, .min = 0, .max = 100, .step = 1, .fallback = "25"});
  // The other languages' texts are on the American disc (sound.cpp's SMUL records); French has about as many as
  // English, Spanish and Italian all of them.
  add({.key = "subtitle_language", .section = "Subtitles", .label = "Subtitle language",
       .help = "The language of the subtitles, when they are on. The voices stay as they are.",
       .type = SettingType::Choice,
       .choices = {{"english", "English"}, {"spanish", "Espa\xc3\xb1ol"}, {"italian", "Italiano"},
                   {"french", "Fran\xc3\xa7" "ais", "Some lines have no French text on the disc, as in English."}},
       .fallback = "english"});
  // Controls
  add({.key = "mouse_sensitivity", .section = "Controls", .label = "Mouse sensitivity",
       .help = "How far the mouse turns the view. The same number turns as far as in Quake and Source games.",
       .type = SettingType::Number, .min = 0.1, .max = 20, .step = 0.05, .fallback = "1.5"});
  add({.key = "aim_sensitivity", .section = "Controls", .label = "Aim sensitivity",
       .help = "How far the mouse turns while you aim. 1x turns as far as when you don't.",
       .type = SettingType::Number, .min = 0.05, .max = 2, .step = 0.05, .fallback = "0.75", .suffix = "x"});
  add({.key = "scope_sensitivity", .section = "Controls", .label = "Scope sensitivity",
       .help = "How far the mouse turns through a sniper scope, at any zoom. 1x turns as far as when you don't aim.",
       .type = SettingType::Number, .min = 0.05, .max = 2, .step = 0.05, .fallback = "0.75", .suffix = "x"});
  add({.key = "invert_mouse", .section = "Controls", .label = "Invert mouse",
       .help = "On: pushing the mouse forward looks down. The game's own Invert look does this too, so with both "
               "on they cancel out.",
       .type = SettingType::Toggle, .choices = kOnOff, .fallback = "off"});
  add({.key = "button_prompts", .section = "Controls", .label = "Button prompts",
       .help = "Which buttons the menus and hints show.", .type = SettingType::Choice,
       .choices = {{"auto", "Automatic",
                    "Keys while you play with the keyboard and mouse, the GameCube's buttons once you use a "
                    "controller."},
                   {"keyboard", "Keyboard and mouse"}, {"gamecube", "GameCube buttons"}},
       .fallback = "auto"});
  // settings.ini's keyboard_layout: lean (the Lean keys layout, removed) is read as classic (main.cpp moves its keys
  // back).
  add({.key = "keyboard_layout", .section = "Layout", .label = "Lean",
       .help = "What moving while you aim does.", .type = SettingType::Choice,
       .choices = {{"classic", "Lean (classic)",
                    "As on the GameCube: you stay in place. Stepping to the side leans round a corner; forward and "
                    "back rise and duck."},
                   {"nolean", "No lean", "You walk while aiming just as when you don't. Nothing leans or ducks."}},
       .fallback = "classic"});
  add({.key = "crouch_mode", .section = "Layout", .label = "Crouch",
       .help = "How the crouch key works.", .type = SettingType::Choice,
       .choices = {{"toggle", "Toggle (original)", "One press crouches, the next stands up, as on the GameCube."},
                   {"hold", "Hold", "Crouched while the key is held. Let go and you stand once there's room."}},
       .fallback = "toggle"});
  add({.key = "crosshair", .section = "Layout", .label = "Crosshair",
       .help = "When the crosshair is on screen.", .type = SettingType::Choice,
       .choices = {{"original", "Classic",
                    "As on the GameCube: always on Easy, only while you aim on Normal and Hard."},
                   {"always", "Always", "The crosshair stays on screen, hidden while you reload."}},
       .fallback = "original"});
  // Controller
  add({.key = "pad_layout", .section = "Controller", .label = "Layout",
       .help = "What the controller's buttons do.", .type = SettingType::Choice,
       .choices = {{"modern", "Modern", "The buttons listed below, which you can change, and finer turning."},
                   {"original", "Original (GameCube)",
                    "The game's own layouts and turning, picked in its Options screen, Controller. A GameCube "
                    "controller always uses these."}},
       .fallback = "modern"});
  add({.key = "pad_sensitivity", .section = "ControllerModern", .label = "Look sensitivity",
       .help = "How fast the stick turns the view. 1x is the GameCube's top speed.", .type = SettingType::Number,
       .min = 0.25, .max = 4, .step = 0.05, .suffix = "x", .fallback = "1.5"});
  add({.key = "pad_aim_sensitivity", .section = "ControllerModern", .label = "Aim sensitivity",
       .help = "How fast the stick turns while you aim. 1x turns as fast as when you don't, for most weapons.",
       .type = SettingType::Number, .min = 0.1, .max = 2, .step = 0.05, .suffix = "x", .fallback = "0.75"});
  add({.key = "pad_scope_sensitivity", .section = "ControllerModern", .label = "Scope sensitivity",
       .help = "How fast the stick turns through a sniper scope. The game slows it further as you zoom in.",
       .type = SettingType::Number, .min = 0.1, .max = 4, .step = 0.05, .suffix = "x", .fallback = "1"});
  add({.key = "pad_deadzone", .section = "ControllerModern", .label = "Stick dead zone",
       .help = "How far a stick moves before it counts. Raise it if the view drifts by itself.",
       .type = SettingType::Number, .min = 0, .max = 40, .step = 1, .suffix = "%%", .fallback = "12"});
  add({.key = "pad_invert", .section = "ControllerModern", .label = "Invert look",
       .help = "On: pushing the stick up looks down. The game's own Invert look does this too, so with both on they "
               "cancel out.",
       .type = SettingType::Toggle, .choices = kOnOff, .fallback = "off"});
  add({.key = "pad_sticks", .section = "ControllerModern", .label = "Sticks",
       .help = "Which stick moves and which looks.", .type = SettingType::Choice,
       .choices = {{"default", "Left moves, right looks"}, {"southpaw", "Right moves, left looks"}},
       .fallback = "default"});
  add({.key = "pad_crouch", .section = "ControllerModern", .label = "Crouch",
       .help = "How the controller's crouch button works.", .type = SettingType::Choice,
       .choices = {{"toggle", "Toggle", "One press crouches, the next stands up."},
                   {"hold", "Hold", "Crouched while the button is held."}},
       .fallback = "toggle"});
  add({.key = "pad_vibration", .section = "Controller", .label = "Vibration strength",
       .help = "How hard the controller shakes. The game's own Vibration option must be on too.",
       .type = SettingType::Number, .min = 0, .max = 100, .step = 5, .suffix = "%%", .fallback = "50"});
  add({.key = "controller_buttons", .section = "Controller", .label = "Button pictures",
       .help = "Which buttons the menus and hints show while you use a controller.", .type = SettingType::Choice,
       .choices = {{"auto", "Automatic", "Your controller's own."}, {"xbox", "Xbox"}, {"playstation", "PlayStation"},
                   {"nintendo", "Nintendo"}, {"gamecube", "GameCube"}},
       .fallback = "auto"});
  add({.key = "bug_fixes", .section = "Footer", .label = "Bug fixes",
       .help = "Fixes bugs from the original game: a ladder that drops you, soldiers firing through doors, a captain who gets stuck on D-Day.",
       .type = SettingType::Toggle, .choices = kOnOff, .fallback = "off"});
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
      {"preset", "modern"}, {"hud", "edges"}, {"crouch_mode", "hold"}, {"keyboard_layout", "nolean"},
      {"crosshair", "always"}, {"pad_layout", "modern"}, {"bug_fixes", "on"}};
  static const std::vector<std::pair<const char*, const char*>> classic = {
      {"preset", "gamecube"}, {"hud", "center"}, {"crouch_mode", "toggle"}, {"keyboard_layout", "classic"},
      {"crosshair", "original"}, {"pad_layout", "original"}, {"bug_fixes", "off"}};
  return experience == Experience::Modern ? modern : classic;
}

void chooseExperience(SettingsModel& model, Settings& ini, Experience experience) {
  for (const auto& [key, value] : experienceSettings(experience)) {
    model.set(key, value);
  }
  ini.set("experience", experience == Experience::Modern ? "modern" : "classic");
  ini.save();
}

void addNewModernSettings(SettingsModel& model, const Settings& ini) {
  if (ini.get("experience") == "modern" && ini.get("bug_fixes").empty()) {
    model.set("bug_fixes", "on");
  }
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
