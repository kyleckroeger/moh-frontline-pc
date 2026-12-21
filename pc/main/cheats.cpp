#include "cheats.hpp"

#include "bindings.hpp"
#include "restart.hpp"
#include "start_level.hpp"

#include <imgui.h>
#include <pc/cheats.h>
#include <pc/input.h>

#include <atomic>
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
    {PC_CHEAT_INVINCIBLE, "Invincible", "Bullets and explosions do the player no harm."},
    {PC_CHEAT_INFINITE_AMMO, "Infinite ammunition",
     "Firing never empties the clip, and the reserve never runs out. The original has this code but nothing in it "
     "ever turns it on."},
    {PC_CHEAT_ZOOM, "Sniper zoom on every weapon", "Every weapon zooms in as the sniper rifle does."},
    {PC_CHEAT_SLOWMO_ON_JUMP, "Slow motion on jump", "A jump slows the whole game down for a while."},
    {PC_CHEAT_BULLET_SHIELD, "Bullet shield", "Bullets that reach the player bounce off in a shower of sparks."},
    {PC_CHEAT_RANDOM_STATIC_MESHES, "Random objects",
     "The level's scenery objects are swapped for random ones. Takes effect when a level is loaded."},
    {PC_CHEAT_KEEP_GRENADE_SPEED, "Bouncy grenades", "Grenades bounce without slowing down."},
    {PC_CHEAT_NO_MUZZLE_FLASH, "No muzzle flash",
     "No muzzle flashes, bullets aren't drawn, and grenades explode bigger."},
    {PC_CHEAT_BIG_DAMAGE, "Big damage", "Every hit on an enemy soldier kills him."},
    {PC_CHEAT_HEAD_SHOTS_ONLY, "Head shots only", "Only hits on the head or neck hurt enemy soldiers."},
    {PC_CHEAT_ONE_HIT_KILLS, "One-hit deaths", "Any hit on the player kills him (Invincible wins over it)."},
    {PC_CHEAT_INVISIBLE_SOLDIERS, "Invisible soldiers", "Soldiers aren't drawn."},
};

// Written by the overlay and read by the game's PCApplyCheats; both run on the game thread, but atomics cost
// nothing here and keep it right if that changes.
std::atomic<unsigned> g_flags{0};
std::atomic<unsigned> g_requests{0};
std::atomic<int> g_levelWanted{0};  // 1-19: the level select's level, started at the game's next safe point

int g_levelPicked = 1;    // the level select's choice
bool g_confirm = false;   // Start was clicked once: the next click starts the level
std::string g_status;     // what the page last did

constexpr ImVec4 kHeading{184 / 255.f, 158 / 255.f, 92 / 255.f, 1.0f};
constexpr ImVec4 kDim{150 / 255.f, 146 / 255.f, 124 / 255.f, 1.0f};

void heading(const char* text) {
  ImGui::Spacing();
  ImGui::PushStyleColor(ImGuiCol_Text, kHeading);
  ImGui::TextUnformatted(text);
  ImGui::PopStyleColor();
  ImGui::Separator();
}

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

void drawCheatsPage() {
  const bool inLevel = bindingsContext() == PC_INPUT_PLAY;
  ImGui::PushStyleColor(ImGuiCol_Text, kDim);
  ImGui::TextWrapped("The original's cheats, on and off at once. Off when the game starts; they stay as set from one "
                     "level to the next.");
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
  tooltip("Fills every weapon the player carries: its reserve to the most it holds, and its clip.");
  ImGui::SameLine();
  if (ImGui::Button("Full health")) {
    g_requests |= PC_CHEAT_FULL_HEALTH;
    g_status = "Health is full.";
  }
  tooltip("The player's health to its maximum.");
  ImGui::EndDisabled();
  if (!inLevel) {
    ImGui::SameLine();
    ImGui::TextDisabled("In a level only");
  }

  heading("Level select");
  ImGui::PushStyleColor(ImGuiCol_Text, kDim);
  ImGui::TextWrapped("Starts a campaign level as the --level option does: later stages of a mission start with full "
                     "health and 20 rounds for each weapon. The game in progress is left.");
  ImGui::PopStyleColor();
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24);
  const std::string current = campaignLevelLabel(g_levelPicked);
  if (ImGui::BeginCombo("##level", current.c_str())) {
    for (int n = 1; n <= kCampaignLevels; ++n) {
      const bool selected = n == g_levelPicked;
      if (ImGui::Selectable(campaignLevelLabel(n).c_str(), selected)) {
        g_levelPicked = n;
        g_confirm = false;
      }
      if (selected) {
        ImGui::SetItemDefaultFocus();
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SameLine();
  if (g_levelWanted.load() != 0) {
    ImGui::TextDisabled("Starting...");
  } else if (ImGui::Button(g_confirm ? "Leave this game and start it" : "Start")) {
    if (g_confirm) {
      g_levelWanted = g_levelPicked;
    }
    g_confirm = !g_confirm;
  }
  if (!g_status.empty()) {
    ImGui::Spacing();
    ImGui::TextUnformatted(g_status.c_str());
  }
}

}  // namespace pc

extern "C" {

unsigned int pcCheatFlags(void) { return g_flags.load(); }

unsigned int pcTakeCheatRequests(BOOL inLevel) {
  if (const int level = g_levelWanted.exchange(0); level != 0) {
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
