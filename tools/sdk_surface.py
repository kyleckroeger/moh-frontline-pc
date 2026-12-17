#!/usr/bin/env python3
"""List the GameCube SDK surface the game uses, and who provides each piece on PC.

The game and EA library code reach the Dolphin SDK through a fixed set of
functions and globals. This tool finds that set from the original executable's
relocation tables, which its ELF preserves, so it sees exactly the calls the game makes. Each symbol is then looked up in:

  pc/      this repo's own SDK code (the gaps Aurora doesn't fill)
  Aurora   the GX/OS/DVD/CARD/PAD/VI compatibility layer

and written to pc/sdk_surface.tsv:

  name  kind  module  refs  provider  where

  kind      func or data
  refs      relocations from game code or game-owned data to the symbol
  provider  pc, aurora, aurora-stub (body calls UNIMPLEMENTED or similar),
            aurora-empty (body is {}), pc-wrapped (game code reaches Aurora's
            version through a pc/sdk wrapper, renamed by pc/game_prelude.h),
            conflict (defined in both pc/ and Aurora), or missing

Relocations don't show GX's inline vertex functions, which write to the graphics
FIFO without calling anything; Aurora provides those in its headers.

Usage: tools/sdk_surface.py [--elf PATH]
Exits non-zero if a symbol is missing or in conflict.

The ELF comes from your own disc. Point --elf at it, or at a decomp checkout's
orig/GMFE69/Moh2RelGC.elf.
"""
import argparse
import bisect
import collections
import hashlib
import json
import os
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ELF_SHA1 = "eb75ebc0073db35e75eba06742b151591d36c004"

# Where each decomp source tree sits on PC.
SDK_PREFIXES = ("src/dolphin/", "src/dolsdk2001/", "src/tww/dolphin/", "src/tww/odenotstub/",
                "src/tww/OdemuExi2/", "src/tww/TRK_MINNOW_DOLPHIN/")
HOST_PREFIXES = ("src/msl/", "src/prime/runtime/", "src/tww/PowerPC_EABI_Support/")
DECOMP = ROOT / "extern/decomp"
AURORA = ROOT / "extern/aurora"
TABLE = ROOT / "pc/sdk_surface.tsv"


def area(source):
    if source.startswith(SDK_PREFIXES):
        return "sdk"
    if source.startswith(HOST_PREFIXES):
        return "host"
    if source == "original":  # data the decomp takes from the original's bytes
        return "unowned"
    return "game"


def module(source):
    parts = source.split("/")
    if parts[1] in ("dolphin", "dolsdk2001"):
        return parts[2]
    if parts[1] == "tww" and parts[2] == "dolphin":
        return parts[3]
    if "odenotstub" in source:
        return "odenotstub"
    if "OdemuExi2" in source:
        return "odemuexi2"
    if "TRK" in source:
        return "trk"
    return parts[1]


# --- ELF ------------------------------------------------------------------

def read_elf(path):
    d = path.read_bytes()
    if d[:4] != b"\x7fELF" or d[4] != 1 or d[5] != 2:
        sys.exit(f"{path}: not a 32-bit big-endian ELF")
    shoff = struct.unpack_from(">I", d, 0x20)[0]
    shnum, shstr = struct.unpack_from(">HH", d, 0x30)
    secs = [struct.unpack_from(">10I", d, shoff + 40 * i) for i in range(shnum)]

    def cstr(at):
        return d[at:d.index(b"\0", at)].decode("latin1")

    names = [cstr(secs[shstr][4] + s[0]) for s in secs]
    symtabs = {}
    for i, s in enumerate(secs):
        if s[1] != 2:
            continue
        strtab = secs[s[6]]
        syms = []
        for at in range(s[4], s[4] + s[5], 16):
            name_at, value, size, info, _, shndx = struct.unpack_from(">IIIBBH", d, at)
            syms.append((cstr(strtab[4] + name_at), value))
        symtabs[i] = syms
    relocs = []  # (section the reloc patches, location, target name, target address)
    for s in secs:
        if s[1] != 4:
            continue
        syms = symtabs[s[6]]
        target_sec = names[s[7]]
        for at in range(s[4], s[4] + s[5], 12):
            off, info, _ = struct.unpack_from(">IIi", d, at)
            relocs.append((target_sec, off) + syms[info >> 8])
    return relocs


