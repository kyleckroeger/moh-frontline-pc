#include "parity.hpp"

#include "frame_dump.hpp"

#include <pc/dvd.h>
#include <pc/os.h>
#include <pc/parity.h>
#include <pc/ax.h>
#include <pc/vi.h>

#include <dolphin/os.h>
#include <dolphin/pad.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
std::string g_scriptText;  // the script as read, the start of the bot's route

// --bot: the route is recorded from g_botRecordFrom (the end of the boot and menus, g_botPrefix), the script's
// steps played until g_botFrom (a route made before, to go on from), and the bot's from there.
bool g_bot = false;
unsigned g_botFrom = 0;
unsigned g_botRecordFrom = 0;
std::string g_botPrefix;
std::string g_botRoute;
std::FILE* g_botLog = nullptr;
std::vector<Step> g_botSteps;  // one per update from g_botFrom
int g_botResult = -1;          // once it has ended: 1 the level is complete, 2 it gave up
unsigned g_botWritten = 0;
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
// With the reference's timing (the decomp's PT_TIMING), also the ticks of game time since that
// pad read (-1 without).
struct DvdEnd {
  unsigned update;
  unsigned vi;
  long long ticks;
};
std::vector<DvdEnd> g_dvdEnds;
// And with that timing, for each update, how long after the last retrace the game read the pad
// there, how long before that AX's last frame and the REAL timer's last tick came, and their counts
// (the X lines): the port reads the pad as late and keeps AX's frames and the timer's ticks where
// they were (pcParityBeforePad).
struct PadTiming {
  unsigned retraces;  // since the boot's first pad read
  OSTime afterRetrace;
  OSTime sinceFrame;  // -1: no frame since the last X line (AX not started)
  OSTime sinceTick;   // the REAL timer's last tick; -1: none since the last X line
  int soundFrames;    // the sound driver's frame count (everyother); -1: not given
  int timerTicks;     // the REAL timer's tick count (libticks); -1: not given
};
std::map<unsigned, PadTiming> g_padTimings;
// And when the main thread entered the sound system (the K lines): per update, the ticks after the pad read before.
std::map<unsigned, std::vector<OSTime>> g_soundCalls;
OSThread* g_mainThread = nullptr;  // the thread that reads the pad
size_t g_soundCallsMade = 0;       // since the last pad read
std::map<unsigned, OSTime> g_padTimes;  // this run's: the game time of each pad read
bool g_axAligned = false;
// How far AX's last frame may be from where it was there before it is put back (the X lines' times are the CPU's,
// a little after the frame's interrupt).
constexpr OSTime kAxSlack = 2000;
bool g_timerAligned = false;
bool g_timerTicked = false;  // since the boot
s64 g_timerTickAt = 0;
bool g_viCounted = false;
u32 g_viBase = 0;  // the retrace count at the boot's first pad read
bool g_dvdScheduled = false;
// And the frames that took longer than the fixed length there (the SLIP lines): frame -> retraces.
// The port holds them as long, so that game time, and with it the sound system's 100 Hz tick and
// AX's frames, stands where it stood in the reference at every update after a load.
std::map<unsigned, unsigned> g_frameHolds;
// ParityTimingNow's counts are from its first call in this start of the program.
bool g_timingStarted = false;
u32 g_timingViBase = 0;
u32 g_timingAxBase = 0;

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
  g_scriptText.clear();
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
    g_scriptText += line + "\n";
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
      } else if (op == "pad") {
        // The whole pad for N updates: main stick, C stick and buttons, the analog triggers following L and R
        // (the bot's routes, pc/parity/bot.cpp).
        Step s;
        const int n = number(words, 1);
        s.stickX = static_cast<s8>(number(words, 2));
        s.stickY = static_cast<s8>(number(words, 3));
        s.substickX = static_cast<s8>(number(words, 4));
        s.substickY = static_cast<s8>(number(words, 5));
        s.button = words.size() > 6 ? buttons(words[6]) : 0;
        s.triggerLeft = (s.button & 0x40) != 0 ? 255 : 0;
        s.triggerRight = (s.button & 0x20) != 0 ? 255 : 0;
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
  std::vector<std::map<unsigned, PadTiming>> timings;
  std::vector<std::map<unsigned, std::vector<OSTime>>> calls;
  unsigned lastAx = 0;
  unsigned lastTm = 0;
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
    unsigned xvi = 0;
    unsigned vt = 0;
    unsigned ax = 0;
    unsigned axAgo = 0;
    unsigned tm = 0;
    unsigned tt = 0;
    unsigned eo = 0;
    int fields = 0;
    if (kind == 'X' && bootsSeen > 0 &&
        (fields = std::sscanf(line.c_str() + at, "PT %u X vi=%u vt=%u ax=%u at=%u hz=%*u tm=%u tt=%u eo=%u", &update,
                              &xvi, &vt, &ax, &axAgo, &tm, &tt, &eo)) >= 5) {
      timings.resize(bootsSeen);
      const bool ticked = tm != lastTm && std::strstr(line.c_str() + at, " tt=") != nullptr;
      timings[bootsSeen - 1][update] = {xvi, vt, ax != lastAx ? static_cast<OSTime>(axAgo) : -1,
                                        ticked ? static_cast<OSTime>(tt) : -1, fields >= 8 ? static_cast<int>(eo) : -1,
                                        fields >= 7 ? static_cast<int>(tm) : -1};
      lastAx = ax;
      lastTm = tm;
      continue;
    }
    unsigned first = 0;
    char list[1024];
    if (kind == 'K' && bootsSeen > 0 && std::sscanf(line.c_str() + at, "PT %u K i=%u t=%1023s", &update, &first, list) == 3) {
      calls.resize(bootsSeen);
      std::vector<OSTime>& times = calls[bootsSeen - 1][update];
      times.resize(first);
      for (const char* p = list; *p != 0;) {
        char* end = nullptr;
        times.push_back(static_cast<OSTime>(std::strtoull(p, &end, 10)));
        p = *end == ',' ? end + 1 : end;
      }
      continue;
    }
    if (kind == 'B') {
      ++bootsSeen;
      lastAx = 0;
      lastTm = 0;
      if (sawB) {
        boots.emplace_back();
      }
      sawB = true;
    } else if (kind == 'D' && std::sscanf(line.c_str() + at, "PT %u D n=%u vi=%u", &update, &n, &vi) == 3) {
      if (sawB && update == 0 && !boots.back().empty() && boots.back().back().update > 0) {
        boots.emplace_back();  // the next start's reads, before its B line
        sawB = false;
      }
      unsigned ticks = 0;
      const bool timed = std::sscanf(line.c_str() + at, "PT %*u D n=%*u vi=%*u t=%u", &ticks) == 1;
      boots.back().push_back({update, vi, timed && update > 0 ? static_cast<long long>(ticks) : -1});
    }
  }
  if (boot >= boots.size()) {
    std::fprintf(stderr, "--dvd-schedule: %s has no start %u\n", path.c_str(), boot);
    return false;
  }
  g_dvdEnds = boots[boot];
  slips.resize(bootsSeen);
  g_frameHolds = boot < slips.size() ? slips[boot] : std::map<unsigned, unsigned>();
  timings.resize(bootsSeen);
  g_padTimings = boot < timings.size() ? timings[boot] : std::map<unsigned, PadTiming>();
  calls.resize(bootsSeen);
  g_soundCalls = boot < calls.size() ? calls[boot] : std::map<unsigned, std::vector<OSTime>>();
  return true;
}

