// Quitting the game from inside it: Escape on the main menu's desk asks "QUIT THE GAME?" with YES and NO, drawn in the
// game's own legend font with the port's white box round the choice (as the pause screen's SETTINGS item is), and the
// settings overlay's Quit game button asks the same in its own style (settings_overlay.cpp). YES quits as closing the
// window does (main.cpp's quit): the settings and keys are saved as they change and the memory card as it's written,
// so nothing is left to write; a save still being written is waited for (pcCARDBusy).
#pragma once

struct ImDrawList;

namespace pc {

// scripted: --press or --input-script drive the game. The desk's question is off then (PC_QUIT_CONFIRM=1 turns it
// on), so test runs that press Escape on the desk play as before.
void initQuitGame(bool scripted);

// Quits at the main loop's next frame (main.cpp polls quitRequested), once the memory card isn't being written.
// from: for the log ("the main menu", "the settings").
void requestQuit(const char* from);
bool quitRequested();
const char* quitRequestedFrom();

// The menu actions newly pressed this input update (bindings.cpp: their keys, not waiting to be let go), and the left
// mouse button.
struct QuitConfirmKeys {
  bool up, down, left, right, accept, back, click;
};
// Game thread, once an input update, with the bindings' context (pc/input.h's PC_INPUT_*). Opens the question on the
// desk when back is pressed; while it is open, moves and chooses with the keys and the pointer, and returns true: the
// game gets no input then.
bool quitConfirmInput(int context, const QuitConfirmKeys& keys);
bool quitConfirmOpen();

// Draws the desk's question, if it's open, into `list` (the game layer, game_layer.hpp) for an area `width` x
// `height` (the layer's 640x448), its dimming over the whole picture.
void drawQuitConfirm(ImDrawList* list, float width, float height);

}  // namespace pc
