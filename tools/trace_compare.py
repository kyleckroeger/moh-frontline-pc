#!/usr/bin/env python3
"""Compare two parity traces: the port's (--trace FILE) and the original's in Dolphin (the
decomp's research/probes/parity_trace.cpp, whose lines Dolphin writes to its log), or two of
either.

  tools/trace_compare.py A B [--tol FIELD=EPS ...] [--tol-default EPS] [--context N] [--json]

The traces are lined up at markers: each start of the program (B) and each change of the
level or of the game state's bits (E level, E gamestate). Between two markers, records are
compared by their distance in updates from the marker before them, so a marker that falls a
few updates later on one side (disc reads take emulated time in Dolphin, none in the port)
shifts everything after it, rather than making every line differ. The shift is reported.

Integers, flags and events are compared exactly. A float (written ~ and its IEEE bits) is
equal within its tolerance: --tol x=0.001 for one field, --tol-default for the rest. The
default is 0, exact bits: start strict, then loosen with reasons.

Prints, per segment, the first difference with the lines around it on both sides, and a
summary: records compared, where floats first differ at all (drift), and which fields drift
first. Exit status 0 if nothing differs beyond the tolerances, 1 otherwise.

Lines without "PT " (Dolphin's log, SLIP lines) are skipped; SLIP lines are counted, since
a slipped frame invalidates exact comparison after it.

  tools/trace_compare.py --legacy DOLPHIN.log PORT_TRACE [--every N]

compares the decomp's older reference logs instead: the TRACE lines of its input probe
(research/probes/input_probe.cpp, every 30 updates: pad, position, yaw, pitch, weapon and
the HUD's ammunition, positions printed to 3 decimals and angles to 4) with the port's PT
records at the same updates. It prints how far the position and angles are apart over time
and where each first exceeds the printed precision.
"""
import argparse
import collections
import json
import re
import struct
import sys

LINE = re.compile(r"PT (\d+) (\w+)(.*)$")
SLIP = re.compile(r"\bSLIP (\d+) (\d+)")
MARKERS = ("level", "gamestate")
PERIODIC = ("S", "P", "W", "A")  # written every N updates, at updates that are multiples of N
# Fields that differ by design: when a disc read ended in retraces after the pad read (the port
# ends a read Dolphin ended late in an update at that update's pad read instead).
IGNORED = {("D", "vi")}


def float_of(bits):
    return struct.unpack("<f", struct.pack("<I", bits))[0]


class Record:
    __slots__ = ("update", "kind", "fields", "text", "line")

    def __init__(self, update, kind, rest, text, line):
        self.update, self.kind, self.text, self.line = update, kind, text, line
        self.fields = []
        words = rest.split()
        if kind == "E" and words:
            self.fields.append(("event", words[0]))
            words = words[1:]
        for w in words:
            key, _, value = w.partition("=")
            self.fields.append((key, value))

    def ident(self):
        """What says which record this is: its kind, the event's name, the AI's index, the slot."""
        d = dict(self.fields)
        return (self.kind, d.get("event"), d.get("i"), d.get("slot"))


def parse(path, skip=()):
    records, slips = [], []
    with open(path, errors="replace") as f:
        for number, line in enumerate(f, 1):
            m = LINE.search(line)
            if m:
                if m.group(2) in skip:
                    continue
                records.append(Record(int(m.group(1)), m.group(2), m.group(3), m.group(0).strip(), number))
                continue
            s = SLIP.search(line)
            if s:
                slips.append((int(s.group(1)), int(s.group(2))))
    return records, slips


def segments(records):
    """[(marker, marker's update, [records])]: split at B and at the level and game-state events."""
    out = []
    current = ["start", 0, []]
    starts = 0
    for r in records:
        d = dict(r.fields)
        marker = None
        if r.kind == "B":
            starts += 1
            marker = f"B#{starts}"
        elif r.kind == "E" and d.get("event") in MARKERS:
            marker = " ".join(f"{k}={v}" for k, v in r.fields if k not in ("from",))
        if marker is not None:
            if current[2] or current[0] != "start":
                out.append(tuple(current))
            current = [marker, r.update, []]
        current[2].append(r)
    out.append(tuple(current))
    # Events at one update can come in either order after a marker: keep the markers'
    # own records first, as both sides write them in the same order anyway.
    return out


