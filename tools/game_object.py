#!/usr/bin/env python3
"""The compiler launcher for game code (pc/main/CMakeLists.txt): compiles, then moves what the compiler put in the
object's .bss and .data into sections of the port's own.

Game code's globals go to .gdata and .gbss (pc/game_prelude.h), but #pragma clang section doesn't reach the guard
variables of function-local statics, which the compiler leaves in .bss with the host's. The in-place restart
(pc/main/inplace_restart.cpp) has to put those back too, as a new process has them, so they go to .pchostz (and
anything in .data to .pchost, with the PC_HOST_STATIC statics). Neither section is game state: fingerprints don't
cover them, and the game's globals stay where they were.

llvm-objcopy can't rename COFF sections, so this renames them in the object's section table: the names are 8 bytes
there, and the new ones fit.
"""

import struct
import subprocess
import sys

RENAMES = {b".bss": b".pchostz", b".data": b".pchost"}


def rename_sections(path):
    with open(path, "r+b") as f:
        data = bytearray(f.read())
        if len(data) >= 56 and struct.unpack_from("<HH", data, 0) == (0, 0xFFFF):  # /bigobj
            sections = struct.unpack_from("<I", data, 44)[0]
            table = 56
        else:
            sections = struct.unpack_from("<H", data, 2)[0]
            size_of_optional = struct.unpack_from("<H", data, 16)[0]
            table = 20 + size_of_optional
        changed = False
        for i in range(sections):
            at = table + 40 * i
            name = bytes(data[at:at + 8]).rstrip(b"\0")
            new = RENAMES.get(name)
            if new is not None:
                data[at:at + 8] = new.ljust(8, b"\0")
                changed = True
        if changed:
            f.seek(0)
            f.write(data)


def main():
    args = sys.argv[1:]
    result = subprocess.run(args).returncode
    if result != 0:
        return result
    for i, arg in enumerate(args):
        if arg == "-o" and i + 1 < len(args):
            out = args[i + 1]
            break
        if arg.startswith("-o") and len(arg) > 2:
            out = arg[2:]
            break
    else:
        return 0  # nothing written (a dependency scan, say)
    if out.endswith(".obj") or out.endswith(".o"):
        rename_sections(out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
