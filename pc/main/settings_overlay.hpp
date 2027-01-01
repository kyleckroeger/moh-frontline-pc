// The settings overlay: F1 opens it over the game, with the mouse and keyboard. Video, Sound, Controls (the mouse,
// button prompts and every key binding, with click-to-rebind), Game and Cheats (cheats.hpp). Each change is
// checked, applied at once where it can be, and written to settings.ini or bindings.ini at once (user_settings.hpp,
// bindings.hpp). While it is open, in a level the game's own pause screen opens, and no key or mouse input reaches
// the game.
//
// It is drawn with Dear ImGui (bundled with Aurora) in the game's window. For tests without a window (--headless),
// --ui-dump DIR draws it in software over the dumped frames instead, driven by --press items FRAME:ui=ACTION.
#pragma once

#include <imgui.h>

#include <string>

struct SDL_Window;

namespace pc {

struct OverlayOptions {
  std::string dumpDir;  // --ui-dump: draw it in software and write pictures here
  int dumpWidth = 1920;
  int dumpHeight = 1080;
  int dumpEvery = 60;  // --dump-every: the frames dumped; a picture is written for each while the overlay is open
};

// Aurora's ImGui init callback: the overlay's fonts, before ImGui builds its font atlas.
void addOverlayFonts();

// window: the game's window, or null without one (then only --ui-dump draws it).
void initOverlay(SDL_Window* window, const OverlayOptions& options);

// Game thread, once per game frame between aurora_begin_frame and aurora_end_frame.
void overlayFrame(int frame);
// After overlayFrame: the F1 SETTINGS legend and the quit question, into the game's picture (game_layer.hpp).
void drawGameLayerItems();

// For --ui-dump: the dumped game frame, to draw the overlay over (frame_dump.cpp).
void overlayDumpedFrame(int frame, const unsigned char* rgba, unsigned width, unsigned height);

bool overlayOpen();

// A picture for the overlay's ImGui drawing (straight RGBA, rows top to bottom): Aurora's texture, or with --ui-dump
// one the software drawing samples. On the thread that draws the overlay; kept for the program's life.
// A controller's button (SDL_GamepadButton) pressed while it is open: B closes it (or what is open in it), the
// shoulders change the tab. ImGui does the rest: the D-pad and the left stick move, A presses. Any thread.
void overlayPadButton(int button);
// Sets the controller's layout to Original at the next frame (a layout was chosen in the game's own screen). Any thread.
void pickOriginalPadLayout();
ImTextureID overlayTexture(int width, int height, const unsigned char* rgba);

// Opens the overlay at the next game frame, as F1 does (a click on F1 SETTINGS).
void openOverlay();
// Opens it, or closes it if open, as F1 does (a controller's Back button: pad_devices.hpp).
void toggleOverlay();

// The frame rate in the top right corner (Video, Show frame rate): the frames presented in the last second.
void setFpsCounter(bool on);

// A --press item FRAME:ui=ACTION, for tests: open, close, tab:NAME, click:X/Y (pixels in the --ui-dump picture;
// rclick:X/Y with the right button; the press is heard as a key would be while rebinding),
// set:KEY=VALUE (as the overlay would), game:OPTION=VALUE (one of the game's own settings, pc/game_options.h,
// as the Sound tab changes it), rebind:SET.ACTION:SLOT (start listening for slot SLOT of play.reload, say),
// hear:KEY (the key heard while listening, as bindings.ini names it), clear:SET.ACTION:SLOT, reset-keys,
// reset-settings, dump (a picture now). False if ACTION is none of them.
bool addOverlayScript(int frame, const std::string& action);

}  // namespace pc
