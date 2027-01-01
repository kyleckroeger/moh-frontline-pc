// The host side of the game: options, Aurora, the disc, game memory, and
// presenting frames. Then it hands over to the game's own main(), renamed
// pcGameMain by the build, on this thread.

#include <imgui.h>

#include "audio_output.hpp"
#include "console.hpp"
#include "crash.hpp"
#include "disc_check.hpp"
#include "log_file.hpp"
#include "settings.hpp"
#include "window_state.hpp"
#include "draw_tags.hpp"
#include "frame_dump.hpp"
#include "game_layer.hpp"
#include "frame_log.hpp"
#include "perf_log.hpp"
#include "game_memory.hpp"
#include "fingerprint.hpp"
#include "widescreen.hpp"
#include "wide_pass.hpp"
#include "focus_pause.hpp"
#include "bindings.hpp"
#include "game_fixes.hpp"
#include "keyboard.hpp"
#include "menu_mouse.hpp"
#include "pause_settings.hpp"
#include "quit_game.hpp"
#include "first_start.hpp"
#include "mouse.hpp"
#include "options.hpp"
#include "parity.hpp"
#include "game_keys.hpp"
#include "loading_text.hpp"
#include "mission_names.hpp"
#include "pad_devices.hpp"
#include "pad_play.hpp"
#include "prompts.hpp"
#include "screen_skip.hpp"

#include <pc/card.h>
#include <pc/input.h>
#include "settings_legend.hpp"
#include "settings_overlay.hpp"
#include "motion_blur.hpp"
#include "present_filter.hpp"
#include "user_settings.hpp"
#include "profiler.hpp"
#include "cheats.hpp"
#include "inplace_restart.hpp"
#include "name_entry.hpp"
#include "restart.hpp"
#include "object_blend.hpp"
#include "vertex_blend.hpp"
#include "smooth_view.hpp"
#include "start_level.hpp"
#include "vc_runtime.hpp"

#include <aurora/aurora.h>
#include <aurora/gfx.h>
#include <aurora/dvd.h>
#include <aurora/event.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_video.h>
#include <dolphin/dvd.h>
#include <dolphin/gx.h>
#include <dolphin/gx/GXAurora.h>
#include <dolphin/vi.h>
#include <dolphin/os.h>
#include <pc/dvd.h>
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
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

int pcGameMain();  // Moh2.cpp's main()

namespace {
SDL_Window* g_window = nullptr;  // the game's window; null with --headless
}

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
  MessageBoxA(nullptr, kMessage, "Medal of Honor Frontline", MB_OK | MB_ICONERROR);  // not SDL's: not loaded yet
  std::_Exit(1);
}

constexpr u32 kAudioMemory = 16u * 1024 * 1024;  // ARAM, as on the GameCube

pc::Options g_options;
int g_frames = 0;
bool g_black = true;

// The window that has the keyboard: this one, another (by its process) or none, for the log.
std::string foreground() {
  HWND window = GetForegroundWindow();
  if (window == nullptr) {
    return "none";
  }
  if (window == static_cast<HWND>(pc::windowNativeHandle())) {
    return "the game's window";
  }
  DWORD process = 0;
  GetWindowThreadProcessId(window, &process);
  char text[64];
  std::snprintf(text, sizeof text, "another window (process %lu)", static_cast<unsigned long>(process));
  return text;
}

int g_focusCheckAt = 0;
// After an in-place restart, until the program copies its first picture out (GXCopyDisp): frames before that show
// Aurora's EFB, which the program hasn't drawn yet. The picture before stays.
bool g_awaitCopy = false;  // a frame at which to log who has the keyboard (after an in-place restart)

// Aurora's messages. Its information (the graphics card and backend, say) goes only to the log file, for reports,
// unless --verbose prints it.
void log(AuroraLogLevel level, const char* module, const char* message, unsigned int length) {
  static constexpr const char* kNames[] = {"debug", "info", "warning", "error", "fatal"};
  if (level < LOG_WARNING && !g_options.verbose) {
    pc::logOnly("[%s] %s: %.*s", kNames[level], module, static_cast<int>(length), message);
    return;
  }
  std::fprintf(stderr, "[%s] %s: %.*s\n", kNames[level], module, static_cast<int>(length), message);
  if (level == LOG_FATAL) {
    std::fflush(nullptr);
    std::abort();
  }
}

// Other game threads may be parked anywhere, so nothing is unwound.
[[noreturn]] void quit(int code) {
  pc::saveWindowSettings();
  pc::stopProfiler();
  pc::finishPerfLog();
  pc::finishDrawTags(static_cast<unsigned>(std::max(g_frames, 0)));
  pc::printPredictionSummary();
  std::fflush(nullptr);
  std::_Exit(code);
}

