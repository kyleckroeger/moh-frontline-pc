#include "parity.hpp"

#include "frame_dump.hpp"

#include <pc/dvd.h>
#include <pc/os.h>
#include <pc/parity.h>

#include <dolphin/pad.h>

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

// One step of the script: from `update` on, controller 1 holds these until the next step
// (the input probe's Step).
struct Step {
  unsigned update = 0;
  u16 button = 0;
  s8 stickX = 0, stickY = 0, substickX = 0, substickY = 0;
  u8 triggerLeft = 0, triggerRight = 0;
};

std::vector<Step> g_steps;
size_t g_step = 0;
bool g_scripted = false;
int g_pads = 1;
unsigned g_update = 0;  // pad updates since the process started, as the probe's s_update

u32 g_frameVsyncs = 0;
bool g_seeded = false;
u32 g_seed = 0;
// MSL's rand (the decomp's src/prime/runtime/rand.c): an LCG whose state starts at 1.
u32 g_randNext = 1;
u32 g_randDraws = 0;

int g_routeKind = 0;
int g_routeMission = 0;
int g_routeStage = 0;

std::FILE* g_trace = nullptr;
unsigned g_boot = 0;  // the program's starts before this one (the trace's B lines)

// --dvd-schedule: when each disc read ended in the reference, as the update and the
// retraces since that update's pad read (the trace's D lines), for this start of the program.
struct DvdEnd {
  unsigned update;
  unsigned vi;
};
std::vector<DvdEnd> g_dvdEnds;
bool g_dvdScheduled = false;
// And the frames that took longer than the fixed length there (the SLIP lines): frame -> retraces.
// The port holds them as long, so that game time, and with it the sound system's 100 Hz tick and
// AX's frames, stands where it stood in the reference at every update after a load.
std::map<unsigned, unsigned> g_frameHolds;

// The buttons' bits in PADStatus (input_script.py's BUTTONS).
u16 buttonBit(const std::string& name) {
  static const std::map<std::string, u16> kBits = {
      {"LEFT", 0x1}, {"RIGHT", 0x2}, {"DOWN", 0x4}, {"UP", 0x8},   {"Z", 0x10},  {"R", 0x20},
      {"L", 0x40},   {"A", 0x100},   {"B", 0x200},  {"X", 0x400}, {"Y", 0x800}, {"START", 0x1000},
  };
  std::string upper = name;
  std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return std::toupper(c); });
  const auto it = kBits.find(upper);
  if (it == kBits.end()) {
    throw std::runtime_error("unknown button " + name);
  }
  return it->second;
}

u16 buttons(const std::string& spec) {
  u16 value = 0;
  size_t start = 0;
  while (true) {
    const size_t plus = spec.find('+', start);
    const std::string name = spec.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
    if (!name.empty()) {
      value |= buttonBit(name);
    }
    if (plus == std::string::npos) {
      return value;
    }
    start = plus + 1;
  }
}

int number(const std::vector<std::string>& words, size_t i) {
  if (i >= words.size()) {
    throw std::runtime_error("missing a number");
  }
  size_t used = 0;
  const int value = std::stoi(words[i], &used, 10);
  if (used != words[i].size()) {
    throw std::runtime_error("not a number: " + words[i]);
  }
  return value;
}

