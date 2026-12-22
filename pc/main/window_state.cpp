#include "window_state.hpp"

#include "log_file.hpp"
#include "settings.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_video.h>

#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00  // Windows 10's DPI functions
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace pc {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int kDefaultWidth = 1280;
constexpr int kDefaultHeight = 960;
constexpr int kMinWidth = 640;  // Aurora's smallest window
constexpr int kMinHeight = 480;

SDL_Window* g_window = nullptr;
std::atomic<bool> g_toggle{false};  // Alt+Enter was pressed

// The window as settings.ini keeps it: its place when last in a window (not full screen, minimised or maximised).
struct Place {
  int x = 0;
  int y = 0;
  int width = kDefaultWidth;
  int height = kDefaultHeight;
  bool known = false;  // x and y were set
  bool fullscreen = false;
};
Place g_place;
Place g_saved;
bool g_dirty = false;
Clock::time_point g_changed;

bool parseInt(const std::string& text, int* out) {
  if (text.empty()) {
    return false;
  }
  char* end = nullptr;
  const long n = std::strtol(text.c_str(), &end, 10);
  if (*end != '\0' || n < -100000 || n > 100000) {
    return false;
  }
  *out = static_cast<int>(n);
  return true;
}

bool sameAs(const Place& a, const Place& b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height && a.known == b.known &&
         a.fullscreen == b.fullscreen;
}

// The usable area (less the taskbar) of the display that holds most of the window's title bar, if any does.
bool displayUnder(const Place& place, SDL_Rect* usable) {
  int count = 0;
  SDL_DisplayID* displays = SDL_GetDisplays(&count);
  if (displays == nullptr) {
    return false;
  }
  // The strip the title bar is in, just above the client area SDL places: it must be on a screen to drag the window.
  const SDL_Rect bar{place.x, place.y - 30, std::min(place.width, 400), 30};
  int best = 0;
  for (int i = 0; i < count; ++i) {
    SDL_Rect bounds;
    SDL_Rect overlap;
    if (SDL_GetDisplayUsableBounds(displays[i], &bounds) && SDL_GetRectIntersection(&bar, &bounds, &overlap) &&
        overlap.w * overlap.h > best && overlap.w >= 64 && overlap.h >= 10) {
      best = overlap.w * overlap.h;
      *usable = bounds;
    }
  }
  SDL_free(displays);
  return best > 0;
}

SDL_Rect primaryUsable() {
  SDL_Rect usable{0, 0, 1920, 1080};
  SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable);
  return usable;
}

void fitSize(Place& place, const SDL_Rect& usable) {
  // Room for the title bar and borders.
  const int maxWidth = std::max(kMinWidth, usable.w - 16);
  const int maxHeight = std::max(kMinHeight, usable.h - 40);
  if (place.width > maxWidth || place.height > maxHeight) {
    const double scale = std::min(static_cast<double>(maxWidth) / place.width, static_cast<double>(maxHeight) / place.height);
    place.width = std::max(kMinWidth, static_cast<int>(place.width * scale));
    place.height = std::max(kMinHeight, static_cast<int>(place.height * scale));
  }
}

void save() {
  Settings& s = settings();
  if (g_place.known) {
    s.set("window_x", std::to_string(g_place.x));
    s.set("window_y", std::to_string(g_place.y));
  }
  s.set("window_width", std::to_string(g_place.width));
  s.set("window_height", std::to_string(g_place.height));
  s.set("fullscreen", g_place.fullscreen ? "on" : "off");
  if (s.save()) {
    g_saved = g_place;
  }
  g_dirty = false;
}

bool SDLCALL watchEvents(void*, SDL_Event* event) {
  if (event->type == SDL_EVENT_KEY_DOWN && !event->key.repeat && (event->key.mod & SDL_KMOD_ALT) != 0 &&
      (event->key.scancode == SDL_SCANCODE_RETURN || event->key.scancode == SDL_SCANCODE_KP_ENTER) &&
      g_window != nullptr && event->key.windowID == SDL_GetWindowID(g_window)) {
    g_toggle = true;
  }
  return true;
}

