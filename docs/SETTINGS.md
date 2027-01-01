# Settings, keys and the command line

The details behind the README's short guide: the settings (F1), `settings.ini`, the keys and `bindings.ini`, and the command-line options a player may want. The options for test runs are in [TESTING.md](TESTING.md).

## The first start, F1 and quitting

**The first start** asks CHOOSE HOW TO PLAY before anything else: **MODERN** (the Modern picture preset, the HUD at the screen's edges, hold to crouch, no lean, the crosshair always, [bug fixes](#bug-fixes) on) or **CLASSIC** (as on the GameCube: the GameCube preset, 4:3, the HUD as in 4:3, toggle crouch, lean, the crosshair as the game shows it, no bug fixes), with the keys or the mouse (a click chooses only on a choice). It is drawn into the game's picture, as the game's own text is. Esc leaves it for the next start, keeping the defaults; without the legends' font from the disc it isn't asked. The choice is kept in `settings.ini` (`experience`) and is asked once; F1 changes each of its settings later. If the choice needs MSAA, filtering or smooth motion changed, the game starts again at once to apply them, before the intro movies (the window stays). Runs with `--press`, `--lockstep` or `--headless` aren't asked (`PC_FIRST_START=1` asks them) and keep the defaults: Modern's picture with toggle crouch and lean.

F1 opens the settings over the game, in any menu or while playing (a level pauses behind them). The menus say so as one of their own legends: **F1 SETTINGS** at the bottom right of the picture, the F1 key drawn as the legends' keys are, the word in their font and colour, on their bottom row (it shows only beside the game's own legends at the bottom, so not during the start-up movies and title, and it stays off screens that have something there, such as the Mission Log and the save screens' cards; F1 opens the settings either way). A click on it opens the settings too, as a click on the game's legends presses their buttons. The pause screen has it too, beside CHANGE and CHOOSE in the row at its foot (the port moves those two left so the three are centred); its *Abort Mission?* box doesn't. Each change is saved and applied at once, except those marked *Restart to apply*; the settings are listed under [Settings](#settings).

**Quitting**: Esc on the main menu asks QUIT THE GAME? (YES or NO, with the keys or the mouse; Esc again is NO), and **Quit game** at the bottom right of the settings, beside Close, asks the same (in a level: progress since your last save is lost). YES quits as closing the window does: settings and keys are saved as they change, and a memory card save still being written is waited for.

## Starting the game

Unzip the release into a folder of its own, anywhere, and run `moh_frontline.exe` (`PLAYING.txt` in the zip is a short version of this section). The first time, it asks for your disc image in a file dialog and remembers it in `settings.ini`. It then checks the image: the game ID and revision, and a hash of the game's files against a good dump's (a few seconds, once per image; the result is kept with the image's size and date). A wrong game, region or revision is named in a message, with what the port expects. A damaged or modified image gets a message with the expected and actual hashes, and you can choose another or play anyway. `moh_frontline.exe --verify-disc IMAGE` runs the same check and prints the result.

You can also give the image on the command line, which overrides the remembered one:

```powershell
.\moh_frontline.exe "C:\path\to\disc image.iso"
```

The `.exe` isn't signed yet, so Windows' Smart App Control may block it.

If the Microsoft Visual C++ Redistributable is missing or older than 14.51, the game says so when it starts and offers to install it. Install downloads Microsoft's installer from Microsoft's permanent link ([aka.ms/vc14/vc_redist.x64.exe](https://aka.ms/vc14/vc_redist.x64.exe), about 20 MB) with its progress shown, checks that it carries a valid Authenticode signature by Microsoft, and runs it (`/install /passive /norestart`) after Windows' permission prompt; once it has finished, the game checks again and starts. Nothing is installed without your click. If the download, the signature or the installation fails, the message says why and offers the same download in your browser: run `VC_redist.x64.exe`, then start the game again. Test runs and runs with output redirected (`--headless`, `--lockstep`, `--press`, `--input-script`, `--window-test`, `--help`, `--version`, `--verify-disc`, a pipe or a file) print that one line instead and exit with code 3.


The game is a Windows program, not a console one, so no console window opens with it; what it reports goes to the log (see [Where files are kept](#where-files-are-kept)). Started from a terminal, it writes there too, and with its output redirected (`> out.txt`, a pipe), there. A terminal doesn't wait for a Windows program, so the prompt comes back at once and the output appears after it; in PowerShell, `| Out-Host` waits for it and sets `$LASTEXITCODE`:

```powershell
.\moh_frontline.exe --verify-disc "C:\path\to\disc image.iso" | Out-Host
```

A mistake on the command line (an unknown option, say) with nowhere to print it, as from a shortcut, is shown in a message. `--version` prints the version and the commit the `.exe` was built from, which the log's first line names too.

## Keyboard and mouse

See [Controls](#controls) below for the default keys. **F1** opens the settings, where the keys can be changed too. Alt+Enter switches between a window and full screen.

The menus and hints show the keys you use, drawn as the game's own typewriter keys: at start-up the port cuts a key from the name-entry screen's keyboard on your disc (`Save_master.gsh` and the lit `I_HL.gsh` in `data/shell/shell.viv`, read through the game's disc access, about 15 ms), so it ships no art; the mouse buttons are drawn to match (a black mouse with the keys' metal rim, the button meant filled in the keys' label colour). If the pictures can't be read, the log says why and the port's own keycaps show instead. while you play with the keyboard and mouse, the game's GameCube buttons are drawn as the keys they're bound to (Enter in place of A, Esc in place of B, the arrow keys in place of the control pad, and "Press E to Open Door" in place of "Press ACTION to Open Door"), and they follow your key changes. This includes the buttons painted into the mission journal's pages ("A Next Page", "B Exit Journal"). Once you use a controller, the GameCube buttons come back. On the game's controller layout screen (Options, Controller), each layout's picture of the GameCube controller gives way to a card in the same style for your keyboard layout ([Lean](#lean)): its name, how it leans, and your keys for the jobs the layout names, under the game layout's title. Cycling the screen's layouts doesn't change the keyboard layout (the screen's script picks among the game's own five); the card says where to change it; the controller comes back once you use a controller. The controller panel itself and the custom layouts show a controller, with a note that the keys are in the settings. Starting a new game with the keyboard and mouse goes straight past the game's "Choose Controller Configuration": the port picks the layout the screen highlights, MOH Sharpshooter, through the screen itself (it presses Enter twice for you), so the game sets and saves it as if you had; the layout doesn't change what the keys do. You never see the screen: from the moment it loads until the next screen is current, the port keeps the picture before it (the difficulty pick) on screen instead of presenting new frames, and the game goes on to its loading screen as usual (`--screen-skip` does the same in test runs). With a controller in the Modern layout it does the same; in the Original layout the screen asks as before.

## Menus with the mouse

The game's menus work with the mouse alone, through the same presses the keys give, so they behave exactly as with the keyboard:

- Each item has one hover area: a text's box with a few pixels round it, a desk object's own shape, a knob's picture, a typewriter key's rim. Moving the pointer into an item's area selects it at once, with one press's sound (see below). The item stays selected when the pointer drifts off it into empty space; only entering another item's area selects that one. Moving inside an area, or not moving the mouse, never moves the highlight.
- A left click on an item goes to it and accepts it (Enter). A click in empty space does nothing; on a screen with nothing to point at (the title, briefings, results, and screens the port doesn't describe), a click anywhere accepts.
- A click on a legend at the bottom or top of a screen ("Enter SELECT", "Esc GO BACK") presses that key.
- The right button, or the mouse's back button (Mouse4), goes back (Esc).
- The wheel moves up and down a list; in a row of choices (the pause screen's CONTINUE and QUIT), on a setting with a value beside it, and on the main menu's desk, it moves left and right.

The cursor shows in the menus and on the pause screen, is captured while you play, and is hidden while a movie plays or a level loads.

## Controls

Keys and mouse buttons drive the game's own actions (reload, jump, next weapon...), not GameCube buttons, so they mean the same whichever controller layout is picked in the game's options. A controller works alongside them (see [Controllers](#controllers)). Each key gives the game what the controller input mapped to that action would: the same dead zone and response for movement, and one press for actions that happen once per press.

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

The GameCube game has no weapon number keys, and no grenade button: a grenade is a weapon you switch to (4, or the mouse wheel) and throw with fire, as in the original. The number keys do what a player would, each to a kind of weapon (the game's weapon types: its pistols, its rifles and automatic weapons, its scoped rifles and launchers, its grenades): from another kind to the one of that kind you last held, and pressed again to the next of that kind you carry. Mounted guns, the knife and the wrench are only on the mouse wheel. Each switch is the game's own: the key presses next or previous weapon once, and the switch the player's script then makes goes straight to the weapon wanted (as its own `PlayerForceToWeapon` does), with its put-away and draw animations, so it takes as long as one switch by hand. They do nothing while you can't switch weapons (on a ladder, on a mounted gun, aiming or zoomed, with the weapon put away). An earlier version had a grenade key (F) that switched to a grenade, threw it and switched back; a `grenade` line in `bindings.ini` is dropped, and F is free.

### Controllers

Plug a controller in, or pair it with Windows, at any time: SDL recognises Xbox, PlayStation and Nintendo controllers and several hundred others. The keyboard, the mouse and the controller all work all the time, together too: the stick and the mouse add up when they turn the view at once, each at its own sensitivity, and a held key and the stick each move you. What you used last only decides what the menus and hints show: the keys, or the controller's own buttons (Xbox, PlayStation or Nintendo; Button pictures in the settings picks one).

**In the menus**, the pause screen and the movies the game reads the controller itself, as the GameCube's: control pad or left stick, A accept, B back, Start, X, Y, Z (RB), L and R (LT and RT). By place, whatever they are called: accept is the bottom button and back the right one (Cross and Circle; B and A on a Nintendo controller). View (Create, Share, -) opens the settings there, and F1's settings work with the controller: the control pad moves, LB and RB change the tab (the two inside Controls too), B closes.

**While playing**, the Layout setting has two:

- **Modern** (the default):

| Action | Xbox | PlayStation | |
|---|---|---|---|
| Move / look | Left / right stick | the same | Sticks swaps them |
| Fire / aim | RT / LT | R2 / L2 | |
| Jump / crouch | A / B | Cross / Circle | crouch toggles, or is held (Crouch) |
| Reload / use | X / Y | Square / Triangle | |
| Melee | Right stick pressed | R3 | |
| Level the view | Left stick pressed | L3 | |
| Next / previous weapon | RB / LB | R1 / L1 | |
| Main weapon, pistol, heavy, grenades | Control pad up, down, right, left | the same | as keys 1, 2, 3 and 4; up and down zoom a scope |
| Call HQ for a hint | View | Create | |
| Pause | Menu | Options | |

  Every button can be changed in the settings (Controls, Controller), two for each action; X there removes one. The sticks have a round dead zone, a curve that is fine near the middle, and turn at 1.5 times the GameCube's top speed (Look sensitivity), evenly at any frame rate. There is no aim assist: the original has none.

- **Original (GameCube)**: the game's own layouts (MOH Sharpshooter, Classic MOH...) and its own turning, picked in its Options screen, Controller. Choosing a layout on that screen with a controller sets this. A GameCube controller always plays this way.

In a campaign level the controller last used plays. In multiplayer the first controller is player 1's, with the keyboard and mouse, and the next ones are the other players'; everyone plays in the game's own layouts. If the controller in use is unplugged or its battery runs out while you play, the game pauses.

**If a controller isn't recognised**, the settings (Controls, Controller) name it, and the log gives its GUID. Put a `gamecontrollerdb.txt` with a line for it in the [user folder](#where-files-are-kept): the community's [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) has many, and Steam or the SDL2 Gamepad Tool can make one. It is read when the game starts.

Xbox, PlayStation, Switch and GameCube controllers are checked with virtual ones (`tools/pad_check.py`), which shows that the buttons, pictures and menus are right, not how a real one's vibration or sticks feel.

### Changing the keys

The settings (F1, Controls) change them: click a key, then press the new one. They are kept in `bindings.ini` in the user folder (`--user`, or Aurora's default folder), written with the defaults on the first run:

```ini
[play]
reload = R
crouch = Ctrl, C
melee = Q, Mouse4

[menu]
accept = Enter, Space
```

Each line is an action and its keys, up to two, separated by commas; an empty right side leaves the action without a key. Keys use SDL's names (`A`, `1`, `Space`, `Escape`, `Tab`, `Up`, `F1`, `Keypad 1`, see [SDL_Scancode](https://wiki.libsdl.org/SDL3/SDL_Scancode)). `Ctrl`, `Shift` and `Alt` are either key of the pair, and `Enter` either Enter key (the main one or the keypad's): the left and right keys are one key, shown once, and `Left Ctrl` or `Right Ctrl` in the file means `Ctrl`. An older file with three keys for an action keeps the first two (the log says which was left out). Mouse buttons are `Mouse1` (left) to `Mouse5`, `Wheel Up` and `Wheel Down`. Actions the file leaves out keep their defaults, so new actions get keys after an update. A `[pad_play]` section has the controller's buttons in the Modern layout, by place: `Pad South`, `Pad East`, `Pad West`, `Pad North`, `Pad LB`, `Pad RT`, `Pad Up`, `Pad Start`... Lines the port can't read are reported when it starts and ignored. Delete the file to get the defaults back. F1 opens the settings and can't be bound.

### Lean

The GameCube game holds the player still while aiming: strafing leans round corners (the player stays where aiming began and the strafe peeks left or right, springing back when let go), and forward and back rise from a crouch or duck. The Lean setting (F1, Controls, beside Crouch, or `keyboard_layout` in `settings.ini`) picks what the keyboard does there:

| Lean | Moving while aiming |
|---|---|
| Lean (classic) (`classic`, the default) | strafing leans and forward and back rise or duck, as on the GameCube |
| No lean (`nolean`) | walks forward, back and to the sides at the game's walking speeds (a quarter of them crouched), as when not aiming; nothing leans, rises or ducks |

Classic changes nothing in the game. No lean changes only the player's movement while aiming on foot (the game has no speed of its own for moving while aiming, so it is the walking one). The keys are the same in both. The game's own controller layout (Options, Controller) is a separate setting and stays as it is. An earlier version had a third layout, Lean keys (`lean`: Q and E leaned, use on F, melee on V, the removed grenade key on G); a `settings.ini` with it starts as Classic, and the keys it moved that are still where it put them go back to the defaults (keys you chose yourself stay).

### Crosshair

The GameCube game shows the weapon's crosshair while aiming. Choosing **Easy** for a new game also shows it when not aiming, and the game's own Options, Controller, can turn that on or off (the choice made first sticks: once a mission has started, a different difficulty doesn't change it, and saves keep it). It is hidden while reloading. The Crosshair setting (F1, Controls, or `crosshair` in `settings.ini`) keeps that (**Classic**, `original`, the default, which changes nothing in the game) or shows it `always`, when not aiming too, on any difficulty, still hidden while reloading; game memory isn't changed. A level started with `--level` or the cheats' level select is on Easy, the game's default difficulty, with what choosing Easy does (its crosshair), as the menus always ask for a difficulty before a mission's first level; a level select after playing keeps the difficulty and crosshair played with. A save made before this change, from a level started those ways, keeps the crosshair off: Always, or the game's Options, Controller, shows it.

### Bug fixes

**Bug fixes** (`bug_fixes`), the checkbox at the bottom of the settings on every tab, fixes bugs of the original game, all of them with the one switch. Off changes nothing in the game. It is off by default, on with Modern, and turned on once for a player who chose Modern before the setting existed. The bugs:

- *Into the Breach* (6_2): its ladders have overlapping trigger areas, and leaving one of them made the player let go while still inside another. The player now holds on until out of all of them. No other level has ladders that overlap.
- *Your Finest Hour* (6_1): the captain runs to the first bunker until a small trigger there stops him. Pushed aside before it, he ran against the bunker's wall for good and the level couldn't end; now he stops once he is past it. He also waits there for the guns to be taken and the Germans killed, and never heard of either if it was done before he got there; now he does. The log says `bug fix:` when either happens.
- Soldiers firing through doors: the game's bullets start at the gun's muzzle, so a soldier whose gun poked through a door or a wall could shoot the player through it. Such a bullet now starts on his side, so it hits the door or the wall as any bullet does. This is only for a soldier who is behind it himself (his eyes can't see his gun's muzzle): one who fires over a parapet or round a corner shoots as before. The log says `bug fix:` for these shots.

### Subtitles

The American disc has the subtitles in Spanish, Italian and French too, though its game only shows English. **Subtitle language** (F1, Sound, or `subtitle_language`) picks the language, from the next line spoken. **Subtitles**, above it, is the game's own switch, the one in its Options: a change in either shows in the other. It stays as last set (see [What stays set](#what-stays-set)). The game shows some lines even when it is off (about a third of the English and French ones, nearly half of the Spanish and Italian ones, which include what is said in English). Spanish and Italian have text for every line. French has it only where English does, which is mostly what the Germans say: the disc has no French for most lines spoken in English, such as those in the landing craft on D-Day. The voices and menus stay English: the disc has no others.

### Crouch

The GameCube game's crouch toggles: a press crouches, the next stands. The Crouch setting (F1, Controls, or `crouch_mode` in `settings.ini`) keeps that (`toggle`, the default, which changes nothing in the game) or makes it `hold`: crouched while the crouch key or the controller's crouch button is held, standing when it's let go. Hold goes through the game's own crouch: whenever the key and the player differ, the player's update gets the press it would toggle with, under the game's rules (only on the ground and while the player can move; under a low ceiling the player stays crouched and stands as soon as there's room). Menus, the pause screen, the settings and the window losing focus count as the key let go. In the controller's Original layout the button always toggles. With Hold, a level that starts the player crouched stands the player up unless the key is held.

Not yet: the arrow keys looking up and down while aiming with the game's controller layout 2, which pitches the aimed view with the left stick's Y (the mouse works there).

## What stays set

A setting stays as you last set it until you change it: everything in F1 and everything in the game's own Options. Starting a level (from the level select too), loading a save or starting the game again changes none of them. The game itself keeps its options in each save; the port keeps your last choice of each in `settings.ini` as well, and that wins. An option you have never changed is as the save has it.

The difficulty is the exception: it belongs to the save, as part of that playthrough. The level select starts at the difficulty of the game you are in.

## Settings

**F1** opens the settings over the game, in any menu or while playing (in a level the game's pause screen opens behind them). They work with the mouse and the keyboard; F1, Esc or Close puts them away. Each change is saved at once and applies at once, except where it says *Restart to apply*. While they are open the game gets no key or mouse input. F1 is kept for them: it can't be bound to an action.

- **Video**: pausing when the window loses focus (see [Pausing when you switch away](TECHNICAL.md#pausing-when-you-switch-away)), the preset (see [Presets and looks](TECHNICAL.md#presets-and-looks)), resolution (Native, the window's or screen's own, is recommended; the sizes listed have the picture's shape: the screen's with Widescreen, 4:3 with Original), full screen, VSync, frame limit, smooth motion, motion blur, the frame rate counter, anti-aliasing, anisotropic filtering and the graphics API (the last four at the next start), the picture's shape and HUD placement (see Resolution), and the deflicker filter, sharpening, brightness, the look and its strength (see Presets and looks).
- **Sound**: the game's own settings, the same ones as its Options screen (sound effects volume, music volume, and stereo, surround or mono): the overlay reads and changes the game's values as that screen does, so a change in either shows in the other. They stay as last set (see [What stays set](#what-stays-set)). Then the master volume, the port's own, which turns down all of the sound after the game's mix, and subtitles: on or off (the game's own setting, the same one as in its Options) and their language (see Subtitles).
- **Controls** starts with what the keyboard, the mouse and the controller share: Lean (see Lean), Crouch (toggle or hold, see Crouch), Crosshair (see Crosshair) and Button prompts (on or off: the hints during play that name a button, such as "Press E to Open Door"; they, and the menus, always name those of the device in use). Under them are two tabs, **Keyboard and mouse** and **Controller**.
  - **Keyboard and mouse**: mouse sensitivity, aim and scope sensitivity (how far the mouse turns while aiming and through a sniper scope: 1x turns as far as not aiming), inverted mouse, and every key, two for each action: click a key and press the new key or mouse button (or turn the wheel); Esc cancels, right-click removes a key, and each action and the whole list can go back to the defaults. Inverted mouse is the port's, for the mouse alone; the game's own Invert look (its Options) turns the controller's look and the mouse over too, from the next level it loads, so with both on they cancel out.
  - **Controller**: the controller found, its layout, vibration and button pictures, and for the Modern layout its sensitivities, dead zone, inverted look, sticks and buttons (see [Controllers](#controllers)).
- **Bug fixes**, at the bottom of every tab: see [Bug fixes](#bug-fixes).
- **Cheats**: switches for the game's own cheat flags (`g_cheats`), named as the GameCube's Bonus screen names them, in its order, each tooltip giving the password that unlocks it there (`pc/main/cheat_list.hpp`): MOHton Torpedo (BIGBOOMER: bullets fly slowly as glowing torpedoes, no muzzle flashes, grenades blow up with another effect), Silver Bullet (SILVERSHOT: any hit kills an enemy), Bullet Shield (REFLECTOR: bullets glance off a sphere round the player in sparks; explosions and bullets fired from inside it still hurt; the pause screen's code B B R L Y X also turns it on or off for the level), Perfectionist (FLAWLESS: any bullet or explosion kills the player), Invisible Enemy (HIDENSEEK: soldiers, allies too, drawn see-through; their helmets and weapons show), Achilles Head (HEADSUP: soldiers hurt only by hits to the head or neck), Rubber Grenades (BOUNCE), Men With Hats (MADHATTER: random static objects of the level in place of helmets, from a level's load), Snipe-o-Rama (SUPERSHOT: aiming any weapon hides it and zooms as a sniper rifle, Zoom in and Zoom out changing it); then three the original has no way to turn on from its menus: slow motion on jump (secret 9, which has no password and which the Bonus screen leaves out), invincible (the pause screen's code B L B R Y L X Down turns it on and off for the level: Backspace Q Backspace E Y Q X Down with the default keys) and infinite ammunition. A switch takes effect at the next game update and is set again after each, so a level's start (which sets the flags from the Bonus screen's choices: `SetGlobalCheatStructure`) doesn't undo it; turning one off gives the game its own values back (the Bonus screen's, which also ends the pause screen's invincibility). The game's own passwords and Bonus screen work as on the GameCube, beside the switches: a cheat on in either is on. **Give ammo** fills every weapon the player carries (its reserve to the most it holds, and its clip) and **Full health** fills the health bar, in a level. The **level select** starts a campaign level as `--level` does (later stages of a mission with full health and 20 rounds for each weapon): the game starts again, as at a reset, and the game in progress is left, but its options go along: the difficulty and everything in its Options as they are at that moment. It lists the levels under their missions in the order they're played ("Mission 1: D-Day", "1. Your Finest Hour"), named as the game's mission log names them: the port reads them at start-up from that screen's text (`missionlog.scr` in `data/shell/shell.viv`) and shows the level codes (`6_1`) if it can't. **Start** takes a second click, and forgets the first when the overlay closes, another tab is opened or 5 seconds pass. It waits while the game is saving to the memory card: Aurora's card calls finish at once, but a save is several of them, so the port's wrappers of the calls that change the card (`pcCARDBusy`, pc/card.h) count the card busy for 2 seconds after each, and Start stays greyed with a note until then. The cheats aren't saved in `settings.ini`: they are off when the game starts, and carried over the restarts at each level's end. With all of them off the game runs exactly as without them.

They are kept in `settings.ini` in the user folder, one `key = value` per line, which can be edited by hand too:

| Key | Values | |
|---|---|---|
| `disc` | a path | the disc image, set when you choose one |
| `resolution` | `original`, `896`, `1344`, `1792` (2x to 4x the original), `720`, `1080`, `1440`, `2160`, a height, or `window` | how sharp the picture is drawn (see [Resolution](TECHNICAL.md#resolution)) |
| `fullscreen` | `on`, `off` | kept from the last run: Alt+Enter changes it (on the first time) |
| `vsync` | `on`, `off` | wait for the display (on by default) |
| `fps` | `display`, a number from 30 to 1000, or `max` | the frame limit (the display's refresh rate by default) |
| `smooth_motion` | `on`, `off` | `--smooth-motion`, `--no-smooth-motion` (on by default) |
| `motion_blur` | `off`, `low`, `high` | the view blurred as it turns or moves (off by default; see [Presets and looks](TECHNICAL.md#presets-and-looks)) |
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
| `audio_output` | `shared`, `exclusive`, `sdl` | `--audio-output` (see [Sound](TECHNICAL.md#sound); `shared` by default) |
| `mouse_sensitivity` | 0.1 to 20 | 0.022 degrees a count for each unit (1.5 by default) |
| `aim_sensitivity` | 0.05 to 2 | how far the mouse turns while aiming, times its turn when not aiming (0.75 by default) |
| `scope_sensitivity` | 0.05 to 2 | the same through a sniper scope, at any zoom (0.75 by default) |
| `invert_mouse` | `on`, `off` | the mouse alone; the game's own Invert look flips it too |
| `keyboard_layout` | `classic`, `nolean` | Lean: while aiming, strafing leans, as on the GameCube (the default), or the player walks (`nolean`) |
| `crouch_mode` | `toggle`, `hold` | the crouch key and the controller's crouch button toggle, as on the GameCube (the default), or crouch while held |
| `pad_layout` | `modern`, `original` | the controller's layout (see [Controllers](#controllers)); Classic at the first start sets `original` |
| `pad_sensitivity` | 0.25 to 4 | how fast the stick turns: 1 is the GameCube's top speed (1.5 by default) |
| `pad_aim_sensitivity`, `pad_scope_sensitivity` | 0.1 to 2, 0.1 to 4 | the same while aiming (0.75) and through a sniper scope (1), times the game's own slowing |
| `pad_deadzone` | 0 to 40 | the sticks' dead zone, in percent (12 by default) |
| `pad_invert` | `on`, `off` | the controller's look alone; the game's own Invert look turns it over too |
| `pad_sticks` | `default`, `southpaw` | left moves and right looks, or the other way round |
| `pad_vibration` | 0 to 100 | how hard it shakes (50 by default), with the game's own Vibration on |
| `controller_buttons` | `auto`, `xbox`, `playstation`, `nintendo`, `gamecube` | the button pictures; `auto` follows the controller |
| `button_prompts` | `on`, `off` | hints during play that name a button (on by default). They name those of the device in use |
| `pause_on_focus_loss` | `on`, `off` | open the pause screen when the window loses focus (on by default) |
| `aspect` | `fill`, `original` | Picture shape: Widescreen (`fill`, the default) or Original (4:3) |
| `hud` | `edges`, `center` | HUD placement on a wider screen: at its edges (the default) or as in 4:3 |
| `crosshair` | `original`, `always` | Crosshair: Classic (`original`, the default) or Always |
| `bug_fixes` | `on`, `off` | fixes for the original's own bugs (off by default; on with Modern) |
| `effects_volume`, `music_volume` | `1` (silent) to `7` | the game's own options, as last set in its Options or the settings. The game writes these and the next three rows; one that is missing is as the save has it |
| `sound_mode` | `stereo`, `surround`, `mono` | the same |
| `subtitles`, `game_invert_look`, `game_crosshair`, `game_vibration`, `game_cook_grenades` | `on`, `off` | the same |
| `game_controller_layout`, `game_controller_buttons` | `1` to `9`; 52 numbers | the same: the controller layout, and the custom ones' buttons |
| `subtitle_language` | `english`, `spanish`, `italian`, `french` | the subtitles' language (`english` by default) |
| `experience` | `modern`, `classic` | the first start's choice; the game writes it, and asks again if it is missing |
| `window_x`, `window_y`, `window_width`, `window_height` | pixels | the window's place and size, kept from the last run. A window that was on a monitor that isn't there any more opens on the main one |

A value the port can't use is reported when it starts and the default is used. Command-line options (`--help` lists them) override the file for that run. The port writes `disc_check` and `disc_accepted` itself: they remember the disc check.

Full screen is borderless, on the monitor the window is on. The window is DPI-aware per monitor, so Windows doesn't scale it up and blur it on high-DPI screens.

## Multiplayer maps alone

The game's eight deathmatch maps can be played alone. Choose Multiplayer on the main menu, press START (P) in Player 1's window to join, choose PLAY on the dossier, set up the match (map, weapon set, time and kill limits) and choose PLAY. The original needs two to four players on one screen and waits for a second; the port lets one player start, and draws the match on the whole screen like the campaign, with the HUD at the screen's edges and the wide pass. The match is the game's own: the original has no computer players, so a lone player has the map to himself and scores only by losing points to his own grenades and rockets. It ends at its time limit (TIME), or with QUIT on the pause screen, which goes to the battle report and from there to the match settings or the main menu. With two or more controllers, split screen is the original's and unchanged, but it isn't a port feature and isn't tested.

## Where files are kept

Everything is in the user folder, `%APPDATA%\Medal of Honor Frontline` (or the folder given with `--user DIR`):

| File | |
|---|---|
| `USA\Card A` | the memory card: your saved games |
| `USA\Card A\_deleted` | saves the game deleted or saved over, kept in case one is wanted back |
| `settings.ini` | settings (above) |
| `bindings.ini` | keys, mouse buttons and the controller's buttons |
| `gamecontrollerdb.txt` | yours, if you add one: mappings for controllers SDL doesn't know |
| `logs\moh_frontline.log` | the log of the last run; `moh_frontline.1.log` to `.4.log` are the runs before it |
| `logs\crash-DATE-TIME.dmp` | a crash dump, written when the game crashes; the newest five are kept |

The memory card is a folder of GCI files, as Dolphin keeps one (`69-GMFE-MOHFLx000.gci` is a saved game, `69-GMFE-MOHFLprefs.gci` says which one to load at start), and the saves are written as the original writes them, in the GameCube's byte order: the save of a scripted run is byte for byte the original's in Dolphin, but for the file's date and a few header bytes. To move saves between the port and Dolphin, copy both files to or from Dolphin's `GC\USA\Card A` folder in its user folder (with Slot A set to a GCI folder, the default in recent versions). The port still reads the saves it wrote before, in its own byte order, and writes them the GameCube's way the next time the game saves.

---

## Command-line options

`moh_frontline.exe --help` lists every option, and `--version` prints the version. Most are for test runs (see [TESTING.md](TESTING.md)); those a player may want:

- `DISC_IMAGE` (or the environment variable `MOH_FRONTLINE_DISC`): the disc image to play, instead of the remembered one. `--verify-disc IMAGE` checks it and exits.
- `--user DIR`: keep the saves, settings and keys in DIR instead of `%APPDATA%\Medal of Honor Frontline`.
- `--fullscreen`, `--window-size WxH`, `--resolution R`, `--aspect fill|original`, `--hud edges|center`: the window and the picture.
- `--backend auto|d3d12|vulkan`, `--msaa 1|4`, `--aniso N`, `--no-vsync`, `--fps N|display|max`, `--smooth-motion`, `--no-smooth-motion`: graphics and frame rate.
- `--mouse-sensitivity N`, `--aim-sensitivity N`, `--scope-sensitivity N`, `--invert-mouse`, `--prompts auto|keyboard|gamecube`: the mouse and the button prompts.
- `--audio-output shared|exclusive|sdl`, `--audio-buffer MS`, `--audio-stats`: the sound output.
- `--no-pause-on-focus-loss`: keep playing when the window loses focus.

An option overrides `settings.ini` for that run only.
