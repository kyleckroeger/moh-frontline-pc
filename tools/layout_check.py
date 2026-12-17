#!/usr/bin/env python3
"""Check that every struct that mirrors a loaded file has the GameCube's layout on PC.

Such structs declare their fields with pc/game_types.h's types: Ptr32 (a 32-bit pointer), BE
(a big-endian value) and BEPtr32. If one pointer-sized field in such a struct was missed, the
struct is laid out differently on a 64-bit host and silently reads the file wrong.

This compiles each game file twice with clang's record-layout dump: the decomp's own source
for 32-bit PowerPC (the GameCube's layout rules) and build/gen/game as the port compiles it
(tools/game_flags.py). For every record that holds one of those types on PC, the size and
the offset of each field that has the same name in both must match. A record that only a patch
brings into a file is compared with the decomp's from another file. KNOWN lists the
differences that are intended.

Usage: tools/layout_check.py [--only SUBSTR] [--jobs N]
Exits non-zero if a record differs in a way KNOWN doesn't list, or a KNOWN entry no longer
applies.
"""
import argparse
import concurrent.futures
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import game_flags  # noqa: E402
import gen_sources  # noqa: E402

KNOWN = {  # (record, what differs): why that is right
    ("FONT", "120 bytes on PC, 116 on the GameCube"):
        "m_owner, last in the 128-byte file header, is a host pointer set at run time",
    ("CPTNode", "m_lights at 104 on PC, 92 on the GameCube"):
        "a run-time field, now a host pointer in the record's spare bytes",
    ("Shape", "18 bytes on PC, 20 on the GameCube"):
        "a header before variable-length data, with less alignment padding at its end",
    ("CPartBinArray", "not in the decomp"):
        "a port type, the size of the 32-bit pointer it replaces in CDMesh",
}

RECORD = re.compile(r"^\s*0 \| (?:struct|class|union) (\S+)")
FIELD = re.compile(r"^\s*(\d+)(?::[\d-]+)? \|   (\S.*?)\s*$")
SIZE = re.compile(r"\[sizeof=(\d+)")
# A field of one of the port's types, or an array of them; not a pointer to one.
FILE_FIELD = re.compile(r"^(?:class |struct )?pc::(?:Ptr32|BE|BEPtr32)<.*>(?:\[\d+\])* \w+$")
# CodeWarrior's intrinsics in the decomp's source; any expression of the right type will do.
PPC_ARGS = ["-x", "c++", "-std=gnu++20", "--target=powerpc-unknown-eabi", "-fdeclspec", "-fsigned-char",
            "-Wno-c++11-narrowing",
            "-D__fabs=__builtin_fabs", "-D__frsqrte=__builtin_sqrt"]


def unit_include_dirs(decomp):
    """{source: the include directories its unit is built with}"""
    units = [json.loads(f.read_text()) for f in (decomp / "config/GMFE69").glob("*.json")]
    return {u["source"]: u.get("include_dirs", []) for u in units if "source" in u}


def layouts(text):
    """{record: (size, {field name: (offset, declaration)})} from clang's record-layout dump."""
    records, name, fields = {}, None, {}
    for line in text.splitlines():
        m = RECORD.match(line)
        if m:
            name, fields = m.group(1), {}
            continue
        if name is None:
            continue
        m = SIZE.search(line)
        if m:
            records.setdefault(name, (int(m.group(1)), fields))
            name = None
            continue
        m = FIELD.match(line)
        if m:
            fields[m.group(2).split()[-1]] = (int(m.group(1)), m.group(2))
    return records


def dump(args, source):
    r = subprocess.run([game_flags.CXX, "-fsyntax-only", "-w", "-Xclang", "-fdump-record-layouts-complete",
                        *args, str(source)], capture_output=True, text=True)
    return layouts(r.stdout), r.stderr if r.returncode else ""


def is_file_record(name, fields):
    return not name.startswith("pc::") and any(FILE_FIELD.match(decl) for _o, decl in fields.values())


def gamecube_layouts(path, decomp, include_dirs=()):
    """The decomp's own layouts. Some files use CodeWarrior features clang rejects, but the
    records before the error are still listed; one that is missing shows up as a problem."""
    return dump([*PPC_ARGS, *(f"-I{decomp / d}" for d in ("include", *include_dirs))], decomp / path)[0]


def differences(name, pc, gc):
    """What differs between a record's (size, fields) on PC and on the GameCube."""
    (size, fields), (gc_size, gc_fields) = pc, gc
    out = []
    if size != gc_size:
        out.append((name, f"{size} bytes on PC, {gc_size} on the GameCube"))
    for field, (offset, _decl) in fields.items():
        if field in gc_fields and gc_fields[field][0] != offset:
            out.append((name, f"{field} at {offset} on PC, {gc_fields[field][0]} on the GameCube"))
            break  # what follows it usually moves too
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--only", default="")
    ap.add_argument("--jobs", type=int, default=4)
    args = ap.parse_args()
    decomp = (ROOT / "extern/decomp").resolve()
    dirs = unit_include_dirs(decomp)
    fallback = ["include/dolsdk2001", "include/dolsdk2001/libc"]
    paths = [p for p in gen_sources.sources(decomp) if args.only in p]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        gc = list(pool.map(lambda p: gamecube_layouts(p, decomp, dirs.get(p, fallback)), paths))
        pc = list(pool.map(lambda p: dump(game_flags.compile_args(decomp), game_flags.GAME_SRC / p), paths))
    anywhere = {name: record for records in reversed(gc) for name, record in records.items()}

    checked, found, bad = 0, set(), []
    for path, own, (records, error) in zip(paths, gc, pc):
        if error:
            bad.append(f"{path}: doesn't compile (tools/compile_check.py)")
        for name, record in sorted(records.items()):
            if not is_file_record(name, record[1]):
                continue
            checked += 1
            other = own.get(name) or anywhere.get(name)
            problems = differences(name, record, other) if other else [(name, "not in the decomp")]
            found.update(problems)
            bad += [f"{path}: {n}: {what}" for n, what in problems if (n, what) not in KNOWN]
    if not args.only:
        bad += [f"KNOWN lists a difference that is gone: {name}: {what}" for name, what in KNOWN if (name, what) not in found]
    print("\n".join(bad + [f"{checked} records in {len(paths)} files checked, {len(bad)} problems, "
                           f"{len(found & set(KNOWN))} known differences"]))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