# --- Definitions in C/C++ source --------------------------------------------

COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)
DISABLED = re.compile(r"^[ \t]*#[ \t]*if[ \t]+0\b.*?^[ \t]*#[ \t]*(?:else|elif|endif)\b", re.M | re.S)
DEFN = re.compile(r"^(?:extern[ \t]+\"C\"[ \t]+)?[A-Za-z_][\w \t\*&:<>,]*?\b([A-Za-z_]\w*)[ \t]*\(([^;{}()]|\([^;{}()]*\))*\)[ \t\w]*\n?\s*\{", re.M)
STUB = re.compile(r"\b(UNIMPLEMENTED|STUB|unimplemented|stubbed)\b")
ALIAS = re.compile(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)[ \t]+([A-Za-z_]\w*)[ \t]*$", re.M)
# A function-like rename in the prelude: #define CARDInit(...) pcCARDInit()
CALL_ALIAS = re.compile(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)\([^)]*\)[ \t]+([A-Za-z_]\w*)[ \t]*\(", re.M)
KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "catch"}


def source_text(path):
    """A file without its comments and `#if 0` blocks."""
    return DISABLED.sub("", COMMENT.sub("", path.read_text(errors="replace")))


def body_after(text, brace):
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[brace + 1:i]
    return text[brace + 1:]


def definitions(root, subdirs):
    """name -> (state, relative path); state is ok, stub or empty."""
    found, aliases = {}, {}
    for sub in subdirs:
        base = root / sub
        if not base.is_dir():
            continue
        for path in sorted(base.rglob("*")):
            if path.suffix not in (".c", ".cpp", ".cc", ".mm", ".h", ".hpp", ".inc"):
                continue
            if "tests" in path.relative_to(base).parts:
                continue  # test doubles, not providers
            text = source_text(path)
            for m in DEFN.finditer(text):
                name = m.group(1)
                if name in KEYWORDS:
                    continue
                body = body_after(text, m.end() - 1)
                state = "stub" if STUB.search(body) else "empty" if not body.strip() else "ok"
                prev = found.get(name)
                if prev is None or (prev[0] != "ok" and state == "ok"):
                    found[name] = (state, str(path.relative_to(root)))
            for alias, real in ALIAS.findall(text):
                aliases.setdefault(alias, real)
    for alias, real in aliases.items():
        seen = set()
        while real in aliases and real not in found and real not in seen:
            seen.add(real)
            real = aliases[real]
        if alias not in found and real in found:
            found[alias] = (found[real][0], f"{found[real][1]} (as {real})")
    # Data: plain global definitions at file scope, e.g. "OSHeapHandle __OSCurrHeap = -1;"
    return found


def data_definitions(root, subdirs, names):
    found = {}
    for sub in subdirs:
        base = root / sub
        if not base.is_dir():
            continue
        for path in sorted(base.rglob("*")):
            if path.suffix not in (".c", ".cpp", ".cc", ".mm"):
                continue
            if "tests" in path.relative_to(base).parts:
                continue
            text = source_text(path)
            for name in names:
                if name not in found and re.search(
                        rf"^(?:extern[ \t]+\"C\"[ \t]+(?=[^;\n]*=)|(?!\s*extern\b))[A-Za-z_][\w \t\*:<>,]*\b{re.escape(name)}\b\s*(\[[^\]]*\]\s*)*(=|;)",
                        text, re.M):
                    found[name] = ("ok", str(path.relative_to(root)))
    return found


# --- Main ---------------------------------------------------------------------

def find_elf(arg):
    cands = [arg] if arg else []
    cands += [os.environ.get("MOH_FRONTLINE_ELF"), DECOMP / "orig/GMFE69/Moh2RelGC.elf",
              ROOT.parent / "moh-frontline/orig/GMFE69/Moh2RelGC.elf"]
    for c in cands:
        if c and Path(c).is_file():
            return Path(c)
    sys.exit("Moh2RelGC.elf not found: pass --elf or set MOH_FRONTLINE_ELF")


