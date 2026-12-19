#!/usr/bin/env python3
"""Generate the port's list of decomp source files from the decomp's port manifest.

The decomp publishes progress/GMFE69.port_manifest.json: the source file of every function
and data object in the original executable. This tool turns it into what the build compiles.

Only game code is listed: src/game and src/ea, files that hold only data included. The
Dolphin SDK, the debugger stubs and the CodeWarrior runtime are replaced on PC (by Aurora,
pc/sdk and the host toolchain), so their files are left out.

Writes build/gen/decomp_sources.cmake: DECOMP_SOURCES, in the original's link order,
DECOMP_FP_CONTRACT_SOURCES, the files MWCC compiled with -fp_contract on (fused multiply-add;
the build compiles them with -ffp-contract=on), and the game compile flags (tools/game_flags.py).

Usage: tools/gen_sources.py
Exits non-zero if a game function has no source or isn't verified byte-exact, a listed file
doesn't exist, or a file's MWCC settings break the port's assumptions: -char unsigned (the
port builds all game code with signed char, MWCC's default), or a .c file compiled without
-lang c++ (the port builds all game code as C++).
"""
import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from sdk_surface import area  # noqa: E402  one definition of what counts as game code
import game_flags  # noqa: E402


def generate(decomp):
    """(the game's source files in link order, what is wrong with the manifest)"""
    manifest = json.loads((decomp / "progress/GMFE69.port_manifest.json").read_text())
    if manifest.get("schema_version") != 1:
        sys.exit(f"port manifest schema {manifest.get('schema_version')} is not supported; update this tool")

    first = {}  # each file's lowest address in the original
    errors = []
    for addr, _size, name, status, src in manifest["functions"]:
        if not src:
            errors.append(f"{name} @ {addr:#x}: no source")
        elif area(src) == "game":
            if status != "verified":
                errors.append(f"{name} in {src}: {status}, not verified")
            first[src] = min(addr, first.get(src, addr))

    # Files with data but no functions (input tables, globals), and files the manifest doesn't
    # mention because the original's copy is assembly: the game needs both to link.
    with_functions = set(first)
    for addr, _size, _name, _sec, src in manifest["data"]:
        if area(src) == "game" and src not in with_functions:
            first[src] = min(addr, first.get(src, addr))
    for d in ("src/game", "src/ea"):
        for f in sorted((decomp / d).glob("*")):
            if f.suffix in (".c", ".cpp"):
                first.setdefault(f"{d}/{f.name}", 1 << 32)  # after everything with an address

    for src in sorted(first):
        if not (decomp / src).is_file():
            errors.append(f"{src}: listed in the manifest but not in the checkout")
    errors += settings_errors(decomp, set(first))
    return sorted(first, key=lambda src: (first[src], src)), errors


def option(flags, name, default):
    return flags[flags.index(name) + 1].strip(",") if name in flags else default


def settings_errors(decomp, paths):
    """Listed files whose MWCC settings make plain char unsigned, or compile a .c file as C."""
    errors = []
    for f in sorted((decomp / "config/GMFE69").glob("*.json")):
        unit = json.loads(f.read_text())
        src, flags = unit.get("source"), unit.get("compiler_flags")
        if src not in paths or flags is None:
            continue
        if option(flags, "-char", "signed") != "signed":
            errors.append(f"{src}: built with -char unsigned by {f.name}; the port assumes signed char")
        if src.endswith(".c") and option(flags, "-lang", "c") != "c++":
            errors.append(f"{src}: built as C by {f.name}; the port compiles all game code as C++")
    return errors


def fp_contract_sources(decomp, paths):
    """The listed files MWCC compiled with -fp_contract on (off is its default)."""
    found = set()
    for f in sorted((decomp / "config/GMFE69").glob("*.json")):
        unit = json.loads(f.read_text())
        src, flags = unit.get("source"), unit.get("compiler_flags")
        if src in paths and flags is not None and option(flags, "-fp_contract", "off") == "on":
            found.add(src)
    return [p for p in paths if p in found]


def sources(decomp):
    """The game's source files, or exit if the manifest has problems."""
    paths, errors = generate(decomp)
    if errors:
        print("\n".join(errors[:50]), file=sys.stderr)
        sys.exit(f"{len(errors)} problems in the port manifest")
    return paths


def main():
    argparse.ArgumentParser(description=__doc__.split("\n")[0]).parse_args()
    decomp = ROOT / "extern/decomp"
    paths = sources(decomp)
    fused = fp_contract_sources(decomp, paths)
    out = ROOT / "build/gen/decomp_sources.cmake"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("# Generated by tools/gen_sources.py from the decomp's port manifest. Do not edit.\n"
                   "set(DECOMP_SOURCES\n" + "".join(f'  "${{DECOMP_DIR}}/{p}"\n' for p in paths) + ")\n"
                   "set(DECOMP_FP_CONTRACT_SOURCES\n" + "".join(f'  "${{DECOMP_DIR}}/{p}"\n' for p in fused) + ")\n"
                   + game_flags.cmake_block())
    print(f"{len(paths)} game source files")


if __name__ == "__main__":
    main()
