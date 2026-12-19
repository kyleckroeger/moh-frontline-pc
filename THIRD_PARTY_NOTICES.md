# Third-party notices

The Medal of Honor: Frontline PC Port is built with the software below. The full license texts are in the
`licenses` folder next to this file; the build copies both into `build/windows/moh-frontline`, next to the
`.exe`.

*Medal of Honor* is a trademark of Electronic Arts. This is an unofficial fan project, not affiliated with or
endorsed by Electronic Arts or Nintendo. No game data is included: the port reads it from your own copy of the
game.

## What ships

**DLLs next to the `.exe`:**

| File | Component | Version | License | License text |
|---|---|---|---|---|
| `SDL3.dll` | [SDL](https://libsdl.org) | 3.4.20 | zlib | `SDL3.txt` |
| `webgpu_dawn.dll` | [Dawn](https://dawn.googlesource.com/dawn), [encounter's build](https://github.com/encounter/dawn) | v20260807.225922 | BSD-3-Clause, with third-party parts (see below) | `Dawn.txt` |
| `dxcompiler.dll` | [DirectX Shader Compiler](https://github.com/microsoft/DirectXShaderCompiler) | 1.9.0.1 | University of Illinois/NCSA (LLVM), with third-party parts | `DirectXShaderCompiler.txt` |
| `dxil.dll` | Microsoft's DXIL signing library, from the DirectX Shader Compiler release | 1.8.2502.11 | Microsoft's redistribution terms (see below) | |
| `nod.dll` | [nod](https://github.com/encounter/nod), disc image reader | v2.0.0-alpha.12 | MIT or Apache-2.0 (MIT used) | `nod.txt` |
| `png16.dll` | [libpng](https://github.com/pnggroup/libpng) | 1.6.58 | libpng (PNG Reference Library License v2) | `libpng.txt` |
| `zlib1.dll` | [zlib-ng](https://github.com/zlib-ng/zlib-ng) | 2.3.3 | zlib | `zlib-ng.txt` |

**Linked into the `.exe`:**

| Component | Version | License | License text |
|---|---|---|---|
| [Aurora](https://github.com/encounter/aurora), GameCube APIs on modern graphics, with the port's patch | f77492f | MIT | `Aurora.txt` |
| Aurora's memory card code, based on [kabufuda](https://github.com/AxioDL/kabufuda) | | MIT | `Aurora.txt` |
| Aurora's `SRAM.hpp`, modified from [libogc](https://github.com/devkitPro/libogc) | | zlib | `libogc.txt` |
| [magic_enum](https://github.com/Neargye/magic_enum), in Aurora's headers | 0.9.8 | MIT | `magic_enum.txt` |
| [Abseil](https://github.com/abseil/abseil-cpp) | 20240722.0 | Apache-2.0 | `abseil.txt` |
| [Dear ImGui](https://github.com/ocornut/imgui) (with its stb_truetype, stb_rect_pack and stb_textedit, and the ProggyClean font) | 1.91.9b (docking) | MIT | `imgui.txt` |
| [FreeType](https://freetype.org) | 2.14.3 | FreeType License (FTL) | `FreeType-FTL.txt` |
| [{fmt}](https://github.com/fmtlib/fmt) | 12.1.0 | MIT (with an exception for binaries) | `fmt.txt` |
| [xxHash](https://github.com/Cyan4973/xxHash) | 0.8.3 | BSD-2-Clause | `xxHash.txt` |
| [Zstandard](https://github.com/facebook/zstd) | 1.5.7 | BSD-3-Clause (of BSD or GPLv2) | `zstd.txt` |
| [SQLite](https://sqlite.org) | 3.51.3 | Public domain | |
| [Tracy](https://github.com/wolfpld/tracy) client, built with profiling off | 0.14.1 | BSD-3-Clause | `Tracy.txt` |
| [JSON for Modern C++](https://github.com/nlohmann/json) | 3.12.0 | MIT | `nlohmann_json.txt` |
| mpeg2decode, the MPEG Software Simulation Group's MPEG-2 decoder, which the game's movie decoder is adapted from | | MSSG notice (see below) | `mssg-mpeg2decode.txt` |
| fdlibm, Sun's maths library as the GameCube's C library (MSL) builds it, which the port's maths functions are ported from | 5.3 | Sun's notice: keep it | `fdlibm.txt` |
| LLVM's libc++, libc++abi, libunwind and compiler-rt, from [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) | LLVM 23.1.8 | Apache-2.0 with LLVM Exceptions | `LLVM.txt` |
| The MinGW-w64 runtime and winpthreads, from llvm-mingw | | Mostly public domain; parts need their notices kept | `mingw-w64-runtime.txt`, `winpthreads.txt` |

The game code itself is compiled from the [moh-frontline-decomp](https://github.com/kyleckroeger/moh-frontline-decomp)
decompilation, which is dedicated to the public domain under CC0 1.0, except the MPEG-2 decoder files above.

## Obligations

- **Keep the notices with every copy.** The BSD, MIT, zlib, libpng, NCSA, FreeType and MinGW-w64 licenses ask
  that binary copies carry the copyright notice and license text in their documentation. This file and the
  `licenses` folder do that; a release zip must include both.
- **Apache-2.0 (Abseil):** include the license text, and any NOTICE file the component has (Abseil has none). The
  LLVM runtime's "LLVM Exceptions" waive the notice requirement for compiled binaries, but the text is included
  anyway.
- **FreeType credit line**, which the FTL requires in the documentation: Portions of this software are copyright
  © 2026 The FreeType Project (https://freetype.org). All rights reserved.
- **zlib (SDL, zlib-ng, libogc):** don't misrepresent the origin; altered sources must be marked as altered.
  Aurora's `SRAM.hpp` says it is modified.
- **No endorsement:** BSD-3-Clause (Dawn, Zstandard, Tracy) and NCSA (DXC) forbid using their authors' names to
  promote the port.
- **MSSG notice:** keep the disclaimer. It also warns that MPEG-2 implementations were subject to patent royalties;
  the MPEG-2 video patents have since expired.
- **fdlibm:** keep Sun's notice, which `fdlibm.txt` and `pc/sdk/msl/math.cpp` carry.
- **Dawn's third-party parts.** `webgpu_dawn.dll` also contains code from Dawn's `third_party` folder (among
  them Abseil, SPIRV-Tools, SPIRV-Headers and the Vulkan headers and utility libraries, under Apache-2.0 and MIT)
  and Tint. The prebuilt package ships no license files for them, so `Dawn.txt` has only Dawn's own license.
  Before a public release, the texts for exactly what that build contains have to be collected from Dawn's source
  at the same version.
- **`dxil.dll`** is a Microsoft binary, not open source. The DirectX Shader Compiler's releases allow it to be
  redistributed with applications under the Microsoft license that comes in the release zip. Its text has to be
  added here from the release this `dxil.dll` came from before a public release.

## Not shipped

Build tools (CMake, Ninja, Python, llvm-mingw's compilers) and test-only code are not part of a release. The
decompilation's GameCube SDK sources are not used: the port has its own `pc/sdk`.