// Whether the read-th disc read may end now: the game has reached the update and retrace
// it ended at in the reference. Reads past the schedule's end, or while the game has
// stopped reading the pad for 10 s (it never does in the reference), end at once.
bool g_atPad = false;  // in pcParityBeforePad: every read that ended before this pad read may end

constexpr OSTime kRetraceTicks = static_cast<OSTime>(OS_TIMER_CLOCK) * 1001 / 60000;  // vi.cpp's NTSC field

// A lockstep clock for pcParityWaitUntil: due at the time the game thread waits for.
std::atomic<OSTime> g_waitUntil{-1};

OSTime waitDue() { return g_waitUntil.load(); }

void waitOver(void*) {}

void waitFire() {
  g_waitUntil = -1;
  pcOSPostInterrupt(waitOver, nullptr);
}

// Lockstep: the game thread keeps the CPU until game time reaches `target`, taking interrupts meanwhile, as a
// GameCube thread running code that long would.
bool g_waitClockAdded = false;  // pcParityWaitUntil's clock, for this start of the program

void pcParityWaitUntil(OSTime target) {
  if (!g_waitClockAdded) {
    pcOSAddLockstepClock(waitDue, waitFire);
    g_waitClockAdded = true;
  }
  const BOOL enabled = OSDisableInterrupts();
  OSRestoreInterrupts(enabled);
  if (!enabled) {
    return;  // nothing could come meanwhile
  }
  while (OSGetTime() < target) {
    g_waitUntil = target;
    pcOSWaitForInterrupt();
  }
  g_waitUntil = -1;
}

