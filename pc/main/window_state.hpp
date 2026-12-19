// The game window: Alt+Enter toggles full screen (borderless, on the window's monitor), and settings.ini remembers
// the window's size, position (so its monitor) and full screen for the next start.
#pragma once

#include <aurora/aurora.h>

struct SDL_Window;

namespace pc {

// Before aurora_initialize: the window as settings.ini left it, on a monitor that is still there.
// fullscreen: --fullscreen, which starts in full screen whatever settings.ini says.
void loadWindowSettings(AuroraConfig& config, bool fullscreen);

// After it: Alt+Enter, and keeping track of the window.
void initWindow(SDL_Window* window);

// On the main thread, between frames: toggles full screen if asked, and saves the window's place once it settles.
void updateWindow();

// At exit.
void saveWindowSettings();

// For tests (--window-test): from frame `start`, toggles full screen as Alt+Enter does, minimises and restores
// without taking focus, and checks frames keep coming. Prints each step; false when it's done.
bool windowTestStep(int frame, int start);

}  // namespace pc
