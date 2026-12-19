#include "focus_pause.hpp"

#include <pc/input.h>
#include <SDL3/SDL_events.h>

#include <atomic>

namespace pc {
namespace {

SDL_WindowID g_window = 0;
std::atomic_bool g_owed = false;  // focus was lost and the game hasn't paused for it yet

// Runs on whichever thread SDL queues the event on.
bool SDLCALL watchEvents(void*, SDL_Event* event) {
  if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST && event->window.windowID == g_window) {
    g_owed = true;
  } else if (event->type == SDL_EVENT_WINDOW_FOCUS_GAINED && event->window.windowID == g_window) {
    g_owed = false;
  }
  return true;
}

}  // namespace

void initFocusPause(SDL_Window* window) {
  if (window == nullptr) {
    return;
  }
  g_window = SDL_GetWindowID(window);
  SDL_AddEventWatch(watchEvents, nullptr);
}

void owePause() { g_owed = true; }

}  // namespace pc

extern "C" BOOL pcTakeFocusPause(void) { return pc::g_owed.exchange(false) ? TRUE : FALSE; }
