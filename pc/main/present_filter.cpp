#include "present_filter.hpp"

#include "user_settings.hpp"

#include <aurora/aurora.h>

#include <algorithm>
#include <cstring>

namespace pc {
namespace {

// A look: a colour grade and film or TV effects, as AuroraPresentFilter has them. The port's own numbers.
struct Look {
  const char* name;
  float saturation, contrast;
  float lift[3], gain[3];
  float grain, vignette, flicker, scratches, scanlines, blur;
  bool deflicker;
};

constexpr Look kLooks[] = {
    // Black and white film as the intro movies show it (measured from their frames: neutral grey, blacks at about
    // a tenth, whites at about four fifths), with grain, a dark edge, flicker, scratches and dust.
    {"newsreel", 0.f, 1.1f, {0.12f, 0.12f, 0.12f}, {0.8f, 0.8f, 0.8f}, 0.7f, 0.55f, 0.8f, 0.6f, 0.f, 0.f, false},
    // A warm, faded colour print: browns for black and cream for white.
    {"sepia", 0.25f, 0.92f, {0.10f, 0.06f, 0.03f}, {1.04f, 0.94f, 0.76f}, 0.3f, 0.35f, 0.3f, 0.f, 0.f, 0.f, false},
    // Drained, slightly cold colour, hard contrast and crushed blacks.
    {"warfilm", 0.38f, 1.32f, {-0.05f, -0.05f, -0.04f}, {0.97f, 1.0f, 1.03f}, 0.3f, 0.3f, 0.f, 0.f, 0.f, 0.f,
     false},
    // Cleaner and richer: a touch more saturation and contrast.
    {"vivid", 1.25f, 1.08f, {0.f, 0.f, 0.f}, {1.f, 1.f, 1.f}, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, false},
    // The GameCube on a TV of 2002: scan lines, a soft picture across, a little dark at the edges, the deflicker.
    {"tv", 1.05f, 1.04f, {0.01f, 0.01f, 0.01f}, {1.f, 1.f, 1.f}, 0.f, 0.2f, 0.f, 0.f, 0.55f, 0.8f, true},
};

}  // namespace

bool isPresentSetting(const std::string& key) {
  return key == "deflicker" || key == "sharpen" || key == "brightness" || key == "look" || key == "look_strength";
}

void applyPresentFilter(const SettingsModel& settings) {
  AuroraPresentFilter filter{};
  filter.copyFilter = settings.on("deflicker");
  filter.sharpen = static_cast<float>(settings.number("sharpen"));
  filter.gamma = static_cast<float>(settings.number("brightness"));
  filter.gain[0] = filter.gain[1] = filter.gain[2] = 1.f;
  filter.contrast = 1.f;
  filter.saturation = 1.f;
  const std::string look = settings.get("look");
  const float strength = static_cast<float>(std::clamp(settings.number("look_strength"), 0.0, 100.0) / 100.0);
  for (const Look& l : kLooks) {
    if (look == l.name && strength > 0.f) {
      filter.grade = true;
      filter.saturation = l.saturation;
      filter.contrast = l.contrast;
      std::memcpy(filter.lift, l.lift, sizeof filter.lift);
      std::memcpy(filter.gain, l.gain, sizeof filter.gain);
      filter.grain = l.grain;
      filter.vignette = l.vignette;
      filter.flicker = l.flicker;
      filter.scratches = l.scratches;
      filter.scanlines = l.scanlines;
      filter.blur = l.blur;
      filter.copyFilter = filter.copyFilter || l.deflicker;
      filter.intensity = std::max(strength, 0.001f);
    }
  }
  aurora_set_present_filter(&filter);
}

}  // namespace pc
