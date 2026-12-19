// The host side of the game: options, Aurora, the disc, game memory, and
// presenting frames. Then it hands over to the game's own main(), renamed
// pcGameMain by the build, on this thread.

#include "audio_output.hpp"
#include "draw_tags.hpp"
#include "frame_dump.hpp"
#include "frame_log.hpp"
#include "game_memory.hpp"
#include "fingerprint.hpp"
#include "focus_pause.hpp"
#include "bindings.hpp"
#include "keyboard.hpp"
#include "mouse.hpp"
#include "options.hpp"
#include "parity.hpp"
#include "profiler.hpp"
#include "restart.hpp"
#include "object_blend.hpp"
#include "smooth_view.hpp"
#include "start_level.hpp"

#include <aurora/aurora.h>
#include <aurora/gfx.h>
#include <aurora/dvd.h>
#include <aurora/event.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_video.h>
#include <dolphin/dvd.h>
#include <dolphin/gx.h>
#include <dolphin/gx/GXAurora.h>
#include <dolphin/vi.h>
#include <dolphin/os.h>
#include <pc/gx.h>
#include <pc/os.h>
#include <pc/vi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

int pcGameMain();  // Moh2.cpp's main()

namespace {

// The game code uses FMA3 (fused multiply-add, as the GameCube's CPU has: tools/game_flags.py), which CPUs older than
// about 2013 lack. Checked before any of it runs, the game's static constructors included, so such a CPU gets a
// message rather than a crash.
__attribute__((constructor(101))) void checkCpu() {
  __builtin_cpu_init();
  if (__builtin_cpu_supports("fma")) {
    return;
  }
  static const char kMessage[] =
      "This processor has no FMA3 instructions, which the game needs (Intel Haswell, AMD Piledriver or later).";
  std::fprintf(stderr, "%s\n", kMessage);
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Medal of Honor Frontline", kMessage, nullptr);
  std::_Exit(1);
}

constexpr u32 kAudioMemory = 16u * 1024 * 1024;  // ARAM, as on the GameCube

pc::Options g_options;
int g_frames = 0;
bool g_black = true;

void log(AuroraLogLevel level, const char* module, const char* message, unsigned int length) {
  static constexpr const char* kNames[] = {"debug", "info", "warning", "error", "fatal"};
  std::fprintf(stderr, "[%s] %s: %.*s\n", kNames[level], module, static_cast<int>(length), message);
  if (level == LOG_FATAL) {
    std::fflush(nullptr);
    std::abort();
  }
}

// Other game threads may be parked anywhere, so nothing is unwound.
[[noreturn]] void quit(int code) {
  pc::stopProfiler();
  pc::finishDrawTags(static_cast<unsigned>(std::max(g_frames, 0)));
  std::fflush(nullptr);
  std::_Exit(code);
}

void pumpEvents() {
  for (const AuroraEvent* e = aurora_update(); e != nullptr && e->type != AURORA_NONE; ++e) {
    if (e->type == AURORA_EXIT) {
      quit(0);
    }
  }
  pc::updateKeyboardPad(g_frames);
  pc::updateMouseCapture();
}

void beginFrame() {
  // False while there is nothing to draw to, e.g. a minimised window. The game
  // waits; its interrupts still run, so sound goes on.
  while (!aurora_begin_frame()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    pumpEvents();
    pcOSSafePoint();
  }
}

// The game handed VI a finished frame (VISetNextFrameBuffer), or only turned
// the picture black or back on.
void onFrame(void*, BOOL black) {
  const bool wasBlack = g_black;
  g_black = black != FALSE;
  if (g_black != wasBlack) {
    return;
  }
  ++g_frames;
  if (g_frames == g_options.profileFrom) {
    pc::startProfiler(g_options.profile);
  }
  if (g_frames == g_options.focusLossAt) {
    std::fprintf(stderr, "frame %d: acting as if the window lost focus\n", g_frames);
    pc::owePause();
  }
  pc::writeFingerprint(g_frames);
  pc::logFrame(g_frames);
  pc::attachFrameView();
  pc::endMouseFrame();
  aurora_end_frame();
  pumpEvents();
  if (g_options.exitAfter != 0 && g_frames >= g_options.exitAfter && !pc::frameDumpPending()) {
    std::fprintf(stderr, "stopping after %d frames\n", g_frames);
    quit(0);
  }
  beginFrame();
}

void onDisplayCopy() { pc::dumpFrame(g_frames); }

// While the game waits for its next update: fresh input, for the game's next
// controller read and for frames drawn between updates.
void hostIdle() {
  SDL_PumpEvents();
  pc::updateKeyboardPad(g_frames);
  pc::updateMouseCapture();
  pc::readFreshInput();
}

// How many frames a second to present: --fps, or the display's refresh rate.
int presentRate(SDL_Window* window) {
  if (g_options.fps >= 0) {
    return g_options.fps;
  }
  const SDL_DisplayMode* mode = window != nullptr ? SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window)) : nullptr;
  return mode != nullptr && mode->refresh_rate > 0.0f ? static_cast<int>(std::lround(mode->refresh_rate)) : 60;
}