// With the reference's timing, at the game time it ended there after the pad read before it.
OSTime dvdDue(u32 read) {
  if (read >= g_dvdEnds.size()) {
    return 0;
  }
  const DvdEnd& end = g_dvdEnds[read];
  if (g_update > end.update || (g_atPad && g_update == end.update)) {
    return 0;
  }
  const unsigned vi = ParityTraceVsyncsSincePad();
  if (vi > 600) {
    return 0;
  }
  if (g_update < end.update) {
    return -1;
  }
  if (end.ticks >= 0) {
    const auto pad = g_padTimes.find(end.update - 1);
    if (pad != g_padTimes.end()) {
      return pad->second + end.ticks;
    }
  }
  return vi >= end.vi ? 0 : -1;
}

void dvdIssued(u32 offset, u32 length) { ParityTraceRead(g_update, offset, length); }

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


// The bot's side (pc/parity/bot.cpp, built as game code).
struct BotPad {
  unsigned short button;
  signed char stickX, stickY, substickX, substickY;
};
extern "C" int ParityBotPad(unsigned int update, BotPad* pad);
extern "C" void ParityBotSetPlan(const char* text);
extern "C" void ParityBotSetFrom(unsigned update);

std::string buttonNames(u16 bits) {
  static const char* kNames[] = {"LEFT", "RIGHT", "DOWN", "UP", "Z", "R", "L", "", "A", "B", "X", "Y", "START"};
  std::string out;
  for (int i = 0; i < 13; ++i) {
    if ((bits & (1u << i)) != 0 && kNames[i][0] != 0) {
      out += (out.empty() ? "" : "+") + std::string(kNames[i]);
    }
  }
  return out;
}

// The route the bot played: the script up to the bot's start, then a `pad` line per change.
void writeBotRoute() {
  std::string text = "# Made by the port's bot (--bot, pc/parity/bot.cpp, tools/route_bot.py): the boot and menus, then from "
                     "update " + std::to_string(g_botRecordFrom) + " the pad, a line per change.\n";
  text += g_botPrefix;
  text += "at " + std::to_string(g_botRecordFrom) + "\n";
  size_t i = 0;
  while (i < g_botSteps.size()) {
    const Step& s = g_botSteps[i];
    size_t j = i + 1;
    while (j < g_botSteps.size() && g_botSteps[j].button == s.button && g_botSteps[j].stickX == s.stickX &&
           g_botSteps[j].stickY == s.stickY && g_botSteps[j].substickX == s.substickX &&
           g_botSteps[j].substickY == s.substickY) {
      ++j;
    }
    char line[96];
    std::snprintf(line, sizeof(line), "pad %zu %d %d %d %d %s\n", j - i, s.stickX, s.stickY, s.substickX,
                  s.substickY, buttonNames(s.button).c_str());
    text += line;
    i = j;
  }
  const std::string temp = g_botRoute + ".tmp";
  std::FILE* f = std::fopen(temp.c_str(), "wb");
  if (f == nullptr) {
    std::fprintf(stderr, "--bot: can't write %s\n", temp.c_str());
    return;
  }
  std::fwrite(text.data(), 1, text.size(), f);
  std::fclose(f);
  std::remove(g_botRoute.c_str());
  std::rename(temp.c_str(), g_botRoute.c_str());
  g_botWritten = static_cast<unsigned>(g_botSteps.size());
}

}  // namespace

extern "C" void pcBotLog(const char* line) {
  std::fprintf(stderr, "bot: %s", line);
  if (g_botLog != nullptr) {
    std::fprintf(g_botLog, "%u %s", g_update, line);
    std::fflush(g_botLog);
  }
}

namespace {
}  // namespace

