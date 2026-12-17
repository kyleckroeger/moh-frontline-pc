# Medal of Honor: Frontline PC Port

A native Windows port of *Medal of Honor: Frontline* (GameCube, 2002), built from source using the [moh-frontline-decomp](https://github.com/kyleckroeger/moh-frontline-decomp) decompilation.

The goal is the best way to play the game: very high frame rates, fast loading, and the mouse, keyboard, and settings you would expect from a PC game.

> **Status: early development, not yet playable.** The game builds as a native Windows program, boots from your own disc image, and runs its menus and the opening of the first mission. Sound is new and has not been tried on Windows yet, and most of the game is untested.

## You need your own copy of the game

This repository contains no game data and never will. The port will read assets at runtime from your own copy of the US GameCube release (`GMFE69`).

## Planned features

- Mouse and keyboard controls with raw input and no acceleration
- A sensitivity slider that behaves the same at any frame rate
- Fully remappable keybinds, with mouse buttons and wheel support
- A dedicated grenade button and direct weapon-slot keys
- FOV control, widescreen and ultrawide support, and a correctly anchored HUD
- Full controller support, including rebinding and dead zones
- Standard video and audio settings: resolution, window mode, VSync, frame limit, anti-aliasing, and volume levels

A very long-term dream, if it turns out to be possible at all, is online co-op so up to four friends can play the campaign together. It is not planned work.

## Performance targets

These are goals, not measurements. Nothing has been benchmarked yet.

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

## Repository layout

| Path | Contents |
|---|---|
| `extern/decomp` | The decompilation, pinned as a submodule |
| `extern/aurora` | Aurora, pinned as a submodule |
| `pc/main` | The executable: window, disc, sound output, keyboard, crash reports, and options for scripted test runs |
| `pc/sdk` | GameCube SDK code Aurora doesn't provide: OS threads, mutexes, message queues and alarms, video timing, disc reads, controller sampling, memory cards, and the audio mixer (AX) |
| `pc/patches` | Changes to game source that only the PC needs, one patch per file |
| `cmake` | The Windows toolchain file, and headers that let Aurora build with MinGW |
| `tools/game_src.py` | Generates the copy of the game source that the port compiles: `long` spelled `int` to match Aurora's SDK types, and the port's patches applied |
| `tools/gen_sources.py` | Builds the list of game source files to compile from the decomp's port manifest |
| `tools/sync_decomp.py` | Updates `extern/decomp`, lists what changed and runs the checks. It never commits or pushes |
| `tools/compile_check.py` | Checks that every game file compiles, in seconds |
| `tools/layout_check.py` | Checks that structs read straight from game files keep the GameCube's layout on 64-bit Windows |
| `tools/proto_check.py` | Finds calls whose declaration doesn't match the function in a way that breaks on 64-bit |
| `tools/sdk_surface.py` | Lists every GameCube SDK function and global the game uses, and what provides each one on PC |
| `pc/sdk_surface.tsv` | That list |

`sdk_surface.py` reads the original executable, so it needs your own copy of the game: pass `--elf` with the path to `Moh2RelGC.elf`, which the decomp's `tools/import_disc.py` extracts.

## Building

The port is a 64-bit Windows program, cross-compiled from WSL with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw). Clone with submodules (`git clone --recursive`, or `git submodule update --init` in an existing clone). You need CMake 3.25+, Ninja and Python 3 in WSL, and llvm-mingw unpacked as `build/tools/llvm-mingw` (or set `LLVM_MINGW` to its folder).

```sh
cmake -S . -B build/windows -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/windows-x64.cmake
ninja -C build/windows -j4
ctest --test-dir build/windows
python3 -m unittest discover -s tests
```

The build fills `build/windows/moh-frontline` with the `.exe` and its DLLs. Copy that folder to a Windows drive and run it from PowerShell with the path to your disc image (`--help` lists the options):

```powershell
.\moh_frontline.exe "C:\path\to\disc image.iso"
```

The `.exe` isn't signed, so Windows' Smart App Control may block it.

## Medal of Honor: Rising Sun

A port of *Rising Sun* is planned after this one. It will share the platform layer where that makes sense, but it has its own decompilation and will have its own repository.

## Disclaimer

This is an unofficial fan project, not affiliated with or endorsed by Electronic Arts or Nintendo. *Medal of Honor* is a trademark of Electronic Arts.
