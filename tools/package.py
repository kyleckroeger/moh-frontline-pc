#!/usr/bin/env python3
"""Build the release zips from a build's release folder (build/windows/moh-frontline).

    python3 tools/package.py [--build build/windows] [--out build/package]

Writes two zips, named for the version in pc/main/version.h and the commit the .exe was built from:

  moh-frontline-VERSION-COMMIT-windows-x64.zip        what players download: a folder holding the .exe, its DLLs,
                                                      initial_pipeline_cache.db, PLAYING.txt, LICENSE.txt,
                                                      THIRD_PARTY_NOTICES.md and the licenses folder
  moh-frontline-VERSION-COMMIT-windows-x64-debug.zip  moh_frontline.debug, the .exe's debug info, for crash
                                                      backtraces and profiles: put it next to that .exe

No game data is in either. bindings.ini and settings.ini aren't shipped: the game writes them in the user folder
on the first run. Checks before writing: every file the release needs is there; the .exe was built from this
commit (it carries the commit, git_version.h); and every DLL the .exe and its DLLs load is in the folder or comes
with Windows, or is the Visual C++ runtime that PLAYING.txt asks for.
"""

import argparse
import os
import re
import struct
import subprocess
import sys
import time
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Files the release folder must hold, besides the DLLs (which the import check covers).
REQUIRED = ("moh_frontline.exe", "initial_pipeline_cache.db", "THIRD_PARTY_NOTICES.md", "licenses")
# Never in the player's zip.
LEFT_OUT = ("moh_frontline.debug",)

# DLLs that come with every Windows 10 and 11 (lower case). api-ms-win-* and ext-ms-win-* are Windows' API sets.
WINDOWS_DLLS = {
    "advapi32.dll", "avrt.dll", "bcrypt.dll", "bcryptprimitives.dll", "cfgmgr32.dll", "comdlg32.dll", "d3d11.dll", "d3d12.dll",
    "d3dcompiler_47.dll", "dbghelp.dll", "dwmapi.dll", "dxgi.dll", "gdi32.dll", "hid.dll", "imm32.dll",
    "kernel32.dll", "mfplat.dll", "mmdevapi.dll", "msvcrt.dll", "ntdll.dll", "ole32.dll", "oleaut32.dll",
    "psapi.dll", "setupapi.dll", "shcore.dll", "shell32.dll", "shlwapi.dll", "ucrtbase.dll", "user32.dll",
    "uxtheme.dll", "version.dll", "winmm.dll", "ws2_32.dll", "xinput1_4.dll",
}
# The Visual C++ 2015-2022 runtime, which the prebuilt DLLs (SDL, Dawn, the shader compiler, nod) are built
# against. Most PCs have it; PLAYING.txt says where to get it.
VC_RUNTIME = {"vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll",
              "msvcp140_atomic_wait.dll", "concrt140.dll"}


def version():
    text = open(os.path.join(ROOT, "pc", "main", "version.h")).read()
    m = re.search(r'#define PC_VERSION_STRING "([^"]+)"', text)
    if not m:
        sys.exit("pc/main/version.h: no PC_VERSION_STRING")
    return m.group(1)


def git(*args):
    return subprocess.run(["git", "-C", ROOT] + list(args), check=True, capture_output=True,
                          text=True).stdout.strip()


def imports(path):
    """The DLLs a PE file imports by name (its import directory), lower case."""
    data = open(path, "rb").read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("%s: not a PE file" % path)
    sections_count = struct.unpack_from("<H", data, pe + 6)[0]
    optional_size = struct.unpack_from("<H", data, pe + 20)[0]
    optional = pe + 24
    magic = struct.unpack_from("<H", data, optional)[0]
    directories = optional + (112 if magic == 0x20B else 96)
    import_rva = struct.unpack_from("<I", data, directories + 8)[0]
    sections = []
    for i in range(sections_count):
        s = optional + optional_size + 40 * i
        size, rva, raw_size, raw = struct.unpack_from("<IIII", data, s + 8)
        sections.append((rva, max(size, raw_size), raw))

    def offset(rva):
        for start, size, raw in sections:
            if start <= rva < start + size:
                return raw + rva - start
        raise ValueError("%s: RVA %#x is in no section" % (path, rva))

    names = set()
    if import_rva == 0:
        return names
    at = offset(import_rva)
    while True:
        lookup, _, _, name_rva, thunks = struct.unpack_from("<IIIII", data, at)
        if lookup == 0 and name_rva == 0 and thunks == 0:
            break
        o = offset(name_rva)
        names.add(data[o:data.index(b"\0", o)].decode("ascii").lower())
        at += 20
    return names