namespace pc {

bool parseRouteLevel(const std::string& text, int* kind, int* mission, int* stage) {
  // M_S_carry (1_3_carry, the first): level M_S with M_(S-1) won before it, so the player comes with that
  // level's health and ammunition, as in the campaign (tests/parity/probes/level_carry.cpp, the decomp's
  // level_1_3_carry.cpp).
  int m = 0;
  int s = 0;
  char extra = 0;
  bool carry = false;
  const std::string kCarry = "_carry";
  std::string level = text;
  if (level.size() > kCarry.size() && level.compare(level.size() - kCarry.size(), kCarry.size(), kCarry) == 0) {
    carry = true;
    level.resize(level.size() - kCarry.size());
  }
  if (std::sscanf(level.c_str(), "%d_%d%c", &m, &s, &extra) != 2) {
    return false;
  }
  static constexpr int kStages[8] = {0, 4, 3, 3, 3, 4, 2, 8};  // mission 7: the multiplayer maps
  if (m < 1 || m > 7 || s < 1 || s > kStages[m] || (carry && (m == 7 || s < 2))) {
    return false;
  }
  *kind = carry ? 2 : m == 7 ? 3 : 1;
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
  if (!options.bot.empty()) {
    if (!g_scripted) {
      std::fprintf(stderr, "--bot needs --input-script (the boot and menus it starts from)\n");
      return false;
    }
    if (restarted) {
      std::fprintf(stderr, "--bot: the program started again (the level ended or the game reset): stopping\n");
      return false;
    }
    g_bot = true;
    g_botRoute = options.bot;
    if (!options.botPrefix.empty()) {
      // The boot and menus: the route starts with them, and is recorded from their end.
      int unused = 0;
      if (!parseScript(options.botPrefix, &unused)) {
        return false;
      }
      g_botPrefix = g_scriptText;
      g_botRecordFrom = g_steps.back().update;
      if (!parseScript(options.inputScript, &unused)) {
        return false;
      }
    } else {
      g_botPrefix = g_scriptText;
      g_botRecordFrom = g_steps.back().update;
    }
    g_botFrom = options.botFrom >= 0 ? static_cast<unsigned>(options.botFrom) : g_steps.back().update;
    if (g_botFrom < g_botRecordFrom) {
      g_botFrom = g_botRecordFrom;
    }
    ParityBotSetFrom(g_botFrom);
    g_botLog = std::fopen((options.bot + ".log").c_str(), "wb");
    if (!options.botPlan.empty()) {
      std::ifstream plan(options.botPlan, std::ios::binary);
      if (!plan) {
        std::fprintf(stderr, "--bot-plan: can't read %s\n", options.botPlan.c_str());
        return false;
      }
      std::stringstream text;
      text << plan.rdbuf();
      ParityBotSetPlan(text.str().c_str());
    }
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
    std::fprintf(stderr, "--route-level: not MISSION_STAGE (1_2 ... 7_8) or MISSION_STAGE_carry: %s\n",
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
  pcDVDSetParityHooks(g_dvdScheduled ? dvdDue : nullptr, options.trace.empty() ? nullptr : dvdEnded);
  if (!options.trace.empty()) {
    // A level's end starts the process again, as the GameCube loads the program again: the trace goes on.
    g_trace = std::fopen(options.trace.c_str(), restarted ? "ab" : "wb");
    if (g_trace == nullptr) {
      std::fprintf(stderr, "--trace: can't write %s\n", options.trace.c_str());
      return false;
    }
    ParityTraceSetEvery(static_cast<unsigned>(traceEvery));
    ParityTraceSetSound(options.traceSound ? 1 : 0);
    ParityTraceSetTiming(options.traceTiming ? 1 : 0);
    pcDVDSetIssueHook(options.traceTiming ? dvdIssued : nullptr);
  }
  return true;
}

bool parityInput() { return g_scripted; }

bool rebootParity(const Options& options) {
  // What initParity found as main() started, as a new process has it, then initParity as for a level's end.
  if (g_trace != nullptr) {
    std::fclose(g_trace);
    g_trace = nullptr;
  }
  if (g_botLog != nullptr) {
    std::fclose(g_botLog);
    g_botLog = nullptr;
  }
  g_steps.clear();
  g_step = 0;
  g_scriptText.clear();
  g_bot = false;
  g_botFrom = 0;
  g_botRecordFrom = 0;
  g_botPrefix.clear();
  g_botRoute.clear();
  g_botSteps.clear();
  g_botResult = -1;
  g_botWritten = 0;
  g_scripted = false;
  g_pads = 1;
  g_update = 0;
  g_frameVsyncs = 0;
  g_seeded = false;
  g_seed = 0;
  g_randNext = 1;
  g_randDraws = 0;
  g_routeKind = 0;
  g_routeMission = 0;
  g_routeStage = 0;
  g_boot = 0;
  g_dvdEnds.clear();
  g_padTimings.clear();
  g_soundCalls.clear();
  g_mainThread = nullptr;
  g_soundCallsMade = 0;
  g_padTimes.clear();
  g_axAligned = false;
  g_timerAligned = false;
  g_timerTicked = false;
  g_timerTickAt = 0;
  g_viCounted = false;
  g_viBase = 0;
  g_dvdScheduled = false;
  g_frameHolds.clear();
  g_timingStarted = false;
  g_timingViBase = 0;
  g_timingAxBase = 0;
  g_atPad = false;
  g_waitUntil = -1;
  g_waitClockAdded = false;
  return initParity(options, true);
}

bool botEnded(int* code) {
  if (g_botResult < 0) {
    return false;
  }
  *code = g_botResult == 1 ? 0 : 1;
  return true;
}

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
  if (g_bot && g_update >= g_botRecordFrom && g_botResult < 0) {
    BotPad chosen{s.button, s.stickX, s.stickY, s.substickX, s.substickY};
    int result = ParityBotPad(g_update, &chosen);  // before g_botFrom it only looks
    if (g_update < g_botFrom) {
      chosen = BotPad{s.button, s.stickX, s.stickY, s.substickX, s.substickY};
      result = 0;
    }
    Step b;
    b.update = g_update;
    b.button = chosen.button;
    b.stickX = chosen.stickX;
    b.stickY = chosen.stickY;
    b.substickX = chosen.substickX;
    b.substickY = chosen.substickY;
    g_botSteps.push_back(b);
    pad.button = b.button;
    pad.stickX = b.stickX;
    pad.stickY = b.stickY;
    pad.substickX = b.substickX;
    pad.substickY = b.substickY;
    pad.triggerLeft = (b.button & 0x40) != 0 ? 255 : 0;
    pad.triggerRight = (b.button & 0x20) != 0 ? 255 : 0;
    if (result != 0 || g_botSteps.size() - g_botWritten >= 1200) {
      writeBotRoute();
    }
    if (result != 0) {
      g_botResult = result;
    }
  }
  pad.analogA = (pad.button & 0x100) != 0 ? 0xff : 0;
  pad.analogB = (pad.button & 0x200) != 0 ? 0xff : 0;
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
  g_mainThread = OSGetCurrentThread();
  g_soundCallsMade = 0;
  if (!g_dvdScheduled || !pcOSIsLockstep()) {
    return;
  }
  // With the reference's timing: the game reads the pad as long after the retrace as it did there, its CPU having
  // run the game's code meanwhile, which takes no game time here. Disc reads that ended and AX frames that came
  // meanwhile there do here. And once AX has started, its frames come where they came there.
  u32 retraces = 0;
  s64 retraceAt = 0;
  pcVIRetraceStamp(&retraces, &retraceAt);
  if (!g_viCounted) {
    g_viCounted = true;
    g_viBase = retraces;
  }
  const auto timing = g_padTimings.find(g_update);
  if (timing != g_padTimings.end()) {
    // As many retraces after the first pad read as there (a movie's frame can take more than one before its pad
    // read), and as long after the last of them.
    const u32 here = retraces - g_viBase;
    const u32 more = timing->second.retraces > here ? timing->second.retraces - here : 0;
    const OSTime target = retraceAt + static_cast<OSTime>(more) * kRetraceTicks + timing->second.afterRetrace;
    if (!g_axAligned && timing->second.sinceFrame >= 0) {
      u32 frames = 0;
      s64 frameAt = 0;
      pcAXFrameStamp(&frames, &frameAt);
      if (frames > 0) {
        pcAXLockstepAlign(target - timing->second.sinceFrame);
        g_axAligned = true;
      }
    }
    if (!g_timerAligned && g_timerTicked && timing->second.sinceTick >= 0) {
      pcTimerAlign(target - timing->second.sinceTick);
      g_timerAligned = true;
    }
    pcParityWaitUntil(target);
    // AX's frames stay where they came there. Not only set once: there a frame can come late or not at all when
    // the game keeps interrupts off for longer than a frame (loading a level), and here it can't.
    if (g_axAligned && timing->second.sinceFrame >= 0) {
      u32 frames = 0;
      s64 frameAt = 0;
      pcAXFrameStamp(&frames, &frameAt);
      const OSTime now = OSGetTime();
      if (std::llabs((now - frameAt) - timing->second.sinceFrame) > kAxSlack) {
        pcAXLockstepAlign(now - timing->second.sinceFrame);
      }
    }
    // The REAL timer likewise: its ticks where they came there, and as many (its first ticks came at boot, which
    // the schedule doesn't time).
    if (g_timerAligned && timing->second.sinceTick >= 0) {
      const OSTime now = OSGetTime();
      if (std::llabs((now - g_timerTickAt) - timing->second.sinceTick) > kAxSlack) {
        pcTimerAlign(now - timing->second.sinceTick);
      }
    }
    if (g_timerAligned && timing->second.timerTicks > 0 && pcTimerTicks() != timing->second.timerTicks) {
      pcTimerSetTicks(timing->second.timerTicks);
    }
    // And the sound driver counts its frames as there, so its 100 Hz server runs on the same ones (everyother's
    // phase comes from when the driver started, at boot).
    if (g_axAligned && timing->second.soundFrames > 0 && pcSNDFrames() > 0 &&
        pcSNDFrames() != timing->second.soundFrames) {
      pcSNDSetFrames(timing->second.soundFrames);
    }
  }
  // The game spent no time here that Dolphin spent: the reads that ended meanwhile there end now,
  // and their interrupts run before the pad is read.
  g_atPad = true;
  pcDVDReleaseHeld();
  g_atPad = false;
  pcOSSafePoint();
}

void pcParityUpdate(void) {
  if (g_dvdScheduled) {
    g_padTimes[g_update] = OSGetTime();
    if (g_padTimes.size() > 64) {
      g_padTimes.erase(g_padTimes.begin());
    }
  }
  if (g_trace != nullptr) {
    ParityTraceUpdate(g_update);
    std::fflush(g_trace);
  }
  ++g_update;
}

void pcParityTimerTick(void) {
  g_timerTicked = true;
  g_timerTickAt = OSGetTime();
  if (g_trace != nullptr) {
    ParityTraceTimerTick();
  }
}

// The parity trace's timing (X lines): counted from the first call, as the decomp's PT_TIMING does.
void ParityTimingNow(unsigned int* vi, unsigned int* viAgo, unsigned int* ax, unsigned int* axAgo,
                     unsigned int* timerAgo, unsigned int* soundFrames) {
  u32 retraces = 0;
  u32 frames = 0;
  s64 retraceAt = 0;
  s64 frameAt = 0;
  pcVIRetraceStamp(&retraces, &retraceAt);
  pcAXFrameStamp(&frames, &frameAt);
  const s64 now = OSGetTime();
  if (!g_timingStarted) {
    g_timingStarted = true;
    g_timingViBase = retraces;
    g_timingAxBase = frames;
  }
  *vi = retraces - g_timingViBase;
  *viAgo = static_cast<unsigned>(now - retraceAt);
  *ax = frames - g_timingAxBase;
  *axAgo = static_cast<unsigned>(now - frameAt);
  *timerAgo = static_cast<unsigned>(now - g_timerTickAt);
  *soundFrames = static_cast<unsigned>(pcSNDFrames());
}

// With the reference's K lines: the main thread's k-th sound call since the pad read waits for the game time of the
// same call there, the game's code having taken that long there.
static void soundCallWait(size_t k) {
  if (g_dvdScheduled && pcOSIsLockstep() && g_update > 0) {
    const auto calls = g_soundCalls.find(g_update);
    const auto pad = g_padTimes.find(g_update - 1);
    if (calls != g_soundCalls.end() && k < calls->second.size() && pad != g_padTimes.end()) {
      pcParityWaitUntil(pad->second + calls->second[k]);
    }
  }
}

unsigned int pcParitySyncTask(void) { return g_trace != nullptr ? ParityTraceTicksSincePad() : 0; }

void pcParitySyncTaskRan(unsigned int entry, unsigned int tasks) {
  if (g_trace != nullptr && g_mainThread != nullptr && OSGetCurrentThread() == g_mainThread) {
    ParityTraceSyncTasks(entry, tasks);
  }
}

void pcParityStreamStatus(unsigned int done, unsigned int total, unsigned int left) {
  if (g_trace != nullptr && g_mainThread != nullptr && OSGetCurrentThread() == g_mainThread) {
    ParityTraceStream(done, total, left);
  }
}

void pcParitySoundLockNext(void) {
  if (g_mainThread != nullptr && OSGetCurrentThread() == g_mainThread) {
    soundCallWait(g_soundCallsMade);
  }
}

void pcParitySoundLock(void) {
  if (g_mainThread == nullptr || OSGetCurrentThread() != g_mainThread) {
    return;
  }
  soundCallWait(g_soundCallsMade++);
  if (g_trace != nullptr) {
    ParityTraceSoundCall();
  }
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