// input_script.py's parse(): the same commands give the same steps.
bool parseScript(const std::string& path, int* traceEvery) {
  std::ifstream file(path);
  if (!file) {
    std::fprintf(stderr, "--input-script: can't read %s\n", path.c_str());
    return false;
  }
  std::vector<Step> steps{Step{}};
  unsigned cursor = 0;
  int trace = 30;
  int pads = 1;
  const auto add = [&](int length, Step s) {
    s.update = cursor;
    steps.push_back(s);
    cursor += length;
    Step release{};
    release.update = cursor;
    steps.push_back(release);
  };
  std::string line;
  int lineNumber = 0;
  while (std::getline(file, line)) {
    ++lineNumber;
    std::istringstream in(line.substr(0, line.find('#')));
    std::vector<std::string> words;
    for (std::string w; in >> w;) {
      words.push_back(w);
    }
    if (words.empty()) {
      continue;
    }
    std::string op = words[0];
    std::transform(op.begin(), op.end(), op.begin(), [](unsigned char c) { return std::tolower(c); });
    try {
      if (op == "trace") {
        trace = number(words, 1);
      } else if (op == "pads") {
        pads = number(words, 1);
        if (pads < 1 || pads > 4) {
          throw std::runtime_error("pads must be 1..4");
        }
      } else if (op == "at") {
        cursor = number(words, 1);
      } else if (op == "wait") {
        cursor += number(words, 1);
      } else if (op == "press" || op == "hold") {
        if (words.size() < 2) {
          throw std::runtime_error("missing buttons");
        }
        Step s;
        s.button = buttons(words[1]);
        const int length = op == "press" ? (words.size() > 2 ? number(words, 2) : 6) : number(words, 2);
        add(length, s);
        if (op == "press") {
          cursor += 6;  // released long enough for the game to see the next press
        }
      } else if (op == "stick" || op == "cstick") {
        Step s;
        const int x = number(words, 1);
        const int y = number(words, 2);
        const int n = number(words, 3);
        s.button = words.size() > 4 ? buttons(words[4]) : 0;
        if (op == "stick") {
          s.stickX = static_cast<s8>(x);
          s.stickY = static_cast<s8>(y);
        } else {
          s.substickX = static_cast<s8>(x);
          s.substickY = static_cast<s8>(y);
        }
        add(n, s);
      } else if (op == "trigger") {
        if (words.size() < 3) {
          throw std::runtime_error("trigger L|R N [BUTTONS]");
        }
        Step s;
        const u16 which = buttonBit(words[1]);
        if (which != 0x20 && which != 0x40) {
          throw std::runtime_error("trigger L or R");
        }
        const int n = number(words, 2);
        s.button = (words.size() > 3 ? buttons(words[3]) : 0) | which;
        s.triggerLeft = which == 0x40 ? 255 : 0;
        s.triggerRight = which == 0x20 ? 255 : 0;
        add(n, s);
      } else {
        throw std::runtime_error("unknown command " + op);
      }
    } catch (const std::exception& e) {
      std::fprintf(stderr, "--input-script %s: line %d: %s: %s\n", path.c_str(), lineNumber, line.c_str(), e.what());
      return false;
    }
  }
  // Later steps at the same update win.
  std::map<unsigned, Step> merged;
  for (const Step& s : steps) {
    merged[s.update] = s;
  }
  g_steps.clear();
  for (const auto& [update, s] : merged) {
    g_steps.push_back(s);
  }
  g_pads = pads;
  *traceEvery = trace;
  return true;
}

// The D lines of the boot-th start of the program (its "PT u B" line) in a trace or Dolphin log.
bool parseDvdSchedule(const std::string& path, unsigned boot) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    std::fprintf(stderr, "--dvd-schedule: can't read %s\n", path.c_str());
    return false;
  }
  // The D lines of a start come before its B line (they are printed first in update 0).
  std::vector<std::vector<DvdEnd>> boots(1);
  std::vector<std::map<unsigned, unsigned>> slips;
  unsigned bootsSeen = 0;
  bool sawB = false;
  std::string line;
  while (std::getline(file, line)) {
    unsigned frame = 0;
    unsigned vsyncs = 0;
    const size_t slip = line.find("SLIP ");
    if (slip != std::string::npos && std::sscanf(line.c_str() + slip, "SLIP %u %u", &frame, &vsyncs) == 2) {
      if (bootsSeen > 0) {
        slips.resize(bootsSeen);
        slips[bootsSeen - 1][frame] = vsyncs;  // after its start's B line
      }
      continue;
    }
    const size_t at = line.find("PT ");
    if (at == std::string::npos) {
      continue;
    }
    unsigned update = 0;
    unsigned n = 0;
    unsigned vi = 0;
    char kind = 0;
    if (std::sscanf(line.c_str() + at, "PT %u %c", &update, &kind) != 2) {
      continue;
    }
    if (kind == 'B') {
      ++bootsSeen;
      if (sawB) {
        boots.emplace_back();
      }
      sawB = true;
    } else if (kind == 'D' && std::sscanf(line.c_str() + at, "PT %u D n=%u vi=%u", &update, &n, &vi) == 3) {
      if (sawB && update == 0 && !boots.back().empty() && boots.back().back().update > 0) {
        boots.emplace_back();  // the next start's reads, before its B line
        sawB = false;
      }
      boots.back().push_back({update, vi});
    }
  }
  if (boot >= boots.size()) {
    std::fprintf(stderr, "--dvd-schedule: %s has no start %u\n", path.c_str(), boot);
    return false;
  }
  g_dvdEnds = boots[boot];
  slips.resize(bootsSeen);
  g_frameHolds = boot < slips.size() ? slips[boot] : std::map<unsigned, unsigned>();
  return true;
}

