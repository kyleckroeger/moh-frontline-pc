#include "cheats.hpp"

#include "bindings.hpp"
#include "overlay_theme.hpp"
#include "restart.hpp"
#include "start_level.hpp"

#include <imgui.h>
#include <pc/card.h>
#include <pc/cheats.h>
#include <pc/input.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>

namespace {

struct Cheat {
  unsigned bit;
  const char* label;
  const char* help;
};

// In the order of g_cheats (game/Cheats.h). The help says what the game does with each.
constexpr Cheat kCheats[] = {
    {PC_CHEAT_INVINCIBLE, "Invincible", "Bullets and explosions can't hurt you."},
    {PC_CHEAT_INFINITE_AMMO, "Infinite ammunition",
     "Your clip never empties and your spare ammunition never runs out. The original has this cheat but never "
     "lets you turn it on."},
    {PC_CHEAT_ZOOM, "Sniper zoom on every weapon", "Every weapon can zoom in like the sniper rifle."},
    {PC_CHEAT_SLOWMO_ON_JUMP, "Slow motion on jump", "Each jump slows the whole game down for a while."},
    {PC_CHEAT_BULLET_SHIELD, "Bullet shield", "Bullets bounce off you in a shower of sparks."},
    {PC_CHEAT_RANDOM_STATIC_MESHES, "Men with hats",
     "Soldiers wear random objects from the level in place of helmets, from the next level that loads."},
    {PC_CHEAT_KEEP_GRENADE_SPEED, "Bouncy grenades", "Grenades keep bouncing without slowing down."},
    {PC_CHEAT_NO_MUZZLE_FLASH, "No muzzle flash",
     "No muzzle flashes and no visible bullets, and grenades explode bigger."},
    {PC_CHEAT_BIG_DAMAGE, "Big damage", "Any hit kills an enemy soldier."},
    {PC_CHEAT_HEAD_SHOTS_ONLY, "Head shots only", "Enemy soldiers are hurt only by hits to the head or neck."},
    {PC_CHEAT_ONE_HIT_KILLS, "One-hit deaths", "Any hit kills you. Invincible wins over it."},
    {PC_CHEAT_INVISIBLE_SOLDIERS, "Invisible soldiers", "Soldiers can't be seen."},
};

// Written by the overlay and read by the game's PCApplyCheats; both run on the game thread, but atomics cost
// nothing here and keep it right if that changes.
std::atomic<unsigned> g_flags{0};
std::atomic<unsigned> g_requests{0};
std::atomic<int> g_levelWanted{0};  // 1-19: the level select's level, started at the game's next safe point

using Clock = std::chrono::steady_clock;
constexpr auto kConfirmFor = std::chrono::seconds(5);  // how long Start's first click waits for the second

int g_levelPicked = 1;    // the level select's choice
bool g_confirm = false;   // Start was clicked once: the next click starts the level
Clock::time_point g_confirmAt;  // when it was
int g_drawnFrame = -1;    // the overlay's (ImGui's) frame the page was last drawn in
std::string g_status;     // what the page last did

constexpr ImVec4 kDim = pc::theme::kInkDim;

void heading(const char* text) { pc::theme::heading(text); }

void tooltip(const char* text) {
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 24, 0});
    ImGui::BeginTooltip();
    ImGui::TextWrapped("%s", text);
    ImGui::EndTooltip();
  }
}

}  // namespace

