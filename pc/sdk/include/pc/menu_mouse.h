#ifndef PC_MENU_MOUSE_H
#define PC_MENU_MOUSE_H

/* PC-only: the mouse in the game's menus (pc/main/menu_mouse.cpp).
 *
 * The menus are UI Studio screens (UIStudio.c): controls whose scripts move a
 * highlight when the control pad is pressed and act on A. The port learns
 * where each control of the screen being used is drawn, and how bright, from
 * the studio's draw pass, and turns the mouse into the same control pad, A
 * and B presses the keyboard gives (pc/input.h): pointing at an item moves
 * the highlight to it, a click accepts. These calls only report what is
 * drawn: nothing in game memory changes. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* UISDrawObjects: a studio (its UISInfo_t) starts drawing its screens. */
void pcMenuDrawBegin(const void* studio);

/* _ParseObjects: an active control starts drawing (what it and the controls
 * below it draw follows, up to pcMenuControlEnd). `screen` is the screen's
 * index in the studio and `control` the control's in the screen. */
#define PC_MENU_CURRENT 1u /* on the screen that gets the control pad (the top modal, else the current) */
#define PC_MENU_ENABLED 2u /* the control takes events */
#define PC_MENU_ACCEPTS 4u /* it has a handler of its own for A */
#define PC_MENU_ANIMATED 8u /* a rate function (an animation) runs for it */
void pcMenuControlBegin(const void* studio, u32 screen, u32 control, u32 flags);
void pcMenuControlEnd(void);

/* TibTextDraw and TibPolyDraw: a text or polygon drawn, its bounds in the
 * game's 640x448, its colour (red, green, blue, alpha) as it will be once its
 * controls' colour animations end, and its text or texture name. */
#define PC_MENU_TEXT 0u
#define PC_MENU_POLY 1u
void pcMenuDrawn(u32 kind, f32 x0, f32 y0, f32 x1, f32 y1, const f32 color[4], const char* text);
/* After pcMenuDrawn for a textured polygon: its sprite's shape file (SHPG) in
 * game memory, read only while it is drawn (a backdrop the desks' objects are
 * compared with). */
void pcMenuDrawnFile(const void* file);

/* _ParseObjects, after pcMenuControlBegin: the controls below the one just
 * begun that take A are measured, drawn or not (the main menu's desk draws
 * only the object in use), if pcMenuMeasureWanted: each polygon they would
 * draw, its bounds and texture name, and `control`, the index of the control
 * below the begun one that it belongs to; `corners`, x and y where the
 * texture's corners (0,0), (1,0), (1,1) and (0,1) land, and `file`, its
 * sprite's shape file (SHPG) in game memory, or null. */
BOOL pcMenuMeasureWanted(void);
void pcMenuMeasured(f32 x0, f32 y0, f32 x1, f32 y1, u32 control, const char* name, const f32 corners[8],
                    const void* file);

/* ResLoadScreen: a screen file `name` was loaded at `data` (the screen's data, UISScreen_t::data). */
void pcMenuScreenFile(const char* name, const void* data);

/* IStudio's event pass, first: the studio (its UISInfo_t) and the data of its screen that gets the pad (the top
 * modal screen, else the current), or null. pcMenuStudioControl gives that screen's control `index`'s variables
 * (UISControlInfo_t, its script's variables after it, big-endian), or null: the game thread only. */
void pcMenuStudioTop(const void* studio, const void* data);
const void* pcMenuStudioControl(const void* studio, unsigned int index);

/* Then, before the pad's events: an item pointed at to make the selected one in this update, if `studio` is the
 * one to do it. Step `step` (0, 1, ...) while TRUE: send pad event `event` (2 to 5) until the big-endian word at `offset` in control `control`'s variables
 * is `value` (at most `most` presses; it stops early if a press changes nothing or the word comes back to where it
 * was). The steps stop at the first that doesn't get there. The sounds of every press are held back
 * (pcMenuHoldSounds, pcMenuSoundHeld); if all got there, or the last step's word moved, the last press's play
 * (pcMenuHeldSound). Then pcMenuJumped: `moved` if the last step's word isn't where it started (a list that takes
 * one press an update, as the memory card's files do while they read the file, gets there over several). */
BOOL pcMenuJumpWanted(const void* studio, unsigned int step, unsigned int* event, unsigned int* control, unsigned int* offset, int* value,
                      unsigned int* most);
void pcMenuHoldSounds(BOOL on);
/* GameMessage's sound message (530) from screen `group`/`id`: TRUE if held back. */
BOOL pcMenuSoundHeld(unsigned short group, unsigned short id, int sound);
BOOL pcMenuHeldSound(unsigned int index, unsigned short* group, unsigned short* id, int* sound);
void pcMenuJumped(unsigned int presses, BOOL reached, BOOL moved);

#ifdef __cplusplus
}
#endif

#endif
