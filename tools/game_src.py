#!/usr/bin/env python3
"""The game source the port compiles: a generated copy of the decomp's, with C's `long`
made 32 bits wide and the port's own patches applied.

Aurora declares the SDK's s32 and u32 as int and unsigned int, where the game uses long.
Both are 32 bits on Windows, but C++ treats them as different types, so SDK calls wouldn't
match. So `prepare` rewrites `long` to `int` (not `long long` or `long double`) in
src/game, src/ea and include/game. The size parameter of `operator new` becomes the
host's size_t, as C++ requires. Line numbers don't change.

Changes only the PC needs live in pc/patches/, one patch per file, made against the
rewritten copy. The decomp itself is never changed by this tool.

  build/gen/pristine/  the rewritten decomp source, without patches
  build/gen/game/      the same with the patches applied: what is compiled, and where to
                       edit. Run `save` after editing, or the edits exist only in build/

Usage:
  tools/game_src.py prepare [--force]  create or refresh both trees. Refuses if
                                       build/gen/game has unsaved edits, unless --force
  tools/game_src.py save [PATH...]     write pc/patches/ from the edits in build/gen/game
                                       (all files, or only those named: src/game/x.cpp)
  tools/game_src.py status             list files with unsaved edits
"""
import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DECOMP = ROOT / "extern/decomp"
GEN = ROOT / "build/gen"
PATCHES = ROOT / "pc/patches"
DIRS = ("src/game", "src/ea", "include/game")
SUFFIXES = {".c", ".cpp", ".h", ".inc"}

TOKEN = re.compile(r"""
    (?P<skip>//(?:\\\n|[^\n])*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*')
  | (?P<new>\boperator\s+new\s*(?:\[\s*\])?\s*\(\s*)unsigned\s+(?:long|int)\b
  | (?P<keep>\blong\s+long\b(?:\s+int\b)?|\blong\s+double\b)
  | (?P<long>\blong\b(?:\s+int\b)?)
  | (?P<num>\b(?:0[xX][0-9a-fA-F]+|[0-9]+)[uUlL]+\b)
""", re.X | re.S)


def rewrite(text):
    """`long` as `int`, outside comments, strings, `long long` and `long double`."""
    def sub(m):
        if m.group("new"):  # C++ requires size_t, which is 64 bits on the host
            return m.group("new") + "__SIZE_TYPE__"
        if m.lastgroup == "long":
            return "int"
        if m.lastgroup == "num" and "ll" not in m.group().lower():
            return re.sub("[lL]", "", m.group())
        return m.group()
    return TOKEN.sub(sub, text)


def pristine_files(decomp):
    for d in DIRS:
        for f in sorted((decomp / d).rglob("*")):
            if f.is_file() and f.suffix in SUFFIXES:
                yield str(f.relative_to(decomp)), rewrite(f.read_text(encoding="latin-1"))


def patch_path(patches, rel):
    return patches / (rel + ".patch")


def apply_patch(original, patch):
    """The patched text, or None if the patch doesn't apply exactly."""
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        f = Path(d) / "file"
        f.write_text(original, encoding="latin-1")
        r = subprocess.run(["patch", "--quiet", "--fuzz=0", "--no-backup-if-mismatch", "-r", "-", str(f), str(patch)],
                           capture_output=True, text=True)
        return None if r.returncode else f.read_text(encoding="latin-1")


def write_if_changed(path, text):
    """Keeps the timestamp of an unchanged file, so ninja rebuilds only what moved."""
    if path.is_file() and path.read_text(encoding="latin-1") == text:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="latin-1")


def expected(rel, pristine, patches):
    p = patch_path(patches, rel)
    return apply_patch(pristine, p) if p.is_file() else pristine


def unsaved(gen, patches):
    """Files in gen/game that differ from pristine plus the saved patch."""
    out = []
    for f in sorted((gen / "pristine").rglob("*")):
        if not f.is_file():
            continue
        rel = str(f.relative_to(gen / "pristine"))
        edited = gen / "game" / rel
        if edited.is_file() and edited.read_text(encoding="latin-1") != expected(
                rel, f.read_text(encoding="latin-1"), patches):
            out.append(rel)
    return out


def prepare(decomp=DECOMP, gen=GEN, patches=PATCHES, force=False):
    if not force:
        dirty = unsaved(gen, patches)
        if dirty:
            sys.exit("unsaved edits in build/gen/game (run `tools/game_src.py save`, or prepare --force "
                     "to drop them):\n  " + "\n  ".join(dirty))
    wanted, failed = set(), []
    for rel, text in pristine_files(decomp):
        wanted.add(rel)
        patched = expected(rel, text, patches)
        if patched is None:
            failed.append(rel)
            patched = text
        write_if_changed(gen / "pristine" / rel, text)
        write_if_changed(gen / "game" / rel, patched)
    for tree in ("pristine", "game"):
        for f in (gen / tree).rglob("*"):
            if f.is_file() and str(f.relative_to(gen / tree)) not in wanted:
                f.unlink()
    if patches.is_dir():
        for p in patches.rglob("*.patch"):
            rel = str(p.relative_to(patches))[:-len(".patch")]
            if rel not in wanted:
                failed.append(f"{rel} (the decomp no longer has this file)")
    if failed:
        sys.exit("port patches that no longer apply to the decomp; redo them by hand:\n  " + "\n  ".join(failed))
    return len(wanted)


def save(paths, gen=GEN, patches=PATCHES):
    changed = []
    for rel in paths or unsaved(gen, patches):
        old, new = gen / "pristine" / rel, gen / "game" / rel
        if not old.is_file() or not new.is_file():
            sys.exit(f"{rel}: not a game source file")
        r = subprocess.run(["diff", "-u", "--label", f"a/{rel}", "--label", f"b/{rel}", str(old), str(new)],
                           capture_output=True)
        if r.returncode > 1:
            sys.exit(r.stderr.decode())
        p = patch_path(patches, rel)
        if r.returncode:
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(r.stdout)
        elif p.is_file():
            p.unlink()
        changed.append(rel)
    return changed


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("prepare")
    p.add_argument("--force", action="store_true")
    s = sub.add_parser("save")
    s.add_argument("paths", nargs="*")
    sub.add_parser("status")
    args = ap.parse_args()
    if args.cmd == "prepare":
        n = prepare(force=args.force)
        print(f"{n} game files ready in build/gen/game, {len(list(PATCHES.rglob('*.patch')))} patched")
    elif args.cmd == "save":
        for rel in save(args.paths):
            print(f"saved {rel}")
    else:
        print("\n".join(unsaved(GEN, PATCHES)) or "no unsaved edits")


if __name__ == "__main__":
    main()
