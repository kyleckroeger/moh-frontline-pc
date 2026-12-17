#!/usr/bin/env python3
"""Bring the latest decomp into extern/decomp and check the port against it.

Checks out the decomp's main (or --to), lists the game files and headers that changed, then
prepares the game source and runs every check. A patch that no longer applies stops it:
redo that patch by hand and run the checks again.

It changes only the extern/decomp checkout and the files this repository generates from it.
It never commits; to pin the new decomp: git add extern/decomp pc/sdk_surface.tsv

Usage: tools/sync_decomp.py [--to REV] [--elf PATH] [--dry-run]
  --to       check out this decomp revision instead of origin/main
  --elf      the original executable, for tools/sdk_surface.py
  --dry-run  fetch and list the changes only; leave extern/decomp where it is
"""
import argparse
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DECOMP = ROOT / "extern/decomp"
PATCHES = ROOT / "pc/patches"
GAME_PATHS = ("src/game", "src/ea", "include/game")


def git(*args):
    r = subprocess.run(["git", "-C", str(DECOMP), *args], capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"git {' '.join(args)} failed:\n{r.stderr.strip()}")
    return r.stdout.strip()


def run(tool, *args):
    print(f"\n== {tool}", flush=True)
    return subprocess.run([sys.executable, f"tools/{tool}.py", *args], cwd=ROOT).returncode == 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--to", default="origin/main")
    ap.add_argument("--elf")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    if not (DECOMP / ".git").exists():
        sys.exit("extern/decomp is missing: git submodule update --init extern/decomp")
    if git("status", "--porcelain"):
        sys.exit("extern/decomp has uncommitted changes; commit or stash them first")

    git("fetch", "--quiet", "origin")
    old, new = git("rev-parse", "HEAD"), git("rev-parse", args.to)
    print(f"extern/decomp {old[:10]}, {args.to} {new[:10]}")
    for line in git("diff", "--name-status", "--no-renames", old, new, "--", *GAME_PATHS).splitlines():
        status, path = line.split("\t")
        print(f"  {status} {path}" + (" (patched by the port)" if (PATCHES / f"{path}.patch").is_file() else ""))
    if args.dry_run:
        return

    git("checkout", "--quiet", new)
    if not run("game_src", "prepare"):
        sys.exit(1)
    ok = run("gen_sources")
    ok &= run("sdk_surface", *(["--elf", args.elf] if args.elf else []))
    ok &= run("compile_check")
    ok &= run("layout_check")
    ok &= run("proto_check")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