// Whether the read-th disc read may end now: the game has reached the update and retrace
// it ended at in the reference. Reads past the schedule's end, or while the game has
// stopped reading the pad for 10 s (it never does in the reference), end at once.
bool g_atPad = false;  // in pcParityBeforePad: every read that ended before this pad read may end

BOOL dvdReady(u32 read) {
  if (read >= g_dvdEnds.size()) {
    return TRUE;
  }
  const DvdEnd& end = g_dvdEnds[read];
  if (g_update > end.update || (g_atPad && g_update == end.update)) {
    return TRUE;
  }
  const unsigned vi = ParityTraceVsyncsSincePad();
  return (g_update == end.update && vi >= end.vi) || vi > 600 ? TRUE : FALSE;
}

void dvdEnded() {
  if (g_trace != nullptr) {
    ParityTraceDvd(g_update);
  }
}

// How many times the program has started before this one: the B lines the trace has so far.
unsigned bootsSoFar(const std::string& trace) {
  std::ifstream file(trace, std::ios::binary);
  unsigned boots = 0;
  std::string line;
  while (std::getline(file, line)) {
    unsigned update = 0;
    char kind = 0;
    const size_t at = line.find("PT ");
    if (at != std::string::npos && std::sscanf(line.c_str() + at, "PT %u %c", &update, &kind) == 2 && kind == 'B') {
      ++boots;
    }
  }
  return boots;
}

}  // namespace

namespace pc {

bool parseRouteLevel(const std::string& text, int* kind, int* mission, int* stage) {
  if (text == "1_3_carry") {
    *kind = 2;
    *mission = 1;
    *stage = 3;
    return true;
  }
  int m = 0;
  int s = 0;
  char extra = 0;
  if (std::sscanf(text.c_str(), "%d_%d%c", &m, &s, &extra) != 2) {
    return false;
  }
  static constexpr int kStages[8] = {0, 4, 3, 3, 3, 4, 2, 8};  // mission 7: the multiplayer maps
  if (m < 1 || m > 7 || s < 1 || s > kStages[m]) {
    return false;
  }
  *kind = m == 7 ? 3 : 1;
  *mission = m;
  *stage = s;
  return true;
}

bool initParity(const Options& options, bool restarted) {
  int traceEvery = 30;
  if (!options.inputScript.empty()) {
    if (!parseScript(options.inputScript, &traceEvery)) {
      return false;
    }
    g_scripted = true;
  }
  if (options.traceEvery > 0) {
    traceEvery = options.traceEvery;
  }
  // The probes' conditions come with the script, unless given otherwise (clock_probe.cpp).
  const int vsyncs = options.frameVsyncs >= 0 ? options.frameVsyncs : (g_scripted ? 3 : 0);
  g_frameVsyncs = static_cast<u32>(vsyncs);
  const long long seed = options.seed >= 0 ? options.seed : (g_scripted ? 0x1234 : -1);
  if (seed >= 0) {
    g_seeded = true;
    g_seed = static_cast<u32>(seed);
  }
  if (!options.routeLevel.empty() &&
      !parseRouteLevel(options.routeLevel, &g_routeKind, &g_routeMission, &g_routeStage)) {
    std::fprintf(stderr, "--route-level: not MISSION_STAGE (1_2 ... 7_8) or 1_3_carry: %s\n",
                 options.routeLevel.c_str());
    return false;
  }
  if (restarted && !options.trace.empty()) {
    g_boot = bootsSoFar(options.trace);  // before this start's B line
  }
  if (!options.pictureUpdates.empty() && (options.trace.empty() || options.dumpDir.empty())) {
    std::fprintf(stderr, "--picture-updates needs --trace and --dump-frames\n");
    return false;
  }
  if (!options.dvdSchedule.empty()) {
    if (options.trace.empty()) {
      // The trace keeps the retrace count of the last pad read, and counts the program's starts.
      std::fprintf(stderr, "--dvd-schedule needs --trace\n");
      return false;
    }
    if (!parseDvdSchedule(options.dvdSchedule, g_boot)) {
      return false;
    }
    g_dvdScheduled = true;
  }
  pcDVDSetParityHooks(g_dvdScheduled ? dvdReady : nullptr, options.trace.empty() ? nullptr : dvdEnded);
  if (!options.trace.empty()) {
    // A level's end starts the process again, as the GameCube loads the program again: the trace goes on.
    g_trace = std::fopen(options.trace.c_str(), restarted ? "ab" : "wb");
    if (g_trace == nullptr) {
      std::fprintf(stderr, "--trace: can't write %s\n", options.trace.c_str());
      return false;
    }
    ParityTraceSetEvery(static_cast<unsigned>(traceEvery));
    ParityTraceSetSound(options.traceSound ? 1 : 0);
  }
  return true;
}

bool parityInput() { return g_scripted; }

}  // namespace pc