def compare_value(key, a, b, tol, tol_default):
    """None if equal, else (kind, size): kind 'float' or 'exact'."""
    if a == b:
        return None
    if a.startswith("~") and b.startswith("~"):
        fa, fb = float_of(int(a[1:], 16)), float_of(int(b[1:], 16))
        eps = tol.get(key, tol_default)
        diff = abs(fa - fb) if fa == fa and fb == fb else float("inf")
        return ("float", diff, diff <= eps)
    return ("exact", None, False)


def show(value):
    if value.startswith("~"):
        return f"{float_of(int(value[1:], 16)):.7g}({value})"
    return value


def period(records):
    """The updates between two state records (S): the trace's N."""
    updates = sorted({r.update for r in records if r.kind == "S"})
    gaps = collections.Counter(b - a for a, b in zip(updates, updates[1:]) if b > a)
    return gaps.most_common(1)[0][0] if gaps else 30


def compare(a_path, b_path, tol, tol_default, context, as_json, skip=()):
    report, lines = compare_files(a_path, b_path, tol, tol_default, context, skip)
    if as_json:
        print(json.dumps(report, indent=1, default=str))
    else:
        print("\n".join(lines))
    return 0 if report["ok"] else 1


def compare_files(a_path, b_path, tol, tol_default, context, skip=()):
    ra, slips_a = parse(a_path, skip)
    rb, slips_b = parse(b_path, skip)
    return compare_records(ra, rb, slips_a, slips_b, tol, tol_default, context, a_path, b_path)


