// The settings behind pc/game_fixes.h.
#pragma once

#include <string>

namespace pc {
void setBugFixes(bool on);
void setSubtitleLanguage(const std::string& language);  // the setting's value: english, spanish, italian, french
}  // namespace pc