void pumpEvents() {
  for (const AuroraEvent* e = aurora_update(); e != nullptr && e->type != AURORA_NONE; ++e) {
    if (e->type == AURORA_EXIT) {
      quit(0);
    }
  }
  // Quit from the main menu or the settings (quit_game.hpp): as closing the window, once a save has been written.
  if (pc::quitRequested() && !pcCARDBusy()) {
    std::fprintf(stderr, "quitting (asked for in %s)\n", pc::quitRequestedFrom());
    quit(0);
  }
  pc::updateKeyboardPad(g_frames);
  pc::updatePadDevices(g_frames, g_window);
  pc::updateMouseCapture();
  pc::updateWindow();
  // Alt+Enter changes full screen too: the settings show it.
  static int fullscreen = -1;
  if (g_window != nullptr && pc::windowFullscreen() != (fullscreen == 1)) {
    fullscreen = pc::windowFullscreen() ? 1 : 0;
    pc::userSettings().observe("fullscreen", fullscreen == 1 ? "on" : "off");
  }
  if (g_options.windowTest != 0 && !pc::windowTestStep(g_frames, g_options.windowTest)) {
    quit(0);
  }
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

// VI turned the picture black (VISetBlack): the GameCube shows black until it is turned on again, whatever was drawn
// before. At a level's end the game's last frame is its clear colour, grey, and the next program (inplace_restart.hpp)
// takes a moment to show its first: shown as it was, that grey stayed on screen. The frame being drawn goes on.
void showBlack() {
  if (g_window == nullptr || ImGui::GetCurrentContext() == nullptr) {
    return;
  }
  ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0, 0), ImGui::GetIO().DisplaySize, IM_COL32(0, 0, 0, 255));
  pc::attachFrameView();
  aurora_end_frame();
  beginFrame();
}

// The game handed VI a finished frame (VISetNextFrameBuffer), or only turned
// the picture black or back on.
void onFrame(void*, BOOL black) {
  const bool wasBlack = g_black;
  g_black = black != FALSE;
  if (g_black != wasBlack) {
    if (g_black) {
      showBlack();
    }
    pc::loadingTextDue(g_black || g_awaitCopy || pc::screenSkipHolding());  // the black's time counts from here
    return;
  }
  ++g_frames;
  if (g_frames == g_options.profileFrom) {
    pc::startProfiler(g_options.profile);
  }
  if (g_frames == g_options.crashTest) {
    std::fprintf(stderr, "frame %d: crashing on purpose (--crash-test)\n", g_frames);
    if (g_options.crashTestAbort) {
      std::abort();
    }
    *static_cast<volatile int*>(nullptr) = 1;
  }
  if (g_options.restartEvery > 0 && g_frames % g_options.restartEvery == 0) {
    const auto& levels = g_options.restartLevels;
    pc::requestLevelSelect(levels[static_cast<size_t>(g_frames / g_options.restartEvery - 1) % levels.size()]);
  }
  if (g_frames == g_focusCheckAt) {
    std::fprintf(stderr, "frame %d: the keyboard is with %s\n", g_frames, foreground().c_str());
  }
  if (g_frames == g_options.focusLossAt) {
    std::fprintf(stderr, "frame %d: acting as if the window lost focus\n", g_frames);
    pc::owePause();
  }
  pc::writeFingerprint(g_frames);
  pc::perfLogUpdate(g_frames);
  pc::endWidePassFrame(g_frames);
  pc::logFrame(g_frames);
  pc::attachFrameView();
  pc::endMouseFrame();
  pc::overlayFrame(g_frames);
  pc::drawGameLayerItems();
  // The loading screen's steps come as fast as the load goes (pcVIHurryNextRetrace): only those a display refresh
  // apart are shown, so they never wait for the display.
  static auto lastShown = std::chrono::steady_clock::time_point{};
  const auto now = std::chrono::steady_clock::now();
  // While a screen is being gone past for the player (screen_skip.hpp), the picture before it stays.
  // While VI shows black (VISetBlack), the GameCube shows no frame: the program's first ones, of an EFB cleared to
  // GXInit's grey, came up as a grey screen at a level's end. The picture before stays instead.
  const bool hurried = pcVIFrameHurried() && now - lastShown < std::chrono::milliseconds(16);
  const bool hidden = pc::screenSkipHolding() || g_black || g_awaitCopy;
  bool skipped = hurried || hidden;
  // Once that has lasted a moment, black with "Loading..." on it is shown instead (loading_text.hpp).
  if (pc::loadingTextDue(hidden)) {
    pc::drawLoadingText();
    pc::dumpLoadingText(g_frames);
    skipped = hurried;
  }
  if (skipped) {
    aurora_skip_present();
  } else {
    lastShown = now;
  }
  pc::submitGameLayer();
  aurora_end_frame();
  if (!skipped) {
    pc::restartFramePresented(pc::windowNativeHandle());
  }
  pumpEvents();
  int botCode = 0;
  if (pc::botEnded(&botCode)) {
    std::fprintf(stderr, "the bot has ended (%s): stopping\n", botCode == 0 ? "level complete" : "gave up");
    quit(botCode);
  }
  if (g_options.exitAfter != 0 && g_frames >= g_options.exitAfter && !pc::frameDumpPending()) {
    std::fprintf(stderr, "stopping after %d frames\n", g_frames);
    quit(0);
  }
  beginFrame();
}