def compare_records(ra, rb, slips_a, slips_b, tol, tol_default, context, a_name="A", b_name="B"):
    """(report, lines): the comparison of two parsed traces."""
    sa, sb = segments(ra), segments(rb)
    every = period(ra)
    report = dict(a=a_name, b=b_name, records_a=len(ra), records_b=len(rb), slips_a=len(slips_a),
                  slips_b=len(slips_b), segments=[], first_float_drift=None, first_divergence=None,
                  first_fields={}, shifts=[], max_float_diff={}, ok=True)
    lines = []
    out = lines.append
    out(f"A: {a_name}: {len(ra)} records, {len(sa)} segments, {len(slips_a)} SLIP")
    out(f"B: {b_name}: {len(rb)} records, {len(sb)} segments, {len(slips_b)} SLIP")
    for i in range(max(len(sa), len(sb))):
        if i >= len(sa) or i >= len(sb):
            extra = sa[i] if i < len(sa) else sb[i]
            out(f"segment {i}: only in {'A' if i < len(sa) else 'B'}: {extra[0]} at update {extra[1]}"
                " (the other trace ends first)")
            report["segments"].append(dict(index=i, marker=extra[0], only=("A" if i < len(sa) else "B")))
            break
        (ma, ua, xa), (mb, ub, xb) = sa[i], sb[i]
        last = i == len(sa) - 1 or i == len(sb) - 1
        seg = dict(index=i, marker_a=ma, marker_b=mb, update_a=ua, update_b=ub, shift=ub - ua, compared=0,
                   float_drift=None, divergence=None)
        report["segments"].append(seg)
        head = f"segment {i}: {ma} at update {ua} (B: {ub}, shift {ub - ua:+d})"
        if ub - ua:
            report["shifts"].append(dict(segment=i, marker=ma, update_a=ua, shift=ub - ua))
        # Where the next marker comes later on one side, compare only as far as the earlier one.
        span = None
        if i + 1 < len(sa) and i + 1 < len(sb):
            span = min(sa[i + 1][1] - ua, sb[i + 1][1] - ub)
            if sa[i + 1][1] - ua != sb[i + 1][1] - ub:
                xa = [r for r in xa if r.update - ua < span or r.kind == "E" or r is xa[0]]
                xb = [r for r in xb if r.update - ub < span or r.kind == "E" or r is xb[0]]
        by_order = False
        if (ub - ua) % every:
            # The state records fall at other distances from the marker: compare the events only,
            # in order (what waits for the script's input happens at the same update on both).
            xa = [r for r in xa if r.kind not in PERIODIC]
            xb = [r for r in xb if r.kind not in PERIODIC]
            seg["periodic"] = "skipped"
            by_order = True
            head += ", events only"
        if ma != mb:
            out(head + f"\n  markers differ: A {ma} / B {mb}")
            seg["divergence"] = dict(reason="marker", a=ma, b=mb)
            report["ok"] = False
            if report["first_divergence"] is None:
                report["first_divergence"] = dict(segment=i, update_a=ua, update_b=ub, reason="marker", a=ma, b=mb)
            break
        found = None
        for j in range(min(len(xa), len(xb))):
            x, y = xa[j], xb[j]
            seg["compared"] = j + 1
            # Events at the end of a segment whose next marker comes later on one side go with
            # that marker: compare them in order too.
            at_end = span is not None and x.update - ua >= span and y.update - ub >= span
            if (not by_order and not at_end and x.update - ua != y.update - ub) or x.ident() != y.ident():
                found = (j, "record", f"A has {x.text!r}, B has {y.text!r}")
                break
            fa, fb = dict(x.fields), dict(y.fields)
            if fa.keys() != fb.keys():
                found = (j, "fields", f"fields differ: {sorted(fa.keys() ^ fb.keys())}")
                break
            bad = []
            for key in fa:
                if key == "event" or (x.kind, key) in IGNORED:
                    continue
                c = compare_value(key, fa[key], fb[key], tol, tol_default)
                if c is None:
                    continue
                if c[0] == "float":
                    k = f"{x.kind}.{key}"
                    if c[1] > report["max_float_diff"].get(k, (0,))[0]:
                        report["max_float_diff"][k] = (c[1], x.update)
                    if seg["float_drift"] is None:
                        seg["float_drift"] = dict(update_a=x.update, kind=x.kind, field=key, a=show(fa[key]),
                                                  b=show(fb[key]), diff=c[1])
                        if report["first_float_drift"] is None:
                            report["first_float_drift"] = dict(segment=i, **seg["float_drift"])
                    if not c[2]:
                        bad.append((key, fa[key], fb[key], c[1]))
                else:
                    bad.append((key, fa[key], fb[key], None))
            if bad:
                found = (j, "value", "; ".join(
                    f"{k}: A {show(va)} B {show(vb)}" + (f" (|d| {d:.3g})" if d is not None else "")
                    for k, va, vb, d in bad))
                for k, *_ in bad:
                    report["first_fields"][f"{x.kind}.{k}"] = report["first_fields"].get(f"{x.kind}.{k}", 0) + 1
                break
        else:
            if len(xa) != len(xb):
                j = min(len(xa), len(xb))
                longer = "A" if len(xa) > len(xb) else "B"
                rest = (xa if longer == "A" else xb)[j]
                shorter = sb if longer == "A" else sa
                if last and i == len(shorter) - 1:
                    # One trace ends here (the run stopped): that's no difference.
                    seg["ended"] = "B" if longer == "A" else "A"
                else:
                    found = (j, "length", f"{longer} goes on: {rest.text!r}")
        drift = seg["float_drift"]
        if found is None:
            out(head + f": {seg['compared']} records equal" + (f", then {seg['ended']} ends" if seg.get("ended") else "")
                + (f"; floats first differ at update {drift['update_a']} ({drift['kind']}.{drift['field']}: "
                   f"{drift['a']} / {drift['b']})" if drift else "; floats exact"))
            continue
        j, reason, what = found
        report["ok"] = False
        at = xa[j] if j < len(xa) else xb[j]
        seg["divergence"] = dict(reason=reason, record=j, update_a=at.update, detail=what)
        if report["first_divergence"] is None:
            report["first_divergence"] = dict(segment=i, **seg["divergence"])
        out(head + f": differs after {j} equal records, at update {at.update} ({reason})")
        if drift:
            out(f"  floats first differ at update {drift['update_a']} ({drift['kind']}.{drift['field']}: "
                f"{drift['a']} / {drift['b']}, |d| {drift['diff']:.3g})")
        out(f"  {what}")
        for side, xs in (("A", xa), ("B", xb)):
            lo = max(0, j - context)
            for r in xs[lo:j + 1]:
                out(f"  {side} {r.line:6d}: {r.text}")
    if report["first_fields"]:
        out("first differing fields: " + ", ".join(f"{k} ({n})" for k, n in sorted(report["first_fields"].items())))
    if report["max_float_diff"]:
        out("largest float differences compared: " + ", ".join(
            f"{k} {d:.3g} (update {u})" for k, (d, u) in sorted(report["max_float_diff"].items(), key=lambda x: -x[1][0])))
    if report["shifts"]:
        out("markers shifted: " + ", ".join(f"segment {x['segment']} {x['shift']:+d}" for x in report["shifts"]))
    out("result: " + ("equal within tolerances" if report["ok"] else "DIFFERENT"))
    return report, lines


LEGACY = re.compile(r"TRACE (\d+) step \d+ pad ([0-9a-f]{4}) (-?\d+) (-?\d+) (-?\d+) (-?\d+) pos (\S+) (\S+) (\S+) "
                    r"yaw (\S+) pitch (\S+) flags \S+ weapon (-?\d+) ammo (-?\d+)/(-?\d+)")