extern "C" {

BOOL pcParityPad(PADStatus* status) {
  if (!g_scripted) {
    return FALSE;
  }
  // The input probe's ScriptPad.
  while (g_step + 1 < g_steps.size() && g_steps[g_step + 1].update <= g_update) {
    ++g_step;
  }
  const Step& s = g_steps[g_step];
  PADStatus& pad = status[0];
  pad.button = s.button;
  pad.stickX = s.stickX;
  pad.stickY = s.stickY;
  pad.substickX = s.substickX;
  pad.substickY = s.substickY;
  pad.triggerLeft = s.triggerLeft;
  pad.triggerRight = s.triggerRight;
  pad.analogA = (s.button & 0x100) != 0 ? 0xff : 0;
  pad.analogB = (s.button & 0x200) != 0 ? 0xff : 0;
  pad.err = 0;
  pad.extButton = 0;
  // Controllers 2..pads are connected and idle (a multiplayer game pauses when a player's
  // controller is missing); the rest are unplugged.
  for (int i = 1; i < 4; ++i) {
    if (i < g_pads) {
      PADStatus& idle = status[i];
      idle.button = 0;
      idle.stickX = idle.stickY = idle.substickX = idle.substickY = 0;
      idle.triggerLeft = idle.triggerRight = 0;
      idle.analogA = idle.analogB = 0;
      idle.err = 0;
      idle.extButton = 0;
    } else {
      status[i].err = -1;
    }
  }
  return TRUE;
}

void pcParityBeforePad(void) {
  pc::picturePadRead(g_boot, g_update);
  if (!g_dvdScheduled || !pcOSIsLockstep()) {
    return;
  }
  // The game spent no time here that Dolphin spent: the reads that ended meanwhile there end now,
  // and their interrupts run before the pad is read.
  g_atPad = true;
  pcDVDReleaseHeld();
  g_atPad = false;
  pcOSSafePoint();
}

void pcParityUpdate(void) {
  if (g_trace != nullptr) {
    ParityTraceUpdate(g_update);
    std::fflush(g_trace);
  }
  ++g_update;
}

u32 pcParityFrameVsyncs(void) { return g_frameVsyncs; }

u32 pcParityFrameHold(u32 frame) {
  const auto hold = g_frameHolds.find(frame);
  return hold != g_frameHolds.end() && hold->second > g_frameVsyncs ? hold->second : g_frameVsyncs;
}

void pcParitySlip(u32 frame, u32 vsyncs) {
  std::fprintf(stderr, "SLIP %u %u\n", frame, vsyncs);
  pcParityTrace("SLIP %u %u\n", frame, vsyncs);
}

BOOL pcParitySeed(u32* seed) {
  if (!g_seeded) {
    return FALSE;
  }
  *seed = g_seed;
  return TRUE;
}

// The game's rand and srand are MSL's always, as on the GameCube: InitCORE seeds them with
// OSGetTick() at boot (MathFunSRandom), --seed or a script fixes that seed.
int pcGameRand(void) {
  g_randNext = g_randNext * 1103515245u + 12345u;
  ++g_randDraws;
  return static_cast<int>((g_randNext >> 16) & 0x7fff);
}

void pcGameSRand(unsigned int seed) { g_randNext = seed; }

BOOL pcParityRandState(u32* next, u32* draws) {
  *next = g_randNext;
  *draws = g_randDraws;
  return TRUE;
}

int pcParityRouteLevel(int* mission, int* stage) {
  *mission = g_routeMission;
  *stage = g_routeStage;
  return g_routeKind;
}

void pcParityTrace(const char* format, ...) {
  if (g_trace == nullptr) {
    return;
  }
  va_list args;
  va_start(args, format);
  std::vfprintf(g_trace, format, args);
  va_end(args);
}

}  // extern "C"
