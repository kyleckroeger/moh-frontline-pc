# Medal of Honor: Frontline PC Port

An unofficial native Windows port of *Medal of Honor: Frontline* (GameCube, 2002). The game's own code, from the
[moh-frontline-decomp](https://github.com/kyleckroeger/moh-frontline-decomp) decompilation, is compiled for 64-bit
Windows and drawn through [Aurora](https://github.com/encounter/aurora): no emulator.

## Features

- **Extraordinarily high frame rates.** Uncapped, or locked to your monitor's refresh rate (120, 144, 165, 240 Hz and
  beyond), with soldiers, vehicles and the camera moving smoothly between the game's 60 updates a second. Hundreds of
  frames a second on a modern PC.
- **Native widescreen.** Fills 16:9, 16:10 and ultrawide screens with more of the world in view, never stretched, with
  the HUD at the screen's edges. The original 4:3 is one setting away.
- **Any resolution.** Your screen's own, up to 4K and supersampled beyond it, or the GameCube's 640x448 with crisp
  pixels; with up to 8x anti-aliasing and 16x anisotropic filtering.
- **Fully native keyboard and mouse.** Precise mouse aim with separate aim and scope sensitivity, every key
  rebindable, hold or toggle crouch, the original lean or none, and point-and-click menus.
- **Modern or Classic.** Choose at first start: a modern PC shooter feel, or the game as it played on the GameCube.
- **An in-game settings menu (F1)** for video, sound, controls and cheats, with a level select.
- **Picture extras.** Optional film looks (a black-and-white newsreel, a 1940s print, a war film), motion blur and
  brightness.
- **Your saves work with Dolphin's**, and the eight deathmatch maps can be played alone.
- **Direct3D 12 or Vulkan**, fast loading, and no emulator overhead.

**No game data is included.** The port reads everything from a disc image of your own copy of the game.

## What you need

- Windows 10 or 11, 64-bit, with a processor with FMA3 (Intel Haswell, AMD Piledriver or later) and a graphics card
  with Direct3D 12 or Vulkan.
- The Microsoft Visual C++ Redistributable (x64), 14.51 or later. Many PCs have it; if yours doesn't, the game offers
  to install it from Microsoft.
- A disc image of your own, legally obtained *Medal of Honor: Frontline* GameCube disc: the **USA** release
  (`GMFE69`, revision 0). Other regions and revisions aren't supported. Formats: `.iso`, `.gcm`, `.rvz`, `.wia`,
  `.gcz` or `.ciso`, as Dolphin or a disc dumper writes them. A good 1:1 dump is 1,459,978,240 bytes with SHA-1
  `483c0e66fddf9a7dd7a4ac1db94d14f34694071c` (the Redump hash). The game checks the game's files on the image, so a
  compressed or scrubbed image of a good dump passes too.

## Install and play

1. Download `moh-frontline-VERSION-COMMIT-windows-x64.zip` from the
   [Releases](https://github.com/kyleckroeger/moh-frontline-pc/releases) page and unzip it into a folder of its own.
2. Run `moh_frontline.exe`. It isn't signed, so Windows SmartScreen may warn about it (More info, Run anyway).
3. The first time, choose your disc image. The game checks it once (a few seconds) and remembers it.
4. The first start asks how to play: **Modern** (widescreen, hold to crouch, no lean, the crosshair always shown) or
   **Classic** (as on the GameCube: 4:3, toggle crouch, lean, the crosshair as the game shows it). Modern also fixes
   some of the original's bugs ([Bug fixes](docs/SETTINGS.md#bug-fixes)). Every part of it can be
   changed later.

**F1** opens the settings in any menu or while playing (video, sound and subtitles, controls and keys, bug
fixes, and cheats with a level select); the menus and the pause screen say so at the bottom, and a click there works too. **Alt+Enter** switches between a
window and full screen. To quit, press Esc on the main menu, or choose Quit game in the settings.

The eight deathmatch maps can be played alone: Multiplayer on the main menu, P to join as Player 1, then PLAY.

## Controls

| Action | Keys |
|---|---|
| Move | W A S D |
| Look | Mouse (the arrow keys turn too) |
| Fire / aim or scope | Left / right mouse button |
| Use (open, pick up) | E |
| Reload | R |
| Crouch | Ctrl or C |
| Jump | Space |
| Melee | Q |
| Weapons | Mouse wheel; or 1 rifle or submachine gun, 2 pistol, 3 sniper rifle or heavy weapon, 4 grenades (fire throws) |
| Zoom the sniper scope | Mouse wheel, while looking through it |
| Level the view / hint from HQ | V / Tab |
| Pause | Esc |
| Settings | F1 |

In the menus: the arrow keys or W A S D move, Enter or Space accepts, Esc or Backspace goes back and P is START; or
point and click with the mouse (right-click goes back). Every key can be changed in the settings (F1, Controls).
Controllers work too, in every menu and while playing, together with the keyboard and mouse: plug one in and use it.
Xbox, PlayStation and Nintendo controllers show their own buttons. The layout, sensitivity and buttons are in the settings
(View or F1, Controls, Controller); see [Controllers](docs/SETTINGS.md#controllers).

## Your files

Settings, keys, saves and logs are in `%APPDATA%\Medal of Honor Frontline` (paste it into Explorer's address bar):

- `settings.ini` and `bindings.ini`: the settings and keys.
- `USA\Card A`: your saved games, as Dolphin's GCI files. To move saves to or from Dolphin, copy
  `69-GMFE-MOHFLx000.gci` and `69-GMFE-MOHFLprefs.gci` to or from `GC\USA\Card A` in Dolphin's user folder.
- `logs\moh_frontline.log`: the log of the last run, and `logs\crash-DATE-TIME.dmp` if the game crashed.

## Reporting a problem

[Open an issue](https://github.com/kyleckroeger/moh-frontline-pc/issues/new/choose), say what you were doing, and
attach `logs\moh_frontline.log`. If the game crashed, attach the crash dump its message names too, zipped.

## Building from source

See [docs/BUILDING.md](docs/BUILDING.md).

## Credits and legal

- The game's code comes from the [moh-frontline-decomp](https://github.com/kyleckroeger/moh-frontline-decomp)
  decompilation project.
- Graphics run through [Aurora](https://github.com/encounter/aurora), which implements the GameCube's GX API on
  modern graphics APIs. The other software the port is built with is listed in
  [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- The port's own code is under the MIT License ([LICENSE](LICENSE)). That covers only the port's code, not the game,
  whose data comes from your own disc.

This is an unofficial fan project, not affiliated with or endorsed by Electronic Arts or Nintendo. *Medal of Honor*
is a trademark of Electronic Arts; GameCube is a trademark of Nintendo. All other trademarks belong to their owners.
