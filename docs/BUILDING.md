# Building from source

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

## The game source overlay

The port doesn't compile `extern/decomp` directly. `tools/game_src.py prepare` (run by CMake) writes a copy to `build/gen/pristine` with C's `long` spelled `int` (Aurora's SDK types), and `build/gen/game`, the same with the port's patches from `pc/patches` applied: that is what is compiled. To change game code, edit `build/gen/game`, then `python3 tools/game_src.py save src/game/FILE.cpp` writes the patch (`status` lists unsaved edits). Never edit `extern/decomp` for the port. A static or global a patch adds must be `PC_HOST_STATIC` (see [Golden fingerprints](TESTING.md#golden-fingerprints)), and game logic stays as on the GameCube unless it is an option that is off by default. `tools/sync_decomp.py` brings in a newer decomp and runs the checks.

Aurora's changes are `pc/aurora/aurora.patch`, which CMake applies to `extern/aurora`; after editing there, save it with `git -C extern/aurora diff > pc/aurora/aurora.patch`.

## Release package

`python3 tools/package.py` turns the release folder into the zips a release ships, in `build/package`:

- `moh-frontline-VERSION-COMMIT-windows-x64.zip`: a folder of that name holding `moh_frontline.exe`, its DLLs, `initial_pipeline_cache.db`, `PLAYING.txt` (from `pc/release`), `LICENSE.txt`, `THIRD_PARTY_NOTICES.md` and the `licenses` folder. About 21 MB (49 MB unzipped). No game data, and no `settings.ini` or `bindings.ini`: the game writes those in the user folder on its first run.
- `moh-frontline-VERSION-COMMIT-windows-x64-debug.zip`: `moh_frontline.debug`, about 19 MB, for symbolising a player's crash backtrace or dump: unzip it next to that release's `.exe`.

To cut a release, follow [RELEASE_CHECKLIST.md](../RELEASE_CHECKLIST.md). VERSION is `PC_VERSION_STRING` in `pc/main/version.h`; COMMIT is the commit, which the `.exe` carries too (the log's first line, `--version`). The tool refuses an `.exe` built from another commit than the one checked out, warns if it was built with uncommitted changes, checks that every DLL the `.exe` and its DLLs load is in the folder or comes with Windows (or is the Visual C++ runtime), and checks that the runtime check runs before anything needs the runtime (see Starting the game).

## Automatic builds

GitHub Actions builds every push and pull request the same way (`.github/workflows/build.yml`): the `.exe` is cross-compiled on Linux with the same llvm-mingw, checked against its SHA-256, and the Python tests run there. The test programs it builds are Windows programs, so `ctest` runs them on a Windows runner. Each run keeps the release folder as a downloadable artifact, for 7 days on `main` and 3 on other branches, and on `main` `moh_frontline.debug` separately for 7 days: artifacts count against the repository's storage. Started by hand (Actions, Build, Run workflow) or for a version tag, the run also builds the release zips (Release package below) and keeps them 14 days; a tag `v*` then makes a draft release on the Releases page with them, once the tests pass, to check and publish by hand. No game data is involved. If the decomp submodule's repository is ever made private, add a repository secret `DECOMP_TOKEN` holding a token that can read it.

## Repository layout

| Path | Contents |
|---|---|
| `extern/decomp` | The decompilation, pinned as a submodule |
| `extern/aurora` | Aurora, pinned as a submodule |
| `pc/main` | The executable: window, disc (finding, choosing and checking it), sound output, keyboard and mouse, `settings.ini`, the log file, crash reports and dumps, and options for scripted test runs |
| `pc/sdk` | GameCube SDK code Aurora doesn't provide: OS threads, mutexes, message queues and alarms, video timing, disc reads, controller sampling, and the audio mixer (AX). For memory cards it only passes the disc's game and maker codes to Aurora, which does the rest. Also the GameCube C library's maths (`sin`, `pow`, `sqrt` and the rest), so game code gets the original's results to the last bit |
| `pc/patches` | Changes to game source that only the PC needs, one patch per file. A static a patch adds is `PC_HOST_STATIC` (see [Golden fingerprints](TESTING.md#golden-fingerprints)) |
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
| `tools/monkey.py` | Chaos and soak tests: plays the game with random but plausible input, seeded and replayable, and reports crashes, hangs, the log's errors, bad player state, leaks and sound underruns (see [Chaos and soak tests](TESTING.md#chaos-and-soak-tests)). `tools/monkey_window.ps1` resizes, moves and minimises its window meanwhile |
| `tools/trace_compare.py` | Compares two parity traces (`--trace`, or the original's in Dolphin's log), lined up at level starts: integers and events exactly, floats within tolerances, with the first difference in context. `--legacy` compares the decomp's older TRACE logs |
| `tools/msl_math_vectors.py` | Runs the original executable's maths functions in a small Gekko interpreter and writes their results as test values for the port's (`pc/sdk/tests/msl_math_vectors.inc`) |
| `tools/picture_check.py` | Compares the frames the player sees at chosen updates of the parity routes with the original's in Dolphin (see Pictures and sound against the original) |
| `tools/sound_check.py` | Compares which sounds start and stop, with pitch, volume and pan, update by update, with the original's in Dolphin (the same section) |
| `tools/restart_soak.py` | Starts the game's program again in place 200 times in one headless run and checks that private bytes, handles and graphics memory stay flat (see [TESTING.md](TESTING.md), Reproducible test runs) |
| `tools/game_flags.py` | How game code is compiled: the flags, shared by `gen_sources.py` and the checks |
| `tools/game_object.py` | The compiler launcher for game code: moves its globals into the port's own sections, for the in-place restart |
| `tools/parity_check.py` | Plays the decomp's routes on the port and compares the parity traces with the original's (see [Parity check](TESTING.md#parity-check)) |
| `tools/route_bot.py`, `tools/level_map.py`, `tools/level_plot.py` | The route bot (`pc/parity/bot.cpp`): full-level routes for the parity set, and maps of a level for planning them |
| `tools/bench.py` | Benchmarks: CPU and GPU time per frame in the heaviest levels, and level load times (see [Benchmarks](TESTING.md#benchmarks)) |
| `tools/camera_check.py` | The smooth-motion camera's checks, from `--camera-log` files |
| `tools/frame_compare.py` | Compares two folders of `--dump-frames` pictures within a tolerance |
| `tools/golden.py` | Plays every campaign level with a fixed script and checks that game state stays the same, frame by frame, against `tests/golden` (see [TESTING.md](TESTING.md#golden-fingerprints)) |
| `tools/bad_input_check.py` | Feeds the game bad inputs that once crashed it (a disc image cut short or locked, a damaged shader cache, a user folder it can't write at a level's end, bad options) and checks each ends in a message, not a crash |
| `tests/golden` | The golden fingerprints: per level, hashes of game state from a lockstep run (no game data) |
| `tools/profile_report.py` | Reads a `--profile` file: CPU time per thread and each busy thread's hottest stacks, with function names and source lines |
| `pc/sdk_surface.tsv` | That list |
| `tools/make_icon.py` | Draws the icon, `pc/main/moh_frontline.ico`: a worn, bevelled silver star on black, from geometry alone, no game artwork. Replace the `.ico` to use your own |
| `tools/package.py` | Builds the release zips from the build's release folder (see [Release package](#release-package)) |
| `tools/pipeline_seed.py` | Adds the pipelines test runs used to `pc/aurora/initial_pipeline_cache.db` (see [Graphics](TECHNICAL.md#graphics)) |
| `pc/release/PLAYING.txt` | The short "how to start" text in the release zip |
| `docs` | These documents: building, settings, how the port works, testing |
| `RELEASE_CHECKLIST.md` | The steps to cut a release, and the fresh-Windows test |
| `tools/release_smoke.ps1` | Smoke-tests a release zip in a fresh folder on Windows: `--version`, `--verify-disc` and a short headless run (see `RELEASE_CHECKLIST.md`) |
| `.github/workflows/build.yml` | The automatic build on GitHub (see [Automatic builds](#automatic-builds)) |
| `THIRD_PARTY_NOTICES.md` | The third-party software in a release, its licenses and what they ask of a release |

`sdk_surface.py` reads the original executable, so it needs your own copy of the game: pass `--elf` with the path to `Moh2RelGC.elf`, which the decomp's `tools/import_disc.py` extracts.