void onDisplayCopy() {
  g_awaitCopy = false;
  pc::dumpFrame(g_frames);
  pc::pictureCopy();
}

// The first start's question (first_start.hpp), before the game starts: frames with only it, until the player
// chooses. A choice that changes what only a new start applies (MSAA, filtering, smooth motion, the graphics API)
// starts the process again at once (the window handed over, as at a level's end), so the game starts with it.
void runFirstStart() {
  std::fprintf(stderr, "first start: asking how to play\n");
  pc::openFirstStart();
  // Drawn into the game's picture (game_layer.hpp) with the legends' font, from the disc. Without the font there
  // would be nothing but black: not asked then (asked at the next start), so a black screen never holds anyone.
  if (!pc::legendFontLoaded()) {
    std::fprintf(stderr, "first start: no font to ask with: not asked this time\n");
    pc::skipFirstStart();
    return;
  }
  auto paced = std::chrono::steady_clock::now();
  while (pc::firstStartOpen()) {
    ++g_frames;
    pc::firstStartUpdate();
    pc::overlayFrame(g_frames);
    pc::drawGameLayerItems();
    // As the game's frames end (onFrame). The frame's number (attachFrameView) is what has the render worker present
    // it: one without (0, every frame here, before this) was never a new frame to the deferred presenting
    // (smooth_view.cpp's replay), so the window kept the black frames before it while the question went unseen.
    pc::attachFrameView();
    pc::dumpFrame(g_frames);  // (--dump-frames: no display copy comes here; with --dump-presented, the question)
    pc::submitGameLayer();
    aurora_end_frame();
    // Paced to about 120 frames a second: nothing here waits for the game's retraces.
    std::this_thread::sleep_until(paced += std::chrono::microseconds(8333));
    if (std::chrono::steady_clock::now() > paced + std::chrono::milliseconds(100)) {
      paced = std::chrono::steady_clock::now();
    }
    pumpEvents();
    if (g_options.exitAfter != 0 && g_frames >= g_options.exitAfter) {
      std::fprintf(stderr, "stopping after %d frames\n", g_frames);
      quit(0);
    }
    beginFrame();
  }
  if (pc::userSettings().anyRestartNeeded()) {
    std::fprintf(stderr, "first start: starting again for the settings that need it\n");
    pc::setRestartInPlace(false);
    pc::resetGame();
  }
}

// While the game waits for its next update: fresh input, for the game's next
// controller read and for frames drawn between updates.
void hostIdle() {
  SDL_PumpEvents();
  pc::updateKeyboardPad(g_frames);
  pc::updateMouseCapture();
  pc::readFreshInput();
}

// How many frames a second to present: fps (-1: the display's refresh rate; 0: no limit).
int presentRate(SDL_Window* window, int fps) {
  if (fps >= 0) {
    return fps;
  }
  const SDL_DisplayMode* mode = window != nullptr ? SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window)) : nullptr;
  return mode != nullptr && mode->refresh_rate > 0.0f ? static_cast<int>(std::lround(mode->refresh_rate)) : 60;
}

// The in-place restart (inplace_restart.hpp): the SDK and game memory are back as the program found them; the port's
// state that follows the game goes back to how a new process has it once main() has set it up. The frame Aurora began
// for the game stays begun: the program's first frame goes on in it, over the last picture.
// Before anything is put back: the render worker no longer redraws the program's last frame, whose textures Aurora is
// about to drop (it showed a grey window for a moment).
void rebootFirst() { pc::rebootSmoothView(); }

void rebootHost() {
  std::fprintf(stderr, "frame %d: the game's program starts again in place (tick %llu); the keyboard is with %s\n",
               g_frames, static_cast<unsigned long long>(GetTickCount64()), foreground().c_str());
  g_focusCheckAt = g_frames + 120;
  g_awaitCopy = true;
  g_black = true;  // as VI's (pcVIReboot)
  pc::initStartLevel(g_options, true);
  if (!pc::rebootParity(g_options)) {
    quit(2);
  }
  pc::rebootWidePass();  // first: it turns draws back on if the game stopped mid-pass
  pc::rebootMouse();  // after the smooth view's (rebootFirst)
  pc::rebootDrawTags();
  pc::rebootVertexBlend();
  pc::rebootMenuMouse();
  pc::rebootKeyboardPad();
  pc::rebootBindings();
  pc::rebootNameEntry();
  pc::rebootPauseSettings();
  pc::rebootScreenSkip();
  pc::rebootPrompts();
  pc::rebootCheats();
  pc::rebootPictureDump();
  pc::rebootWidescreen();
}

bool g_interactive = false;  // a player's run: dialogs may open

