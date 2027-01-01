// Controllers: which device the player last used, and what kind of controller it is.
//
// Aurora opens every SDL gamepad as it arrives (hot-plug included). The one last used plays: it is put in port 1,
// where the game's own controller code reads it (PADRead) in the Original layout, and its buttons and sticks go to the
// Modern layout's bindings (pad_play.hpp). This file watches SDL's events for that, and for:
//
// - The device last used: the keyboard and mouse (a key, a mouse button or the wheel, or the mouse moved more than a
//   few pixels at once) or a controller (a button, or a stick or trigger pushed well past drift, a third of the way:
//   a resting stick that drifts never takes over). A controller leaving makes the keyboard and mouse current.
// - The controller's kind, from SDL's gamepad type (the one last used, else the first connected): its buttons are
//   drawn as Xbox, PlayStation, Nintendo or GameCube buttons. settings.ini's controller_buttons overrides it.
// - The controller's Back (View, Create, Select, -) button opens and closes the settings, as F1 does, except while
//   playing in the Modern layout, where it is a button to bind (Call HQ by default).
// - A controller unplugged, or out of battery, while it is in use: the game pauses.
// - Controllers SDL doesn't know: a gamecontrollerdb.txt in the user folder (the community's list, or a line made with
//   a mapping tool) teaches it them, and the log and the settings name one that it can't use.
//
// Tests: --press's pad= items attach a virtual SDL gamepad of a given kind, press its buttons and move its sticks,
// and detach it, so switching can be tested headless (SDL_AttachVirtualJoystick, through the same events a real
// controller sends).
#pragma once

#include <string>

struct SDL_Window;

namespace pc {

enum class PadFamily { GameCube, Xbox, PlayStation, Nintendo };

// settings.ini's controller_buttons: auto (the controller's own), gamecube, xbox, playstation or nintendo.
enum class PadButtons { Automatic, GameCube, Xbox, PlayStation, Nintendo };
bool parsePadButtons(const std::string& text, PadButtons* buttons);
const char* padButtonsName(PadButtons buttons);
void setPadButtons(PadButtons buttons);

// Watches the devices (a window's run; a test run with pad= items too). `toggleSettings` is called for Back.
void initPadDevices(bool watch, void (*toggleSettings)());

// Whether the controller was used last (and isn't gone since).
bool padInUse();
// Whether the controller in use (or connected) is a GameCube one, whatever buttons the prompts are set to show.
bool gameCubePad();
// For the settings: the controller in use, or the first connected; empty if there is none.
std::string padName();
// A connected joystick SDL has no gamepad mapping for; empty if there is none.
std::string unknownPadName();
// DIR/gamecontrollerdb.txt's mappings, if there is one. After SDL's gamepads have started.
void loadPadMappings(const std::string& userDir);

// The kind of buttons the controller prompts show: the override, else the controller's kind.
PadFamily padFamily();
const char* padFamilyName(PadFamily family);

// Whether a controller is connected that has a Back button (the settings legend shows it).
bool padHasBack();

// Changes whenever padInUse() or padFamily() does: the prompts' pictures depend on them.
unsigned padDevicesVersion();

// Once a frame, on the main thread: the virtual pad's script, and the mouse cursor (hidden in the menus while the
// controller is in use; the settings overlay navigates with the controller then).
void updatePadDevices(int frame, SDL_Window* window);

// --press items: "pad=attach:KIND" (xbox, ps4, ps5, switch, gamecube), "pad=detach", "pad=BUTTON" (south, east,
// west, north, start, back, up, down, left, right, lb, rb, ls, rs, lt, rt) held for `frames`, and stick pushes
// "pad=leftx+", "pad=lefty-", "pad=rightx+"... (all the way), "pad=drift" (the left stick a little off centre, as a
// worn stick rests). False if the item isn't one of these.
bool addPadScript(int frame, int frames, const std::string& item);
bool padScripted();
// Whether the virtual pad is attached and should reach the game (the --press pad stands aside for it).
// Whether the controller moves about the settings now: not while a button is listened for, nor until the one heard is
// let go. Main thread.
bool padNavigates();
bool virtualPadAttached();
// Whether the script holds that button (SDL_GamepadButton) of it.
bool virtualPadHolds(int button);

// A scripted keyboard or mouse input at `frame` (--press key=, mousex=, pointer=): the keyboard and mouse become
// current then, as a real key press makes them.
void noteScriptedKeyboard(int frame);

// For tests: what the event watch makes of an SDL event, without SDL running.
void notePadEventForTest(bool pad, int gamepadType);

}  // namespace pc
