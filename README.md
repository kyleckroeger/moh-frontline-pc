# Medal of Honor: Frontline PC Port

A native Windows port of *Medal of Honor: Frontline* (GameCube, 2002), built from source using the [moh-frontline-decomp](https://github.com/kyleckroeger/moh-frontline-decomp) decompilation.

The goal is the best way to play the game: very high frame rates, fast loading, and the mouse, keyboard, and settings you would expect from a PC game.

> **Status: early development, not yet played.** The game builds as a native Windows program and boots from your own disc image. Scripted test runs start all 19 campaign levels on Windows and play about a minute of each without crashing, but no person has played the game yet. Sound plays but hasn't been checked by ear, and nothing has been compared with the original game.

## Player guide

### What it is

A native Windows version of the GameCube game, built from its decompiled source code. This repository contains no game data and never will: the port reads the game's files at runtime from a disc image of your own copy of the US GameCube release (`GMFE69`, revision 0). Other regions and revisions aren't supported.

There is no release to download yet: for now the game has to be built (see [Building](#building)). The steps below are as they will be for a release.

### What you need

- Windows 10 or 11, 64-bit.
- A processor with FMA3: Intel Haswell (2013), AMD Piledriver (2012) or later. The game checks this when it starts and says so if yours lacks it.
- A graphics card with Direct3D 12 or Vulkan.
- The Microsoft Visual C++ Redistributable (x64), 14.51 or later, which many PCs already have. If yours doesn't, the game says so when it starts and offers to install it from Microsoft (about 20 MB; Windows asks for your permission).
- A disc image of your own *Medal of Honor: Frontline* disc (USA): `.iso`, `.gcm`, `.rvz`, `.wia`, `.gcz` or `.ciso`, as Dolphin or a disc dumper writes it.

### Starting

1. Download `moh-frontline-VERSION-COMMIT-windows-x64.zip` from the Releases page and unzip it into a folder of its own, anywhere.
2. Run `moh_frontline.exe`. It isn't signed yet, so Windows may warn about it (SmartScreen: More info, Run anyway), and Smart App Control may block it.
3. The first time, choose your disc image in the file dialog. The game checks it once (a few seconds) and remembers it. A wrong game, region or revision, or a damaged image, gets a message that says what's wrong.

### Keys

| Action | Keys |
|---|---|
| Move | W A S D |
| Look | Mouse (the arrow keys turn too) |
| Fire / aim or scope | Left / right mouse button |
| Use (open, pick up) | E |
| Reload | R |
| Crouch | Ctrl or C (toggles; F1 can make it hold) |
| Jump | Space |
| Melee | Q |
| Grenade | F: switches to a grenade, throws when you let go, switches back |
| Weapons | 1 rifle or submachine gun, 2 pistol, 3 sniper rifle or heavy weapon, 4 grenades (again: the next of that kind), or the mouse wheel |
| Level the view / hint from HQ | V / Tab |
| Pause | Esc |
| Settings | F1 |
| Window or full screen | Alt+Enter |

In the menus: the arrow keys or W A S D move, Enter or Space accepts, Esc or Backspace goes back, and P is START. The mouse works too: point at an item, click to accept, right-click to go back, and turn the wheel to scroll ([Menus with the mouse](#menus-with-the-mouse)). The menus and hints show the keys you use. Every key can be changed in the settings (F1, Controls). Version 1 is for the keyboard and mouse: a controller works through the game's own layouts, but isn't supported yet (see [Known issues](KNOWN_ISSUES.md)). More in [Controls](#controls) below.

### Settings (F1)

**The first start** asks CHOOSE HOW TO PLAY before anything else: **MODERN** (the Modern picture preset, the HUD at the screen's edges, hold to crouch, no lean, the crosshair always) or **CLASSIC** (as on the GameCube: the GameCube preset, 4:3, the HUD as in 4:3, toggle crouch, lean, the crosshair as the game shows it), with the keys or the mouse (a click chooses only on a choice). It is drawn into the game's picture, as the game's own text is. Esc leaves it for the next start, keeping the defaults; without the legends' font from the disc it isn't asked. The choice is kept in `settings.ini` (`experience`) and is asked once; F1 changes each of its settings later. If the choice needs MSAA, filtering or smooth motion changed, the game starts again at once to apply them, before the intro movies (the window stays). Runs with `--press`, `--lockstep` or `--headless` aren't asked (`PC_FIRST_START=1` asks them) and keep the defaults: Modern's picture with toggle crouch and lean.

F1 opens the settings over the game, in any menu or while playing (a level pauses behind them). The menus say so as one of their own legends: **F1 SETTINGS** at the bottom right of the picture, the F1 key drawn as the legends' keys are, the word in their font and colour, on their bottom row (it shows only beside the game's own legends at the bottom, so not during the start-up movies and title, and it stays off screens that have something there, such as the Mission Log and the save screens' cards; it never shows in a level, where F1 still opens the settings). A click on it opens the settings too, as a click on the game's legends presses their buttons. The pause screen has them too: **SETTINGS**, between CONTINUE and QUIT in a thin white box (the box marks it as the port's, not the original game's), opens them with Enter or a click (moving onto or off it, and choosing it, play the pause screen's own move and choose sounds, as CONTINUE and QUIT do), and closing them goes back to the pause screen with SETTINGS still selected. Each change is saved and applied at once, except those marked *Restart to apply*.


- **Video**: pausing when the window loses focus, a preset (Modern or GameCube), resolution, full screen, VSync, frame limit, smooth motion, the frame rate counter, anti-aliasing, anisotropic filtering, graphics API, picture shape, the deflicker filter, sharpening, brightness, a look (Newsreel, 1940s print, War film, Vivid, TV) and HUD placement.
- **Sound**: the game's own sound effects and music volumes and sound mode (the same settings as its Options screen: a change in either shows in the other), and the master volume.
- **Controls**: mouse sensitivity, aim and scope sensitivity, inverted mouse, button prompts, lean or no lean, toggle or hold crouch, the crosshair Classic (by difficulty, as on the GameCube) or Always, and every key (two for each action).
- **Cheats**: the original's cheats as switches, with no codes to type (invincible, infinite ammunition, one-hit kills and the rest), **Give ammo** and **Full health** buttons, and a level select that starts any campaign level, listed by mission with the game's own names. The switches are off each time the game starts and stay as set from one level to the next.

**Quitting**: Esc on the main menu asks QUIT THE GAME? (YES or NO, with the keys or the mouse; Esc again is NO), and **Quit game** at the bottom right of the settings, beside Close, asks the same (in a level: progress since your last save is lost). YES quits as closing the window does: settings and keys are saved as they change, and a memory card save still being written is waited for.

### High refresh rates and smooth motion

The game runs 60 updates a second, as on the GameCube; the port draws as many frames as your display shows (Frame limit, *The display's refresh rate* by default). The frames between updates turn the view with the newest mouse input, so turning is immediate at any frame rate. **Smooth motion** (F1, Video; on by default, restart to apply) also draws soldiers, vehicles and props moving smoothly between updates instead of 60 times a second, showing them up to 16.7 ms late. For the most frames, turn VSync off and set the frame limit to Unlimited (the picture can tear). The details are in [Frame rate](#frame-rate).

### Widescreen

By default the picture fills the whole screen (**Picture shape: Widescreen**, F1, Video), and it is never stretched: the 3D view sees more at the sides, with everything there drawn in full, the HUD moves to the screen's edges (**HUD placement**), and menus and movies keep their shape. **Original (4:3)** keeps the game's shape, with black bars on a wider screen. The details are in [Resolution](#resolution).

### Saved games

Your saves are in `%APPDATA%\Medal of Honor Frontline\USA\Card A`, as Dolphin keeps a memory card. To move them to or from Dolphin, copy both `69-GMFE-MOHFLx000.gci` and `69-GMFE-MOHFLprefs.gci` between that folder and the `GC\USA\Card A` folder in Dolphin's user folder (with Dolphin's Slot A set to a GCI folder, the default in recent versions).

### Deathmatch maps alone

The game's eight deathmatch maps can be played alone: on the main menu choose Multiplayer, press P (START) to join as Player 1, choose PLAY on the dossier, set up the match and choose PLAY. The match fills the whole screen. The original has no computer players, so you have the map to yourself. It ends at its time limit, or with Esc, QUIT. Split screen isn't a feature of the port.

### Logs and crash dumps

They are in `%APPDATA%\Medal of Honor Frontline\logs` (paste that into Explorer's address bar):

- `moh_frontline.log`, the log of the last run; `moh_frontline.1.log` to `.4.log` are the runs before it.
- `crash-DATE-TIME.dmp`, written if the game crashes; the message it shows names it. The newest five are kept.

### Reporting a problem

[Open an issue](https://github.com/kyleckroeger/moh-frontline-pc/issues/new/choose) and say what you were doing when it happened. Attach `logs\moh_frontline.log` from the user folder; if the game crashed, it says so in a message box that names the crash dump (`crash-DATE-TIME.dmp`, in the same folder): attach that too, zipped, since GitHub doesn't take `.dmp` files. The log names the port's version and the commit it was built from, your Windows version, processor and graphics card, and the command line; the dump holds the game's state at the crash (thread stacks and the program's globals), not your files. If the game started again since, the log you want may be `moh_frontline.1.log`.

Check [Known issues](KNOWN_ISSUES.md) first: it lists what is known not to work yet.

## Playing in detail

The player guide above is the short version; these are the details. A release is a zip, `moh-frontline-VERSION-COMMIT-windows-x64.zip`, from the repository's Releases page (see Release package).

### Starting the game

Unzip the release into a folder of its own, anywhere, and run `moh_frontline.exe` (`PLAYING.txt` in the zip is a short version of this section). The first time, it asks for your disc image in a file dialog and remembers it in `settings.ini`. It then checks the image: the game ID and revision, and a hash of the game's files against a good dump's (a few seconds, once per image; the result is kept with the image's size and date). A wrong game, region or revision is named in a message, with what the port expects. A damaged or modified image gets a message with the expected and actual hashes, and you can choose another or play anyway. `moh_frontline.exe --verify-disc IMAGE` runs the same check and prints the result.

You can also give the image on the command line, which overrides the remembered one:

```powershell
.\moh_frontline.exe "C:\path\to\disc image.iso"
```

The `.exe` isn't signed yet, so Windows' Smart App Control may block it.

If the Microsoft Visual C++ Redistributable is missing or older than 14.51, the game says so when it starts and offers to install it. Install downloads Microsoft's installer from Microsoft's permanent link ([aka.ms/vc14/vc_redist.x64.exe](https://aka.ms/vc14/vc_redist.x64.exe), about 20 MB) with its progress shown, checks that it carries a valid Authenticode signature by Microsoft, and runs it (`/install /passive /norestart`) after Windows' permission prompt; once it has finished, the game checks again and starts. Nothing is installed without your click. If the download, the signature or the installation fails, the message says why and offers the same download in your browser: run `VC_redist.x64.exe`, then start the game again. Test runs and runs with output redirected (`--headless`, `--lockstep`, `--press`, `--input-script`, `--window-test`, `--help`, `--version`, `--verify-disc`, a pipe or a file) print that one line instead and exit with code 3.


The game is a Windows program, not a console one, so no console window opens with it; what it reports goes to the log (see Where files are kept). Started from a terminal, it writes there too, and with its output redirected (`> out.txt`, a pipe), there. A terminal doesn't wait for a Windows program, so the prompt comes back at once and the output appears after it; in PowerShell, `| Out-Host` waits for it and sets `$LASTEXITCODE`:

```powershell
.\moh_frontline.exe --verify-disc "C:\path\to\disc image.iso" | Out-Host
```

A mistake on the command line (an unknown option, say) with nowhere to print it, as from a shortcut, is shown in a message. `--version` prints the version and the commit the `.exe` was built from, which the log's first line names too.

### Keyboard and mouse

See [Controls](#controls) below for the default keys. **F1** opens the settings, where the keys can be changed too. Alt+Enter switches between a window and full screen.

The menus and hints show the keys you use, drawn as the game's own typewriter keys: at start-up the port cuts a key from the name-entry screen's keyboard on your disc (`Save_master.gsh` and the lit `I_HL.gsh` in `data/shell/shell.viv`, read through the game's disc access, about 15 ms), so it ships no art; the mouse buttons are drawn to match (a black mouse with the keys' metal rim, the button meant filled in the keys' label colour). If the pictures can't be read, the log says why and the port's own keycaps show instead. while you play with the keyboard and mouse, the game's GameCube buttons are drawn as the keys they're bound to (Enter in place of A, Esc in place of B, the arrow keys in place of the control pad, and "Press E to Open Door" in place of "Press ACTION to Open Door"), and they follow your key changes. This includes the buttons painted into the mission journal's pages ("A Next Page", "B Exit Journal"). Once you use a controller, the GameCube buttons come back. On the game's controller layout screen (Options, Controller), each layout's picture of the GameCube controller gives way to a card in the same style for your keyboard layout ([Lean](#lean)): its name, how it leans, and your keys for the jobs the layout names, under the game layout's title. Cycling the screen's layouts doesn't change the keyboard layout (the screen's script picks among the game's own five); the card says where to change it; the controller comes back once you use a controller. The controller panel itself and the custom layouts show a controller, with a note that the keys are in the settings. Starting a new game with the keyboard and mouse goes straight past the game's "Choose Controller Configuration": the port picks the layout the screen highlights, MOH Sharpshooter, through the screen itself (it presses Enter twice for you), so the game sets and saves it as if you had; the layout doesn't change what the keys do. You never see the screen: from the moment it loads until the next screen is current, the port keeps the picture before it (the difficulty pick) on screen instead of presenting new frames, and the game goes on to its loading screen as usual (`--screen-skip` does the same in test runs). With a controller, the screen asks as before.

### Menus with the mouse

The game's menus work with the mouse alone, through the same presses the keys give, so they behave exactly as with the keyboard:

- Each item has one hover area: a text's box with a few pixels round it, a desk object's own shape, a knob's picture, a typewriter key's rim. Moving the pointer into an item's area selects it at once, with one press's sound (see below). The item stays selected when the pointer drifts off it into empty space; only entering another item's area selects that one. Moving inside an area, or not moving the mouse, never moves the highlight.
- A left click on an item goes to it and accepts it (Enter). A click in empty space does nothing; on a screen with nothing to point at (the title, briefings, results, and screens the port doesn't describe), a click anywhere accepts.
- A click on a legend at the bottom or top of a screen ("Enter SELECT", "Esc GO BACK") presses that key.
- The right button, or the mouse's back button (Mouse4), goes back (Esc).
- The wheel moves up and down a list; in a row of choices (the pause screen's CONTINUE and QUIT), on a setting with a value beside it, and on the main menu's desk, it moves left and right.

The cursor shows in the menus and on the pause screen, and is captured while you play. Which things are items, and which one is selected, come from a table of the game's screens, never from how they look: `tools/menu_screens.py` describes each screen from its UI Studio script (read with the decomp's `uis_disasm.py`) and generates `pc/main/menu_screens.inc`. For each screen it gives its lists: the script variable that holds the selection (a control and an offset, such as the desks' `+0x74`), the events that move it (up and down, or left and right), when the list is shown (a variable's value, or a control enabled), and its items, each a value and the control (or the line of a message box's text) whose drawn rectangle is its hover area. A screen with two panels says which variable has the pad and the press that moves it there: on the Mission Log, the mission's page on the left (its levels once it's open) and the note's SAVE GAME, LOAD GAME and NEW GAME on the right. A scrolling list gives its row too: the memory card's files keep the cursor on the fourth of their seven rows while the list scrolls, and draw the files round nine controls, so a row's area is the list's texts counted from the top, and a row is selected when the list's row variable is on it. Pointing at an item makes it selected in one update, the game's own way: the list's press is sent through the studio's event pass again and again within that update until the variable holds the item's value (after the press that moves the pad to its panel, for a two-panel screen), so nothing is drawn in between and of the presses' sounds only the last press's plays. The memory card's files take one press an update: after each, the list reads that file (about 12 updates, the list hidden), so pointing at a row further away moves a row at a time, with each move's sound, until the row under the pointer is selected; where the list scrolls, it scrolls until the pointer's row is the selected one (pointing at the last row reaches the last file). A click meanwhile accepts once it gets there. A press that can't get there (the desk's Next Mission without a game in progress: the presses go round to where they started) leaves the selection where it was, silently, and the item alone until the screen changes; a list that takes no presses for two seconds is left alone the same way. The described screens: the main menu's desk, the Mission Log (both panels, NEW GAME's YES and NO, a mission's levels), the Options desk, difficulty, audio, the password and codename typewriters (each key's area is the circle of its rim, measured once from `Save_master.gsh` and `Password_master.gsh`), Personal Records, the pause screen (CONTINUE, the port's SETTINGS, QUIT, and Abort Mission's YES and NO), the after-mission menu and its "Continue without saving?", and the memory card screens for saving and loading (the card, the files, overwrite, exit without saving). On any other screen (subtitles, the records and medals pages, the title, briefings, results), pointing does nothing: a click accepts, the right button goes back and the wheel moves up and down. The desks' objects are pictures, so their areas are each object's own shape from its highlight picture, a few pixels round it: the picture's pixels that show where it has clear ones (the folder), otherwise the pixels it lights up compared with the desk beneath. Where shapes overlap, the object the pointer is already in keeps it, otherwise the smaller. A picture drawn over the desk that is bigger than a legend's button (a stray prompt) is not taken for a legend and takes no clicks. Keys work as before alongside the mouse: the selection only follows the pointer when the mouse moves.

`python3 tools/menu_mouse_check.py` checks all of this headless (no window: safe while you play): in lockstep runs it goes through every described screen with the keys and, on each, points at every item in turn, then at empty space, then back, and checks after each move, from the screens' script variables, that the selected item is the one pointed at and that empty space changed nothing; it clicks an item on the way to each screen. Each walk also goes from the first item straight to the last. The after-mission routes save over the last file on cards with 6, 7 and 14 saves (the list just full, scrolling, and going round its controls), and one starts with the pointer resting on the last row as the list opens; another loads from a card with 14 saves. It prints a table of the screens and exits non-zero on any mismatch or a screen not reached. It needs the disc (`--disc` or `MOH_FRONTLINE_DISC`); its user folders are under `build/menu-check` (`--work` elsewhere; on WSL, a Windows drive). After a change to a screen's description, run `python3 tools/menu_screens.py` to generate the table again (`--check` says whether it is current; the unit tests check it too, and `--scripts DIR` checks the descriptions against the screens' `.scr` files).

### Controls

Keys and mouse buttons drive the game's own actions (reload, jump, next weapon...), not GameCube buttons, so they mean the same whichever controller layout is picked in the game's options. A controller works alongside them, through that layout. Each key gives the game what the controller input mapped to that action would: the same dead zone and response for movement, and one press for actions that happen once per press.

| Action | Keys | |
|---|---|---|
| Move | W A S D | full stick; diagonals as the stick's |
| Look | Mouse, arrow keys | arrows turn as the C stick does |
| Fire | Left mouse button | also throws a grenade in hand |
| Aim / scope | Right mouse button | while held |
| Use (open, pick up, activate) | E | the game's ACTION |
| Reload | R | |
| Melee | Q | hits with the weapon in hand; not with grenades |
| Crouch | Ctrl, C | toggles, as on the GameCube, or crouches while held (the Crouch setting) |
| Jump | Space | |
| Grenade | F | see below |
| Next / previous weapon | Mouse wheel down / up | |
| Main weapon | 1 | the rifle, submachine gun or machine gun (Garand, Thompson, BAR, STG44...) |
| Pistol | 2 | |
| Heavy / special | 3 | the sniper rifle, shotgun, bazooka, Panzerfaust or Panzerschreck |
| Grenades | 4 | a grenade in hand, to throw with fire |
| Zoom the sniper scope | Mouse wheel up / down | while looking through it |
| Level the view | V | the game's CENTER VIEW |
| Call HQ for a hint | Tab | |
| Pause | Escape | Escape again resumes |

In the menus and on the pause screen the keys stand for the controller's buttons the screens name:

| Button | Keys |
|---|---|
| Control pad | Arrow keys, W A S D |
| A (accept) | Enter, Space |
| B (back) | Escape, Backspace |
| START | P |
| X, Y, Z, L, R | X, Y, Z, Q, E |

On the name screens (CHOOSE CODENAME before saving, and the password screen in Options), type the name: each letter key (the letter printed on it, as your keyboard's layout gives it: T types T on AZERTY and QWERTZ too) moves the screen's highlight to that letter's key and presses it, as the arrow keys and Enter would (the screen's own script takes the letter, so its ten-letter limit and its 26 letters hold), Backspace deletes, and Enter after typing goes to SEND. There the letter keys, Backspace and Enter only type; the arrow keys, Space, Esc and the legends work as on any menu, and Enter before typing (or after moving the highlight yourself) presses the highlighted key. With the mouse, pointing at a key moves the highlight to it and a click types it (the delete key deletes, SEND sends); the keys are painted in the screens' backdrop, so their places were measured once from `Save_master.gsh` and `Password_master.gsh` (the same keyboard), and each key's area is the circle of its rim and a few pixels round it. A click beside the keys does nothing.

A key held when play pauses or resumes does nothing until it is let go, so the Escape that pauses doesn't also resume.

The GameCube game has no grenade button and no weapon number keys: a grenade is a weapon you switch to. **F** does what a player would: it presses next or previous weapon until a grenade is up, holds fire until the pin is pulled, throws when F is let go (hold F to wait before throwing), then switches back to the weapon you had. The number keys switch the same way, each to a kind of weapon (the game's weapon types: its pistols, its rifles and automatic weapons, its scoped rifles and launchers, its grenades): from another kind to the one of that kind you last held, and pressed again to the next of that kind you carry. Mounted guns, the knife and the wrench are only on the mouse wheel. Each switch is the game's own: the key presses next or previous weapon once, and the switch the player's script then makes goes straight to the weapon wanted (as its own `PlayerForceToWeapon` does), with its put-away and draw animations, so it takes as long as one switch by hand. They do nothing while you can't switch weapons (on a ladder, on a mounted gun, aiming or zoomed, with the weapon put away) or have no grenades.

#### Changing the keys

The settings (F1, Controls) change them: click a key, then press the new one. They are kept in `bindings.ini` in the user folder (`--user`, or Aurora's default folder), written with the defaults on the first run:

```ini
[play]
reload = R
crouch = Ctrl, C
grenade = F, Mouse4

[menu]
accept = Enter, Space
```

Each line is an action and its keys, up to two, separated by commas; an empty right side leaves the action without a key. Keys use SDL's names (`A`, `1`, `Space`, `Escape`, `Tab`, `Up`, `F1`, `Keypad 1`, see [SDL_Scancode](https://wiki.libsdl.org/SDL3/SDL_Scancode)). `Ctrl`, `Shift` and `Alt` are either key of the pair, and `Enter` either Enter key (the main one or the keypad's): the left and right keys are one key, shown once, and `Left Ctrl` or `Right Ctrl` in the file means `Ctrl`. An older file with three keys for an action keeps the first two (the log says which was left out). Mouse buttons are `Mouse1` (left) to `Mouse5`, `Wheel Up` and `Wheel Down`. Actions the file leaves out keep their defaults, so new actions get keys after an update. Lines the port can't read are reported when it starts and ignored. Delete the file to get the defaults back. F1 opens the settings and can't be bound.

#### Lean

The GameCube game holds the player still while aiming: strafing leans round corners (the player stays where aiming began and the strafe peeks left or right, springing back when let go), and forward and back rise from a crouch or duck. The Lean setting (F1, Controls, beside Crouch, or `keyboard_layout` in `settings.ini`) picks what the keyboard does there:

| Lean | Moving while aiming |
|---|---|
| Lean (classic) (`classic`, the default) | strafing leans and forward and back rise or duck, as on the GameCube |
| No lean (`nolean`) | walks forward, back and to the sides at the game's walking speeds (a quarter of them crouched), as when not aiming; nothing leans, rises or ducks |

Classic changes nothing in the game. No lean changes only the player's movement while aiming on foot (the game has no speed of its own for moving while aiming, so it is the walking one). The keys are the same in both. The game's own controller layout (Options, Controller) is a separate setting and stays as it is. An earlier version had a third layout, Lean keys (`lean`: Q and E leaned, use on F, melee on V, the grenade on G); a `settings.ini` with it starts as Classic, and the keys it moved that are still where it put them go back to the defaults (keys you chose yourself stay).

#### Crosshair

The GameCube game shows the weapon's crosshair while aiming. Choosing **Easy** for a new game also shows it when not aiming, and the game's own Options, Controller, can turn that on or off (the choice made first sticks: once a mission has started, a different difficulty doesn't change it, and saves keep it). It is hidden while reloading. The Crosshair setting (F1, Controls, or `crosshair` in `settings.ini`) keeps that (**Classic**, `original`, the default, which changes nothing in the game) or shows it `always`, when not aiming too, on any difficulty, still hidden while reloading; game memory isn't changed. A level started with `--level` or the cheats' level select is on Easy, the game's default difficulty, with what choosing Easy does (its crosshair), as the menus always ask for a difficulty before a mission's first level; a level select after playing keeps the difficulty and crosshair played with. A save made before this change, from a level started those ways, keeps the crosshair off: Always, or the game's Options, Controller, shows it.

#### Crouch

The GameCube game's crouch toggles: a press crouches, the next stands. The Crouch setting (F1, Controls, or `crouch_mode` in `settings.ini`) keeps that (`toggle`, the default, which changes nothing in the game) or makes it `hold`: crouched while the crouch key is held, standing when it's let go. Hold goes through the game's own crouch: whenever the key and the player differ, the player's update gets the press it would toggle with, under the game's rules (only on the ground and while the player can move; under a low ceiling the player stays crouched and stands as soon as there's room). Menus, the pause screen, the settings and the window losing focus count as the key let go. Hold is for the keyboard; a level that starts the player crouched stands the player up unless the key is held.

Not yet: the arrow keys looking up and down while aiming with the game's controller layout 2, which pitches the aimed view with the left stick's Y (the mouse works there).

### Settings

**F1** opens the settings over the game, in any menu or while playing (in a level the game's pause screen opens behind them). They work with the mouse and the keyboard; F1, Esc or Close puts them away. Each change is saved at once and applies at once, except where it says *Restart to apply*. While they are open the game gets no key or mouse input. F1 is kept for them: it can't be bound to an action.

- **Video**: pausing when the window loses focus (see Pausing when you switch away), the preset (see Presets and looks), resolution (Native, the window's or screen's own, is recommended; the sizes listed have the picture's shape: the screen's with Widescreen, 4:3 with Original), full screen, VSync, frame limit, smooth motion, motion blur, the frame rate counter, anti-aliasing, anisotropic filtering and the graphics API (the last four at the next start), the picture's shape and HUD placement (see Resolution), and the deflicker filter, sharpening, brightness, the look and its strength (see Presets and looks).
- **Sound**: the game's own settings, the same ones as its Options screen (sound effects volume, music volume, and stereo, surround or mono): the overlay reads and changes the game's values as that screen does, so a change in either shows in the other, and the game saves them with its options on its memory card. Then the master volume, the port's own, which turns down all of the sound after the game's mix.
- **Controls**: mouse sensitivity, aim and scope sensitivity (how far the mouse turns while aiming and through a sniper scope: 1x turns as far as not aiming), inverted mouse, which button prompts the menus show, Lean (see Lean), the Crouch setting (toggle or hold, see Crouch), the Crosshair setting (see Crosshair), and every key, two for each action: click a key and press the new key or mouse button (or turn the wheel); Esc cancels, right-click removes a key, and each action and the whole list can go back to the defaults. Inverted mouse is the port's, for the mouse alone; the game's own Invert look (its Options) turns the controller's look and the mouse over too, from the next level it loads, so with both on they cancel out.
- **Cheats**: switches for the game's own cheat flags (`g_cheats`): invincible, infinite ammunition (in the game's code, though nothing in the original turns it on), sniper zoom on every weapon, slow motion on jump, bullet shield, random objects (at a level's load), bouncy grenades, no muzzle flash, big damage, head shots only, one-hit deaths and invisible soldiers. A switch takes effect at the next game update and is set again after each, so a level's start (which sets the flags from the gallery's secrets) doesn't undo it; turning one off gives the game its own value back. **Give ammo** fills every weapon the player carries (its reserve to the most it holds, and its clip) and **Full health** fills the health bar, in a level. The **level select** starts a campaign level as `--level` does (later stages of a mission with full health and 20 rounds for each weapon): the game starts again, as at a reset, and the game in progress is left. It lists the levels under their missions in the order they're played ("Mission 1: D-Day", "1. Your Finest Hour"), named as the game's mission log names them: the port reads them at start-up from that screen's text (`missionlog.scr` in `data/shell/shell.viv`) and shows the level codes (`6_1`) if it can't. **Start** takes a second click, and forgets the first when the overlay closes, another tab is opened or 5 seconds pass. It waits while the game is saving to the memory card: Aurora's card calls finish at once, but a save is several of them, so the port's wrappers of the calls that change the card (`pcCARDBusy`, pc/card.h) count the card busy for 2 seconds after each, and Start stays greyed with a note until then. The cheats aren't saved in `settings.ini`: they are off when the game starts, and carried over the restarts at each level's end. With all of them off the game runs exactly as without them.

They are kept in `settings.ini` in the user folder, one `key = value` per line, which can be edited by hand too:

| Key | Values | |
|---|---|---|
| `disc` | a path | the disc image, set when you choose one |
| `resolution` | `original`, `896`, `1344`, `1792` (2x to 4x the original), `720`, `1080`, `1440`, `2160`, a height, or `window` | how sharp the picture is drawn (see Resolution below) |
| `fullscreen` | `on`, `off` | kept from the last run: Alt+Enter changes it (on the first time) |
| `vsync` | `on`, `off` | wait for the display (on by default) |
| `fps` | `display`, a number from 30 to 1000, or `max` | the frame limit (the display's refresh rate by default) |
| `smooth_motion` | `on`, `off` | `--smooth-motion`, `--no-smooth-motion` (on by default) |
| `motion_blur` | `off`, `low`, `high` | the view blurred as it turns or moves (off by default; see Presets and looks) |
| `fps_counter` | `on`, `off` | the frame rate in the top right corner (on by default; the GameCube preset turns it off) |
| `msaa` | `1`, `4` | anti-aliasing samples (4 by default) |
| `aniso` | `1`, `2`, `4`, `8`, `16` | anisotropic filtering (16 by default) |
| `backend` | `auto`, `d3d12`, `vulkan` | the graphics API |
| `deflicker` | `on`, `off` | the GameCube's deflicker filter (off by default; see Presets and looks) |
| `sharpen` | 0 to 1 | contrast-adaptive sharpening (0, off, by default) |
| `brightness` | 0.5 to 2 | a gamma: above 1 lifts the dark and middle tones (1 by default: the game's own) |
| `look` | `off`, `newsreel`, `sepia`, `warfilm`, `vivid`, `tv` | a look over the whole picture (off by default) |
| `look_strength` | 0 to 100 | how strongly the look shows, in percent (100 by default) |
| `master_volume` | 0 to 100 | all of the sound, after the game's mix (25 by default) |
| `audio_output` | `shared`, `exclusive`, `sdl` | `--audio-output` (see Sound below; `shared` by default) |
| `mouse_sensitivity` | 0.1 to 20 | 0.022 degrees a count for each unit (1.5 by default) |
| `aim_sensitivity` | 0.05 to 2 | how far the mouse turns while aiming, times its turn when not aiming (0.75 by default) |
| `scope_sensitivity` | 0.05 to 2 | the same through a sniper scope, at any zoom (0.75 by default) |
| `invert_mouse` | `on`, `off` | the mouse alone; the game's own Invert look flips it too |
| `keyboard_layout` | `classic`, `nolean` | Lean: while aiming, strafing leans, as on the GameCube (the default), or the player walks (`nolean`) |
| `crouch_mode` | `toggle`, `hold` | the crouch key toggles, as on the GameCube (the default), or crouches while held |
| `button_prompts` | `auto`, `keyboard`, `gamecube` | the buttons the menus and hints show: `auto` follows the device in use |
| `pause_on_focus_loss` | `on`, `off` | open the pause screen when the window loses focus (on by default) |
| `window_x`, `window_y`, `window_width`, `window_height` | pixels | the window's place and size, kept from the last run. A window that was on a monitor that isn't there any more opens on the main one |

A value the port can't use is reported when it starts and the default is used. Command-line options (`--help` lists them) override the file for that run. The port writes `disc_check` and `disc_accepted` itself: they remember the disc check.

Full screen is borderless, on the monitor the window is on. The window is DPI-aware per monitor, so Windows doesn't scale it up and blur it on high-DPI screens.

### Multiplayer maps alone

The game's eight deathmatch maps can be played alone. Choose Multiplayer on the main menu, press START (P) in Player 1's window to join, choose PLAY on the dossier, set up the match (map, weapon set, time and kill limits) and choose PLAY. The original needs two to four players on one screen and waits for a second; the port lets one player start, and draws the match on the whole screen like the campaign, with the HUD at the screen's edges and the wide pass. The match is the game's own: the original has no computer players, so a lone player has the map to himself and scores only by losing points to his own grenades and rockets. It ends at its time limit (TIME), or with QUIT on the pause screen, which goes to the battle report and from there to the match settings or the main menu. With two or more controllers, split screen is the original's and unchanged, but it isn't a port feature and isn't tested.

### Where files are kept

Everything is in the user folder, `%APPDATA%\Medal of Honor Frontline` (or the folder given with `--user DIR`):

| File | |
|---|---|
| `USA\Card A` | the memory card: your saved games |
| `USA\Card A\_deleted` | saves the game deleted or saved over, kept in case one is wanted back |
| `settings.ini` | settings (above) |
| `bindings.ini` | keys and mouse buttons |
| `logs\moh_frontline.log` | the log of the last run; `moh_frontline.1.log` to `.4.log` are the runs before it |
| `logs\crash-DATE-TIME.dmp` | a crash dump, written when the game crashes; the newest five are kept |

The memory card is a folder of GCI files, as Dolphin keeps one (`69-GMFE-MOHFLx000.gci` is a saved game, `69-GMFE-MOHFLprefs.gci` says which one to load at start), and the saves are written as the original writes them, in the GameCube's byte order: the save of a scripted run is byte for byte the original's in Dolphin, but for the file's date and a few header bytes. To move saves between the port and Dolphin, copy both files to or from Dolphin's `GC\USA\Card A` folder in its user folder (with Slot A set to a GCI folder, the default in recent versions). The port still reads the saves it wrote before, in its own byte order, and writes them the GameCube's way the next time the game saves.

---

# For developers

Everything below is about the project's plans, how the port works, and how it is built and tested. Players need none of it to play.

## Planned features

- Done: mouse and keyboard controls with raw input and no acceleration
- Done: a mouse sensitivity that behaves the same at any frame rate, set in the settings (F1)
- Done: fully remappable keybinds, with mouse buttons and wheel support, in the settings (F1) or `bindings.ini`
- Done: button prompts that show your keys while you play with the keyboard and mouse
- Done: a dedicated grenade button and direct weapon-slot keys
- Widescreen and ultrawide with the HUD at the screen's edges (Picture shape: Widescreen, in the settings): the default
- Not yet: FOV control
- After version 1: full controller support, including rebinding and dead zones. Version 1 is for keyboard and mouse; a controller already works with the game's own button layouts, but nothing about it is tested or adjustable
- Done: standard video and audio settings in a settings overlay (F1): resolution, full screen, VSync, frame limit, anti-aliasing, anisotropic filtering, the graphics API, master volume, and the game's own sound settings, kept in step with its Options screen. It is separate from the game's menus for now

A very long-term dream, if it turns out to be possible at all, is online co-op so up to four friends can play the campaign together. It is not planned work.

## Performance targets

These are goals, not measurements. Nothing has been benchmarked against them yet: so far CPU use and frame pacing have only been measured on one desktop. There is no 15 W laptop to test on, so the laptop target will be checked on a desktop held to a laptop's limits.

| Measure | Target |
|---|---|
| Minimum | 140+ fps 1% lows at 1080p on a 15 W laptop (i7-1355U class) |
| Expected | 500+ fps average on a mid-range desktop at 1440p |
| Stutter | No shader-compilation hitches |
| Loading | Levels in under 2 seconds from an SSD |

## How it will work

- **Native source port.** The decompiled game code is compiled directly for 64-bit Windows, rather than emulated or machine-translated.
- **Graphics through [Aurora](https://github.com/encounter/aurora).** Aurora reimplements the GameCube's GX graphics API on modern graphics backends.
- **Kept in sync with the decomp.** The decompilation's code is complete, but names and types still improve, and those changes keep flowing into the port. The original matching build must stay byte-identical.
- **Tested against the original.** The port's behavior will be compared with the original game running in Dolphin, using recorded inputs and replays.

The approach is expected to change as testing produces real data.

### Frame rate

The game's logic stays exactly as on the GameCube: 59.94 updates a second, each one a whole step. Running it faster or in fractional steps would change how the game plays: timers, animation blending, AI and weapon timing all assume whole steps.

Above 60 frames a second, the frames between updates are the last frame drawn again, with the view turned by the stick and mouse input that has arrived since. The next update turns by exactly that amount, so turning reaches the screen within a millisecond or two of the stick moving, and the game itself is unaffected. Everything else in those frames is as the last update left it, so objects still move 60 times a second unless `--smooth-motion` blends them.

`--smooth-motion` (on by default; `--no-smooth-motion` turns it off) draws soldiers, vehicles, props and the weapon in hand partway between the last two updates: each frame shows them partway from where the update before the last put them to where the last update did, so they move smoothly instead of stepping 60 times a second, but show up to one update (16.7 ms) late. Only drawing is blended, never the game. On foot the camera's position isn't blended but predicted exactly: the game sets the camera from the player before it moves him, so when a frame is drawn the next update's camera position is already known (the player's camera as this update left him). Frames between updates move the camera evenly towards it, so walking glides with no delay added, and it never overshoots when the player stops or turns. Each prediction is first tested against the level with the game's own line-of-sight test (the world and static objects, read only), and cut short of any wall; in the 19 levels' golden scripts no frame was ever shown past a wall. Turning is never blended and stays immediate. Particles (smoke, dust, sparks, splashes, explosions, muzzle flashes) are drawn where they were partway through the update, from where the game would have put them an update earlier; particles that appeared in the last update show up where they are. Tracers are blended from the matching tracer of the update before, if it points the same way and lies on its line; new ones show up where they are. Faces (the soldiers' animated mouths and eyes) are blended vertex by vertex if no vertex moved more than half a unit. Lights still change 60 times a second. `--hold-vertices` leaves particles, tracers and faces unblended, to compare. An object isn't blended if any part of it moved more than 2 units or turned more than 45 degrees in one update, or appeared; nothing is blended across respawns, being placed at a start, mounting a gun, restarts, a change of camera, camera jumps of more than a few steps, or in the frame after those.

While the game has the player riding something (attached to a moving object such as the landing craft, or on a mounted gun that moves with a vehicle), the camera's position is blended too, like the objects. Otherwise what carries the camera would be drawn behind the held camera and jump back at each update. Blended together, the craft and the soldiers in it stay still in the view. The camera starts and stops blending with a game update, so the picture never steps backward. Measured in the landing craft at about 380 frames a second, things riding with the camera move on screen by a median of about 0.1–0.4 milliradians when an update arrives, against about 0.7–1.8 with the camera held. The cost is that the camera position on screen is about half an update older while riding: about 18–22 ms old on average, against 11–17 ms held.

Blending costs about 0.7 ms of the render thread per game update and about 0.13 ms per redrawn frame in the landing craft, which has about 1,000 blended draws. The blended matrices go to the GPU in one upload a frame, and a compute pass copies them into place, so smooth motion redraws about 85% as many frames a second as `--extrapolate-motion`.

- `--fps N` presents at most N frames a second. The default is the display's refresh rate. `--fps 60` shows only the game's own frames. Without tearing, no more frames can be shown than the display refreshes, so `--fps max` goes past the refresh rate only with `--no-vsync`, which shows each frame as soon as it's drawn and lets the picture tear.
- `--latency` prints how old the turning input is when frames are presented, how soon mouse motion reaches the screen, and the snap check: how far each new game frame's view is from the turned frame shown before it. Near zero means turning doesn't jump when an update arrives. It also prints how old the camera position on screen is, averaged over time, with `--smooth-motion` or without.
- `--extrapolate-motion` shows the camera ahead of the last update, as if it kept moving the same way. That has no delay, but overshoots and jumps back whenever the camera stops or changes direction.
- `--blend-camera`, for comparison, blends the camera's position on foot too, as while riding: walking then glides, but the camera position on screen is about half an update older (see the riding numbers above).
- `--no-smooth-motion` turns smoothing off whatever settings.ini says.
- `--hold-camera-on-foot`, for comparison, holds the camera's position on foot where the last update put it, as before the prediction: objects glide, but walking steps 60 times a second.
- `--hold-camera`, for comparison, holds the camera's position even while riding.
- `--camera-log FILE`, with `--smooth-motion`, writes a line per game frame: the camera's position, its move, the predicted move, whether it was a cut or riding, and the wall tests' results; and `FILE.present.csv`, a line per presented frame with where the camera was shown. At exit it prints how many frames were predicted, cut short by a wall, checked, and shown past a wall (always 0). With `--latency`, the `camera path` line gives the largest move of the shown camera from one presented frame to the next and the furthest it was shown off the camera's real path.
- `python3 tools/camera_check.py sim DIR...` replays camera logs (from `golden.py check --extra "--smooth-motion --camera-log camera.csv"`) at 144, 240 and 500 frames a second for the held, blended, extrapolated and predicted camera, and reports how evenly it moves (judder: 1 even, 4 at 240 frames a second for all at once), its largest step, how far off its path it is shown, around stops, starts, turns, jumps, landings, crouching and cuts, and the prediction's error against the next update. `camera_check.py run` plays levels in real time, predicted against held, with `--latency` and `--perf-log`; `camera_check.py frames` checks the pictures of `--blend-test` redraws on each level in lockstep (alpha 1 byte-identical to the game's frame, how unlike both neighbouring frames the redraws between are, the matrices' checks and how far vertex-blended elements move).
- With `--smooth-motion`, `--latency` also prints the riding check: how many game frames carried the camera, and how far things riding with it moved on screen when a new game frame was shown and between redraws.

### Mouse look

The mouse turns the view on foot and while aiming, as the C stick does. The game reads it once per update and adds all the motion since the last update straight to the player's yaw and pitch, with no acceleration or smoothing, and on top of the stick. Frames drawn between updates show the motion the moment it arrives, so mouse turning reaches the screen within a millisecond or two, and the next update turns by exactly what is already on screen. A new game frame is presented turned by any motion that arrived after its update read the mouse, so it doesn't jump back either. The motion is raw, read in SDL's relative mouse mode, so Windows' pointer speed and acceleration don't apply. While aiming, the game slows the stick's turning (a scope by how far it's zoomed, the sights by the weapon's own scale); the mouse has its own settings instead, **Aim sensitivity** and **Scope sensitivity** (`aim_sensitivity`, `scope_sensitivity`), multiples of its turn when not aiming, so they keep in step with mouse sensitivity. At 1x, the default, the mouse turns as far for a count while aiming as when not. The stick keeps the game's slow-down. The game's own scaling for the mouse too (`pcAimMouseScale`, `setOriginalAimScaling` in `pc/main/mouse.cpp`) is there for a Classic option, not yet a setting.

The cursor is captured while the game window has focus and you're playing. It's freed when the window loses focus (Alt+Tab), and half a second after the player stops updating, as in the front-end menus. Mouse motion made while the player isn't updating is dropped.

- `--mouse-sensitivity N` sets how far the mouse turns: 0.022 degrees per count for each unit, the scale Quake and Source games use, so the sensitivity you use there turns the same here. The default is 2.5, about 0.055 degrees per count.
- `--invert-mouse` makes moving the mouse forward look down. The game's own Invert look setting inverts the mouse too (from the next level it loads), so with both on they cancel out.

## Repository layout

| Path | Contents |
|---|---|
| `extern/decomp` | The decompilation, pinned as a submodule |
| `extern/aurora` | Aurora, pinned as a submodule |
| `pc/main` | The executable: window, disc (finding, choosing and checking it), sound output, keyboard and mouse, `settings.ini`, the log file, crash reports and dumps, and options for scripted test runs |
| `pc/sdk` | GameCube SDK code Aurora doesn't provide: OS threads, mutexes, message queues and alarms, video timing, disc reads, controller sampling, and the audio mixer (AX). For memory cards it only passes the disc's game and maker codes to Aurora, which does the rest. Also the GameCube C library's maths (`sin`, `pow`, `sqrt` and the rest), so game code gets the original's results to the last bit |
| `pc/patches` | Changes to game source that only the PC needs, one patch per file. A static a patch adds is `PC_HOST_STATIC` (see Golden fingerprints) |
| `pc/licenses` | License texts for third-party code whose sources don't carry one in the form the release needs; the build copies them, and the others, into the release folder |
| `pc/aurora/aurora.patch` | The port's changes to Aurora, such as redrawing a frame from a turned view. CMake applies it to `extern/aurora`; after editing there, save it with `git -C extern/aurora diff > pc/aurora/aurora.patch` |
| `cmake` | The Windows toolchain file, and headers that let Aurora build with MinGW |
| `tools/game_src.py` | Generates the copy of the game source that the port compiles: `long` spelled `int` to match Aurora's SDK types, and the port's patches applied |
| `tools/gen_sources.py` | Builds the list of game source files to compile from the decomp's port manifest |
| `tools/sync_decomp.py` | Updates `extern/decomp`, lists what changed and runs the checks. It never commits or pushes |
| `tools/compile_check.py` | Checks that every game file compiles, in seconds |
| `tools/layout_check.py` | Checks that structs read straight from game files keep the GameCube's layout on 64-bit Windows |
| `tools/proto_check.py` | Finds calls whose declaration doesn't match the function in a way that breaks on 64-bit |
| `tools/sdk_surface.py` | Lists every GameCube SDK function and global the game uses, and what provides each one on PC |
| `tools/level_smoke.py` | Plays every campaign level for a few thousand frames in lockstep with a simple input script and reports, per level, whether it started, crashes, hangs, warnings, CPU time per frame and memory, with frame dumps as PNG |
| `tools/menu_screens.py` | Describes the menu screens the mouse knows (each list's selection variable, events and items, from the screens' scripts) and generates `pc/main/menu_screens.inc` |
| `tools/menu_mouse_check.py` | Walks every described menu screen headless with the mouse and checks from game memory that pointing selects the item pointed at and empty space changes nothing |
| `tools/monkey.py` | Chaos and soak tests: plays the game with random but plausible input, seeded and replayable, and reports crashes, hangs, the log's errors, bad player state, leaks and sound underruns (see Chaos and soak tests). `tools/monkey_window.ps1` resizes, moves and minimises its window meanwhile |
| `tools/trace_compare.py` | Compares two parity traces (`--trace`, or the original's in Dolphin's log), lined up at level starts: integers and events exactly, floats within tolerances, with the first difference in context. `--legacy` compares the decomp's older TRACE logs |
| `tools/msl_math_vectors.py` | Runs the original executable's maths functions in a small Gekko interpreter and writes their results as test values for the port's (`pc/sdk/tests/msl_math_vectors.inc`) |
| `tools/picture_check.py` | Compares the frames the player sees at chosen updates of the parity routes with the original's in Dolphin (see Pictures and sound against the original) |
| `tools/sound_check.py` | Compares which sounds start and stop, with pitch, volume and pan, update by update, with the original's in Dolphin (the same section) |
| `tools/restart_soak.py` | Starts the game's program again in place 200 times in one headless run and checks that private bytes, handles and graphics memory stay flat (see Reproducible test runs) |
| `tools/golden.py` | Plays every campaign level with a fixed script and checks that game state stays the same, frame by frame, against `tests/golden` (see below) |
| `tools/bad_input_check.py` | Feeds the game bad inputs that once crashed it (a disc image cut short or locked, a damaged shader cache, a user folder it can't write at a level's end, bad options) and checks each ends in a message, not a crash |
| `tests/golden` | The golden fingerprints: per level, hashes of game state from a lockstep run (no game data) |
| `tools/profile_report.py` | Reads a `--profile` file: CPU time per thread and each busy thread's hottest stacks, with function names and source lines |
| `pc/sdk_surface.tsv` | That list |
| `tools/make_icon.py` | Draws the icon, `pc/main/moh_frontline.ico`: a worn, bevelled silver star on black, from geometry alone, no game artwork. Replace the `.ico` to use your own |
| `tools/package.py` | Builds the release zips from the build's release folder (see Release package) |
| `tools/pipeline_seed.py` | Adds the pipelines test runs used to `pc/aurora/initial_pipeline_cache.db` (see Graphics) |
| `pc/release/PLAYING.txt` | The short "how to start" text in the release zip |
| `KNOWN_ISSUES.md` | What is known not to work yet, for players |
| `RELEASE_CHECKLIST.md` | The steps to cut a release, and the fresh-Windows test |
| `tools/release_smoke.ps1` | Smoke-tests a release zip in a fresh folder on Windows: `--version`, `--verify-disc` and a short headless run (see `RELEASE_CHECKLIST.md`) |
| `.github/workflows/build.yml` | The automatic build on GitHub (see Automatic builds) |
| `THIRD_PARTY_NOTICES.md` | The third-party software in a release, its licenses and what they ask of a release |

`sdk_surface.py` reads the original executable, so it needs your own copy of the game: pass `--elf` with the path to `Moh2RelGC.elf`, which the decomp's `tools/import_disc.py` extracts.

## Building

The port is a 64-bit Windows program, cross-compiled from WSL with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw). Clone with submodules (`git clone --recursive`, or `git submodule update --init` in an existing clone). You need CMake 3.25+, Ninja and Python 3 in WSL, and llvm-mingw unpacked as `build/tools/llvm-mingw` (or set `LLVM_MINGW` to its folder): release [20261215](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215), `llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64.tar.xz`.

```sh
cmake -S . -B build/windows -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/windows-x64.cmake
ninja -C build/windows -j4
ctest --test-dir build/windows
python3 -m unittest discover -s tests
```

The build fills `build/windows/moh-frontline` with the `.exe`, its DLLs, `THIRD_PARTY_NOTICES.md` and the `licenses` folder. The `.exe`'s debug info is in `moh_frontline.debug` beside it, for crash backtraces and profiles (see below); the game runs without it. Copy that folder to a Windows drive and run it from PowerShell with the path to your disc image, or without one to choose it (see Playing; `--help` lists the options):

```powershell
.\moh_frontline.exe "C:\path\to\disc image.iso"
```

It needs a processor with FMA3 (Intel Haswell, AMD Piledriver or later): the GameCube's fused multiply-add rounds as FMA3 does, and the game's movement and collision need the same results. Where the GameCube's compiler left a product unfused (the square of a value it loads in the same expression, or a product it computes once and reuses), a PC patch writes it `pcSquare` or `pcMul` (`pc/sdk/include/pc/game_prelude.h`), so clang doesn't fuse it either. For the same reason the game's `sin`, `atan2`, `pow`, `sqrtf` and so on are the GameCube C library's, not Windows'. The `.exe` isn't signed, so Windows' Smart App Control may block it.

### Visual C++ runtime check

Some of the libraries the port ships (SDL, Dawn, the shader compiler, nod) are built with Visual C++ 14.51 and need its runtime, version 14.51 or later. The game checks for it when it starts: if it is missing or older, the game says so and offers to install it (see Starting the game).

How it works: Windows won't start a program at all if a DLL it imports is missing, before any of the program's code runs. So the three shipped DLLs that need the runtime (`SDL3.dll`, `webgpu_dawn.dll`, `nod.dll`; Dawn loads the shader compiler itself, later) are delay-loaded (`-Wl,--delayload`, `pc/main/CMakeLists.txt`), and `pc/main/vc_runtime.cpp` checks first, in a static constructor that runs before the game's: it loads `vcruntime140.dll`, `vcruntime140_1.dll`, `msvcp140.dll` and `msvcp140_atomic_wait.dll` as those DLLs' imports would be found and checks each one's version against the Visual C++ version the DLLs were built with (Microsoft requires a runtime at least that new; 14.40 also changed `std::mutex` in a way older runtimes crash on). Then it loads the delay-loaded DLLs from the game's folder, as Windows did before. `tools/package.py` checks that nothing the `.exe` loads with it needs the runtime, that the check covers every runtime DLL the shipped DLLs use, and that its version is at least theirs. The log notes the runtime found (`Visual C++ runtime 14.51.36247 (needs 14.51)`). For tests, environment variables act out a missing or old runtime and stop short of installing anything (`MOH_TEST_VCRT`, listed at the top of `vc_runtime.cpp`).

### Release package

`python3 tools/package.py` turns the release folder into the zips a release ships, in `build/package`:

- `moh-frontline-VERSION-COMMIT-windows-x64.zip`: a folder of that name holding `moh_frontline.exe`, its DLLs, `initial_pipeline_cache.db`, `PLAYING.txt` (from `pc/release`), `LICENSE.txt`, `THIRD_PARTY_NOTICES.md` and the `licenses` folder. About 21 MB (49 MB unzipped). No game data, and no `settings.ini` or `bindings.ini`: the game writes those in the user folder on its first run.
- `moh-frontline-VERSION-COMMIT-windows-x64-debug.zip`: `moh_frontline.debug`, about 19 MB, for symbolising a player's crash backtrace or dump: unzip it next to that release's `.exe`.

To cut a release, follow [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md). VERSION is `PC_VERSION_STRING` in `pc/main/version.h`; COMMIT is the commit, which the `.exe` carries too (the log's first line, `--version`). The tool refuses an `.exe` built from another commit than the one checked out, warns if it was built with uncommitted changes, checks that every DLL the `.exe` and its DLLs load is in the folder or comes with Windows (or is the Visual C++ runtime), and checks that the runtime check runs before anything needs the runtime (see Starting the game).

### Automatic builds

GitHub Actions builds every push and pull request the same way (`.github/workflows/build.yml`): the `.exe` is cross-compiled on Linux with the same llvm-mingw, checked against its SHA-256, and the Python tests run there. The test programs it builds are Windows programs, so `ctest` runs them on a Windows runner. Each run keeps the release folder as a downloadable artifact, for 7 days on `main` and 3 on other branches, and on `main` `moh_frontline.debug` separately for 7 days: artifacts count against the repository's storage. Started by hand (Actions, Build, Run workflow) or for a version tag, the run also builds the release zips (Release package below) and keeps them 14 days; a tag `v*` then makes a draft release on the Releases page with them, once the tests pass, to check and publish by hand. No game data is involved. If the decomp submodule's repository is ever made private, add a repository secret `DECOMP_TOKEN` holding a token that can read it.

### Resolution

The game draws a 640x448 picture. The port draws it sharper, by default as high as the window (or the screen, with `--fullscreen`), and always in the game's own shape, with black bars on wider windows and screens rather than stretched. `--resolution R` picks the height it is drawn at: `original` (448), `720`, `1080`, `1440`, `2160` or any other height, or `window`; the presentation scales it to fit the window. To keep a choice, put `resolution = 1080` (for example) in `settings.ini` in the user folder; `--resolution` overrides it.

`--aspect fill` (or `aspect = fill` in `settings.ini`, or Picture shape: Widescreen in the settings overlay's Video tab, which applies it at once) fills the window's shape instead, with no black bars: at 16:9 the 3D view sees more to the sides at the same height (82 degrees wide instead of 70), and on narrower windows (4:3, 5:4) more above and below. The default is `fill`; `original` keeps the game's shape with black bars. The picture is never stretched. Only the picture changes, never the game:

- Aurora widens every projection on its way to the GPU; the game's camera, view and culling stay the GameCube's.
- The game culls for its own narrower view, and what it draws feeds its logic (drawing a soldier poses its skeleton; muzzle flashes take random numbers). So before the game's own draw, a throw-away pass draws the scene culled for the whole screen, and that is what is shown; then everything it wrote to game memory is put back, and the game draws as on the GameCube, unseen. It is always on with Widescreen. For tests and benchmarks, `--wide-pass off` leaves it out, saving its CPU time (about 2.5 to 3.5 ms a game update in the heaviest levels): objects beside the game's view then appear late at the side edges. `--wide-pass auto` turns it on with 6 or more logical cores and off with fewer. `settings.ini`'s old `wide_pass` key is ignored.
- Menus, movies, briefings and the loading picture keep their shape in the middle, with black beside them. Fades, the cinematic letterbox, the pop-up bands, the pause screen's dimming and the sniper scope's black fill the whole screen.
- The HUD goes to the screen's edges: the compass and health at the left, the ammo and the weapon's name at the right. `--hud center` (`hud = center`, HUD placement in the overlay) keeps it where it is in the game's shape.
- Most levels clear the picture to magenta before drawing, a colour the game's own view never shows because the sky covers it. A wider or taller view can see past the sky's edge (looking up in D-Day at 21:9, above the sky in a portrait window), so with `fill` a magenta clear becomes the level's fog colour, which the distant sky fades to. Only the colour sent to the graphics card changes; the game's own stays as it was.

### Presets and looks

The **Preset** (F1, Video) sets the picture settings at once. **Modern** is the defaults: Native resolution, Widescreen, 4x MSAA, 16x anisotropic filtering, the display's frame rate with smooth motion, no deflicker, the frame rate counter shown. **GameCube** draws as the original did: 640x448, Original (4:3), no MSAA, the textures filtered as the game asks (the game asks for 2x anisotropic filtering on its unpaletted textures, but they have no mipmaps, so on the GameCube as here it changes nothing), 60 frames a second without smooth motion, the deflicker filter, and no frame rate counter. The preset isn't kept: it shows the preset whose settings all match, or **Custom** once one of them is changed. MSAA, filtering and smooth motion still apply at the next start.

The picture is scaled to the window, never stretched: a smaller one with sharp bilinear filtering (each pixel scaled by the largest whole factor that fits, then smoothed only at its edges, so at a whole ratio the pixels are exact squares), a bigger one averaged over each window pixel (so 3x or 4x the original on a 1080-line screen, or 2160 lines, is supersampling). The rest is applied in the same pass, after the game is done with the frame, so none of it changes what the game draws or sees (golden and parity runs check game memory, not pictures):

- **Deflicker filter**: the vertical filter the game sets for its display copies (`GXSetCopyFilter`, GXNtsc480IntDf's 8, 8, 10, 12, 10, 8, 8: a quarter of the line above, half of the line, a quarter of the line below), in lines of the game's 448. The GameCube softened every frame this way; Aurora skipped it.
- **Sharpening** (0 to 1): contrast-adaptive sharpening on each pixel's four neighbours (a source pixel apart when the picture is scaled up).
- **Brightness** (0.5 to 2, 1 the game's own): a gamma, so black and white stay where they are.
- **Look**, with **Look strength**: **Newsreel**, black and white in the intro movies' neutral grey (measured from their frames: no tint, the blacks a little lifted), film grain, a dark edge, a flickering exposure, scratches and dust; **1940s print**, warm, faded colour; **War film**, drained, slightly cold colour, hard contrast and crushed blacks, with grain; **Vivid**, a touch more colour and contrast; **TV (2002)**, the GameCube on a TV of its day: the game's 448 scan lines, a horizontal blur and the deflicker filter. The film effects change 24 times a second. A look covers the whole picture, menus and HUD too: the HUD is drawn into the same frame.

**Motion blur** (Off, Low, High; off by default) blurs the 3D view along the camera's motion, as a film camera's shutter would, and nothing else: the weapon in hand and the HUD stay sharp, and soldiers moving on their own aren't blurred. It is applied while the frame is drawn, in Aurora, once the world is done (at the game's `AuroraSetViewLocked(true)`, which comes just before the weapon in hand: frames without a weapon in hand, such as cutscenes, aren't blurred), so the game never sees it either. Each pixel's place is worked out from the depth buffer and the projection, and moved to where the eye shown in the last presented frame saw it; the blur covers that move scaled to a fixed shutter time (4 ms on Low, 8 ms on High), centred on the pixel, with at most 8 samples and at most 3% of the picture's width. As the shutter time is fixed, the blur is as long at 500 frames a second as at 60: frames between the game's updates count too, as they turn the view with the newest mouse input. A cut (a respawn, a camera switch, a turn of more than 30 degrees between two frames) isn't blurred. A brisk 130-degree-a-second turn blurs about 15 pixels of a 1080-line picture on Low, 30 on High. It costs about 0.03 ms a frame while the view is still and 0.15 to 0.25 ms during a turn at 1920x1080 with 4x MSAA (GeForce RTX 2080). The game's own motion blur (`motionblur.cpp`, the PlayStation 2's) is an empty stub on the GameCube.

The port's pieces that look like the game's own (the menus' F1 SETTINGS legend, the main menu's QUIT THE GAME? question and the "Loading..." screen) are drawn into the game's picture too, at its resolution, before it is scaled and filtered, so at 640x448 they are as soft as the game's legends beside them and take the same deflicker, sharpening, brightness and look. They are drawn over a copy of the frame (`aurora_imgui_set_game_layer`), so the game's frame itself, and what it reads back or copies, stays as it was. The pause screen's SETTINGS item is the game's own text draw already. The settings overlay and the frame rate counter are the port's menus: they stay sharp, at the window's resolution.

`--dump-presented` (for tests) makes `--dump-frames` and `--picture-updates` write the picture as presented to a window of `--window-size`'s size, all of this applied, instead of the game's frame (with the port's pieces above as drawn for the frame before: they are taken as a frame ends, after its picture is captured).

### Sound

The game's own Options screen sets the effects and music levels and stereo, mono or surround, as on the GameCube; the settings overlay's Sound tab shows the same three and changes them as that screen does (`CShellMenu::SetupAudioSettings`, through `pc/game/game_options.cpp`), so each shows the other's changes. On top of that, `master_volume = 0` to `100` in `settings.ini` turns all of the sound down after the game has mixed it (100, the default, leaves it as the game made it; the scale is squared, so 50 is -12 dB, about half as loud). The mixer follows the GameCube's arithmetic, read from the DSP program the game ships: voices are summed in 32 bits and limited to 16 bits only at the output, so where the original's sound hits full scale, so does the port's.

The sound goes straight to Windows' audio (WASAPI) in shared mode. Windows takes it a period at a time (10 ms on most drivers) and needs about another period to mix it with other programs' sound. Rather than keep a queue, the port has the game mix each 5 ms sound frame just before the period that takes it, with a lead of 4 ms for game code that answers the sound's interrupt late. On a desktop PC a gunshot then leaves Windows' mixer about 22 to 25 ms after the game starts it (measured with `--audio-probe`; SDL's output, used before, took 54 to 61 ms), plus whatever the sound card and its driver add. If a frame is ready less than a millisecond before its period, or too late (an underrun, heard as a crackle), the lead grows by 1 to 3 ms, up to 30, and after each 10 s without one it shrinks by a quarter of the way back. On a busy PC (other games running) the lead settles at about 10 ms and a sound takes about 30 ms; stalls of the game longer than the lead still break up the sound, as they did with SDL's output.

- `--audio-output exclusive` (`audio_output = exclusive`) takes the sound device for the game alone at its shortest period (often 3 ms), saving most of Windows' mixing time; other programs go quiet while the game runs. It is new and less tested: if the sound breaks up, go back to `shared`.
- `--audio-output sdl` uses SDL's output with a 20 ms queue, as before; the port also falls back to it if WASAPI can't open.
- The port follows the default sound device when it changes (headphones plugged in, a different device chosen in Windows).
- `--audio-buffer MS` sets the least lead (SDL: the least queue), and `--audio-stats` prints the timing and the underruns every 10 s. For tests, `--audio-probe` replaces the sound with quiet clicks and measures when they leave Windows' mixer, from the frame's mix and from the game starting a sound, and `--audio-gap-probe` plays a steady tone and counts the gaps in it.

### Graphics

- `--backend d3d12` or `vulkan` picks the graphics API, or `backend = vulkan` in `settings.ini`; `auto`, the default, takes Direct3D 12 and falls back to Vulkan. If the chosen one can't start, the game falls back the same way, so a driver that misbehaves on one has a way out.
- `--msaa 4` (or `msaa = 4`, the default) smooths jagged edges with 4x multisampling; `1` draws as the GameCube did. `--aniso N` (or `aniso = N`; 2, 4, 8 or 16, the default) adds anisotropic filtering, so textures seen at a slant (floors, roads) stay sharp; `1` filters as the game asks.
- Shaders: Aurora compiles a pipeline for every combination of drawing state the game uses, and would leave a draw out until its pipeline is ready. The port never leaves one out: a draw whose pipeline isn't compiled waits for it. To keep that from ever being a hitch, every pipeline the game is known to use is compiled before the game starts: the user folder's `pipeline_cache.db` remembers each one, and `initial_pipeline_cache.db` next to the `.exe` gives a new install all those that the test runs have found (`tools/pipeline_seed.py` collects them from runs' user folders). `tools/golden.py`, `tools/level_smoke.py` and `tools/parity_check.py` end by saying how many pipelines their runs used that the seed lacks, and the command that adds them. The first start compiles them in about a second; after that Dawn's cache (`dawn_cache.db`) makes it take a few milliseconds. `--skip-uncompiled-draws` brings back Aurora's way, for comparison. The frame log (`--frame-log`) counts the pipelines compiled, draws that needed one not ready, draws left out, and the time spent compiling and waiting.
- The caches go in the user folder, so test runs with `--user` each have their own and never touch the player's.
- For tests: `--warp` draws with WARP, Windows' software renderer, instead of the graphics card, and `--gpu-validation` checks every graphics call and logs each kind of error once (Dawn's own checks, which release builds skip; and the driver-level checks of the D3D12 SDK layers or Vulkan's validation layer where they're installed). The D3D12 layers come with Windows' optional Graphics Tools. Vulkan's layer is found where the Vulkan SDK installs it, or in a folder named by `VK_ADD_LAYER_PATH` holding `VkLayer_khronos_validation.dll` and its `.json` (from WSL: `WSLENV=VK_ADD_LAYER_PATH/p`); its settings come from the environment too, as `VK_KHRONOS_VALIDATION_VALIDATE_SYNC=1` for its check of barriers between uses of a resource. On all 19 levels' golden scripts Dawn reports nothing on D3D12, Vulkan or WARP, and Vulkan's layer reports only that Dawn asks for pipeline robustness without turning the feature on (Dawn's, not the port's). `python3 tools/frame_compare.py A B` compares two folders of `--dump-frames` pictures, as from the same lockstep run on two backends, within a tolerance.

### Loading

On the GameCube each step of a level's loading screen waited for the disc, and then for the next retrace. Reading from a disc image takes a fraction of a millisecond a step, so the port doesn't wait for the retrace there: the loading screen takes about a quarter of a second instead of about 0.7 (the steps a display refresh apart are shown, the rest only drawn). Only the time changes; in `--lockstep` runs no step ever waited, and they play exactly as before. `--loading-waits` brings back the old pacing, for comparison. With warm caches a level is in play about 2.5 s after the process starts: about 0.55 s until the graphics are ready, 0.55 s of the game's own start-up, a second of the game's memory card check (its message shown for 60 frames, as on the GameCube; only on a first start, not when the game starts itself again between levels), and the loading screen.

### Pausing when you switch away

When the game window loses focus (Alt+Tab, another window clicked) during play, the game's own pause screen opens, as if you had pressed START; close it as usual when you come back. In the menus and movies nothing changes. `--no-pause-on-focus-loss`, or `pause_on_focus_loss = off` in `settings.ini` (Settings, Video), keeps the game running instead. Runs with `--press`, `--lockstep` or `--headless` never pause this way; `--focus-loss-at N` acts out a focus loss at frame N for tests.

### Reproducible test runs

`--lockstep` makes a run repeatable. Game time stands still while game code runs, and moves only when the game waits, straight to the next retrace, sound frame or alarm, so the same `--press` script gives the same game every run, as fast as the PC can go. It plays no sound.

- `--fingerprint FILE` writes a hash of all of game memory every frame. Compare two runs' files to check they match, for example with extra frames on and off.
- `--dump-memory F+F...,PREFIX` writes game memory at those frames, to find where two runs differ.
- If a lockstep run stops making progress, it prints where the game is stuck.
- `--blend-test A,B,...` checks blending between updates: every game frame is presented as it is, then drawn again with objects and the camera at each alpha (0: where they were an update earlier, 1: the frame's own) and read back. Results go to `blend_test.csv` in the `--dump-frames` folder, the worst 64-pixel tiles at alpha 0 to `blend_tiles.csv`, with the pictures every `--dump-every` frames. At alpha 1 the picture must be identical to the game's; at alpha 0 it should be close to the frame before. `--blend-test-what` picks what moves: `objects`, `camera` (its position), `turn` (its rotation), or `none`, as a list (all three by default). `--blend-test-from N` starts at frame N. At exit it checks every blended matrix: its translation on the segment between the two updates, its rotation orthonormal, its normals the inverse transpose.
- `--window-size WxH` sets the window's size, or with `--headless` the picture's (for example `--window-size 1920x1080 --aspect fill` to test 16:9).
- `--wide-stats FILE` writes, per game frame, what the scene draw drew, how many world and prop nodes its culling left out that the whole screen would show, and what the wide pass cost (pages of game memory taken and put back, microseconds per step).
- `--motion-log FILE` writes each game frame's camera position, how far it moved since the frame before, and any cut the game reported.
- `--block-log FILE`, with `--smooth-motion`, checks that each draw knows which object it is, for moving objects between updates: a line per game frame counts its draws by kind (props, soldiers, the weapon in hand, sky, particles, tracers, the world, decals, other), how many carry their object's tag and how many match a draw of the frame before. `#blend` lines count what was blended, why objects weren't (`#reject` lines), and how far moving objects jump on screen when a new game frame is shown. At exit it adds how far matched objects moved and turned per update. `#vertex` lines count the particles, tracers and faces blended; at exit it adds the judder check (how evenly each particle, tracer and face vertex moves on screen across four redraws an update: 1 is even, 4 is all at once) and how far the lights that light the world moved and changed colour per update. `--latency` prints the same counts every 5 seconds, and how long blending takes.
- A press lasts 6 frames; `FROM-TO:BUTTON` holds a button, stick direction or key from frame FROM through TO. `--press @FILE` reads the list from a file, one item a line or separated by commas, for scripts longer than Windows' command line allows. `--fps display` asks for the display's refresh rate whatever `settings.ini` says.
- `--press` also moves the player: `forward`, `back`, `strafeleft` and `straferight` push the main stick. And the mouse: `FRAME:mousex=N` and `FRAME:mousey=N` move it N counts (x right, y down) all at once at that frame. A script replaces the real mouse, so the cursor is never captured. `FRAME:pointer=X/Y` puts the menu pointer at X, Y in the game's 640x448 ([Menus with the mouse](#menus-with-the-mouse)); only a script with such an item has its clicks and wheel work the menus, so older scripts that use `key=Mouse1` and the wheel for the player play as before. `PC_MENU_MOUSE_LOG=1` in the environment prints each screen's controls, lists and highlighted items, and the presses the mouse makes; `PC_MENU_MOUSE_DEBUG=1` draws the hover areas on the frames `--dump-frames` writes (cyan, the one the pointer is in magenta, legends yellow, the pointer red).
- `FRAME:ui=ACTION` drives the settings overlay: `open`, `close`, `tab:Controls`, `click:X/Y` (and `rclick:X/Y` with the right button; while rebinding, the press is heard as a real click is), `hover:X/Y` (moves the pointer there and leaves it, to show a tooltip), `set:KEY=VALUE` (as the overlay changes a setting), `game:OPTION=VALUE` (one of the game's own sound settings, as the Sound tab changes it: 0 effects and 1 music volume, 1 to 7, 2 the sound mode, 0 stereo, 1 surround, 2 mono), `rebind:play.reload:0` then `hear:T` (rebind slot 0 of an action to a key as if it were pressed), `clear:play.crouch:1`, `reset-keys`, `reset-settings`, `dump`, and `quit` then `quit:yes` or `quit:no` (the Quit game button and its answer). The main menu's quit question is off in `--press` runs unless `PC_QUIT_CONFIRM=1` is set. `--ui-dump DIR` draws the overlay in software over the frames `--dump-frames` writes, into `DIR/ui_FRAME.png` at 1920x1080 (or `--window-size`'s size), while it is open (or at `dump`), so it can be tested headless. `--prompts keyboard|gamecube|auto` picks the button prompts; test runs show the keyboard's unless told otherwise. `pc_main_tests --pictures DIR` writes the keycap pictures that replace the game's button sprites, and `pc_main_tests --page-pictures DIR FILE.gsh...` the journal pages (`J1_1_pg1.gsh`...) and controller layouts (`Config_1.gsh`...) from the disc's `shell.viv` and `*_bLog.viv` as the keyboard shows them (`--layout nolean` right after DIR draws the No lean card); `--typewriter` before either draws typewriter keys instead, and `--game-keys Save_master.gsh I_HL.gsh` (both from `shell.viv`) the game's own typewriter keys, cut from the name-entry keyboard, as the game shows them; `pc_main_tests [--game-keys ...] --key-sheet FILE.png` draws a sheet of keys and mouse buttons on the menus' paper.
- `--level L` skips the intro movies and the menus and starts campaign level L, as the mission menu does: 1 to 19 in the order the campaign is played, or `MISSION_STAGE` as the game numbers them (`6_1`, D-Day, comes first, then `1_1` to `5_4`). `--level list` prints the levels, their files and their names (the mission log's, and the place the level's opening line names). When the level ends, the game goes on as it would: the results screen, saving, the next briefing.
  - A mission's later stage starts as it does when the campaign is played: the stage before it was won, so the player brings health and ammunition with him (the game carries them over; the mission menu takes them from the save). `--level` takes full health and 20 rounds for each weapon, as the decomp's `1_3_carry` level probe does. Without it 6_2, for one, would start with an empty rifle: later stages hand out little ammunition of their own.
- `--end-level N` ends that level as completed after N game updates, as its script does when you finish it, and `--retry-level N` ends it and plays it again, as after dying. `--kill-player N` has a bullet kill the player after N game updates (a hit with the damage of the one-hit-kills cheat), or once he carries a weapon if he doesn't yet: in the D-Day landing craft and the first seconds on the beach nothing can hurt him, and the game's death code crashes there. The game goes on as after any death. `--repeat-every M` does it again every M updates after the first, in whatever level is playing then, across level ends too (`tools/monkey.py soak`). They test the way between levels.
- A level's end starts the game's program again, as the GameCube loads the program again over the running one. By default this happens in the same process (`--restart-mode inplace`): the game's `main()` runs on a fiber, and at a level's end everything the game owns goes back to exactly what a new process has when `main()` starts (game memory, the game's globals and statics, the SDK's threads, timers, sound, disc and graphics state, Aurora's state for them, and the port's own state that follows the game), while the window, the graphics device, the sound output, the settings and the overlay stay. In `--lockstep` runs it plays exactly as a new process: the fingerprints are the same both ways (level ends, quitting to the menu). `--restart-mode process` starts a new process instead, to compare: in a player's game the old process's window stays on top, with its last picture, until the new one has presented its first frames; in a test run the first process stays, out of the way, and waits for the next one, so whatever started the run sees one process from start to end, with all the output and the last one's exit code. Either way frame numbers go on across it: `--exit-after`, `--press`, `--dump-frames`, `--fingerprint` and `--frame-log` count from the run's start. While the game turns the picture black (`VISetBlack`, as at a level's end), the window shows black, as the GameCube does. Once the port's own black (from `VISetBlack` through the restart to the new program's first picture, and quitting to the menu the same way) or a picture it holds (the new game's controller pick gone past) has lasted a quarter of a second, the window shows black with "Loading..." in its bottom right corner, in white, in the game's own font (the pause screen's, read from `SaveContReplay.gfn` in `shell.viv` at start-up, the same bytes as the levels' `PauseScreenFont.gfn`, and kept by the port, as the game's copy may be gone during the restart), at the menus' size in the 640x448 picture's place; its dots come one at a time, one every 0.4 s. Shorter blacks show no text. With `--dump-frames`, the first frame the text shows on (and then every `--dump-every`) is also written as `loading_FRAME.ppm`, drawn in software at 1280x720 from the same font and places; `PC_LOADING_TEXT_MS=N` changes the quarter second, for tests (0: at once).
  - Nothing is left behind: the threads of the program before stop (the restart waits up to 5 seconds for each, and logs one that doesn't) and are freed; the files it left open on the disc are closed; the graphics data of its loaded objects is freed once Aurora has drawn everything sent before the restart. Game threads run on fibers of host threads that are kept for the next game thread, as each new thread costs the process a little that its end doesn't give back (the graphics driver keeps about 200 bytes for each). Each restart logs the process's private bytes, its handle count, its graphics memory and the bytes and blocks in use in its heaps (`restart in place N: private ...`). `python3 tools/restart_soak.py --exe /mnt/c/.../moh_frontline.exe --disc 'C:\path\to\disc image.iso'` checks it: one headless `--lockstep` run that starts level 1 with the settings' level select (`--restart-every N[:LEVEL]`, a test option) every 300 frames (`--every`), 200 times (`--restarts`), then, after 20 restarts of warm-up, fails if private bytes or graphics memory grew more than 1 MB (without the two biggest rises from one restart to the next: pools of the allocators, Dawn and the driver grow now and then to a bigger size and stay), the heap bytes in use more than 256 KB or the handles more than 10 (the average of the last 10 restarts against the 10 after the warm-up). `--levels 12,9,9` changes between levels in turn instead, as a player using the level select does; `--wide` plays at 1920x1080 with `aspect = fill`, so the wide pass runs; `--real-time` drops `--lockstep`, so disc reads end while the game runs, as in a player's game (give it `--restarts 40`: a restart every 1500 frames then takes 25 seconds). Every run also checks the disc reads (`--check-disc-reads`, a test option: each read's bytes are kept and must still be in game memory when the game sees the read end) and fails if one changed. It takes about a minute (`--every 1500`, with the level playing, about 6) and writes the numbers per restart to `usage.csv` in its run folder (`--run`, `build/restart_soak` by default).
- `--frame-log FILE` writes a CSV line per frame: the time, the CPU time the process has used (all threads), its memory, its kernel handles and GDI objects, and how many game updates it has played in levels. Every 300 frames it also walks the heaps (a millisecond or two) for the bytes and blocks in use in them and their committed memory (`heap_mb`, `heap_blocks`, `heap_committed_mb`), and takes DXGI's count of the process's graphics memory (`graphics_mb`): private memory that grows outside the heaps is the graphics library's, Dawn's or the driver's.
- `python3 tools/level_smoke.py` runs every level that way, four at a time, headless (`--help` for its options). `--transition end,retry,death` tests the way between levels for each level (`--at N` updates in; with `--restart-mode process` a level end makes a run two processes, so give it `--jobs 1` or 2):
  - `end`: the level won, then the results, the save to the memory card and the next level, which must start and play (after 5_4, 6_1). Then save and load: the game boots with that user folder, finds the save, and its main menu's first choice must start the next level.
  - `retry`: the level lost; it must start again and play.
  - `death`: the player dies; the level must start again with him back at full health.
  - Each run writes the parity trace's events (`trace.txt`), and the summary says what happened per level.
- `python3 tools/level_smoke.py --mp-solo` plays the eight multiplayer maps (`7_1` to `7_8`) alone, through the game's own menus: Multiplayer, player 1 joins, the map, PLAY; then the player walks, turns, fires, reloads, jumps, crouches and throws, pauses, quits and returns to the main menu from the battle report. A map passes when the log names it with one player (`multiplayer: map 7_N, 1 player(s)`), the match plays, the trace shows the player walking and firing, and the game goes on to the battle report without a crash or hang (give it `--jobs 2` or fewer: each run is two processes).
- Parity runs, to compare the port with the original in Dolphin, replay the decomp's route scripts as its test probes do there. `--input-script FILE` plays a route (`extern/decomp/research/movies/route_*.txt`) on the controllers, one step per game update, with every frame 3 retraces long and the game's `rand` seeded as on the GameCube (`--frame-vsyncs N` and `--seed S` change them). The game's `rand` is always the GameCube C library's (MSL's) generator, seeded at boot from the clock as the original does, so the same seed gives the same numbers as on the GameCube. `--route-level L` makes the menus' new game start level L, as the decomp's level probes do (`1_2` to `6_2`, `7_1` to `7_8` for a two-player match, `1_3_carry`). `--trace FILE` writes the decomp's parity trace: the player, AI, objectives, random generators and level events. `--dvd-schedule TRACE` (with `--lockstep` and `--trace`) ends each disc read at the game update, and the retrace in it, where it ended in a trace of the original (its `D` lines): in Dolphin a read takes emulated time and the game goes on updating while it waits for some (a level's world, streams), while in lockstep reads take none, so without it the port leaves loading screens sooner and everything after is shifted. It also holds each frame that took more than 3 retraces there (the clock probe's `SLIP` lines) as long: game time then stands where it stood in Dolphin at every update after a load, and with it the sound system's 100 Hz tick and AX's frames, which decide in which update a sound ends and a script waiting on it goes on. `python3 tools/trace_compare.py A B` lines two traces up at level starts and reports the first difference; floats are exact unless `--tol` says otherwise. `tools/parity_check.py` runs all routes this way (below).
- Test runs (`--press`, `--input-script`, `--lockstep`, `--headless` or `--window-test`) open no dialogs: a missing or wrong disc image is an error message and exit code 2, and a crash writes its dump and log lines without a message box. They check the disc's ID and revision but not the hash of its files, since their fresh user folders would hash it every run.
- `--crash-test N` crashes at frame N (`N,abort` through `abort()`), to check the backtrace, the crash dump and the message. `--window-test N` switches to full screen and back as Alt+Enter does, minimises and restores the window without taking focus, moves it, checks frames keep coming, and exits; the next start should open the window where it left it.
- Float-to-integer conversions out of range give the GameCube's result only where a PC patch uses `pcFloatToInt` or `pcFloatToUnsigned` (`pc/game_prelude.h`); elsewhere C++ leaves them undefined and x86 differs. To find such places, build into another folder with `-DCMAKE_CXX_FLAGS=-fsanitize=float-cast-overflow -DCMAKE_C_FLAGS=-fsanitize=float-cast-overflow -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=float-cast-overflow -DPC_BUILD_TESTS=OFF` and play: each place is reported once, with its source line, in the run's output.
- `FRAME:key=NAME` holds a key or mouse button through its binding (`bindings.ini`'s names: `key=R`, `key=Left Ctrl`, `key=Mouse1`, `key=Wheel Up`), for as long as a button press lasts. The script replaces the real keyboard and mouse.

#### Chaos and soak tests

`tools/monkey.py` plays the real game with random but plausible input and reports what broke. Each seed makes a run's whole plan (the scenario, options and input script) from Python's `random.Random(seed)`, and the plan is kept with the run, so any failure replays:

```sh
python3 tools/monkey.py run --exe /mnt/c/.../moh_frontline.exe --disc 'C:\path\to\disc image.iso' \
    --runs /mnt/c/.../chaos-runs [--seeds 1-50] [--jobs 3] [--frames 20000] [--template DIR] \
    [--save-template DIR] [--dump-every 500] [--window]
python3 tools/monkey.py replay RUNS/seed-17    # the same run again into RUNS/seed-17/replay; says whether the trace is the same
python3 tools/monkey.py show RUNS/seed-17      # what it found, and the command line to run it by hand
python3 tools/monkey.py soak --kind deaths|retries|ends|play --cycles 60 --runs DIR [--level L] [--window]
python3 tools/monkey.py regress --runs DIR     # the checks for what it found before
```

- Scenarios: `boot` (the movies and every menu, mashed: options, load, multiplayer, mission select, a level when one starts; with `--save-template`, a card with a save), `level` (`--level L`, then play: moving, the mouse, firing, every play key, the pause screen and its menus), `mp` (a deathmatch map alone, then play) and `transition` (`--end-level`, `--retry-level` or `--kill-player` at a random update, then the screens after it mashed). Every scenario opens the settings overlay now and then: tabs, each setting set to a good or a bad value, keys rebound (also to F1 and Escape), removed and reset, clicks anywhere. Runs also vary the picture shape, HUD, window size, prompts, smoothing, mouse settings and a lost focus.
- Headless and in lockstep by default, so runs are reproducible. `--window` plays them in real time in a window that doesn't take focus, with a random frame limit, VSync, graphics API, MSAA, anisotropic filtering and sound output, and `tools/monkey_window.ps1` resizes, moves, minimises and restores the window meanwhile (`--no-window-chaos` turns that off). Full screen is set only briefly.
- Findings, per run in `RUNS/seed-N/result.json` and together in `RUNS/summary.md`: a crash (backtrace, exit code, dump), a hang (lockstep's stall report, or no frame for `--hang` seconds), the log's errors (PANIC, fatal, assert and unexpected `[error]` lines), the player's position or view NaN or far outside any level in the parity trace, private memory or handles growing steadily (memory that grows over a run's second half is checked by playing the seed again for `--confirm-frames`, 60,000 by default: the texture caches and the graphics driver's upload memory fill for 20,000 frames or so as the player reaches new places, menus and levels, then stop, so it is a finding only if it still grows over that run's last third), a run that ended early, sound underruns (`--window`), a long gap between frames (`--hitch-ms`), and with `--dump-every` magenta in the pictures.
- `soak` makes one long run: `deaths` (the player killed every 1,500 updates, `--kill-player` with `--repeat-every`), `retries` (`--retry-level` every 1,200), `ends` (`--end-level` every 3,000: the results, the save and the next level, through the campaign) or `play` (`--cycles` hours of play, best with `--window`). It prints private memory, handles and GDI objects through the run.
- The input script goes to the game as a file (`--press @FILE`).

#### Golden fingerprints

`python3 tools/golden.py check` proves that a change leaves the game playing exactly as before. It plays each of the 19 campaign levels for 6000 frames (10,000 for 6_1, whose landing craft takes that long to reach the beach) in lockstep, headless and four at a time (about 3 minutes in all), with a fixed input script that dismisses the briefing screens, then turns to the level's own heading (chosen so that it walks somewhere open and meets enemies) and walks, stops, strafes, turns and looks with the mouse (keeping near that heading, and sweeping round now and then to get out of dead ends), fires bursts, reloads, uses, crouches, jumps, throws a grenade, hits with the weapon, switches weapons and aims (`python3 tools/golden.py script` prints it). Each frame's fingerprint is compared with the level's file in `tests/golden`. Per level it reports `identical`, or the first frame that differs and, at the next checkpoint (every 500 frames), whether game memory (which 4 MB of it) or the game's globals differ.

```sh
python3 tools/golden.py check --exe /mnt/c/.../moh_frontline.exe --disc 'C:\path\to\disc image.iso' \
    --runs /mnt/c/.../golden-runs [--template /mnt/c/.../user-folder] [--levels 1,2,6_1...]
```

- Builds that only change the port's code or data give the same fingerprints (see `--fingerprint` above), so the files stay valid until something changes what the game does.
- When a change is meant to change the game (a decomp fix, say), check first, explain every difference, then `python3 tools/golden.py record` (the same options) writes new files to commit with it.
- `--reference-exe` names what differs: give it a build of the commit the golden files come from, and for each level that differs it plays both builds to the first differing frame, dumps their state and lists the game's globals that differ by symbol, and the regions of game memory that differ, with pointers decoded (`&g_scene+0xe0`, `mem+0x1234`, `"text"`). It compares exactly the bytes the fingerprint hashes, so a difference in the hashes always comes with the globals or regions that caused it.
- A pointer is hashed by what it points to, so that moving code and constants around changes nothing: into game memory or the game's globals, its offset there; to a symbol, its name; into constant data (`.rdata`), the bytes it points to up to a NUL (a string literal's text, `""` too), since most constants there have no symbol and the nearest one before them moves whenever a constant is added; into a function, a virtual table or the port's data, the nearest symbol and the offset from it. Only `pc::stableAddr32` of a place in the `.exe` outside the game's globals (0xC0000000 plus its offset) still changes with every build: game state must not keep or depend on one.
- PC patches to game files must keep the game's globals where they are: a static or global a patch adds is the port's, so declare it `PC_HOST_STATIC` (`pc/game_prelude.h`), which puts it outside `.gdata` and `.gbss`. Without it the globals after it move, and every level differs from frame 1 with `the game's globals moved`. String literals and other constants in a patch are fine. Test code built like the game's defines `PC_NOT_GAME_STATE` (the parity trace).
- The run folder (`--runs`, on a Windows drive) keeps each level's output and fingerprints. Each level gets a fresh user folder: empty, or a copy of `--template`.
- `python3 tools/golden.py coverage` (the same options) plays the scripts with the parity trace and reports, per level, what the player did: the first shot (frame), rounds fired, reloads, grenades thrown, distance walked, enemies met (within 25 m) and killed, damage taken and deaths. Use it to check that a script still gets the player into the level.
- A golden file holds only hashes: the low 8 bits of each frame's fingerprint, and at each checkpoint the full hashes and a hash of every frame's full hash so far, so a difference between checkpoints is never missed.

#### Parity check

`python3 tools/parity_check.py check` plays the decomp's 27 level routes (and the menus and quitting a mission) on the port, three at a time (about 10 minutes), and compares each parity trace with the original's, recorded in Dolphin. It needs no Dolphin: the original's traces are kept as files.

```sh
python3 tools/parity_check.py check --exe /mnt/c/.../moh_frontline.exe --disc 'C:\path\to\disc image.iso' \
    --runs /mnt/c/.../parity-runs [--ref /mnt/c/.../ref] [--template /mnt/c/.../user-folder] [--routes route_1_2,...]
```

- `--ref` is a folder of the original's traces (`ROUTE.txt`), for a full comparison: per route, the segments (between level and game-state changes) that are equal, the first difference with the records around it (`RUNS/ROUTE/compare.txt`), and how far floats are apart. Without it the check uses `tests/parity/ROUTE.txt`: the original's disc-read times and a hash of each segment, so it says only which segments differ (and can't compare the title menu's segments, whose markers come later on the port by design).
- Integers, flags and events are compared exactly; floats exactly unless `--tol FIELD=EPS` or `--tol-default EPS` (`trace_compare.py`'s).
- `tests/parity/expected.txt` lists the differences known and explained (by route and segment). The check fails on any other.
- To record the references, run each route twice in Dolphin with the decomp's parity probes (`docs/Emulator.md` there: `dolphin_boot.py run --until N --tag ROUTE_a`, then `_b`), then `python3 tools/parity_check.py import --logs DOLPHIN_WORK --ref REF`. It checks that the two runs are the same and writes the reference traces and the digests. `parity_check.py list` names the routes and their scripts.

#### Pictures and sound against the original

These need Dolphin and the decomp's parity probes (`docs/Emulator.md` there), and the parity check's Dolphin work folder.

- `python3 tools/picture_check.py dolphin --decomp DECOMP --work WORK` runs each route in Dolphin with the probe that prints the frame buffer (YUYV) after chosen updates (`POINTS` in the script: menus, movies, loading screens, the D-Day boat, pause and play in ten levels). `port --exe EXE --disc DISC --runs RUNS --work WORK` plays the same routes on the port with that run as its `--dvd-schedule`, checks that the traces match and dumps the same frames: `--picture-updates U,...` (with `--trace` and `--dump-frames`) writes `pic_B_UUUUUU.ppm`, the last frame copied out before update U+1 reads the controllers, B counting the program's starts. `compare --runs RUNS --work WORK --sheets DIR` puts the port's frame through the GameCube's copy to the frame buffer (the deflicker filter, then YUV 4:2:2), compares luma and chroma per pixel within `--tol` and writes, per picture, Dolphin's, the port's and the difference side by side.
- `python3 tools/sound_check.py dolphin|port|compare` (the same options) does the same for sound: with `--trace-sound` the parity trace prints a line for each of EA's sound voices whenever what it plays changes (sound, bank, rate, pitch, volume, pan, effect send, and the AX voice's state, resampling ratio, mix and volume), and `compare` lines the two up by voice and update. With `--timing` (and `--prefix tim_` to keep those logs apart) the Dolphin run also has the decomp's PT_TIMING lines, which say when things happened in each update in the CPU's time: the pad read after its retrace, AX's last frame, the REAL timer's last tick, the sound driver's frame count (`X`), each disc read issued and ended (`R`, `D ... t=`), each time the game's main thread entered the sound system (`K`) or ran its synchronous tasks (`Y`), each timer tick (`T`) and the streams' progress as the game read it (`Q`). The port, given that log as its schedule (`--trace-timing`), reads the pad and makes each sound call when Dolphin did, the time the original's code took on the GameCube's CPU, which lockstep otherwise counts as none, and puts AX's frames, the timer's ticks and the sound driver's frame count where they were; it prints the same lines, to compare.
- Expected differences: Dolphin draws faint lines every 8 pixels over movies (its indirect textures, not the original's); text and the edges of alpha-tested leaves are a little softer in Dolphin. Without `--timing`, a sound can start or end an update apart and two sounds started in one update can take each other's voices, by where the game's CPU time puts its sound calls against AX's frames and the 100 Hz server. With it, the levels' sound matches line for line to the first of a few differences (in 8 routes, 34467 of 36809 lines): the boot movies' sound ends 1 to 3 updates later on the port (the movie's stream gets its first data one stream service later: the port's code runs the decoder in no time and reaches the next service before the timer's tick that Dolphin's had passed), two sounds started in one update can take each other's voices (m1_opening, route_3_2; not yet explained: their sound calls come at the same times), and a volume or mix can be 1 apart.

### Profiling

`--profile FILE` samples every thread's stack about once a millisecond and writes, at exit, how much CPU time each thread used and where. A stack counts only the CPU time its thread actually used, so threads that wait don't look busy. `--profile-from N` starts at frame N, past loading. Read the file in WSL with `python3 tools/profile_report.py FILE` (`--help` for options); it names the executable's frames with llvm-mingw's `llvm-symbolizer`, so give it the `.exe` the file came from with `--exe` if that isn't `build/windows/moh-frontline/moh_frontline.exe`, with the `moh_frontline.debug` built with it in the same folder. Crash backtraces print offsets into the `.exe` the same way: `llvm-symbolizer --relative-address --obj=moh_frontline.exe OFFSET...` names them, given that `.debug` file.

`--functions N` lists each busy thread's N functions with the most CPU time, counting what they call, and `--under FUNC` keeps only the stacks through FUNC.

#### Benchmarks

`--perf-log FILE` writes, at exit, the CPU time per game update of the game's main thread and of Aurora's FIFO processor (which turns the game's GX commands into draws), the render worker's CPU time per presented frame, each frame's GPU time (from timestamp queries), and the disc reads and the time since the process started. CPU times are each thread's own (`QueryThreadCycleTime`), so other programs on the PC disturb them much less than wall-clock times. A GPU time spans the frame's first command to its last on the GPU. A new frame's commands are sent while the game is still drawing it, so without smoothing its GPU time includes the gaps while the game works (6_1: about 4 ms); redraws, and with smoothing new frames' presents, are sent at once and measure the GPU's own work. `--cpu-cores N` runs the game on only N cores, as a slower PC would.

`python3 tools/bench.py run --exe ... --disc ... --runs DIR` plays fixed stretches of the heaviest levels (3_3, 6_1 in the landing craft, 5_4, 2_3) in real time in a window that doesn't take focus, with `--fps max --no-vsync`, each level's golden script and the view turning all the time, once per configuration (`--configs`: the defaults, `smooth`, `fill`, `fill-nowide`, `fill-smooth`, `quality` for msaa 4 and aniso 16, `native` for 640x448), interleaved and `--repeats` times, and writes `summary.md`: game CPU per update (median, 95th and 99th percentile, worst), render worker CPU per new frame and per redraw, GPU time per frame, frames and redraws a second, 1% lows, and GPU and render worker time a second at 140 frames a second. `--exe-b` runs a second build alike, for before and after. `python3 tools/bench.py load ...` times each level's start in phases (Aurora and the pipelines, the game's start-up, the frames before the loading screen, the loading screen and its disc reads), with warm caches; `--b-extra=--loading-waits` compares the old loading pacing.

## Medal of Honor: Rising Sun

A port of *Rising Sun* is planned after this one. It will share the platform layer where that makes sense, but it has its own decompilation and will have its own repository.

## Disclaimer

This is an unofficial fan project, not affiliated with or endorsed by Electronic Arts or Nintendo. *Medal of Honor* is a trademark of Electronic Arts.

The port's own code is under the MIT License: see [LICENSE](LICENSE). That covers only the port's code. It doesn't cover the game, whose data comes from your own disc and is never part of this repository, or Electronic Arts' trademarks.

The port is built with third-party software under its own licenses: see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