// A read from the disc image failed: it is cut short or damaged (a first run's check would have said so, unless the
// player chose to play anyway). The game has no way on from it, so the port says so and stops, rather than the game
// going on with data that isn't there and crashing. On Aurora's disc thread.
void discReadFailed(u32 offset, s32 length, s32 result) {
  char message[512];
  std::snprintf(message, sizeof message,
                "The game can't read the disc image %s (a read of %d bytes at 0x%x in a file gave %d). It may be cut "
                "short or damaged: dump the disc again (Dolphin's Verify checks an image).",
                g_options.disc.c_str(), static_cast<int>(length), static_cast<unsigned>(offset), static_cast<int>(result));
  std::fprintf(stderr, "%s\n", message);
  pc::flushLog(500);
  if (g_interactive) {
    MessageBoxA(nullptr, message, "Medal of Honor Frontline", MB_OK | MB_ICONERROR);
  }
  std::fflush(nullptr);
  std::_Exit(2);
}

void openDisc(const std::string& path) {
  if (!aurora_dvd_open(path.c_str())) {
    std::fprintf(stderr, "not a disc image Aurora can read: %s\n", path.c_str());
    quit(2);
  }
  DVDInit();
  pcDVDSetReadFailedHook(discReadFailed);
  pcDVDSetCheckReads(g_options.checkDiscReads ? TRUE : FALSE);
  const DVDDiskID* id = DVDGetCurrentDiskID();
  if (std::memcmp(id->gameName, "GMFE", 4) != 0 || std::memcmp(id->company, "69", 2) != 0) {
    std::fprintf(stderr, "this disc is %.4s%.2s; the game needs Medal of Honor: Frontline (USA), GMFE69\n",
                 id->gameName, id->company);
    quit(2);
  }
}

// resolution = R from settings.ini (--resolution's values), or -1.
int settingsResolution() {
  const std::string value = pc::settings().get("resolution");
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
bool settingsPauseOnFocusLoss() {
  const std::string value = pc::settings().get("pause_on_focus_loss");
  if (value == "off" || value == "0" || value == "false" || value == "no") {
    return false;
  }
  if (!value.empty() && value != "on" && value != "1" && value != "true" && value != "yes") {
    std::fprintf(stderr, "settings.ini: pause_on_focus_loss is not on or off: %s\n", value.c_str());
  }
  return true;
}

// A choice from settings.ini, parsed by parse (-1: not one of its values), or fallback if it isn't there.
int settingsChoice(const char* key, int (*parse)(const std::string&), int fallback) {
  const std::string value = pc::settings().get(key);
  if (value.empty()) {
    return fallback;
  }
  const int choice = parse(value);
  if (choice < 0) {
    std::fprintf(stderr, "settings.ini: %s can't be %s\n", key, value.c_str());
    return fallback;
  }
  return choice;
}

// master_volume = 0 to 100 from settings.ini; 25 if it's missing or not that (the settings menu's fallback).
int settingsMasterVolume() {
  const std::string value = pc::settings().get("master_volume");
  if (value.empty()) {
    return 25;
  }
  char* end = nullptr;
  const long volume = std::strtol(value.c_str(), &end, 10);
  if (*end != '\0' || volume < 0 || volume > 100) {
    std::fprintf(stderr, "settings.ini: master_volume is not 0 to 100: %s\n", value.c_str());
    return 25;
  }
  return static_cast<int>(volume);
}

// settings.ini's fps: -1 for the display's rate, 0 for no limit, or the number.
int fpsSetting(const std::string& value) {
  if (value == "display") {
    return -1;
  }
  return value == "max" ? 0 : std::atoi(value.c_str());
}

void setResolution(int height);

// The controller's settings, from settings.ini's pad_ keys.
void applyPadSettings() {
  const pc::SettingsModel& model = pc::userSettings();
  pc::PadSettings pad;
  pad.modern = model.get("pad_layout") == "modern";
  pad.sensitivity = model.number("pad_sensitivity");
  pad.aimSensitivity = model.number("pad_aim_sensitivity");
  pad.scopeSensitivity = model.number("pad_scope_sensitivity");
  pad.deadZone = model.number("pad_deadzone") / 100.0;
  pad.invert = model.on("pad_invert");
  pad.southpaw = model.get("pad_sticks") == "southpaw";
  pad.crouchHold = model.get("pad_crouch") == "hold";
  pad.vibration = static_cast<int>(model.number("pad_vibration"));
  pc::setPadSettings(pad);
}

// A setting changed in the settings overlay, applied to the running game: false if it can't be until a restart.
bool applySetting(const std::string& key, const std::string& value) {
  const bool on = value == "on";
  if (key == "resolution") {
    setResolution(pc::parseResolution(value));
  } else if (key == "fullscreen") {
    if (g_window == nullptr) {
      return false;
    }
    pc::setWindowFullscreen(on);
  } else if (key == "vsync") {
    if (g_window == nullptr) {
      return false;
    }
    if (!pc::presentPaced()) {
      aurora_enable_vsync(on);  // else the port paces presenting, with Aurora's vsync off (smooth_view.cpp)
    }
    aurora_allow_tearing(!on);
  } else if (key == "fps") {
    return g_window != nullptr && pc::setPresentRate(presentRate(g_window, fpsSetting(value)));
  } else if (key == "master_volume") {
    pc::setMasterVolume(std::atoi(value.c_str()));
  } else if (key == "mouse_sensitivity") {
    pc::setMouseSensitivity(std::strtod(value.c_str(), nullptr));
  } else if (key == "aim_sensitivity" || key == "scope_sensitivity") {
    const pc::SettingsModel& model = pc::userSettings();
    pc::setAimSensitivity(model.number("aim_sensitivity"), model.number("scope_sensitivity"));
  } else if (key == "invert_mouse") {
    pc::setInvertMouse(on);
  } else if (key == "keyboard_layout") {
    int layout;
    if (!pc::parseKeyboardLayout(value, &layout)) {
      return false;
    }
    pc::setKeyboardLayout(layout);
  } else if (key == "crouch_mode") {
    pc::setCrouchHold(value == "hold");
  } else if (key == "controller_buttons") {
    pc::PadButtons buttons;
    if (pc::parsePadButtons(value, &buttons)) {
      pc::setPadButtons(buttons);
    }
  } else if (key.rfind("pad_", 0) == 0) {
    applyPadSettings();
  } else if (key == "crosshair") {
    pc::setCrosshairAlways(value == "always");
  } else if (key == "bug_fixes") {
    pc::setBugFixes(on);
  } else if (key == "subtitle_language") {
    pc::setSubtitleLanguage(value);
  } else if (key == "button_prompts") {
    pc::PromptStyle style;
    if (pc::parsePromptStyle(value, &style)) {
      pc::setPromptStyle(style);
    }
  } else if (key == "aspect") {
    pc::setAspect(pc::parseAspect(value) == 1);
  } else if (key == "hud") {
    pc::setHudEdges(pc::parseHud(value) != 0);
  } else if (key == "pause_on_focus_loss") {
    pc::setFocusPause(on);
  } else if (key == "fps_counter") {
    pc::setFpsCounter(on);
  } else if (key == "motion_blur") {
    pc::setMotionBlur(value, g_options.headless);
  } else if (pc::isPresentSetting(key)) {
    pc::applyPresentFilter(pc::userSettings());
  } else {
    return false;
  }
  return true;
}

// The 3D picture: drawn at the chosen height and scaled to the window by the presentation, in the shape aspect picks
// (pc::setAspect).
void setResolution(int height) {
  VISetFrameBufferScale(height > 0 ? static_cast<float>(height) / pc::kOriginalHeight : 0.f);  // 0: the window's
}

}  // namespace