def check_imports(folder):
    """Every DLL that the .exe and the DLLs in the folder import is in the folder or comes with Windows. Returns the
    Visual C++ runtime DLLs needed."""
    present = {f.lower() for f in os.listdir(folder)}
    missing = {}
    runtime = set()
    for f in sorted(os.listdir(folder)):
        if not f.lower().endswith((".exe", ".dll")):
            continue
        for dll in imports(os.path.join(folder, f)):
            if dll in present or dll in WINDOWS_DLLS or dll.startswith(("api-ms-win-", "ext-ms-win-")):
                continue
            if dll in VC_RUNTIME:
                runtime.add(dll)
                continue
            missing.setdefault(dll, []).append(f)
    if missing:
        sys.exit("DLLs neither in %s nor part of Windows: %s" % (
            folder, "; ".join("%s (for %s)" % (d, ", ".join(by)) for d, by in sorted(missing.items()))))
    return runtime


def add_tree(z, folder, prefix, stamp):
    for base, dirs, files in os.walk(folder):
        dirs.sort()
        for f in sorted(files):
            if f in LEFT_OUT:
                continue
            path = os.path.join(base, f)
            add_file(z, path, prefix + "/" + os.path.relpath(path, folder).replace(os.sep, "/"), stamp)


def add_file(z, path, name, stamp, data=None):
    info = zipfile.ZipInfo(name, date_time=stamp)  # the commit's time: the same build zips to the same bytes
    info.compress_type = zipfile.ZIP_DEFLATED
    info.external_attr = 0o644 << 16
    if data is None:
        data = open(path, "rb").read()
    z.writestr(info, data, compresslevel=9)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default=os.path.join(ROOT, "build", "windows"), help="the CMake build folder")
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "package"), help="where the zips go")
    ap.add_argument("--allow-other-commit", action="store_true",
                    help="package an .exe built from another commit than this one (for tests)")
    args = ap.parse_args()

    folder = os.path.join(args.build, "moh-frontline")
    for f in REQUIRED + LEFT_OUT:
        if not os.path.exists(os.path.join(folder, f)):
            sys.exit("%s: no %s; build first (ninja -C %s -j4)" % (folder, f, args.build))
    commit = git("rev-parse", "--short=10", "HEAD")
    exe = open(os.path.join(folder, "moh_frontline.exe"), "rb").read()
    built = re.search(rb"(?<![0-9a-f])" + commit.encode() + rb"(-modified)?\0", exe)  # PC_GIT_HASH
    if built is None:
        message = "the .exe wasn't built from this commit (%s): build again" % commit
        if not args.allow_other_commit:
            sys.exit(message)
        print("warning: " + message, file=sys.stderr)
    elif built.group(1):
        print("warning: the .exe was built with changes that aren't committed", file=sys.stderr)
    runtime = check_imports(folder)

    ver = version()
    name = "moh-frontline-%s-%s-windows-x64" % (ver, commit)
    stamp = time.gmtime(int(git("show", "-s", "--format=%ct", "HEAD")))[:6]
    playing = open(os.path.join(ROOT, "pc", "release", "PLAYING.txt"), encoding="utf-8").read()
    playing = playing.replace("@VERSION@", "%s (%s)" % (ver, commit))
    playing = playing.replace("\n", "\r\n").encode("utf-8")  # Notepad's line ends
    licence = open(os.path.join(ROOT, "LICENSE"), "rb").read().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")

    os.makedirs(args.out, exist_ok=True)
    player_zip = os.path.join(args.out, name + ".zip")
    debug_zip = os.path.join(args.out, name + "-debug.zip")
    with zipfile.ZipFile(player_zip + ".tmp", "w") as z:
        add_tree(z, folder, name, stamp)
        add_file(z, None, name + "/PLAYING.txt", stamp, playing)
        add_file(z, None, name + "/LICENSE.txt", stamp, licence)
    os.replace(player_zip + ".tmp", player_zip)
    with zipfile.ZipFile(debug_zip + ".tmp", "w") as z:
        add_file(z, os.path.join(folder, "moh_frontline.debug"), name + "/moh_frontline.debug", stamp)
    os.replace(debug_zip + ".tmp", debug_zip)

    for path in (player_zip, debug_zip):
        with zipfile.ZipFile(path) as z:
            unpacked = sum(i.file_size for i in z.infolist())
            print("%s: %.1f MB (%.1f MB unpacked, %d files)" % (path, os.path.getsize(path) / 1e6, unpacked / 1e6,
                                                               len(z.infolist())))
    if runtime:
        print("needs the Visual C++ 2015-2022 runtime (PLAYING.txt says so): %s" % ", ".join(sorted(runtime)))


if __name__ == "__main__":
    main()
