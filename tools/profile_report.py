#!/usr/bin/env python3
"""Summarise a --profile file: CPU time per thread, then each busy thread's hottest stacks.

    python3 tools/profile_report.py PROFILE [--exe build/windows/moh-frontline/moh_frontline.exe]
                                    [--top 8] [--depth 8] [--idle] [--functions 25]

Frames in the executable are symbolised with llvm-symbolizer, from the DWARF line info in moh_frontline.debug next to
the .exe (the build moves it there); frames in system
DLLs show as the nearest export the game found when it wrote the file. A stack's CPU time is the CPU its thread
used in the sample intervals that ended there, so waiting threads don't look busy. --idle also lists where each
thread waits. --functions N lists, per busy thread, the N functions with the most CPU time inclusive: every stack
they are anywhere in counts, once, so a function's share includes what it calls.
"""

import argparse
import bisect
import collections
import os
import shutil
import subprocess
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def find_tool(name):
    """One of llvm-mingw's tools: from $LLVM_MINGW, build/tools/llvm-mingw (as the build looks), or PATH."""
    for folder in (os.environ.get("LLVM_MINGW"), os.path.join(ROOT, "build", "tools", "llvm-mingw")):
        if folder and os.path.exists(os.path.join(folder, "bin", name)):
            return os.path.join(folder, "bin", name)
    return shutil.which(name)


def image_base(exe_path):
    with open(exe_path, "rb") as f:
        head = f.read(4096)
    pe = struct.unpack_from("<I", head, 0x3C)[0]
    return struct.unpack_from("<Q", head, pe + 24 + 24)[0]  # PE32+ optional header's ImageBase


def nearest_symbols(exe_path, offsets):
    """offset -> 'symbol+0xN' from the executable's symbol table, for code without line info (libc++)."""
    nm = find_tool("llvm-nm")
    if nm is None or not offsets:
        return {}
    base = image_base(exe_path)
    out = subprocess.run([nm, "-C", "-n", "--defined-only", exe_path], capture_output=True, text=True,
                         check=False).stdout
    symbols = []
    for line in out.splitlines():
        parts = line.split(" ", 2)
        if len(parts) == 3 and parts[1] in "tT":
            symbols.append((int(parts[0], 16) - base, parts[2]))
    addresses = [a for a, _ in symbols]
    names = {}
    for offset in offsets:
        i = bisect.bisect_right(addresses, offset) - 1
        if i >= 0:
            names[offset] = "%s+0x%x" % (symbols[i][1], offset - symbols[i][0])
    return names


def short(name):
    """Drops template arguments, which make libc++ names unreadable."""
    out = []
    depth = 0
    for c in name:
        if c == "<":
            if depth == 0:
                out.append("<>")
            depth += 1
        elif c == ">" and depth > 0:
            depth -= 1
        elif depth == 0:
            out.append(c)
    return "".join(out)


def parse(path):
    header = {}
    modules = {}
    threads = {}
    stacks = []
    exports = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            parts = line.split()
            if not parts:
                continue
            kind = parts[0]
            if kind == "profile":
                header = {"seconds": float(parts[2]), "tsc_hz": float(parts[4])}
            elif kind == "module":
                modules[parts[1]] = (int(parts[2], 16), int(parts[3], 16))
            elif kind == "thread":
                tid = int(parts[1])
                threads[tid] = {
                    "cycles": int(parts[2]),
                    "cpu_ms": float(parts[3]),
                    "samples": int(parts[4]),
                    "busy": int(parts[5]),
                    "name": " ".join(parts[6:]).replace("_", " "),
                }
            elif kind == "stack":
                stacks.append({
                    "tid": int(parts[1]),
                    "cycles": int(parts[2]),
                    "busy": int(parts[3]),
                    "idle": int(parts[4]),
                    "frames": parts[5:],
                })
            elif kind == "export":
                exports[parts[1]] = parts[2]
    return header, modules, threads, stacks, exports


def debug_file(exe_path):
    """The file holding the executable's debug info: moh_frontline.debug beside moh_frontline.exe."""
    return os.path.splitext(exe_path)[0] + ".debug"