void openDisc(const std::string& path) {
  if (!aurora_dvd_open(path.c_str())) {
    std::fprintf(stderr, "not a disc image Aurora can read: %s\n", path.c_str());
    quit(2);
  }
  DVDInit();
  const DVDDiskID* id = DVDGetCurrentDiskID();
  if (std::memcmp(id->gameName, "GMFE", 4) != 0 || std::memcmp(id->company, "69", 2) != 0) {
    std::fprintf(stderr, "this disc is %.4s%.2s; the game needs Medal of Honor: Frontline (USA), GMFE69\n",
                 id->gameName, id->company);
    quit(2);
  }
}

// A key's value in settings.ini in the user folder ("key = value" lines), or empty.
std::string settingsValue(const char* userPath, const char* key) {
  std::ifstream file(std::filesystem::path{userPath != nullptr ? userPath : ""} / "settings.ini");
  std::string line;
  std::string value;
  const auto trim = [](std::string s) {
    const size_t first = s.find_first_not_of(" \t\r");
    const size_t last = s.find_last_not_of(" \t\r");
    return first == std::string::npos ? std::string() : s.substr(first, last - first + 1);
  };
  while (std::getline(file, line)) {
    const size_t equals = line.find('=');
    if (line.empty() || line[0] == '#' || line[0] == ';' || equals == std::string::npos) {
      continue;
    }
    if (trim(line.substr(0, equals)) == key) {
      value = trim(line.substr(equals + 1));
    }
  }
  return value;
}

// resolution = R from settings.ini (--resolution's values), or -1.
int settingsResolution(const char* userPath) {
  const std::string value = settingsValue(userPath, "resolution");
  if (value.empty()) {
    return -1;
  }
  const int height = pc::parseResolution(value);
  if (height < 0) {
    std::fprintf(stderr, "settings.ini: resolution is not original, window or a height: %s\n", value.c_str());
  }
  return height;
}

// pause_on_focus_loss = on or off from settings.ini; on if it's neither.
bool settingsPauseOnFocusLoss(const char* userPath) {
  const std::string value = settingsValue(userPath, "pause_on_focus_loss");
  if (value == "off" || value == "0" || value == "false" || value == "no") {
    return false;
  }
  if (!value.empty() && value != "on" && value != "1" && value != "true" && value != "yes") {
    std::fprintf(stderr, "settings.ini: pause_on_focus_loss is not on or off: %s\n", value.c_str());
  }
  return true;
}

// The 3D picture: drawn at the chosen height, in the game's own shape (black bars around it
// rather than stretched), and scaled to the window by the presentation.
void setResolution(int height) {
  AuroraSetViewportPolicy(AURORA_VIEWPORT_FIT);
  VISetFrameBufferScale(height > 0 ? static_cast<float>(height) / pc::kOriginalHeight : 0.f);  // 0: the window's
}

}  // namespace

