// The player's settings as data: what each one is, its values, its default, whether it applies at once or at the
// next start, and settings.ini, where each change is written at once. The settings overlay (settings_overlay.cpp)
// shows and changes them; a menu inside the game could later use the same model. Key bindings are bindings.cpp's.
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace pc {

class Settings;

enum class SettingType {
  Choice,  // one of `choices` (or another value `valid` accepts, as settings.ini may hold)
  Toggle,  // on or off
  Number,  // from min to max
};

struct SettingChoice {
  const char* value;  // as settings.ini has it
  const char* label;  // for people
  const char* help = "";  // shown while the choice is hovered in the open list; empty where the label says it all
};

struct SettingInfo {
  const char* key;      // settings.ini's key
  const char* section;  // Video, Sound, Subtitles (in Sound), Controls and Layout (Controls, Keyboard and mouse), Controller and ControllerModern (Controls, Controller) or Footer (on every tab)
  const char* label;
  const char* help;  // what the setting is, in a sentence or two; each choice's own is in `choices`
  SettingType type;
  std::vector<SettingChoice> choices;
  double min = 0, max = 0, step = 0;  // Number
  const char* suffix = "";            // Number: after the value on the slider (x for a multiple; %% for percent)
  const char* fallback;               // the default
  bool restart = false;               // takes effect at the next start
  bool enabled = true;                // false: shown, but can't be changed yet
  const char* disabledWhy = "";
  // Choice: whether a value outside `choices` is good too (a resolution of 900, say). Null: only the choices.
  bool (*valid)(const std::string&) = nullptr;
};

class SettingsModel {
 public:
  // Applies a changed value to the running game; false if it can't until the next start.
  using Applier = std::function<bool(const std::string& key, const std::string& value)>;

  static const std::vector<SettingInfo>& infos();
  static const SettingInfo* info(const std::string& key);

  // Reads every setting from settings.ini (kept to write changes back), reporting values that aren't good ones;
  // those, and missing ones, take their defaults.
  void load(Settings* ini);
  // What the game started with, where the command line overrode settings.ini: a restart setting shows as needing a
  // restart only when its value differs from this.
  void setRunning(const std::string& key, const std::string& value);
  void setApplier(Applier applier) { m_applier = std::move(applier); }

  std::string get(const std::string& key) const;
  double number(const std::string& key) const;
  bool on(const std::string& key) const;

  // Changes a setting: checked, written to settings.ini and applied. False, with why, if the value isn't one the
  // setting takes (nothing changes then).
  bool set(const std::string& key, const std::string& value, std::string* why = nullptr);
  // Every setting back to its default.
  void resetAll();
  // A value the game changed itself (Alt+Enter's full screen): shown, not written or applied.
  void observe(const std::string& key, const std::string& value);

  // Whether the setting's value takes effect only at the next start, and differs from what's running.
  bool restartNeeded(const std::string& key) const;
  bool anyRestartNeeded() const;

  // The value as settings.ini should have it, or empty if it isn't one the setting takes.
  static std::string normalize(const SettingInfo& info, const std::string& value);

 private:
  struct Entry {
    std::string value;
    std::string running;
    bool liveFailed = false;  // the applier couldn't apply it: needs a restart
  };
  Entry* entry(const std::string& key);
  const Entry* entry(const std::string& key) const;

  Settings* m_ini = nullptr;
  std::vector<Entry> m_entries;  // as infos()
  Applier m_applier;
};

// The game's settings.
SettingsModel& userSettings();

// The first start's choice (first_start.hpp), kept as settings.ini's experience (modern or classic): asked while it's
// missing. Modern: the Modern picture preset, the HUD at the screen's edges, hold to crouch, no lean. Classic: the
// GameCube preset, the HUD as in 4:3, toggle crouch, lean as on the GameCube.
enum class Experience { Modern, Classic };
bool experienceChosen(const Settings& ini);
const std::vector<std::pair<const char*, const char*>>& experienceSettings(Experience experience);
// Sets its settings (written and applied as the overlay's changes are) and keeps the choice.
void chooseExperience(SettingsModel& model, Settings& ini, Experience experience);
// A player who chose Modern in a version before the Bug fixes setting gets it as Modern has it now. Call after load().
void addNewModernSettings(SettingsModel& model, const Settings& ini);

// The resolution setting's value as people read it: "Native (recommended)", "640x448 (original)", "1920x1080". The
// width is the picture's: the window's shape (displayAspect, its width over its height) with Picture shape Widescreen
// (fill), else 4:3.
std::string resolutionLabel(const std::string& value, double displayAspect, bool fill);

}  // namespace pc
