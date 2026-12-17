#!/usr/bin/env python3
"""Compile every game source file, syntax only, the way the build does (tools/game_flags.py).

Takes seconds, where a build takes minutes. Checks build/gen/game as it is, unsaved edits
included; `tools/game_src.py prepare` creates it.

Usage: tools/compile_check.py [--jobs N] [--only SUBSTR]
  --only  check only paths containing SUBSTR
Prints each failing file's error count and first error, and exits non-zero if there are any.
"""
import argparse
import concurrent.futures
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import game_flags  # noqa: E402
import gen_sources  # noqa: E402

DECOMP = ROOT / "extern/decomp"
ERROR = re.compile(r"^.*?:\d+:\d+: (?:fatal )?error: .*$", re.M)


def check(path):
    """The file's error lines."""
    r = subprocess.run([game_flags.CXX, "-fsyntax-only", "-w", "-ferror-limit=0",
                        *game_flags.compile_args(DECOMP), str(game_flags.GAME_SRC / path)],
                       capture_output=True, text=True)
    if not r.returncode:
        return []
    return [e.replace(f"{ROOT}/", "") for e in ERROR.findall(r.stderr)] or [r.stderr.strip() or f"exit {r.returncode}"]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--only", default="")
    args = ap.parse_args()
    paths = [p for p in gen_sources.sources(DECOMP) if args.only in p]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        failed = [(p, e) for p, e in zip(paths, pool.map(check, paths)) if e]
    for path, errors in failed:
        print(f"{path}: {len(errors)} errors, first: {errors[0]}")
    print(f"{len(paths) - len(failed)} of {len(paths)} game files compile")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
