"""How the port compiles the decomp's game code: one definition, used by
gen_sources.py (written into build/gen/decomp_sources.cmake for the build) and by
the checks (compile_check.py, proto_check.py, layout_check.py).

Flags, and why each is needed:

  -DTARGET_PC              Aurora's headers switch to their PC types (s32 = int, ...)
  -include game_prelude.h  routes some SDK calls to pc/sdk wrappers (never Aurora or pc/sdk)
  -fsigned-char            MWCC's plain char is signed; gen_sources.py fails if a game
                           file is ever built with -char unsigned
  -fno-strict-aliasing     decomp code reinterprets memory through other types freely
  -fdeclspec               __declspec in decomp headers (DwiHashMap.h); not -fms-extensions,
                           which would quietly allow pointer-to-int truncating casts
  -Wno-c++11-narrowing     constant tables that put values over 127 in char arrays
  -fwrapv, -fno-delete-null-pointer-checks, -fno-strict-return
                           the code was written for a 2001 compiler: it overflows signed ints,
                           tests `this` for null, and some functions whose result nobody
                           reads have no return statement. Clang would optimise on all three
  -fno-sized-deallocation, -fno-aligned-allocation
                           every new and delete must reach the game's own operators, which have
                           only the plain forms (renamed in game_prelude.h)
  -Wno-register            MWCC-era `register` locals, an error in C++17
  -mfma, -ffp-contract=off the Gekko's fused multiply-add (fmadds, fmsubs, fnmadds, fnmsubs) rounds once, as
                           x86's FMA3 does. MWCC fuses a*b+c with -fp_contract on, which most game files
                           have: gen_sources.py lists those files (DECOMP_FP_CONTRACT_SOURCES) and the build
                           compiles them with -ffp-contract=on (clang fuses within an expression, which gave
                           the original's results in parity runs); the rest don't fuse, there or here. Rounding twice instead is far from harmless:
                           collision and movement amplify the last bit, and the player walking down the
                           landing craft's ramp in 6_1 left a different path within 20 updates. FMA3 needs
                           a 2013 or later CPU (Intel Haswell, AMD Piledriver); main() checks for it

Language: all of it is C++. MWCC compiles the game's and EA's .c files with
-lang c++ (they use struct names without the tag, C++ casts, ...), and gen_sources.py
fails if a listed .c file ever isn't.

Include order: the port's own headers first, then Aurora's SDK headers (they replace
the decomp's include/dolsdk2001 and include/dolphin-sdk, which are GameCube
layouts), then the game's headers and last the decomp's include/. The game's sources and
headers are the generated copy in build/gen/game (tools/game_src.py), where `long` is
32 bits and the port's patches are applied. The C library is the
host's, but for its maths, which is MSL's (pc/sdk/msl/math.cpp, named in
game_prelude.h); the decomp's include/dolphin-sdk/libc is not used.
"""
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
# The Windows cross compiler (cmake/windows-x64.cmake), so the checks see what the build sees.
CXX = str(Path(os.environ.get("LLVM_MINGW", ROOT / "build/tools/llvm-mingw")) / "bin/x86_64-w64-mingw32-clang++")
GAME_SRC = ROOT / "build/gen/game"
PRELUDE = ROOT / "pc/sdk/include/pc/game_prelude.h"

COMMON = [
    "-DTARGET_PC",
    "-fsigned-char",
    "-fno-strict-aliasing",
    "-fwrapv",
    "-fno-delete-null-pointer-checks",
    "-fno-strict-return",
    "-fno-sized-deallocation",
    "-fno-aligned-allocation",
    "-fdeclspec",
    "-Wno-c++11-narrowing",
    "-Wno-register",
    "-mfma",
    "-ffp-contract=off",
]
CXX_STD = "-std=gnu++20"


def include_dirs(decomp, game_src=GAME_SRC):
    return [ROOT / "pc/sdk/include", ROOT / "extern/aurora/include",
            game_src / "include", Path(decomp) / "include"]


def compile_args(decomp, game_src=GAME_SRC):
    """Compiler arguments for a game file, without the compiler or the source."""
    args = ["-x", "c++", CXX_STD]
    args += COMMON + ["-include", str(PRELUDE)]
    args += [f"-I{d}" for d in include_dirs(decomp, game_src)]
    return args


def cmake_block():
    """The flags as CMake variables, for build/gen/decomp_sources.cmake."""
    flags = " ".join(f'"{f}"' for f in COMMON)
    return (f"set(DECOMP_GAME_FLAGS {flags})\n"
            f'set(DECOMP_GAME_PRELUDE "${{PROJECT_SOURCE_DIR}}/pc/sdk/include/pc/game_prelude.h")\n'
            f'set(DECOMP_GAME_CXX_STD "{CXX_STD}")  # every game file, .c included, is C++\n')