namespace pc {

unsigned cheatFlags() { return g_flags.load(); }

void restoreCheatFlags(unsigned flags) {
  g_flags = flags;
  if (flags != 0) {
    std::fprintf(stderr, "cheats: on from the last level (0x%x)\n", flags);
  }
}

void cheatsPageHidden() { g_confirm = false; }

void rebootCheats() {
  g_requests = 0;
  g_levelWanted = 0;
  g_confirm = false;
  g_status.clear();
}

void drawCheatsPage() {
  const bool inLevel = bindingsContext() == PC_INPUT_PLAY;
  // Start's first click is forgotten once the page was away (another tab, or the overlay closed) or after a while.
  const int frame = ImGui::GetFrameCount();
  if (g_drawnFrame != frame - 1 || Clock::now() - g_confirmAt > kConfirmFor) {
    g_confirm = false;
  }
  g_drawnFrame = frame;
  ImGui::PushStyleColor(ImGuiCol_Text, kDim);
  ImGui::TextWrapped("The original's cheats. Each works at once and stays as set from level to level; all are off "
                     "when the game starts.");
  ImGui::PopStyleColor();
  heading("Cheats");
  const float column = ImGui::GetFontSize() * 17;
  for (size_t i = 0; i < sizeof kCheats / sizeof kCheats[0]; ++i) {
    const Cheat& cheat = kCheats[i];
    if (i % 2 != 0) {
      ImGui::SameLine(column);
    }
    bool on = (g_flags.load() & cheat.bit) != 0;
    if (ImGui::Checkbox(cheat.label, &on)) {
      if (on) {
        g_flags |= cheat.bit;
      } else {
        g_flags &= ~cheat.bit;
        g_requests |= PC_CHEAT_RESTORE;
      }
      g_status.clear();
    }
    tooltip(cheat.help);
  }

  heading("Now");
  ImGui::BeginDisabled(!inLevel);
  if (ImGui::Button("Give ammo")) {
    g_requests |= PC_CHEAT_GIVE_AMMO;
    g_status = "Every weapon carried is full.";
  }
  tooltip("Fills every weapon you carry, clip and spare ammunition.");
  ImGui::SameLine();
  if (ImGui::Button("Full health")) {
    g_requests |= PC_CHEAT_FULL_HEALTH;
    g_status = "Health is full.";
  }
  tooltip("Fills your health.");
  ImGui::EndDisabled();
  if (!inLevel) {
    ImGui::SameLine();
    ImGui::TextDisabled("In a level only");
  }

  heading("Level select");
  ImGui::PushStyleColor(ImGuiCol_Text, kDim);
  ImGui::TextWrapped("Starts any level of the campaign. Later parts of a mission start with full health and 20 rounds "
                     "for each weapon. Anything not saved in the game in progress is lost.");
  ImGui::PopStyleColor();
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 26);
  const std::string current = campaignLevelLabel(g_levelPicked);
  if (ImGui::BeginCombo("##level", current.c_str(), ImGuiComboFlags_HeightLargest)) {
    // The levels under their missions, in the order they're played.
    for (int n = 1; n <= kCampaignLevels; ++n) {
      if (n == 1 || campaignMission(n) != campaignMission(n - 1)) {
        ImGui::SeparatorText(campaignMissionLabel(n).c_str());
      }
      const bool selected = n == g_levelPicked;
      ImGui::PushID(n);
      ImGui::Indent();
      if (ImGui::Selectable(campaignStageLabel(n).c_str(), selected)) {
        g_levelPicked = n;
        g_confirm = false;
      }
      ImGui::Unindent();
      ImGui::PopID();
      if (selected) {
        ImGui::SetItemDefaultFocus();
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SameLine();
  // Not while the game is saving to the memory card: starting again would leave the save half done.
  const bool cardBusy = pcCARDBusy();
  if (g_levelWanted.load() != 0) {
    ImGui::TextDisabled(cardBusy ? "Starting after the save..." : "Starting...");
  } else {
    ImGui::BeginDisabled(cardBusy);
    if (ImGui::Button(g_confirm ? "Leave this game and start it" : "Start")) {
      if (g_confirm) {
        g_levelWanted = g_levelPicked;
      }
      g_confirm = !g_confirm;
      g_confirmAt = Clock::now();
    }
    ImGui::EndDisabled();
    if (cardBusy) {
      ImGui::SameLine();
      ImGui::TextDisabled("Saving to the memory card");
    }
  }
  if (!g_status.empty()) {
    ImGui::Spacing();
    ImGui::TextUnformatted(g_status.c_str());
  }
}

void requestLevelSelect(int n) { g_levelWanted = n; }

}  // namespace pc

extern "C" {

unsigned int pcCheatFlags(void) { return g_flags.load(); }

unsigned int pcTakeCheatRequests(BOOL inLevel) {
  // The level select's level, once the game isn't saving to the memory card.
  if (const int level = pcCARDBusy() ? 0 : g_levelWanted.exchange(0); level != 0) {
    std::fprintf(stderr, "cheats: level select starting level %d\n", level);
    pc::restartIntoLevel(level);
  }
  unsigned requests = g_requests.exchange(0);
  if (!inLevel) {
    requests &= ~static_cast<unsigned>(PC_CHEAT_GIVE_AMMO | PC_CHEAT_FULL_HEALTH);
  }
  return requests;
}

}  // extern "C"
