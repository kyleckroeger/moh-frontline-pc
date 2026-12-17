#!/usr/bin/env python3
"""Find calls whose file declares the function differently from its definition, where that
breaks on a 64-bit PC.

Many game files declare the functions they call themselves, and C linkage (or a return
type, which C++ doesn't put in the name) lets a wrong declaration link. On the GameCube
every integer and pointer is a full register, so it did no harm. On PC these do:

  - the caller uses a result wider than the function returns (the upper bits are garbage),
    or the result of a function that returns nothing;
  - one side has a pointer and the other an integer;
  - the caller passes fewer arguments than the function takes.

Results nobody reads, and narrower reads of a wider result, are fine and not listed.
Compiles every game file to LLVM IR in a temporary folder and compares calls with
definitions. Checks build/gen/game as it is, unsaved edits included.

Usage: tools/proto_check.py [--jobs N]
Exits non-zero if a harmful call is found.
"""
import argparse
import concurrent.futures
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import game_flags  # noqa: E402
import gen_sources  # noqa: E402

DEFINE = re.compile(r"^define (?!.*\binternal\b)(.*?)@([\w.$]+)\(")
CALL = re.compile(r"^\s+(?:(%[\w.]+) = )?(?:tail |musttail |notail )?(?:call|invoke) (.*?)@([\w.$]+)\(")
INT = re.compile(r"i(\d+)$")


def split_args(text):
    """The argument types of a parameter list that starts just after its '('."""
    args, depth, cur = [], 0, ""
    for ch in text:
        if ch in "([{<":
            depth += 1
        elif ch in ")]}>":
            if depth == 0:
                break
            depth -= 1
        if ch == "," and depth == 0:
            args.append(cur)
            cur = ""
        else:
            cur += ch
    if cur.strip():
        args.append(cur)
    return [a.split()[0] for a in args]


def parse(ir):
    """(definitions {name: (return, args)}, calls [(name, return, args, result used)])."""
    defines, calls, body = {}, [], []

    def finish():
        text = "\n".join(body)
        for line in body:
            m = CALL.match(line)
            if m and not m.group(3).startswith("llvm."):
                result, ret, name = m.groups()
                ret = re.sub(r"\(.*\)\s*$", "", ret).split()
                used = bool(result) and len(re.findall(re.escape(result) + r"\b", text)) > 1
                calls.append((name, ret[-1] if ret else "void", split_args(line[m.end():]), used))

    for line in ir.splitlines():
        m = DEFINE.match(line)
        if line.startswith("define"):
            body = []
            if m:
                defines[m.group(2)] = (m.group(1).split()[-1], split_args(line[m.end():]))
        elif line == "}":
            finish()
        else:
            body.append(line)
    return defines, calls


def harm(define, ret, args, used):
    """Why a call with this view of the function is wrong, or None."""
    dret, dargs = define
    dargs = [a for a in dargs if a != "..."]
    dret = "i8" if dret == "i1" else dret  # a bool is returned as a whole 0 or 1 byte
    if used and dret != ret and (dret, ret) != ("i8", "i1"):
        if dret == "void":
            return f"uses a {ret} result, but it returns nothing"
        d, r = INT.match(dret), INT.match(ret)
        if d and r and int(d.group(1)) < int(r.group(1)):
            return f"uses a {ret} result, but it returns {dret}"
        if (dret == "ptr") != (ret == "ptr"):
            return f"uses a {ret} result, but it returns {dret}"
    if len(args) < len(dargs):
        return f"passes {len(args)} arguments, but it takes {len(dargs)}"
    for i, (d, a) in enumerate(zip(dargs, args), 1):
        if (d == "ptr") != (a == "ptr"):
            return f"passes {a} as argument {i}, but it takes {d}"
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--jobs", type=int, default=4)
    args = ap.parse_args()
    decomp = ROOT / "extern/decomp"
    paths = gen_sources.sources(decomp)
    defines, calls, failed = {}, [], []
    with tempfile.TemporaryDirectory() as tmp:
        def compile_ir(path):
            out = Path(tmp) / (path.replace("/", "_") + ".ll")
            r = subprocess.run([game_flags.CXX, "-S", "-emit-llvm", "-O0", "-w", *game_flags.compile_args(decomp),
                                str(game_flags.GAME_SRC / path), "-o", str(out)], capture_output=True)
            return path, None if r.returncode else parse(out.read_text())
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            for path, result in pool.map(compile_ir, paths):
                if result is None:
                    failed.append(path)
                    continue
                defines.update(result[0])
                calls += [(path, *c) for c in result[1]]
    found = sorted({f"{path}: {name} {why}" for path, name, ret, a, used in calls if name in defines
                    for why in [harm(defines[name], ret, a, used)] if why})
    for line in found:
        print(line)
    print(f"{len(calls)} calls in {len(paths) - len(failed)} files, {len(found)} with a harmful declaration"
          + (f"; {len(failed)} files don't compile" if failed else ""))
    sys.exit(1 if found or failed else 0)


if __name__ == "__main__":
    main()
