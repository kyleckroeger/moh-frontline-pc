# Building from source

The port is a 64-bit Windows program, cross-compiled on Linux or WSL with
[llvm-mingw](https://github.com/mstorsjo/llvm-mingw). No game data is needed to build it.

## What you need

- CMake 3.25 or later, Ninja and Python 3.
- llvm-mingw release [20261215](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215)
  (`llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64.tar.xz`), unpacked as `build/tools/llvm-mingw`, or set `LLVM_MINGW`
  to its folder.
- The submodules: clone with `git clone --recursive`, or run `git submodule update --init` in a clone.

## Build

```sh
cmake -S . -B build/windows -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/windows-x64.cmake
ninja -C build/windows -j4
```

The build fills `build/windows/moh-frontline` with `moh_frontline.exe`, its DLLs, `THIRD_PARTY_NOTICES.md` and the
`licenses` folder; `moh_frontline.debug` beside the `.exe` holds its debug info, for crash backtraces. Copy the folder
to a Windows drive and run `moh_frontline.exe`, as in the [README](../README.md).

`python3 tools/package.py` turns that folder into the release zips in `build/package`. The GitHub workflow
(`.github/workflows/build.yml`) builds every push the same way, and a version tag `vX.Y.Z` makes a draft release
with the zips.

## How the source is laid out

- `extern/decomp`: the [decompilation](https://github.com/kyleckroeger/moh-frontline-decomp), a submodule. The port
  doesn't compile it directly: CMake runs `tools/game_src.py prepare`, which copies its game source to `build/gen/game`
  with C's `long` spelled `int` (Aurora's SDK types) and the port's patches from `pc/patches` applied. To change
  game code, edit `build/gen/game`, then `python3 tools/game_src.py save src/game/FILE.cpp` writes the patch.
- `extern/aurora`: [Aurora](https://github.com/encounter/aurora), a submodule; CMake applies the port's changes,
  `pc/aurora/aurora.patch`.
- `pc/main`: the executable: window, disc image, sound output, keyboard and mouse, settings and the settings overlay.
- `pc/sdk`: the GameCube SDK parts Aurora doesn't provide (threads, timing, disc reads, the audio mixer, the
  GameCube C library's maths).
- `pc/licenses`, `pc/release`: licence texts and `PLAYING.txt` for the release zip.
- `cmake`: the Windows toolchain file and headers Aurora needs to build with MinGW.
