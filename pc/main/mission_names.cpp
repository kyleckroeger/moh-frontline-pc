#include "mission_names.hpp"

#include "game_keys.hpp"

#include <cstdio>
#include <vector>

namespace pc {

namespace {

constexpr int kStages[7] = {0, 4, 3, 3, 3, 4, 2};  // CShellMenu::CheckIfThisIsTheLastLevelForTheMission

MissionNames g_names;

// Latin-1 (the game's text) to UTF-8 (ImGui's).
std::string utf8(const uint8_t* text, size_t length) {
  std::string out;
  for (size_t i = 0; i < length; ++i) {
    const uint8_t c = text[i];
    if (c < 0x80) {
      out += static_cast<char>(c);
    } else {
      out += static_cast<char>(0xc0 | c >> 6);
      out += static_cast<char>(0x80 | (c & 0x3f));
    }
  }
  return out;
}

// The runs of the screen's text: strings that each start on a 4-byte boundary and end with a 0 and one to four bytes
// of 0xff, up to the next boundary, one after another. Anything else between them ends a run.
std::vector<std::vector<std::string>> textRuns(const uint8_t* data, size_t size) {
  std::vector<std::vector<std::string>> runs;
  std::vector<std::string> run;
  size_t at = 0;
  while (at + 4 <= size) {
    size_t end = at;
    while (end < size && data[end] != 0 && (data[end] >= 0x20 && data[end] != 0x7f && data[end] != 0xff)) {
      ++end;
    }
    const size_t next = (end + 5) & ~size_t{3};
    bool isText = end < size && data[end] == 0 && next <= size;
    for (size_t i = end + 1; isText && i < next; ++i) {
      isText = data[i] == 0xff;
    }
    if (!isText) {
      if (run.size() > 1) {
        runs.push_back(std::move(run));
      }
      run.clear();
      at += 4;
      continue;
    }
    run.push_back(utf8(data + at, end - at));
    at = next;
  }
  if (run.size() > 1) {
    runs.push_back(std::move(run));
  }
  return runs;
}

// The mission list in a run from `i`: D-Day's title, its opening and its two levels, then each of missions 1-5 as
// its title, its briefing (the same words for each) and its levels.
bool matchAt(const std::vector<std::string>& s, size_t i, MissionNames* out) {
  size_t count = 4;
  for (int m = 1; m <= 5; ++m) {
    count += 2 + kStages[m];
  }
  if (i + count > s.size()) {
    return false;
  }
  MissionNames names;
  size_t at = i;
  names.mission[6] = s[at];
  names.stage[6][0] = s[at + 2];
  names.stage[6][1] = s[at + 3];
  at += 4;
  const std::string& briefing = s[at + 1];
  if (briefing.empty()) {
    return false;
  }
  for (int m = 1; m <= 5; ++m) {
    if (s[at + 1] != briefing) {
      return false;
    }
    names.mission[m] = s[at];
    for (int k = 0; k < kStages[m]; ++k) {
      names.stage[m][k] = s[at + 2 + k];
    }
    at += 2 + kStages[m];
  }
  for (int m = 1; m <= 6; ++m) {
    if (names.mission[m].empty() || names.mission[m] == briefing) {
      return false;
    }
    for (int k = 0; k < kStages[m]; ++k) {
      if (names.stage[m][k].empty() || names.stage[m][k] == briefing) {
        return false;
      }
    }
  }
  *out = std::move(names);
  return true;
}

}  // namespace

bool parseMissionLog(const uint8_t* data, size_t size, MissionNames* out) {
  for (const std::vector<std::string>& run : textRuns(data, size)) {
    for (size_t i = 0; i < run.size(); ++i) {
      if (matchAt(run, i, out)) {
        return true;
      }
    }
  }
  return false;
}

bool loadMissionNames() {
  std::vector<uint8_t> file;
  if (!readShellFile("missionlog.scr", &file)) {
    std::fprintf(stderr, "level names: missionlog.scr couldn't be read from shell.viv; level codes show instead\n");
    return false;
  }
  if (!parseMissionLog(file.data(), file.size(), &g_names)) {
    std::fprintf(stderr, "level names: not found in missionlog.scr; level codes show instead\n");
    return false;
  }
  return true;
}

const std::string& missionName(int mission) {
  static const std::string kNone;
  return mission >= 1 && mission <= 6 ? g_names.mission[mission] : kNone;
}

const std::string& stageName(int mission, int stage) {
  static const std::string kNone;
  return mission >= 1 && mission <= 6 && stage >= 1 && stage <= kStages[mission] ? g_names.stage[mission][stage - 1]
                                                                                  : kNone;
}

}  // namespace pc