int main(int argc, char** argv) {
  g_options = pc::parseOptions(argc, argv);
  pcNameHostThread("main");
  if (g_options.profileFrom == 0) {
    pc::startProfiler(g_options.profile);
  }

  if (!pc::setScriptedPresses(g_options.presses)) {
    std::fprintf(stderr, "--press: not a FRAME:BUTTON,... list: %s\n", g_options.presses.c_str());
    quit(2);  // not return: the game's static destructors expect a game that started
  }

  AuroraConfig config{};
  config.appName = "Medal of Honor Frontline";
  config.userPath = g_options.userPath.empty() ? nullptr : g_options.userPath.c_str();
  config.vsync = g_options.vsync;
  config.startFullscreen = g_options.fullscreen;
  config.windowPosX = -1;
  config.windowPosY = -1;
  config.windowWidth = 1280;
  config.windowHeight = 960;
  config.allowCpuAdapter = true;  // Windows' software renderer, where there is no GPU
  config.emulateXfb = true;       // the copy to the display clears the EFB
  config.logCallback = log;
  config.logLevel = g_options.verbose ? LOG_DEBUG : LOG_WARNING;
  config.mem1Size = pc::kGameMemory;
  config.mem2Size = kAudioMemory;
  if (g_options.headless) {
    config.surface.type = AURORA_SURFACE_HEADLESS;
    config.surface.width = 640;
    config.surface.height = 448;
  }
  const AuroraInfo info = aurora_initialize(argc, argv, &config);
  if (g_options.renderHeight < 0) {
    g_options.renderHeight = std::max(0, settingsResolution(info.userPath));
  }
  setResolution(g_options.renderHeight);

  pc::setRestartArguments(argc, argv, info.userPath);
  pc::loadRestartState(g_options);
  pcOSSetResetHook(pc::resetGame);
  pc::initStartLevel(g_options);
  if (!pc::initParity(g_options, !g_options.restartState.empty())) {
    quit(2);
  }
  pc::initFrameLog(g_options.frameLog);
  if (g_options.blendTest.empty()) {
    pc::initFrameDump(g_options.dumpDir, g_options.dumpEvery);
  }
  pc::initMotionLog(g_options.motionLog);
  pc::initFingerprint(g_options.fingerprint, !g_options.restartState.empty(), g_options.dumpMemory,
                     g_options.fingerprintFull);
  if (g_options.lockstep) {
    pcOSSetLockstep();
  }
  pc::initAudio(!g_options.headless && !g_options.lockstep, g_options.dumpAudio);
  pc::initOS();
  openDisc(g_options.disc);
  if (!g_options.headless) {
    aurora_allow_tearing(!g_options.vsync);  // without vsync, show frames as soon as they're drawn
    pc::SmoothMotion motion;
    motion.blend = g_options.smoothMotion;
    motion.extrapolate = g_options.extrapolateMotion;
    motion.testAlphas = g_options.blendTest;
    motion.testDir = g_options.blendTest.empty() ? std::string() : g_options.dumpDir;
    motion.testEvery = g_options.dumpEvery;
    motion.testFrom = g_options.blendTestFrom;
    motion.blendCamera = g_options.blendCamera;
    motion.testObjects = g_options.blendTestObjects;
    motion.testCamera = g_options.blendTestCamera;
    motion.testTurn = g_options.blendTestTurn;
    if (g_options.smoothMotion) {
      pc::initDrawTags(g_options.blockLog, g_options.latency);  // which object each draw is
      pc::initObjectBlend(!g_options.blendTest.empty());       // to move objects between updates
    }
    pc::initSmoothView(presentRate(info.window), g_options.latency, motion);
  }
  // A route script is all the input: no keyboard or mouse.
  const bool scripted = pc::scriptedInput() || pc::parityInput();
  pc::initMouse(g_options.headless ? nullptr : info.window, g_options.mouseSensitivity, g_options.invertMouse,
                scripted);
  pc::loadBindings(info.userPath != nullptr ? info.userPath : "");
  if (!g_options.headless && !scripted) {
    pc::initBindings();
  }
  if (g_options.pauseOnFocusLoss < 0) {
    g_options.pauseOnFocusLoss = settingsPauseOnFocusLoss(info.userPath) ? 1 : 0;
  }
  if (g_options.pauseOnFocusLoss != 0 && !g_options.headless && !g_options.lockstep && !scripted) {
    pc::initFocusPause(info.window);
  }
  pcOSSetHostIdle(hostIdle);

  pcVISetFrameHook(onFrame);
  pcGXSetCopyHook(onDisplayCopy);
  pumpEvents();
  beginFrame();
  quit(pcGameMain());
}
