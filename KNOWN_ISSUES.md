# Known issues

What is known not to work yet, or hasn't been tried. The port is in early development: expect problems, and please [report them](README.md#reporting-a-problem), even ones listed here if they look worse than described.

## The whole game

- No person has played the game through on the port yet, and nothing has been compared by eye or ear with the original. Scripted test runs start every campaign level and play a few minutes of each, change level, die, restart, save and load, and the decompilation's recorded routes through the levels match the original's game state in Dolphin; that is all.
- The `.exe` isn't signed yet, so Windows' SmartScreen may warn about it (More info, Run anyway) and Smart App Control may block it. It will be signed before version 1.

## Disc images

- Tested: `.iso`, `.gcm`, `.rvz`, `.wia`, `.gcz` and `.ciso`. The file dialog also offers `.wbfs`, `.tgc` and `.nfs`, which the disc library reads but which haven't been tried.
- Only the US disc, revision 0 (`GMFE69`). Other regions and revisions aren't supported.

## Saves

- Each file on the memory card is written whole or not at all (to a temporary file, then renamed), so a crash or power cut never leaves a half-written file. A save is several files, though, written one after another as on the GameCube: if the game is stopped part way through, the save it was writing can be left unfinished, and the game then calls it corrupt and offers to delete it (Enter continues, Esc deletes), as the original does when a memory card is pulled out during a save.
- Saving over an existing save deletes the old one first and then writes the new one, as the original does. If the game is stopped in between, the old save is in `USA\Card A\_deleted` in the user folder: copy it back to `USA\Card A` to restore it.
- An interrupted save can leave a file named `….gci.tmp-…` in `USA\Card A`. The game ignores it, and it can be deleted.
- If a `.gci` file in `USA\Card A` is damaged (the wrong size, or a broken header), the game says the whole memory card is damaged and offers to go on without saving. Nothing on the card is changed, and the log (`logs\moh_frontline.log`) names the file: move it out of the folder to use the card again.

## Controls

- Version 1 is for the keyboard and mouse. A controller works through the game's own button layouts, but nothing about it is tested, and it can't be rebound or adjusted (no dead zones). Full controller support comes after version 1.
- Crouch toggles, as on the GameCube; there is no hold-to-crouch yet.
- With the game's controller layout 2, the arrow keys don't pitch the view while aiming (the mouse does).

## Multiplayer

- The eight deathmatch maps can be played alone, but the original has no computer players, so the map is empty.
- Split screen (two to four players on one screen with controllers) is the original's and unchanged, but it isn't a feature of the port and isn't tested.

## Picture

- Only one graphics card has been tried: an NVIDIA RTX 2080. Intel and AMD graphics are untested. Every level runs with no errors from the graphics library's own checks on Direct3D 12 and Vulkan and on Windows' software renderer, and the pictures match between them, which catches most mistakes other drivers would reject. If the game misbehaves on your card, try the other graphics API (F1, Video, Graphics API).
- The driver-level checks of Direct3D 12's debug layer haven't been run (they need Windows' optional Graphics Tools). Vulkan's validation layer has: it reports only something in the graphics library, not the port.
- Widescreen is being tested: by default the picture is 4:3 with black bars on a wider screen. Picture shape: Fill (F1, Video, or `aspect = fill` in `settings.ini`) fills the screen; it becomes the default once it has been played and checked. There is no field-of-view setting yet.
- The very first start of a new install shows about a second of black while the shaders compile. A drawing state the test runs never met would still be compiled the first time it is needed, which can hitch one frame.

## Sound

- Sound plays but hasn't been checked by ear.
- When the PC is very busy (other games running), the sound can break up: about one gap of 10 to 20 ms every 10 to 30 seconds, when the game itself is held up. With nothing else heavy running, none were found in testing.
- The exclusive sound mode (`audio_output = exclusive`) is new and less tested; if the sound breaks up, go back to `shared`. Bluetooth headphones haven't been tried.
- In heavy fire the sound can clip: the original's mixer does the same.

## Starting the game

- The Visual C++ runtime prompt has been tested up to running Microsoft's installer, but not yet on a PC that lacks the runtime.
- Starting a level or a match from the menus freezes the picture for about a second and a half while the menu music fades out. The original does the same: it waits for the fade before leaving the menus.
- From a terminal, the prompt comes back before the game's output, since the game is a Windows program; in PowerShell add `| Out-Host` to wait for it.

## Performance

- The performance targets (140 fps or more on a 15 W laptop, 500 or more on a mid-range desktop) are goals: so far only one desktop has been measured.

## Fixed

- Faint lines through the movies.
- A console window opening with the game.
- The right mouse button acting as the middle one, and the middle as the right (aim was on the middle button).
- Binding a mouse button by clicking it in Settings, Controls: the left button started listening again, and the right button removed the key at once.
- A magenta wedge past the sky's edge with Picture shape: Fill on very wide or tall windows.
- A disc image cut short or damaged crashed the game when it read the missing part; the game now says the image can't be read.
- A damaged shader cache (`pipeline_cache.db`) could stop the game; damaged entries are now skipped.
- `settings.ini` and `bindings.ini` saved by Notepad in UTF-16 or with a byte order mark lost their first line or all of it; both are now read. A settings file the game couldn't read (locked by another program) was replaced with the defaults; it is now left alone.
- If the user folder couldn't be written, the game quit at the end of every level.
