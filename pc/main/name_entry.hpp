// Typing on the game's name entry screens: CHOOSE CODENAME (Save_Main.SCR, the shell's screen 6) and the password
// screen (opt_Password_Main.SCR, screen 7). Both show a typewriter's keys, 26 letters with delete and SEND, picked
// with the control pad and A; the screen's script adds the letter, as the GameCube's player does it.
//
// A letter typed on the keyboard moves the screen's highlight to that letter's key with control pad presses, as the
// arrow keys would, and presses A on it; Backspace does the same with the delete key. Enter after typing goes to SEND
// and presses it; Enter before typing (or after the highlight was moved with the arrows or the mouse) is A, on the
// highlighted key, as before. The mouse points at keys and clicks them (menu_mouse.cpp). While such a screen is current with no message over it, the letter keys, Backspace
// and Enter don't do what they're bound to in menus (W A S D the control pad, Q and E L and R, P START, Backspace
// back); arrows, Space and Esc do. The names' length and letters are the screen's own: it ignores a letter once the
// name is full, as it does a press of A.
#pragma once

#include <cstdint>

namespace pc {

// The keys of the typewriter, in the screens' order (the script's key index): 18 is delete, 27 SEND.
constexpr int kNameKeys = 28;
constexpr int kNameDelete = 18;
constexpr int kNameSend = 27;

// The letter an SDL key (a keycode: what the keyboard's layout prints on the key) types, upper case; 0 for any
// other key. Only A to Z: the screens have no others.
char nameLetterOfKey(uint32_t key);

// The key a letter ('A'..'Z', either case) is on, or -1.
int nameKeyOf(char letter);

// Where the screen's script moves the highlight from key `from` for control pad direction 0 up, 1 down, 2 left,
// 3 right.
int nameKeyMove(int from, int direction);

// The game key (the menus' control pad, 123..126, or A, 128) that takes the highlight from `from` one step nearer
// `to`, or A if it's there.
int nameKeyStep(int from, int to);

// The mouse (menu_mouse.cpp), on the game thread: whether a name screen is current with no message over it; then the
// pointer entering key `key` moves the highlight there without pressing it, and a click on it types it as its letter
// on the keyboard would. Each is taken at the next input update, with the screen's own moves.
bool nameEntryScreen();
void nameEntryPoint(int key);
void nameEntryClick(int key);

// Where key `key`'s cap is on the screens' backdrop (Save_master.gsh and Password_master.gsh show the same keyboard),
// in the picture's 640x448: its centre and the radius of its rim.
struct NameKeyCap {
  float x, y, r;
};
NameKeyCap nameKeyCap(int key);

// Once per input update in menus, from pcInputKeys: `now` is each input held. Marks in `consumed` the inputs that
// type on the screen now (their bindings then do nothing), and returns the game key to press, or -1.
int nameEntryKey(int context, const bool* now, bool* consumed);

// An in-place restart (inplace_restart.hpp): forgets the name screen and the typing, as a new process has them. The
// screen's control is in game memory, which the new boot uses again.
void rebootNameEntry();

}  // namespace pc
