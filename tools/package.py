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
commit (it carries the commit, git_version.h); every DLL the .exe and its DLLs load is in the folder or comes with
Windows, or is the Visual C++ runtime; and nothing the .exe loads with it needs that runtime, so the .exe starts
without it and checks for it (pc/main/vc_runtime.cpp), which covers every runtime DLL used, at the version the DLLs
were built with.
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
    "advapi32.dll", "avrt.dll", "bcrypt.dll", "bcryptprimitives.dll", "cfgmgr32.dll", "comdlg32.dll", "crypt32.dll",
    "d3d11.dll", "d3d12.dll", "d3dcompiler_47.dll", "dbghelp.dll", "dwmapi.dll", "dxgi.dll", "gdi32.dll", "hid.dll",
    "imm32.dll", "kernel32.dll", "mfplat.dll", "mmdevapi.dll", "msvcrt.dll", "ntdll.dll", "ole32.dll",
    "oleaut32.dll", "psapi.dll", "setupapi.dll", "shcore.dll", "shell32.dll", "shlwapi.dll", "ucrtbase.dll",
    "user32.dll", "uxtheme.dll", "version.dll", "winhttp.dll", "winmm.dll", "wintrust.dll", "ws2_32.dll",
    "xinput1_4.dll",
}
# The Visual C++ runtime, which the prebuilt DLLs (SDL, Dawn, the shader compiler, nod) are built against. Most PCs
# have it; where it's missing or too old the .exe offers to install it (pc/main/vc_runtime.cpp).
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


class PE:
    """A PE file's headers and sections, enough to read its import tables."""

    def __init__(self, path):
        self.path = path
        data = self.data = open(path, "rb").read()
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("%s: not a PE file" % path)
        sections_count = struct.unpack_from("<H", data, pe + 6)[0]
        optional_size = struct.unpack_from("<H", data, pe + 20)[0]
        optional = pe + 24
        magic = struct.unpack_from("<H", data, optional)[0]
        self.linker = struct.unpack_from("<BB", data, optional + 2)  # (major, minor)
        self.directories = optional + (112 if magic == 0x20B else 96)
        self.sections = []
        for i in range(sections_count):
            s = optional + optional_size + 40 * i
            size, rva, raw_size, raw = struct.unpack_from("<IIII", data, s + 8)
            self.sections.append((rva, max(size, raw_size), raw))

    def offset(self, rva):
        for start, size, raw in self.sections:
            if start <= rva < start + size:
                return raw + rva - start
        raise ValueError("%s: RVA %#x is in no section" % (self.path, rva))

    def name(self, rva):
        o = self.offset(rva)
        return self.data[o:self.data.index(b"\0", o)].decode("ascii").lower()

    def directory(self, index):
        return struct.unpack_from("<I", self.data, self.directories + 8 * index)[0]

    def imports(self):
        """The DLLs loaded with it (its import directory), lower case."""
        names = set()
        at = self.directory(1)
        if at == 0:
            return names
        at = self.offset(at)
        while True:
            lookup, _, _, name_rva, thunks = struct.unpack_from("<IIIII", self.data, at)
            if lookup == 0 and name_rva == 0 and thunks == 0:
                return names
            names.add(self.name(name_rva))
            at += 20

    def delay_imports(self):
        """The DLLs loaded when first used (its delay-import directory), lower case."""
        names = set()
        at = self.directory(13)
        if at == 0:
            return names
        at = self.offset(at)
        while True:
            name_rva = struct.unpack_from("<I", self.data, at + 4)[0]
            if name_rva == 0:
                return names
            names.add(self.name(name_rva))
            at += 32


def imports(path):
    """The DLLs a PE file loads with it (its import directory), lower case."""
    return PE(path).imports()


def check_imports(folder):
    """Every DLL that the .exe and the DLLs in the folder load is in the folder or comes with Windows. Returns the
    Visual C++ runtime DLLs needed."""
    present = {f.lower() for f in os.listdir(folder)}
    missing = {}
    runtime = set()
    for f in sorted(os.listdir(folder)):
        if not f.lower().endswith((".exe", ".dll")):
            continue
        pe = PE(os.path.join(folder, f))
        for dll in pe.imports() | pe.delay_imports():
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


def vc_runtime_check():
    """pc/main/vc_runtime.cpp's runtime DLLs (lower case) and the version it requires, (major, minor)."""
    text = open(os.path.join(ROOT, "pc", "main", "vc_runtime.cpp")).read()
    major = re.search(r"kNeedMajor = (\d+);", text)
    minor = re.search(r"kNeedMinor = (\d+);", text)
    dlls = re.search(r"kRuntimeDlls\[\] = \{([^}]*)\}", text)
    if not (major and minor and dlls):
        sys.exit("pc/main/vc_runtime.cpp: no kNeedMajor, kNeedMinor or kRuntimeDlls")
    return {d.lower() for d in re.findall(r'L"([^"]+)"', dlls.group(1))}, (int(major.group(1)), int(minor.group(1)))


def check_runtime_first(folder):
    """The Visual C++ runtime check (pc/main/vc_runtime.cpp) runs before anything needs the runtime: nothing the .exe
    loads with it needs the runtime, however indirectly, so Windows starts it without; the check covers every runtime
    DLL that the DLLs in the folder use; and it requires at least the Visual C++ version they were built with."""
    present = {f.lower(): f for f in os.listdir(folder)}
    pes = {}

    def pe(dll):
        if dll not in pes:
            pes[dll] = PE(os.path.join(folder, present[dll]))
        return pes[dll]

    # The .exe's load-time imports, and theirs, within the folder (Windows' own DLLs don't use the runtime).
    loaded = {}
    todo = [("moh_frontline.exe", "moh_frontline.exe")]
    while todo:
        dll, by = todo.pop()
        for d in pe(dll).imports():
            if d in VC_RUNTIME:
                sys.exit("%s loads %s with the .exe (loaded by: %s), so Windows wouldn't start the game without the Visual "
                         "C++ runtime: delay-load it (pc/main/CMakeLists.txt)" % (by.split(" <- ")[0], d, by))
            if d in present and d not in loaded:
                loaded[d] = True
                todo.append((d, "%s <- %s" % (d, by)))
    checked, need = vc_runtime_check()
    used = set()
    built = (0, 0)
    for f in present:
        if not f.endswith((".exe", ".dll")):
            continue
        uses = pe(f).imports() & VC_RUNTIME
        if uses:
            used |= uses
            built = max(built, pe(f).linker)
    if used - checked:
        sys.exit("pc/main/vc_runtime.cpp's kRuntimeDlls lacks %s, which DLLs in %s use" % (
            ", ".join(sorted(used - checked)), folder))
    if built > need:
        sys.exit("the DLLs in %s were built with Visual C++ %d.%d, newer than the %d.%d pc/main/vc_runtime.cpp requires "
                 "(kNeedMajor, kNeedMinor)" % ((folder,) + built + need))
    return sorted(pe("moh_frontline.exe").delay_imports()), built, need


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
    delayed, built, need = check_runtime_first(folder)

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
        print("needs the Visual C++ runtime %d.%d or later (DLLs built with %d.%d), which the .exe checks for before it "
              "loads %s: %s" % (need + built + (", ".join(delayed), ", ".join(sorted(runtime)))))


if __name__ == "__main__":
    main()
