// Key bindings: the keyboard and mouse buttons drive the game's actions directly (pc/input.h), whatever controller
// layout is picked in the game's options. The bindings are a table of actions, read from bindings.ini in the user
// folder (written with the defaults when missing).
#pragma once

#include "quit_game.hpp"  // QuitConfirmKeys

#include <dolphin/pad.h>

#include <string>
#include <vector>

namespace pc {

// Reads DIR/bindings.ini, or writes it with the defaults if there is none. Bad lines are reported and ignored;
// actions the file doesn't name keep their defaults.
void loadBindings(const std::string& userDir);

// Starts following the real keyboard and mouse buttons: not with --press, whose keys replace them.
void initBindings();
// An in-place restart (inplace_restart.hpp): no input held, latched or waiting (wheel notches), and the game's
// context back to the menus with nothing suppressed, as in a new process, which hears only keys pressed after it
// starts. The bindings, the layout, crouch, the scripted keys and the overlay's blocking and listening stay.
void rebootBindings();

// A --press item FRAME:key=NAME: NAME (a key or mouse button, as in bindings.ini) held for the frames a scripted
// press lasts. False if NAME is no key.
bool addScriptedKey(int frame, int frames, const std::string& name);

// Once per game frame, with the frame number: scripted keys are held by it.
void setBindingsFrame(int frame);
// That frame (for logs).
int bindingsFrame();

// The keyboard's turning and looking in play, now, as a C stick (substickX and substickY, clamped as the game
// clamps a controller's): for frames drawn between updates. False if no look key is held.
bool keyboardLook(PADStatus* pad);

// CGCDevice::Update: the device's analog byte for one of the sticks' axes (0 main stick X, 1 main stick Y, 2 C stick
// X, 3 C stick Y).
u8 analogByte(const PADStatus& pad, unsigned input);

// --- The bindings as data, for the settings overlay and the button prompts. ---

// An input: an SDL scancode, a mouse button (kInputMouse1 + 0..4: left, right, middle, 4, 5, as bindings.ini's Mouse1
// to Mouse5) or a wheel direction.
constexpr int kNoInput = -1;
constexpr int kInputMouse1 = 512;  // SDL_SCANCODE_COUNT
constexpr int kInputWheelUp = kInputMouse1 + 5;
constexpr int kInputWheelDown = kInputWheelUp + 1;
// A controller's buttons, by place as SDL names them (SDL_GamepadButton), then its triggers as buttons and the left
// stick's four ways: bound apart from the keys (boundPadInputs), for the Modern controller layout (pad_play.hpp).
constexpr int kInputPad0 = kInputWheelDown + 1;
constexpr int kInputPadLeftTrigger = kInputPad0 + 26;  // SDL_GAMEPAD_BUTTON_COUNT
constexpr int kInputPadRightTrigger = kInputPadLeftTrigger + 1;
constexpr int kInputPadStickUp = kInputPadRightTrigger + 1;  // then down, left, right
constexpr int kInputPadEnd = kInputPadStickUp + 4;
constexpr bool isPadInput(int input) { return input >= kInputPad0 && input < kInputPadEnd; }
// The most inputs an action has. Left and right Ctrl, Shift and Alt, and Enter and the keypad's Enter, are one input
// each (the left key's, and Enter's): either physical key holds it.
constexpr int kBindingSlots = 2;
// The key that opens the settings overlay: never bound to a game action.
constexpr int kOverlayKey = 58;  // SDL_SCANCODE_F1

struct BindingAction {
  bool play;          // the player's set ([play]), or the menus' ([menu])
  const char* name;   // as bindings.ini names it
  const char* label;  // for people
  const char* help;
};

int bindingCount();
BindingAction bindingAction(int action);
// The action's index, or -1.
int findBinding(const char* name, bool play);
std::vector<int> boundInputs(int action);
std::vector<int> defaultInputs(int action);
// Changes an action's inputs and writes bindings.ini. Inputs that aren't keys, the overlay's key, repeats and any
// past kBindingSlots are left out.
void setBoundInputs(int action, const std::vector<int>& inputs);
// Every action back to its default keys, and bindings.ini written.
void resetBindings();
// The same for the controller's buttons ([pad_play] and [pad_menu] in bindings.ini). The moving and turning actions
// have none: the sticks do those (padBindable).
bool padBindable(int action);
std::vector<int> boundPadInputs(int action);
std::vector<int> defaultPadInputs(int action);
void setBoundPadInputs(int action, const std::vector<int>& inputs);
void resetPadBindings();
// pad_devices.cpp: a controller's button, trigger or stick way pressed or let go. True if a rebinding heard it, or it
// was pressed with the settings open: it isn't for the game.
bool holdPadInput(int input, bool down);
// The controller left, or another took its place: nothing of it is held.
void releasePadInputs();
// Writes bindings.ini as it stands. False if it can't.
bool saveBindings();
// The keyboard layout (pc/input.h's PC_LAYOUT_*: Classic, No lean), settings.ini's keyboard_layout (classic,
// nolean): what strafing while aiming does. The keys are the same in both.
bool parseKeyboardLayout(const std::string& text, int* layout);
const char* keyboardLayoutName(int layout);
int keyboardLayout();
void setKeyboardLayout(int layout);
// settings.ini's keyboard_layout was lean, the removed Lean keys layout: after loadBindings, the keys it moved that
// are still at its defaults (use F, melee V, grenade G, level the view unbound) go back to the defaults; keys the
// player chose stay. bindings.ini is written, without the lean keys.
void migrateLeanKeys();
// The Crosshair setting (crosshair): always, or the game's own choice (pcCrosshairAlways, pc/input.h).
void setCrosshairAlways(bool always);
// The crouch setting (crouch_mode): hold, or toggle as the game does (pcCrouchHold, pc/input.h).
void setCrouchHold(bool hold);

// Outside the game's input (the first start's question, first_start.hpp): samples the keys and mouse buttons now and
// gives the menu actions newly pressed. resuppressBindings: keys held now wait to be let go before the game gets them.
void takeMenuPresses(QuitConfirmKeys* keys);
void resuppressBindings();

// Changes whenever a binding does.
unsigned bindingsVersion();

// bindings.ini's name for an input ("Ctrl", "Enter", "Mouse1", "Wheel Up"), and back (kNoInput if none; "Left Ctrl",
// "Right Ctrl" and "Ctrl" are all Ctrl, "Return", "Keypad Enter" and "Enter" all Enter).
std::string inputName(int input);
int inputFromName(const std::string& name);
// The input for SDL's mouse button (SDL_BUTTON_LEFT...), or kNoInput.
int mouseInput(int sdlButton);
// A name for people: "Enter", "Esc", "Ctrl", "Left Mouse Button", "Wheel Up".
std::string inputLabel(int input);

// Which bindings applied at the last input update: PC_INPUT_MENU, PC_INPUT_PLAY or PC_INPUT_PAUSE (pc/input.h).
int bindingsContext();

// While the settings overlay is open: no key or mouse button reaches the game, and those held when it closes do
// nothing until they're let go.
void setBindingsBlocked(bool blocked);
// Rebinding: from now on the next key, mouse button or wheel notch is kept for takeHeardInput, and reaches neither
// the game nor the overlay. Escape cancels. pad: the next controller button instead (Escape cancels too).
void listenForInput(bool on, bool pad = false);
bool listeningForInput();
// The input heard, kNoInput while listening, or kCancelled for Escape. Stops listening once one is heard.
constexpr int kCancelled = -2;
int takeHeardInput();
// For tests: as if `input` were heard.
void hearInput(int input);

}  // namespace pc
