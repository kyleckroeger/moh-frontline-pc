// Mouse look: raw mouse motion turns the player's view, added straight to the
// yaw and pitch at each game update (pcTakeMouseLook, pc/view.h), and shown in
// frames drawn between updates the moment it arrives (smooth_view.cpp).
#pragma once

#include <SDL3/SDL_video.h>

#include <cstdint>

namespace pc {

// Degrees per count for each unit of --mouse-sensitivity: Quake's and Source's m_yaw, so the same sensitivity turns
// the same as there.
constexpr double kMouseDegreesPerCount = 0.022;

// window: the game's window, or null for none. scripted: --press drives the game, so the real mouse is ignored and
// never captured.
void initMouse(SDL_Window* window, double sensitivity, bool invert, bool scripted);
// An in-place restart (inplace_restart.hpp), after rebootSmoothView: the motion counted so far, taken or not, and the
// game frames counted go back to none, as in a new process, so the new boot takes no motion from before it and the
// cursor is freed until the player is in play again. Sensitivity, inversion, aim scaling and whether the overlay has
// freed the cursor are settings and UI that stay.
void rebootMouse();

// Main thread, after events are pumped: captures the cursor while the game window has focus and the player is in
// play, and frees it otherwise.
void updateMouseCapture();

// The settings overlay: sensitivity and inverted mouse from now on.
void setMouseSensitivity(double sensitivity);
void setInvertMouse(bool invert);
// The settings overlay: how far the mouse turns while aiming and through a sniper scope, as multiples of its turn
// when not aiming (1: the same), in place of the game's own slow-down for the stick (pcAimMouseScale, pc/view.h).
void setAimSensitivity(double sights, double scope);
// The game's own aim and scope slow-down for the mouse too, as the stick has. Off for now: for a future Classic
// option.
void setOriginalAimScaling(bool original);
// While the overlay is open the cursor is free, for it.
void setMouseFreed(bool freed);
// Game thread: a menu has the pad in this frame. With none, and out of play (a movie, a loading screen), the cursor is
// hidden.
void noteMenuFrame();
// Game thread: a movie draws in this frame.
void noteMovieFrame();

// The controller's turning stick (pad_play.cpp): a rate, in radians a second (right and down), turned into motion as
// time passes, whoever asks for the motion, so frames between updates turn evenly. While it is in use, aiming scales
// it by the game's own slow-down for the stick times its own sensitivities, not the mouse's.
struct StickLook {
  double yawRate = 0.0, pitchRate = 0.0;
  float sights = 1.0f, scope = 1.0f;
};
void setStickLook(const StickLook& look);
// --lockstep: each player update takes one 59.94 Hz step of the turn, whatever the clock says, so runs repeat.
void setStickLockstep(bool on);

// Scripted motion (--press), in counts as the mouse reports them: x right, y down.
void addScriptedMouseMotion(double x, double y);

// Game thread, once per game frame: motion that no player update took this frame is dropped, so motion made in
// menus or with the game paused never turns the view later.
void endMouseFrame();

// Mouse motion in counts, added up since the start, and how many motions that was.
struct MouseTotals {
  double x, y;
  uint64_t count;
};
// All motion so far.
MouseTotals mouseMotion();
// The motion player updates have taken, or dropped.
MouseTotals mouseTaken();
// When motion number `n` (1 for the first) arrived, on the steady clock in nanoseconds; 0 if that is too long ago.
int64_t mouseArrivalNs(uint64_t n);

// Counts to radians, before the game's own scales: yaw grows turning left, pitch grows looking down.
void mouseLookRadians(double x, double y, float* yaw, float* pitch);

}  // namespace pc