int main(int argc, char** argv) {
  pc::setUpConsole();  // before anything prints
  g_options = pc::parseOptions(argc, argv);
  pcNameHostThread("main");
  if (g_options.cpuCores > 0) {
    // Before any other thread starts: they all inherit it.
    DWORD_PTR process = 0;
    DWORD_PTR system = 0;
    GetProcessAffinityMask(GetCurrentProcess(), &process, &system);
    DWORD_PTR mask = 0;
    int n = 0;
    for (int bit = 8 * sizeof(DWORD_PTR) - 1; bit >= 0 && n < g_options.cpuCores; --bit) {
      if (system & (DWORD_PTR{1} << bit)) {
        mask |= DWORD_PTR{1} << bit;
        ++n;
      }
    }
    if (mask == 0 || !SetProcessAffinityMask(GetCurrentProcess(), mask)) {
      std::fprintf(stderr, "--cpu-cores: can't limit the process to %d cores\n", g_options.cpuCores);
    }
  }
  if (g_options.profileFrom == 0) {
    pc::startProfiler(g_options.profile);
  }

  if (!pc::setScriptedPresses(g_options.presses)) {
    std::fprintf(stderr, "--press: not a FRAME:BUTTON,... list: %s\n", g_options.presses.c_str());
    quit(2);  // not return: the game's static destructors expect a game that started
  }

  // The user folder: saves, settings, bindings and logs. --user's, or %APPDATA%\Medal of Honor Frontline.
  constexpr char kAppName[] = "Medal of Honor Frontline";
  std::string userPath = g_options.userPath;
  if (userPath.empty()) {
    if (char* path = SDL_GetPrefPath(nullptr, kAppName)) {  // made if it isn't there
      userPath = path;
      SDL_free(path);
    }
  } else {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(userPath), ec);
  }
  const std::filesystem::path userDir = std::filesystem::path(userPath);
  pc::startLog(userDir, !g_options.restartState.empty());
  pc::logOnly("Visual C++ runtime %s", pc::vcRuntimeSummary());
  // A player's run, as opposed to a test's, which nobody watches: dialogs may open.
  const bool interactive = !g_options.headless && !g_options.lockstep && g_options.presses.empty() &&
                           g_options.inputScript.empty() && g_options.windowTest == 0;
  pc::setCrashReport(pc::logDir(), interactive);
  g_interactive = interactive;
  pc::settings().load(userDir / "settings.ini");
  pc::SettingsModel& model = pc::userSettings();
  model.load(&pc::settings());
  pc::addNewModernSettings(model, pc::settings());
  if (!g_options.vsyncGiven) {
    g_options.vsync = model.on("vsync");
  }
  if (g_options.fps == pc::kFpsDisplay) {
    g_options.fps = -1;
  } else if (g_options.fps < 0) {
    g_options.fps = fpsSetting(model.get("fps"));
  }
  if (!g_options.smoothMotionGiven) {
    g_options.smoothMotion = model.on("smooth_motion");
  }
  if (g_options.mouseSensitivity < 0) {
    g_options.mouseSensitivity = model.number("mouse_sensitivity");
  }
  if (g_options.invertMouse < 0) {
    g_options.invertMouse = model.on("invert_mouse") ? 1 : 0;
  }
  if (g_options.prompts.empty()) {
    g_options.prompts = model.get("button_prompts");
  }

  if (g_options.verifyDisc) {
    quit(pc::verifyDisc(g_options.disc));
  }
  // Test runs check only the disc's ID and revision: their user folders are fresh each time, so nothing would keep
  // the hash.
  const pc::DiscChoice disc = pc::findDisc(g_options.disc, interactive, interactive);
  if (disc.path.empty()) {
    quit(disc.exitCode);
  }
  g_options.disc = disc.path;

  AuroraConfig config{};
  config.appName = kAppName;
  config.userPath = userPath.empty() ? nullptr : userPath.c_str();
  if (g_options.backend.empty()) {
    g_options.backend = pc::settings().get("backend");
    if (pc::parseBackend(g_options.backend) < 0) {
      if (!g_options.backend.empty()) {
        std::fprintf(stderr, "settings.ini: backend is not d3d12, vulkan or auto: %s\n", g_options.backend.c_str());
      }
      g_options.backend = "auto";
    }
  }
  if (g_options.msaa < 0) {
    g_options.msaa = settingsChoice("msaa", pc::parseMsaa, 4);
  }
  if (g_options.aniso < 0) {
    g_options.aniso = settingsChoice("aniso", pc::parseAniso, 16);
  }
  constexpr AuroraBackend kBackends[] = {BACKEND_AUTO, BACKEND_D3D12, BACKEND_VULKAN};
  config.desiredBackend = kBackends[pc::parseBackend(g_options.backend)];
  config.msaa = static_cast<uint32_t>(g_options.msaa);
  config.forceTextureAnisotropy = static_cast<uint16_t>(g_options.aniso);
  config.forceFallbackAdapter = g_options.warp;
  config.gpuValidation = g_options.gpuValidation;
  config.waitForPipelines = !g_options.skipUncompiledDraws;  // never a missing object the first time it's drawn
  config.gpuTimestamps = !g_options.perfLog.empty();
  // The pipeline caches (pipeline_cache.db, dawn_cache.db) go with the saves: under %APPDATA% by default, and
  // with --user in that folder, so test runs never share or touch the player's.
  config.cachePath = config.userPath;
  config.vsync = g_options.vsync;
  if (!g_options.headless) {
    config.imGuiInitCallback = [](const AuroraWindowSize*) { pc::addOverlayFonts(); };
  }
  config.windowWidth = 1280;
  config.windowHeight = 960;
  if (!g_options.headless) {
    pc::loadWindowSettings(config, g_options.fullscreen, interactive);  // where it was last time
  }
  if (g_options.windowWidth > 0) {
    config.windowWidth = g_options.windowWidth;
    config.windowHeight = g_options.windowHeight;
  }
  config.allowCpuAdapter = true;  // Windows' software renderer, where there is no GPU
  config.emulateXfb = true;       // the copy to the display clears the EFB
  config.logCallback = log;
  config.logLevel = g_options.verbose ? LOG_DEBUG : LOG_INFO;  // information to the log file only
  config.mem1Size = pc::kGameMemory;
  config.mem2Size = kAudioMemory;
  if (g_options.headless) {
    config.surface.type = AURORA_SURFACE_HEADLESS;
    config.surface.width = g_options.windowWidth > 0 ? g_options.windowWidth : 640;
    config.surface.height = g_options.windowHeight > 0 ? g_options.windowHeight : 448;
  }
  if (!interactive) {
    SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");  // a test run's window leaves the focus where it is
  }
  const AuroraInfo info = aurora_initialize(argc, argv, &config);
  // Compile every pipeline the game is known to draw with (the player's pipeline cache, seeded from
  // initial_pipeline_cache.db) before it starts, so none is compiled mid-game. After the first run Dawn's own
  // cache makes this quick.
  {
    const auto start = std::chrono::steady_clock::now();
    const bool all = aurora_wait_for_pipelines(30000);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (!all || ms >= 1000.0 || g_options.verbose) {
      std::fprintf(stderr, "compiled %llu pipelines in %.0f ms%s\n",
                   static_cast<unsigned long long>(aurora_get_pipeline_stats().compiled),
                   ms, all ? "" : ", and went on with some still compiling");
    }
  }
  pc::applyPresentFilter(model);
  pc::setMotionBlur(model.get("motion_blur"), g_options.headless);
  if (g_options.dumpPresented) {
    aurora_set_capture_presented(config.surface.width > 0 ? config.surface.width : config.windowWidth,
                                 config.surface.height > 0 ? config.surface.height : config.windowHeight);
  }
  if (g_options.renderHeight < 0) {
    g_options.renderHeight = std::max(0, settingsResolution());
  }
  if (g_options.aspect < 0) {
    g_options.aspect = settingsChoice("aspect", pc::parseAspect, 1);
  }
  pc::setAspect(g_options.aspect == 1);
  setResolution(g_options.renderHeight);
  if (g_options.hud < 0) {
    g_options.hud = settingsChoice("hud", pc::parseHud, 1);
  }
  pc::setHudEdges(g_options.hud == 1);
  if (g_options.widePass < 0) {
    g_options.widePass = 1;  // the sides always drawn in full; settings.ini's old wide_pass is ignored
  }
  pc::initWidePass(pc::resolveWidePass(g_options.widePass));  // it runs only while the picture fills a wider or taller window
  pc::initWideStats(g_options.wideStats);
  if (!g_options.headless) {
    pc::initWindow(info.window);
    pc::setCrashWindow(SDL_GetPointerProperty(SDL_GetWindowProperties(info.window), SDL_PROP_WINDOW_WIN32_HWND_POINTER,
                                              nullptr));
  }

  pc::setRestartArguments(argc, argv, info.userPath, !interactive, g_options.restartSupervised, [] {
    pc::RestartCounters now;
    now.frames = g_frames;
    now.levelUpdates = pc::levelUpdates();
    pc::lastFrameLogTimes(&now.logWallMs, &now.logCpuMs);
    return now;
  });
  pc::loadRestartState(g_options);
  pc::setRestartHandover(g_options.restartHandover);
  g_frames = pc::restartCounters().frames;  // a test run's frames go on across a level's end
  pcOSSetResetHook(pc::resetGame);
  pc::initStartLevel(g_options, !g_options.restartState.empty());
  if (!pc::initParity(g_options, !g_options.restartState.empty())) {
    quit(2);
  }
  pc::initPerfLog(g_options.perfLog);
  pc::initFrameLog(g_options.frameLog, !g_options.restartState.empty(), pc::restartCounters().logWallMs,
                   pc::restartCounters().logCpuMs);
  if (!g_options.pictureUpdates.empty()) {
    pc::initPictureDump(g_options.dumpDir, g_options.pictureUpdates);
  } else if (g_options.blendTest.empty()) {
    pc::initFrameDump(g_options.dumpDir, g_options.dumpEvery);
  }
  pc::initMotionLog(g_options.motionLog);
  // The predicted camera's wall tests run in the game thread, headless too.
  pc::initCameraPrediction(g_options.smoothMotion && !g_options.extrapolateMotion, g_options.cameraLog);
  pc::initFingerprint(g_options.fingerprint, !g_options.restartState.empty(), g_options.dumpMemory,
                     g_options.fingerprintFull);
  if (g_options.lockstep) {
    pcOSSetLockstep();
  }
  pc::AudioSettings audio;
  audio.masterVolume = settingsMasterVolume();
  if (g_options.audioBufferMs > 0) {
    audio.bufferMs = g_options.audioBufferMs;
  }
  audio.stats = g_options.audioStats;
  audio.probe = g_options.audioProbe;
  {
    const bool given = !g_options.audioOutput.empty();
    const std::string output = given ? g_options.audioOutput : pc::settings().get("audio_output");
    if (!output.empty() && !pc::parseAudioOutput(output, &audio.output)) {
      std::fprintf(stderr, "%s: audio_output is not shared, exclusive or sdl: %s\n",
                   given ? "--audio-output" : "settings.ini", output.c_str());
    }
  }
  pc::initAudio((!g_options.headless || g_options.playSound) && !g_options.lockstep, g_options.dumpAudio, audio);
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
    motion.holdCamera = g_options.holdCamera;
    motion.holdCameraOnFoot = g_options.holdCameraOnFoot;
    motion.cameraLog = g_options.cameraLog;
    motion.testObjects = g_options.blendTestObjects;
    motion.testCamera = g_options.blendTestCamera;
    motion.testTurn = g_options.blendTestTurn;
    if (g_options.smoothMotion) {
      pc::initDrawTags(g_options.blockLog, g_options.latency);  // which object each draw is
      pc::initObjectBlend(!g_options.blendTest.empty());       // to move objects between updates
      if (!g_options.holdVertices) {
        pc::initVertexBlend(!g_options.blockLog.empty());  // and particles, tracers and faces
      }
    }
    pc::initSmoothView(presentRate(info.window, g_options.fps), g_options.latency, motion);
  }
  // A route script is all the input: no keyboard or mouse.
  const bool scripted = pc::scriptedInput() || pc::parityInput();
  pc::initMouse(g_options.headless ? nullptr : info.window, g_options.mouseSensitivity, g_options.invertMouse == 1,
                scripted);
  pc::setAimSensitivity(g_options.aimSensitivity > 0 ? g_options.aimSensitivity : model.number("aim_sensitivity"),
                        g_options.scopeSensitivity > 0 ? g_options.scopeSensitivity : model.number("scope_sensitivity"));
  pc::initMenuMouse(g_options.headless ? nullptr : info.window, scripted);
  pc::initPauseSettings(scripted);
  pc::initQuitGame(scripted);
  int keyboardLayout = PC_LAYOUT_CLASSIC;
  pc::parseKeyboardLayout(model.get("keyboard_layout"), &keyboardLayout);
  pc::setKeyboardLayout(keyboardLayout);
  pc::setCrouchHold(model.get("crouch_mode") == "hold");
  pc::setCrosshairAlways(model.get("crosshair") == "always");
  pc::setBugFixes(model.on("bug_fixes"));
  pc::setSubtitleLanguage(model.get("subtitle_language"));
  pc::loadBindings(info.userPath != nullptr ? info.userPath : "");
  // The Lean keys layout was removed: settings.ini's lean is read as classic (user_settings.cpp), and the keys it
  // moved go back to the defaults.
  if (pc::settings().get("keyboard_layout") == "lean") {
    pc::migrateLeanKeys();
    model.set("keyboard_layout", "classic");
    std::fprintf(stderr, "settings.ini: keyboard_layout lean (Lean keys, removed) is now classic\n");
  }
  if (g_options.screenSkip) {
    pc::setScreenSkip(true);
  }
  if (!g_options.headless && !scripted) {
    pc::initBindings();
  }
  if (g_options.pauseOnFocusLoss < 0) {
    g_options.pauseOnFocusLoss = settingsPauseOnFocusLoss() ? 1 : 0;
  }
  // Watched in every run with a window, so the settings can turn it on and off.
  pc::setFocusPause(g_options.pauseOnFocusLoss != 0);
  if (!g_options.headless && !g_options.lockstep && !scripted) {
    pc::initFocusPause(info.window);
  }
  pc::PromptStyle prompts = pc::PromptStyle::Automatic;
  pc::parsePromptStyle(g_options.prompts, &prompts);
  pc::loadGameKeys();  // the keys the prompts draw, cut from the disc's own (game_keys.hpp)
  pc::loadLoadingFont();  // "Loading..." on the port's black screens (loading_text.hpp)
  pc::loadSettingsLegendFont();  // the menus' F1 SETTINGS legend (settings_legend.hpp)
  pc::initLoadingTextDump(g_options.dumpDir, g_options.dumpEvery);
  pc::loadMissionNames();  // the level select's names, in the game's words (mission_names.hpp)
  pc::initPrompts(prompts);
  {
    pc::PadButtons buttons = pc::PadButtons::Automatic;
    pc::parsePadButtons(model.get("controller_buttons"), &buttons);
    pc::setPadButtons(buttons);
  }
  applyPadSettings();
  pc::setStickLockstep(g_options.lockstep);
  pc::loadPadMappings(info.userPath != nullptr ? info.userPath : "");
  // A test run's inputs are the keyboard's, unless its script plugs in a virtual controller.
  pc::initPadDevices((!g_options.headless && !scripted && !pc::scriptedInput()) || pc::padScripted(),
                     pc::toggleOverlay);
  // What runs where the command line overrode settings.ini: settings that need a restart show it only when
  // settings.ini has something else.
  const auto onOff = [](bool on) { return std::string(on ? "on" : "off"); };
  model.setRunning("vsync", onOff(g_options.vsync));
  model.setRunning("smooth_motion", onOff(g_options.smoothMotion));
  model.setRunning("msaa", std::to_string(g_options.msaa));
  model.setRunning("aniso", std::to_string(g_options.aniso));
  model.setRunning("backend", g_options.backend);
  model.setApplier(applySetting);
  pc::setFpsCounter(model.on("fps_counter"));
  g_window = g_options.headless ? nullptr : info.window;
  pc::OverlayOptions overlay;
  overlay.dumpDir = g_options.uiDump;
  overlay.dumpEvery = g_options.dumpEvery;
  if (g_options.headless && g_options.windowWidth >= 640 && g_options.windowHeight >= 448) {
    overlay.dumpWidth = g_options.windowWidth;  // --window-size: the pictures at the picture's size (a 4:3 one, say)
    overlay.dumpHeight = g_options.windowHeight;
  }
  pc::initOverlay(g_window, overlay);
  pcOSSetHostIdle(hostIdle);

  pcVIAllowHurry(g_options.loadingWaits ? FALSE : TRUE);
  pcVISetFrameHook(onFrame);
  pcGXSetCopyHook(onDisplayCopy);
  pumpEvents();
  beginFrame();
  if (pc::firstStartWanted(g_options.headless || g_options.lockstep || scripted)) {
    runFirstStart();
  }
  pc::setRestartInPlace(g_options.restartInPlace);
  pc::setRebootHost(rebootFirst, rebootHost);
  quit(pc::runGame(pcGameMain));
}