def build(elf):
    manifest = json.loads((DECOMP / "progress/GMFE69.port_manifest.json").read_text())
    if hashlib.sha1(elf.read_bytes()).hexdigest() != ELF_SHA1:
        sys.exit(f"{elf}: not the GMFE69 rev 0 Moh2RelGC.elf")

    funcs = sorted((a, s, n, src) for a, s, n, _st, src in manifest["functions"])
    starts = [f[0] for f in funcs]
    func_at = {a: (n, area(src), src) for a, _s, n, src in funcs}
    datas = sorted((a, s, n, src) for a, s, n, _sec, src in manifest["data"])
    dstarts = [d[0] for d in datas]
    data_at = {a: (n, area(src), src) for a, _s, n, src in datas}

    def owner(addr, table, keys):
        i = bisect.bisect_right(keys, addr) - 1
        if i >= 0 and addr < table[i][0] + max(table[i][1], 1):
            return table[i]
        return None

    refs = collections.Counter()
    kinds = {}
    for sec, loc, _name, value in read_elf(elf):
        tgt = func_at.get(value) or data_at.get(value)
        if not tgt or tgt[1] != "sdk":
            continue
        target = tgt[0]
        site = owner(loc, funcs, starts) if sec in (".text", ".init") else owner(loc, datas, dstarts)
        if site is None:
            continue
        if area(site[3]) == "game":
            refs[target] += 1
            kinds[target] = ("func" if value in func_at else "data", module(tgt[2]))

    globals_used = [n for n, (kind, _m) in kinds.items() if kind == "data"]

    def provided(root, dirs, data_dirs):
        return data_definitions(root, data_dirs, globals_used) | definitions(root, dirs)

    adefs = provided(AURORA, ["lib", "include/dolphin"], ["lib"])
    pdefs = provided(ROOT, ["pc/sdk"], ["pc/sdk"])

    # Calls the game reaches through a PC wrapper in front of Aurora's version.
    prelude = ROOT / "pc/sdk/include/pc/game_prelude.h"
    wrapped = {}
    if prelude.is_file():
        text = COMMENT.sub("", prelude.read_text())
        for real, wrapper in ALIAS.findall(text) + CALL_ALIAS.findall(text):
            if wrapper in pdefs:
                wrapped[real] = pdefs[wrapper][1]

    rows = []
    for name in sorted(refs, key=lambda n: (kinds[n][1], n)):
        kind, mod = kinds[name]
        p, a = pdefs.get(name), adefs.get(name)
        if name in wrapped and a:
            rows.append((name, kind, mod, refs[name], "pc-wrapped", f"{wrapped[name]} over {a[1]}"))
            continue
        if p and a and "(as " not in a[1]:  # a pc/sdk function may replace one of Aurora's macros
            provider, where = "conflict", f"{p[1]} + {a[1]}"
        elif p:
            provider, where = "pc" if p[0] == "ok" else f"pc-{p[0]}", p[1]
        elif a:
            provider, where = "aurora" if a[0] == "ok" else f"aurora-{a[0]}", a[1]
        else:
            provider, where = "missing", ""
        rows.append((name, kind, mod, refs[name], provider, where))
    return rows


def summary(rows):
    by = collections.defaultdict(collections.Counter)
    for _name, _kind, mod, _refs, provider, _where in rows:
        by[mod][provider] += 1
    provs = sorted({p for c in by.values() for p in c})
    out = [f"{len(rows)} SDK symbols referenced from game code", ""]
    out.append(f"{'module':<10}" + "".join(f"{p:>14}" for p in provs))
    for mod in sorted(by, key=lambda m: -sum(by[m].values())):
        out.append(f"{mod:<10}" + "".join(f"{by[mod][p] or '':>14}" for p in provs))
    out.append(f"{'total':<10}" + "".join(f"{sum(c[p] for c in by.values()):>14}" for p in provs))
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--elf")
    args = ap.parse_args()
    if not (AURORA / "lib").is_dir():
        sys.exit("extern/aurora is missing: git submodule update --init --recursive")
    rows = build(find_elf(args.elf))
    TABLE.write_text("name\tkind\tmodule\trefs\tprovider\twhere\n"
                     + "".join("\t".join(map(str, r)) + "\n" for r in rows))
    print(summary(rows))
    bad = [f"{r[0]}: {r[4]} {r[5]}".rstrip() for r in rows if r[4] in ("missing", "conflict")]
    if bad:
        sys.exit("\n".join(bad))


if __name__ == "__main__":
    main()