HWND windowHandle() {
  return static_cast<HWND>(
      SDL_GetPointerProperty(SDL_GetWindowProperties(g_window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
}

// The window's state, to the log, and to stderr too in the window test.
void describe(const char* what, bool console) {
  const SDL_WindowFlags flags = SDL_GetWindowFlags(g_window);
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
  int pw = 0;
  int ph = 0;
  SDL_GetWindowPosition(g_window, &x, &y);
  SDL_GetWindowSize(g_window, &w, &h);
  SDL_GetWindowSizeInPixels(g_window, &pw, &ph);
  const SDL_DisplayID display = SDL_GetDisplayForWindow(g_window);
  SDL_Rect bounds{};
  SDL_GetDisplayBounds(display, &bounds);
  const char* name = SDL_GetDisplayName(display);
  // The display's refresh rate now, and the highest it offers at this size: borderless full screen runs at the
  // desktop's rate, so a 165 Hz screen set to 120 in Windows caps VSync at 120.
  const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(display);
  const float hz = mode != nullptr ? mode->refresh_rate : 0.0f;
  float maxHz = hz;
  int count = 0;
  if (SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display, &count)) {
    for (int i = 0; i < count; ++i) {
      if (mode != nullptr && modes[i]->w == mode->w && modes[i]->h == mode->h && modes[i]->refresh_rate > maxHz) {
        maxHz = modes[i]->refresh_rate;
      }
    }
    SDL_free(modes);
  }
  char rate[64] = "";
  if (hz > 0.0f) {
    std::snprintf(rate, sizeof rate, maxHz > hz + 0.5f ? " at %.0f Hz (up to %.0f Hz)" : " at %.0f Hz", hz, maxHz);
  }
  char line[640];
  std::snprintf(line, sizeof line, "window %s: %s%s%sat %d,%d, %dx%d (%dx%d pixels), on display \"%s\" %dx%d%s at %d,%d, scale %.2f",
               what, (flags & SDL_WINDOW_FULLSCREEN) != 0 ? "full screen, " : "",
               (flags & SDL_WINDOW_MINIMIZED) != 0 ? "minimised, " : "",
               (flags & SDL_WINDOW_MAXIMIZED) != 0 ? "maximised, " : "", x, y, w, h, pw, ph,
               name != nullptr ? name : "?", bounds.w, bounds.h, rate, bounds.x, bounds.y, SDL_GetWindowDisplayScale(g_window));
  if (console) {
    std::fprintf(stderr, "%s\n", line);
  } else {
    logOnly("%s", line);
  }
}

}  // namespace

void loadWindowSettings(AuroraConfig& config, bool fullscreen, bool fullscreenByDefault) {
  Settings& s = settings();
  Place place;
  int width = 0;
  int height = 0;
  if (parseInt(s.get("window_width"), &width) && parseInt(s.get("window_height"), &height)) {
    place.width = std::max(width, kMinWidth);
    place.height = std::max(height, kMinHeight);
  }
  place.known = parseInt(s.get("window_x"), &place.x) && parseInt(s.get("window_y"), &place.y);
  const std::string full = s.get("fullscreen");
  place.fullscreen = fullscreen || full == "on" || full == "1" || full == "true" || full == "yes" ||
                    (full.empty() && fullscreenByDefault);

  // Displays are known once SDL's video starts (Aurora starts it again, which only counts up).
  SDL_Rect usable = primaryUsable();
  if (SDL_InitSubSystem(SDL_INIT_VIDEO)) {
    usable = primaryUsable();
    if (place.known && !displayUnder(place, &usable)) {
      std::fprintf(stderr, "settings.ini: the window was at %d,%d, on a monitor that isn't there now; it opens on "
                   "the main one\n", place.x, place.y);
      place.known = false;
      usable = primaryUsable();
    }
  }
  fitSize(place, usable);
  config.windowPosExact = true;
  config.windowPosX = place.known ? place.x : SDL_WINDOWPOS_CENTERED;
  config.windowPosY = place.known ? place.y : SDL_WINDOWPOS_CENTERED;
  config.windowWidth = static_cast<uint32_t>(place.width);
  config.windowHeight = static_cast<uint32_t>(place.height);
  config.startFullscreen = place.fullscreen;
  g_place = place;
  g_saved = place;
}

void initWindow(SDL_Window* window) {
  g_window = window;
  if (window == nullptr) {
    return;
  }
  SDL_AddEventWatch(watchEvents, nullptr);
  // Per-monitor DPI awareness (v2, from the manifest): the window is drawn at the screen's own pixels, not scaled up
  // by Windows and blurred.
  const HWND hwnd = windowHandle();
  const DPI_AWARENESS_CONTEXT context = hwnd != nullptr ? GetWindowDpiAwarenessContext(hwnd) : nullptr;
  const bool perMonitorV2 =
      context != nullptr && AreDpiAwarenessContextsEqual(context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  logOnly("window: DPI awareness %s, %u dpi", perMonitorV2 ? "per monitor (v2)" : "NOT per monitor v2",
               hwnd != nullptr ? GetDpiForWindow(hwnd) : 0u);
  describe("opened", false);
}

bool windowFullscreen() {
  return g_window != nullptr && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0;
}

void setWindowFullscreen(bool on) {
  if (g_window != nullptr && on != windowFullscreen()) {
    g_toggle = true;
  }
}

void updateWindow() {
  if (g_window == nullptr) {
    return;
  }
  const SDL_WindowFlags flags = SDL_GetWindowFlags(g_window);
  const bool fullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;
  if (g_toggle.exchange(false)) {
    // Borderless full screen on the monitor the window is on (SDL's default: no exclusive display mode set).
    SDL_SetWindowFullscreen(g_window, !fullscreen);
    return;  // the flags change once Windows has done it
  }
  Place now = g_place;
  now.fullscreen = fullscreen;
  if (!fullscreen && (flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_HIDDEN)) == 0) {
    SDL_GetWindowPosition(g_window, &now.x, &now.y);
    SDL_GetWindowSize(g_window, &now.width, &now.height);
    now.known = true;
  }
  if (!sameAs(now, g_place)) {
    g_place = now;
    g_dirty = true;
    g_changed = Clock::now();
  }
  // Once it's been still for a second: dragging a window moves it many times.
  if (g_dirty && Clock::now() - g_changed > std::chrono::seconds(1)) {
    if (sameAs(g_place, g_saved)) {
      g_dirty = false;
    } else {
      save();
    }
  }
}

void saveWindowSettings() {
  if (g_window == nullptr) {
    return;
  }
  updateWindow();
  if (!sameAs(g_place, g_saved)) {
    save();
  }
}

void* windowNativeHandle() { return g_window != nullptr ? windowHandle() : nullptr; }

bool windowTestStep(int frame, int start) {
  if (g_window == nullptr || frame < start) {
    return true;
  }
  static int step = 0;
  static Clock::time_point at;
  static int frames = 0;  // at the step's start
  static int failures = 0;
  static int windowedWidth = 0;
  static int windowedHeight = 0;
  const auto check = [](bool ok, const char* what) {
    std::fprintf(stderr, "window test: %s: %s\n", ok ? "ok" : "FAILED", what);
    failures += ok ? 0 : 1;
  };
  const auto pressAltEnter = [] {
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.windowID = SDL_GetWindowID(g_window);
    event.key.scancode = SDL_SCANCODE_RETURN;
    event.key.key = SDLK_RETURN;
    event.key.mod = SDL_KMOD_LALT;
    event.key.down = true;
    SDL_PushEvent(&event);
    event.type = SDL_EVENT_KEY_UP;
    event.key.down = false;
    SDL_PushEvent(&event);
  };
  const auto elapsed = [] { return Clock::now() - at; };
  const SDL_WindowFlags flags = SDL_GetWindowFlags(g_window);
  int w = 0;
  int h = 0;
  SDL_GetWindowSize(g_window, &w, &h);
  switch (step) {
  case 0:
    describe("before the test", true);
    windowedWidth = w;
    windowedHeight = h;
    pressAltEnter();
    break;
  case 1: {
    if (elapsed() < std::chrono::milliseconds(700)) {
      return true;
    }
    describe("after Alt+Enter", true);
    SDL_Rect bounds{};
    SDL_GetDisplayBounds(SDL_GetDisplayForWindow(g_window), &bounds);
    check((flags & SDL_WINDOW_FULLSCREEN) != 0, "Alt+Enter goes full screen");
    check(w == bounds.w && h == bounds.h, "full screen covers the whole monitor");
    check((flags & SDL_WINDOW_BORDERLESS) != 0 || SDL_GetWindowFullscreenMode(g_window) == nullptr,
          "borderless full screen, not an exclusive display mode");
    check(frame > frames + 5, "frames keep coming in full screen");
    pressAltEnter();
    break;
  }
  case 2:
    if (elapsed() < std::chrono::milliseconds(700)) {
      return true;
    }
    describe("after Alt+Enter again", true);
    check((flags & SDL_WINDOW_FULLSCREEN) == 0, "Alt+Enter again goes back to a window");
    check(w == windowedWidth && h == windowedHeight, "the window has its size from before");
    check(frame > frames + 5, "frames keep coming");
    ShowWindow(windowHandle(), SW_SHOWMINNOACTIVE);  // as a click on minimise does, without taking focus
    break;
  case 3:
    if (elapsed() < std::chrono::milliseconds(700)) {
      return true;
    }
    describe("minimised", true);
    check((flags & SDL_WINDOW_MINIMIZED) != 0, "minimised");
    std::fprintf(stderr, "window test: %d frames while minimised\n", frame - frames);
    ShowWindow(windowHandle(), SW_SHOWNOACTIVATE);  // restored, still without taking focus
    break;
  case 4:
    if (elapsed() < std::chrono::milliseconds(700)) {
      return true;
    }
    describe("restored", true);
    check((flags & SDL_WINDOW_MINIMIZED) == 0, "restored");
    check(w == windowedWidth && h == windowedHeight, "the restored window has its size from before");
    check(frame > frames + 5, "frames keep coming after restoring");
    // Somewhere else, for the next start to find in settings.ini.
    SDL_SetWindowSize(g_window, 1024, 768);
    SDL_SetWindowPosition(g_window, 100, 120);
    break;
  case 5:
    if (elapsed() < std::chrono::milliseconds(1500)) {
      return true;
    }
    describe("moved", true);
    check(frame > frames + 5, "frames keep coming after moving");
    std::fprintf(stderr, "window test: %s\n", failures == 0 ? "passed" : "FAILED");
    return false;
  }
  ++step;
  at = Clock::now();
  frames = frame;
  return true;
}

}  // namespace pc