def symbolize(exe_name, exe_path, offsets):
    """offset -> 'function file:line' for frames in the executable."""
    names = {}
    symbolizer = find_tool("llvm-symbolizer")
    if not offsets or not os.path.exists(exe_path) or symbolizer is None:
        if offsets:
            print("(no llvm-symbolizer or %s: executable frames stay as offsets)" % exe_path, file=sys.stderr)
        return names
    if not os.path.exists(debug_file(exe_path)):
        print("(no %s: frames get function names but no source lines)" % debug_file(exe_path), file=sys.stderr)
    ordered = sorted(offsets)
    # Return addresses point after the call; look up the call instruction itself.
    lines = "\n".join(hex(o - 1 if o > 0 else o) for o in ordered) + "\n"
    out = subprocess.run([symbolizer, "--relative-address", "--obj=" + exe_path, "--functions=short",
                          "--demangle", "--no-inlines", "--basenames"],
                         input=lines, capture_output=True, text=True, check=False).stdout
    blocks = out.strip("\n").split("\n\n")
    unnamed = []
    for offset, block in zip(ordered, blocks):
        rows = block.splitlines()
        if len(rows) >= 2:
            function, location = rows[0], rows[1]
            if function == "??":
                unnamed.append(offset)
                continue
            location = location if not location.startswith("??") else ""
            names[offset] = short(function) + ("  " + location if location else "")
    for offset, name in nearest_symbols(exe_path, unnamed).items():
        names[offset] = short(name)
    return names


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("profile")
    parser.add_argument("--exe", default=os.path.join(ROOT, "build", "windows", "moh-frontline", "moh_frontline.exe"))
    parser.add_argument("--top", type=int, default=6, help="stacks per thread")
    parser.add_argument("--depth", type=int, default=8, help="frames per stack")
    parser.add_argument("--min-percent", type=float, default=1.0, help="leave out threads below this %% of a core")
    parser.add_argument("--idle", action="store_true", help="also show where threads wait")
    parser.add_argument("--functions", type=int, default=0,
                        help="also list each busy thread's N functions with the most CPU time, inclusive")
    parser.add_argument("--under", help="with --functions: only stacks through this function (and the share is of "
                        "the time in it)")
    args = parser.parse_args()

    header, modules, threads, stacks, exports = parse(args.profile)
    seconds = header.get("seconds", 1.0)
    tsc_hz = header.get("tsc_hz", 1.0)
    exe_name = os.path.basename(args.exe)

    offsets = set()
    for s in stacks:
        for frame in s["frames"] if args.functions else s["frames"][:args.depth]:
            module, _, offset = frame.partition("+")
            if module == exe_name:
                offsets.add(int(offset, 16))
    names = symbolize(exe_name, args.exe, offsets)

    def frame_name(frame):
        module, _, offset = frame.partition("+")
        if module == exe_name:
            return names.get(int(offset, 16), frame)
        if frame in exports:
            return "%s!%s" % (module, exports[frame])
        return frame

    by_thread = collections.defaultdict(list)
    for s in stacks:
        by_thread[s["tid"]].append(s)

    total_cycles = sum(t["cycles"] for t in threads.values())
    print("%.1f s profiled; all threads together: %.0f%% of a core" % (seconds, 100.0 * total_cycles / tsc_hz / seconds))
    print()
    print("%8s %7s %9s %7s  %s" % ("tid", "% core", "cpu ms", "busy %", "thread"))
    ordered = sorted(threads.items(), key=lambda kv: -kv[1]["cycles"])
    for tid, t in ordered:
        core = 100.0 * t["cycles"] / tsc_hz / seconds
        if core < args.min_percent and not args.idle:
            continue
        busy = 100.0 * t["busy"] / max(t["samples"], 1)
        print("%8d %7.1f %9.0f %7.1f  %s" % (tid, core, t["cpu_ms"], busy, t["name"]))
    for tid, t in ordered:
        core = 100.0 * t["cycles"] / tsc_hz / seconds
        if core < args.min_percent:
            continue
        print()
        print("== %s (tid %d): %.1f%% of a core" % (t["name"], tid, core))
        # Merge stacks that look the same at the shown depth.
        merged = collections.defaultdict(lambda: [0, 0, 0])
        for s in by_thread[tid]:
            key = tuple(s["frames"][:args.depth])
            m = merged[key]
            m[0] += s["cycles"]
            m[1] += s["busy"]
            m[2] += s["idle"]
        if args.functions:
            inclusive = collections.defaultdict(int)
            under_cycles = 0
            for s in by_thread[tid]:
                if args.under and not any(frame_name(f).split("  ")[0] == args.under for f in s["frames"]):
                    continue
                under_cycles += s["cycles"]
                seen = set()
                for frame in s["frames"]:
                    name = frame_name(frame).split("  ")[0]
                    if "!" in name and "+0x" in name:
                        name = name.split("!")[0] + "!..."  # a system DLL's frames, by DLL
                    elif name.startswith(exe_name + "+"):
                        name = "(unnamed)"
                    if name not in seen:
                        seen.add(name)
                        inclusive[name] += s["cycles"]
            base = under_cycles if args.under else t["cycles"]
            print("  inclusive, %% of %s (%.0f ms):" % ("the time in " + args.under if args.under else "the thread",
                                                   1000.0 * base / tsc_hz))
            for name, cycles in sorted(inclusive.items(), key=lambda kv: -kv[1])[:args.functions]:
                print("    %5.1f%%  %s" % (100.0 * cycles / max(base, 1), name))
        hot = sorted(merged.items(), key=lambda kv: -kv[1][0])[:args.top]
        for frames, (cycles, busy, idle) in hot:
            share = 100.0 * cycles / max(t["cycles"], 1)
            print("  %5.1f%% of the thread (%.1f%% of a core), %d busy samples" %
                  (share, 100.0 * cycles / tsc_hz / seconds, busy))
            for frame in frames:
                print("      " + frame_name(frame))
    if args.idle:
        for tid, t in ordered:
            merged = collections.defaultdict(int)
            for s in by_thread[tid]:
                merged[tuple(s["frames"][:args.depth])] += s["idle"]
            waits = sorted(((n, f) for f, n in merged.items() if n), reverse=True)[:2]
            if not waits:
                continue
            print()
            print("-- %s (tid %d) waits in:" % (t["name"], tid))
            for n, frames in waits:
                print("  %d idle samples" % n)
                for frame in frames:
                    print("      " + frame_name(frame))
    return 0


if __name__ == "__main__":
    sys.exit(main())