def legacy_compare(log_path, trace_path, every):
    legacy = {}
    with open(log_path, errors="replace") as f:
        for line in f:
            m = LEGACY.search(line)
            if m:
                g = m.groups()
                legacy[int(g[0])] = dict(pad=(int(g[1], 16), int(g[2]), int(g[3]), int(g[4]), int(g[5])),
                                         pos=(float(g[6]), float(g[7]), float(g[8])), yaw=float(g[9]),
                                         pitch=float(g[10]), weapon=int(g[11]), clip=int(g[12]), reserve=int(g[13]))
    port = {}
    for r in parse(trace_path)[0]:
        d = dict(r.fields)
        entry = port.setdefault(r.update, {})
        if r.kind == "S" and "pad" in d:
            sx, sy = d["stick"].split(",")
            cx, cy = d["cstick"].split(",")
            entry["pad"] = (int(d["pad"], 16), int(sx), int(sy), int(cx), int(cy))
        elif r.kind == "P":
            f = {k: float_of(int(v[1:], 16)) for k, v in d.items() if v.startswith("~")}
            entry.update(pos=(f["x"], f["y"], f["z"]), yaw=f["yaw"], pitch=f["pitch"], weapon=int(d["weapon"]),
                         clip=int(d["clip"]), reserve=int(d["reserve"]))
    common = sorted(u for u in legacy if u in port)
    print(f"{log_path}: {len(legacy)} TRACE lines; {trace_path}: {len(common)} at the same updates")
    first = {}
    rows = []
    for u in common:
        a, b = legacy[u], port[u]
        if "pad" in b and a["pad"] != b["pad"]:
            first.setdefault("pad", (u, a["pad"], b["pad"]))
        if "pos" not in b:
            continue
        dpos = max(abs(x - y) for x, y in zip(a["pos"], b["pos"]))
        dyaw = abs(a["yaw"] - b["yaw"])
        dpitch = abs(a["pitch"] - b["pitch"])
        if dpos > 0.0005 + 1e-6:
            first.setdefault("position", (u, a["pos"], tuple(round(v, 3) for v in b["pos"])))
        if dyaw > 0.00005 + 1e-7:
            first.setdefault("yaw", (u, a["yaw"], round(b["yaw"], 4)))
        if dpitch > 0.00005 + 1e-7:
            first.setdefault("pitch", (u, a["pitch"], round(b["pitch"], 4)))
        if a["weapon"] != b["weapon"]:
            first.setdefault("weapon", (u, a["weapon"], b["weapon"]))
        if a["weapon"] >= 0 and (a["clip"], a["reserve"]) != (b["clip"], b["reserve"]):
            first.setdefault("ammo", (u, (a["clip"], a["reserve"]), (b["clip"], b["reserve"])))
        rows.append((u, dpos, dyaw, dpitch))
    print("first beyond the printed precision (update, Dolphin, port):")
    for key in ("pad", "position", "yaw", "pitch", "weapon", "ammo"):
        print(f"  {key:8s} {first.get(key, 'never')}")
    print("update  max|d pos|  |d yaw|   |d pitch|")
    for u, dpos, dyaw, dpitch in rows:
        if u % every == 0:
            print(f"{u:6d}  {dpos:10.4f}  {dyaw:8.4f}  {dpitch:8.4f}")
    return 0 if not first else 1


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "--legacy":
        lp = argparse.ArgumentParser(prog="trace_compare.py --legacy")
        lp.add_argument("log")
        lp.add_argument("trace")
        lp.add_argument("--every", type=int, default=300, help="print the distance every N updates")
        la = lp.parse_args(sys.argv[2:])
        sys.exit(legacy_compare(la.log, la.trace, la.every))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--tol", action="append", default=[], metavar="FIELD=EPS",
                    help="tolerance for a float field (x, y, z, yaw, pitch, vx, vy, vz, hp), absolute")
    ap.add_argument("--tol-default", type=float, default=0.0, help="tolerance for other floats (default 0: exact)")
    ap.add_argument("--context", type=int, default=4, help="records shown before a difference")
    ap.add_argument("--json", action="store_true", help="print the report as JSON")
    ap.add_argument("--skip", default="", help="record kinds to leave out, e.g. D (disc reads' ends)")
    args = ap.parse_args()
    tol = {}
    for t in args.tol:
        key, _, value = t.partition("=")
        tol[key] = float(value)
    sys.exit(compare(args.a, args.b, tol, args.tol_default, args.context, args.json, tuple(args.skip)))


if __name__ == "__main__":
    main()
