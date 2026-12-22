#include "start_level.hpp"

#include <pc/level.h>

#include "mission_names.hpp"
#include "restart.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

struct Level {
  int mission;
  int stage;
};

// The campaign in the order it's played (CShellMenu::GetNextLevel): D-Day (mission 6) first.
constexpr Level kCampaign[] = {
    {6, 1}, {6, 2}, {1, 1}, {1, 2}, {1, 3}, {1, 4}, {2, 1}, {2, 2}, {2, 3}, {3, 1},
    {3, 2}, {3, 3}, {4, 1}, {4, 2}, {4, 3}, {5, 1}, {5, 2}, {5, 3}, {5, 4},
};
constexpr int kStages[7] = {0, 4, 3, 3, 3, 4, 2};  // CShellMenu::CheckIfThisIsTheLastLevelForTheMission

int g_mission = -1;  // -1: no --level; 0: list
int g_stage = 0;
int g_endAfter = 0;    // --end-level: game updates into the level
int g_retryAfter = 0;  // --retry-level
int g_killAfter = 0;   // --kill-player
int g_repeatEvery = 0; // --repeat-every
int g_updates = 0;
bool g_started = false;  // --level started this process's level

// "D-Day: Your Finest Hour" for the log, or "" without the game's names.
std::string logName(int mission, int stage) {
  const std::string& title = pc::missionName(mission);
  const std::string& name = pc::stageName(mission, stage);
  return title.empty() || name.empty() ? std::string() : title + ": " + name;
}

}  // namespace

namespace pc {

bool parseLevel(const std::string& text, int* mission, int* stage) {
  if (text == "list") {
    *mission = 0;
    *stage = 0;
    return true;
  }
  char* end = nullptr;
  const long n = std::strtol(text.c_str(), &end, 10);
  if (!text.empty() && *end == '\0' && n >= 1 && n <= 19) {
    *mission = kCampaign[n - 1].mission;
    *stage = kCampaign[n - 1].stage;
    return true;
  }
  if (!text.empty() && (*end == '_' || *end == '-') && n >= 1 && n <= 6) {
    char* end2 = nullptr;
    const long s = std::strtol(end + 1, &end2, 10);
    if (end[1] != '\0' && *end2 == '\0' && s >= 1 && s <= kStages[n]) {
      *mission = static_cast<int>(n);
      *stage = static_cast<int>(s);
      return true;
    }
  }
  return false;
}

void initStartLevel(const Options& options, bool restarted) {
  g_mission = -1;
  g_stage = 0;
  g_started = false;
  g_updates = restartCounters().levelUpdates;  // a test run counts on across a level's end
  if (const int n = restartLevel(); n >= 1 && n <= kCampaignLevels) {  // the settings overlay's level select
    g_mission = kCampaign[n - 1].mission;
    g_stage = kCampaign[n - 1].stage;
    return;
  }
  if (options.level.empty()) {
    return;
  }
  g_endAfter = options.endLevel;
  g_retryAfter = options.retryLevel;
  g_killAfter = options.killPlayer;
  g_repeatEvery = options.repeatEvery;
  // A process the game started again (a level ended) goes on as the game says; with --repeat-every the events go
  // on in whatever level it plays.
  if (restarted) {
    g_started = g_repeatEvery != 0;
    return;
  }
  parseLevel(options.level, &g_mission, &g_stage);
}

int levelUpdates() { return g_updates; }

int campaignMission(int n) {
  if (n < 1 || n > kCampaignLevels) {
    return 0;
  }
  const int mission = kCampaign[n - 1].mission;
  return mission == 6 ? 1 : mission + 1;  // D-Day, the game's mission 6, is played first
}

std::string campaignMissionLabel(int n) {
  if (n < 1 || n > kCampaignLevels) {
    return {};
  }
  const std::string& title = missionName(kCampaign[n - 1].mission);
  return "Mission " + std::to_string(campaignMission(n)) + (title.empty() ? "" : ": " + title);
}

std::string campaignStageLabel(int n) {
  if (n < 1 || n > kCampaignLevels) {
    return {};
  }
  const Level& l = kCampaign[n - 1];
  const std::string& name = stageName(l.mission, l.stage);
  char code[8];
  std::snprintf(code, sizeof code, "%d_%d", l.mission, l.stage);
  return std::to_string(l.stage) + ". " + (name.empty() ? std::string(code) : name);
}

std::string campaignLevelLabel(int n) {
  if (n < 1 || n > kCampaignLevels) {
    return {};
  }
  return campaignMissionLabel(n) + " \u2014 " + campaignStageLabel(n);  // an em dash
}

}  // namespace pc

extern "C" {

BOOL pcStartLevel(PCLevelNameFn landmark, int* mission, int* stage) {
  if (g_mission == 0) {
    for (int i = 0; i < 19; ++i) {
      const Level& l = kCampaign[i];
      const char* place = landmark(l.mission, l.stage);
      const bool hasPlace = place != nullptr && place[0] != '\0' && place[0] != ' ';
      std::printf("%2d  %d_%d  data/%d/%d_%d/level.viv  %s%s%s%s\n", i + 1, l.mission, l.stage, l.mission, l.mission,
                  l.stage, logName(l.mission, l.stage).c_str(), hasPlace ? " (" : "", hasPlace ? place : "",
                  hasPlace ? ")" : "");
    }
    std::fflush(nullptr);
    std::_Exit(0);
  }
  if (g_mission < 0) {
    return FALSE;
  }
  std::fprintf(stderr, "--level: starting %d_%d %s\n", g_mission, g_stage, logName(g_mission, g_stage).c_str());
  *mission = g_mission;
  *stage = g_stage;
  g_started = true;
  return TRUE;
}

namespace {
// Whether an event set for `after` updates happens now: then, and every --repeat-every after.
bool due(int after) {
  if (after == 0 || g_updates < after) {
    return false;
  }
  return g_updates == after || (g_repeatEvery != 0 && (g_updates - after) % g_repeatEvery == 0);
}
}  // namespace

int pcEndLevel(void) {
  ++g_updates;
  if (!g_started) {
    return -1;
  }
  if (due(g_endAfter)) {
    std::fprintf(stderr, "--end-level: ending the level as completed after %d updates\n", g_updates);
    return 1;
  }
  if (due(g_retryAfter)) {
    std::fprintf(stderr, "--retry-level: playing the level again after %d updates\n", g_updates);
    return 0;
  }
  if (due(g_killAfter)) {
    std::fprintf(stderr, "--kill-player: a bullet kills the player after %d updates\n", g_updates);
    return 2;
  }
  return -1;
}

}  // extern "C"
