#ifndef PC_INPUT_H
#define PC_INPUT_H

/* PC-only: the keyboard and mouse as game actions.
 *
 * The game reads its controls as keys of its input manager (CInputManager::
 * GetValue: 11 jump, 14 fire, 15 reload, 123 menu up...), which a keymap fills
 * from the controller's buttons and sticks. The player picks the keymap in the
 * options (five layouts and custom ones), so a PC key standing for a GameCube
 * button would mean a different action in each layout. Instead the PC's keys
 * and mouse buttons drive the game's keys directly (pc/main/bindings.cpp), and
 * the input manager adds them to the controller's (input.cpp, a PC patch), with
 * the same edge, dead zone and response as a controller gets. A controller
 * keeps working through the game's own layouts. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PC_INPUT_KEYS 189 /* the input manager's keys */

/* Actions the GameCube had no key for, done with the game's own keys
 * (PCPlayerActions in input.cpp): */
/* Bit 0 was the removed grenade key's (select a grenade, throw it, switch back): reserved. */
#define PC_ACTION_WEAPON(n) (1u << (n)) /* n 1-4: a weapon of a kind: main, pistol, heavy or special, grenade */
/* Bits 12 and 13 were the removed Lean keys layout's lean keys: reserved. */

/* The keyboard layout picked in the settings (Lean): what moving while
 * aiming does. CLASSIC: as on the GameCube, it peeks round a corner
 * (CPlayerObject::PeekLeftRight), the player held at the spot aiming began.
 * NO_LEAN: the player walks while aiming, forward, back and to the sides, as
 * when not aiming, and nothing peeks or ducks. Classic changes nothing in the
 * game. 1 was the removed Lean keys layout. */
#define PC_LAYOUT_CLASSIC 0
#define PC_LAYOUT_NO_LEAN 2
int pcKeyboardLayout(void);

/* The crouch setting: 0 toggle (the game's own: a press crouches or stands),
 * 1 hold (crouched while the keyboard's crouch key is held, CPlayerObject::
 * BeginUpdate). Toggle changes nothing in the game. */
int pcCrouchHold(void);
/* The Crosshair setting: 1 Always (the weapon's crosshair shown when not
 * aiming too, as the game shows it on Easy), 0 While aiming (original: the
 * game's own choice, CShellMenu::GetCrosshairStatus, which choosing Easy turns
 * on). Original changes nothing in the game. */
int pcCrosshairAlways(void);
/* The game's crosshair status, difficulty and difficulty lock, as the player's
 * crosshair is drawn: logged when they change. */
void pcNoteCrosshair(int status, int difficulty, int locked);
/* The keyboard's crouch key (the game's key 12) held at the last input update,
 * in play; 0 otherwise (menus, pause, the settings open). */
int PCCrouchHeld(void);

typedef struct PCInputKeys {
  u8 down[PC_INPUT_KEYS];   /* digital keys: 1 while held */
  u8 analog[PC_INPUT_KEYS]; /* analog keys: the device's analog byte, as a GameCube stick held there gives
                               it (128 is centred); 0 if the keyboard doesn't drive the key */
  u32 actions;              /* PC_ACTION_* held */
} PCInputKeys;

/* Which bindings apply. */
#define PC_INPUT_MENU 0  /* the front end */
#define PC_INPUT_PLAY 1  /* the player updated since the last input update, alive, no pause, death or intro screen */
#define PC_INPUT_PAUSE 2 /* in a level otherwise: the pause screen, death, an intro screen */

/* Called by CInputManager::Update for the first controller: what the keyboard
 * and mouse hold. False if they hold nothing. */
BOOL pcInputKeys(int context, PCInputKeys* out);

/* Called by Pause::PauseUpdate where START opens the pause screen: true once
 * after the game window lost focus, if pausing then is on (pc/main/focus_pause.cpp). */
BOOL pcTakeFocusPause(void);

#ifdef __cplusplus
}
#endif

#endif
