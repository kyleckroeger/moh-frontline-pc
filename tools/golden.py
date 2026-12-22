#!/usr/bin/env python3
"""Golden fingerprints: play every campaign level in lockstep with a fixed script, and check game state is unchanged.

    python3 tools/golden.py record --exe /mnt/c/.../moh_frontline.exe --disc 'C:\\...\\disc.iso' \\
        --runs /mnt/c/.../golden-runs [--template /mnt/c/.../user-template] [--levels 1,2,6_1...]
    python3 tools/golden.py check  (the same options) [--reference-exe /mnt/c/.../old/moh_frontline.exe]

Each level starts with --level, plays its script (golden_script) for a fixed number of frames with --lockstep and
--fingerprint, four games at a time, headless. `record` writes tests/golden/<level>.txt; `check` plays again and
compares, per level: identical, or the first frame that differs, whether game memory or the game's globals differ
(and which 4 MB of game memory) at the next checkpoint. With --reference-exe (a build of the commit the golden files
come from) it also plays that build to the first differing frame, dumps both states and names what differs: the
game's globals by symbol, game memory by region, with pointers decoded.

    python3 tools/golden.py coverage  (the same options) [--heading DEGREES]

`coverage` plays the scripts with the parity trace (--trace) and reports per level what the player did: the first
shot, rounds fired, reloads, grenades thrown, distance walked, enemies met (within MET_M) and killed, damage taken
and deaths (coverage.md and coverage.json in the run folder). --heading makes every script start by turning that
far, to choose a level's HEADING.

Fingerprints count pointers by what they point to (pc/main/fingerprint.cpp), so a build that plays the same as the
one recorded gives the same files. A golden file holds hashes only: per frame the low 8 bits of the hash of all game
state; every CHECKPOINT frames and at the end the full hashes, of game memory, the globals and each 4 MB of game
memory, and a hash of every frame's full hash so far. Run folders (--runs, on a Windows drive) keep each level's
output (out.txt) and fingerprints (fp.txt).
"""

import argparse
import bisect
import concurrent.futures
import hashlib
import json
import os
import random
import shutil
import struct
import subprocess
import sys
import threading
import time

# The mouse turns the recordings were made with, whatever settings.ini defaults to now.
PINNED_MOUSE = ["--mouse-sensitivity", "2.5", "--aim-sensitivity", "1", "--scope-sensitivity", "1"]

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import level_smoke  # noqa: E402
import pipeline_seed  # noqa: E402
from level_smoke import CAMPAIGN, level_id, windows_path, kill_leftovers  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GOLDEN = os.path.join(ROOT, "tests", "golden")
FORMAT = 1
FRAMES = 6000
# Levels that need longer to reach play: in 6_1 the landing craft reaches the beach near frame 7000.
LEVEL_FRAMES = {"6_1": 10000}

# Mouse counts per degree of turn (x: right).
COUNTS_PER_DEGREE = 18.2
# Each level's heading: the turn (degrees, right) at the start of play that points its walk somewhere open with
# enemies, chosen by `coverage` runs of each heading (golden.py coverage --heading). From there the script keeps
# to it, within WANDER degrees either way, and turns SWEEP degrees every SWEEP_EVERY frames, which gets it out of
# a dead end.
HEADING = {"6_2": 270, "1_3": 90, "1_4": 180, "2_2": 90, "3_1": 90, "3_2": 270, "3_3": 270, "4_3": 270, "5_3": 270}
# Levels whose player starts with something other than a gun in hand: mouse wheel steps (down: positive) at the
# start of play to one.
SWITCH = {"2_3": -1}  # 2_3 starts with grenades (slot 33): one step up is the Colt
WANDER = 35
# Levels that do better turning further either way: in 4_1 the player is handed his Colt sooner (near frame 2500
# instead of 3750), whatever the heading.
LEVEL_WANDER = {"4_1": 90}
SWEEP = 90
SWEEP_EVERY = 1600
CHECKPOINT = 500
PER_LINE = 64  # per-frame hashes on a line

# Where a level's script starts: past loading (the first update in a level is near frame 105, level_smoke).
START = 150


def level_frames(level):
    return LEVEL_FRAMES.get(level, FRAMES)


def golden_script(level, frames=None, heading=None):
    """The level's input script: --press items. Fixed per level (its own seed for turns), played from START.

    Briefing and objective screens: A every 100 frames for 1200 frames. Then it turns to the level's heading and
    walks forward with pauses, turning with the mouse every 120 frames within WANDER degrees of the heading, and
    SWEEP degrees further every SWEEP_EVERY frames; it looks up and down a little, strafes, fires bursts, reloads,
    uses, crouches and stands, jumps, throws a grenade, hits with the weapon, switches weapons and back, and aims.
    """
    frames = frames or level_frames(level)
    heading = HEADING.get(level, 0) if heading is None else heading
    rng = random.Random("golden:" + level)
    items = []

    def add(frame, what, to=None):
        if frame < frames:
            items.append((frame, "%d-%d:%s" % (frame, min(to, frames), what) if to is not None else "%d:%s" % (frame, what)))

    for f in range(START, START + 1200, 100):
        add(f, "a")
    play = START + 300
    f = play
    while f < frames:  # walk, stop a moment, walk on
        add(f, "forward", f + 700)
        f += 800
    side = rng.choice(("strafeleft", "straferight"))
    for f in range(play + 200, frames, 400):
        add(f, side, f + 59)
        side = "straferight" if side == "strafeleft" else "strafeleft"
    # Turns: to the heading at the start, then within WANDER of it, sweeping on now and then. Mouse counts are
    # whole, so the script keeps count of where it points.
    pointing = 0
    if heading:
        add(play, "mousex=%d" % round(heading * COUNTS_PER_DEGREE))
        pointing = round(heading * COUNTS_PER_DEGREE)
    steps = SWITCH.get(level, 0)
    for i in range(abs(steps)):
        add(play + 20 + 15 * i, "key=Wheel Down" if steps > 0 else "key=Wheel Up")
    base = heading
    for f in range(play + 100, frames, 120):
        if f - play >= SWEEP_EVERY and (f - play) % SWEEP_EVERY < 120:
            base += SWEEP
        wander = LEVEL_WANDER.get(level, WANDER)
        target = round((base + rng.uniform(-wander, wander)) * COUNTS_PER_DEGREE)
        if target != pointing:
            add(f, "mousex=%d" % (target - pointing))
            pointing = target
    for f in range(play + 160, frames, 600):  # look up or down, and back
        pitch = rng.choice((-120, -60, 60, 120))
        add(f, "mousey=%d" % pitch)
        add(f + 240, "mousey=%d" % -pitch)
    for f in range(play + 50, frames, 90):
        add(f, "key=Mouse1", f + 19)
    for f in range(play + 400, frames, 600):
        add(f, "key=R")
    for f in range(play + 30, frames, 250):
        add(f, "key=E")
    for f in range(play + 900, frames, 1500):
        add(f, "key=Left Ctrl")
        add(f + 300, "key=Left Ctrl")
    for f in range(play + 500, frames, 700):
        add(f, "key=Space")
    for f in range(play + 1300, frames, 2500):
        add(f, "key=F", f + 40)
    for f in range(play + 650, frames, 800):
        add(f, "key=Q")
    for f in range(play + 2000, frames, 3000):
        add(f, "key=Wheel Down")
        add(f + 500, "key=Wheel Up")
    for f in range(play + 2800, frames, 3000):
        add(f, "key=Mouse2", f + 90)
    return ",".join(text for _, text in sorted(items))


def script_id(level, frames):
    return hashlib.sha1(golden_script(level, frames).encode()).hexdigest()[:16]


def combine(h, v):
    return ((h ^ v) * 0x9E3779B97F4A7C15 + 0x632BE59BD9B4E019) & 0xFFFFFFFFFFFFFFFF


def read_fingerprints(path):
    """fp.txt: {frame: (all, memory, globals, [16 per 4 MB])}."""
    out = {}
    with open(path) as f:
        for line in f:
            p = line.split()
            if len(p) < 4:
                continue
            out[int(p[0])] = (int(p[1], 16), int(p[2], 16), int(p[3], 16), p[4:])
    return out


def golden_text(level, frames, fps):
    lines = ["# Golden fingerprints (tools/golden.py): hashes of game state, no game data.",
             "format %d" % FORMAT, "level %s" % level, "frames %d" % frames, "script %s" % script_id(level, frames)]
    chain = 0
    row = []
    for frame in range(1, frames + 1):
        h = fps.get(frame)
        if h is None:
            raise ValueError("%s: no fingerprint for frame %d" % (level, frame))
        chain = combine(chain, h[0])
        row.append("%02x" % (h[0] & 0xFF))
        if len(row) == PER_LINE or frame == frames:
            lines.append("f %d %s" % (frame - len(row) + 1, "".join(row)))
            row = []
        if frame % CHECKPOINT == 0 or frame == frames:
            lines.append("c %d %016x %016x %016x %016x %s" % (frame, chain, h[0], h[1], h[2], " ".join(h[3])))
    return "\n".join(lines) + "\n"


def read_golden(path):
    g = {"short": {}, "checks": {}}
    with open(path) as f:
        for line in f:
            p = line.split()
            if not p or p[0].startswith("#"):
                continue
            if p[0] == "f":
                first = int(p[1])
                for i in range(0, len(p[2]), 2):
                    g["short"][first + i // 2] = int(p[2][i:i + 2], 16)
            elif p[0] == "c":
                g["checks"][int(p[1])] = {"chain": int(p[2], 16), "all": int(p[3], 16), "memory": int(p[4], 16),
                                          "globals": int(p[5], 16), "groups": p[6:]}
            else:
                g[p[0]] = p[1]
    return g


def compare(golden, fps):
    """Where a run's fingerprints differ from a golden file's: None if they don't."""
    frames = int(golden["frames"])
    chain = 0
    first = None
    for frame in range(1, frames + 1):
        h = fps.get(frame)
        if h is None:
            return {"missing": frame, "first": first}
        chain = combine(chain, h[0])
        if first is None and (h[0] & 0xFF) != golden["short"].get(frame):
            first = frame
        check = golden["checks"].get(frame)
        if check is not None and (chain != check["chain"] or first is not None):
            what = []
            if h[1] != check["memory"]:
                groups = [i for i, (a, b) in enumerate(zip(h[3], check["groups"])) if a != b]
                what.append("game memory (%s)" % ", ".join("%d-%d MB" % (4 * i, 4 * i + 4) for i in groups))
            if h[2] != check["globals"]:
                what.append("the game's globals")
            return {"first": first, "checkpoint": frame, "differs": what or ["nothing at the checkpoint"],
                    "short_hashes_matched": first is None}
    return None


def run_level(args, exe, level, run, frames, extra=(), stop=None, script=None):
    """Plays the level's script (or another) for frames (stopping at stop, if given) and reads its fingerprints."""
    shutil.rmtree(run, ignore_errors=True)
    os.makedirs(run)
    if args.template:
        shutil.copytree(args.template, os.path.join(run, "user"))
    else:
        os.makedirs(os.path.join(run, "user"))
    run_win = windows_path(run)
    cmd = [exe, "--headless", "--lockstep", *PINNED_MOUSE, "--user", run_win + "\\user", "--level", level, "--exit-after",
           str(stop or frames), "--fingerprint", run_win + "\\fp.txt", "--press", script or golden_script(level, frames)]
    cmd += list(extra)
    cmd.append(args.disc)
    start = time.monotonic()
    result = {"level": level}
    lines = []
    stalled_at = None
    with open(os.path.join(run, "out.txt"), "w") as out:
        proc = subprocess.Popen(cmd, cwd=run, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                errors="replace", bufsize=1)

        def pump():
            for line in proc.stdout:
                out.write(line)
                lines.append(line.rstrip("\n"))
        reader = threading.Thread(target=pump, daemon=True)
        reader.start()
        while proc.poll() is None:
            time.sleep(0.5)
            elapsed = time.monotonic() - start
            if stalled_at is None and any(level_smoke.STALL in l for l in lines[-50:]):
                stalled_at = elapsed
            if (stalled_at is not None and elapsed - stalled_at > 10) or elapsed > args.timeout:
                kill_leftovers(run_win)
                result["killed"] = "hang" if stalled_at is not None else "timeout"
                proc.wait(30)
                break
        reader.join(5)
    result["exit_code"] = proc.returncode
    result["wall_s"] = round(time.monotonic() - start, 1)
    result["crash"] = next((l.strip() for l in lines if level_smoke.CRASH.match(l.strip())), None)
    try:
        result["fps"] = read_fingerprints(os.path.join(run, "fp.txt"))
    except OSError:
        result["fps"] = {}
    return result


# Coverage: what a level's script gets the player to do, from the parity trace (pc/parity/parity_trace.cpp).

GRENADE_SLOTS = (33, 34)  # the hand grenades' weapon slots (in 1_1, 2_1, 4_2 the player is given a few)
TRACE_EVERY = 5  # updates between state records in a coverage run
MET_M = 25.0  # an enemy this close (in metres, across the ground) counts as met


def float_bits(text):
    """A trace float, ~ and its IEEE bits in hex."""
    return struct.unpack("<f", struct.pack("<I", int(text.lstrip("~"), 16)))[0]


def play_frames(frames_csv):
    """frames.csv: the first frame at which each count of level updates is reached."""
    first = {}
    try:
        with open(frames_csv) as f:
            header = f.readline().strip().split(",")
            col = header.index("level_updates")
            for line in f:
                p = line.split(",")
                n = int(p[col])
                if n not in first:
                    first[n] = int(p[0])
    except (OSError, ValueError, IndexError):
        pass
    return first


def coverage(trace_path, frames_csv=None):
    """What the player did in a run: first shot, shots, reloads, grenades, distance, AI met and killed, damage."""
    first_frame = play_frames(frames_csv) if frames_csv else {}
    play_start = None
    out = {"first_shot_frame": None, "shots": 0, "reloads": 0, "grenades": 0, "distance_m": 0.0,
           "ai_engaged": 0, "ai_killed": 0, "damage_taken": 0, "deaths": 0, "first_damage_frame": None}
    slots = {}
    last_pos = None
    engaged, killed, alive = set(), set(), {}

    def frame_of(update):
        if play_start is None:
            return None
        n = update - play_start
        while n > 0 and n not in first_frame:
            n -= 1
        return first_frame.get(n, n + START)

    try:
        f = open(trace_path, errors="replace")
    except OSError:
        return None
    with f:
        for line in f:
            p = line.split()
            if len(p) < 3 or p[0] != "PT":
                continue
            update, kind = int(p[1]), p[2]
            if kind == "B":
                play_start, last_pos, slots = None, None, {}
                continue
            if kind == "E":
                if p[3] == "gamestate" and play_start is None and int(p[5].split("=")[1], 16) & 4:
                    play_start = update
                elif p[3] == "health":
                    a, b = int(p[4].split("=")[1]), int(p[5].split("=")[1])
                    if b < a and play_start is not None:
                        out["damage_taken"] += a - b
                        if out["first_damage_frame"] is None:
                            out["first_damage_frame"] = frame_of(update)
                elif p[3] in ("death", "respawn"):
                    if p[3] == "death":
                        out["deaths"] += 1
                    last_pos, slots = None, {}  # the player is made again, with his weapons
                continue
            if play_start is None:
                continue
            v = dict(kv.split("=", 1) for kv in p[3:] if "=" in kv)
            if kind == "P":
                pos = (float_bits(v["x"]), float_bits(v["y"]))
                if last_pos is not None and int(v["flags"], 16) & 1 == 0:
                    step = ((pos[0] - last_pos[0]) ** 2 + (pos[1] - last_pos[1]) ** 2) ** 0.5
                    if step < 20.0:  # not a respawn or a scripted move
                        out["distance_m"] += step
                last_pos = pos
            elif kind == "W":
                slot, clip, reserve = int(v["slot"]), int(v["clip"]), int(v["reserve"])
                was = slots.get(slot)
                if was is not None:
                    total, was_total = clip + reserve, was[0] + was[1]
                    if slot in GRENADE_SLOTS:
                        out["grenades"] += max(0, was_total - total)
                    else:
                        if clip > was[0] and reserve < was[1]:
                            out["reloads"] += 1
                        used = max(0, was_total - total)
                        if used:
                            out["shots"] += used
                            if out["first_shot_frame"] is None:
                                out["first_shot_frame"] = frame_of(update)
                slots[slot] = (clip, reserve)
            elif kind == "A" and v["team"] == "2" and v["kind"] in ("4", "7"):  # a German soldier or tank
                ident = v["id"]
                hp = float_bits(v["hp"])
                if hp > 0:
                    alive[ident] = True
                    if last_pos is not None and ((float_bits(v["x"]) - last_pos[0]) ** 2 +
                                                 (float_bits(v["y"]) - last_pos[1]) ** 2) ** 0.5 < MET_M:
                        engaged.add(ident)
                elif alive.get(ident):
                    killed.add(ident)
    out["ai_engaged"] = len(engaged)
    out["ai_killed"] = len(killed)
    out["distance_m"] = round(out["distance_m"], 1)
    return out


# Symbol-aware differences between two dumps (--reference-exe).

class PE:
    """An .exe's sections and its COFF symbol table, read as pc/main/fingerprint.cpp reads them."""

    def __init__(self, exe):
        with open(exe, "rb") as f:
            self.bytes = f.read()
        b = self.bytes
        nt = struct.unpack_from("<I", b, 0x3C)[0]
        nsec, _, table_at, count, opt_size = struct.unpack_from("<HIIIH", b, nt + 6)
        self.base = struct.unpack_from("<Q", b, nt + 24 + 24)[0]
        self.sections = {}  # name: (address, virtual size, file offset, size in the file)
        order = []
        for i in range(nsec):
            o = nt + 24 + opt_size + 40 * i
            name = b[o:o + 8].rstrip(b"\0").decode("latin-1")
            vsize, va, rsize, raw = struct.unpack_from("<IIII", b, o + 8)
            if name.startswith("/"):  # a long name, in the string table
                name = self._string(table_at, count, int(name[1:]))
            self.sections.setdefault(name, (self.base + va, vsize, raw, rsize))
            order.append(self.base + va)
        named = {}
        i = 0
        while i < count:
            o = table_at + 18 * i
            short = b[o:o + 8]
            value, number, _, storage, aux = struct.unpack_from("<IhHBB", b, o + 8)
            if (storage == 2 or (storage == 3 and aux == 0)) and 0 < number <= nsec:
                if struct.unpack_from("<I", short)[0] != 0:
                    name = short.split(b"\0")[0].decode("latin-1")
                else:
                    name = self._string(table_at, count, struct.unpack_from("<I", short, 4)[0])
                # lld's names for unnamed data ($R...) are numbered in link order; section names aren't symbols.
                if name and name[0] not in "$.":
                    address = order[number - 1] + value
                    if address not in named or name < named[address]:
                        named[address] = name
            i += 1 + aux
        self.symbols = sorted(named.items())  # (address, name): the first name by name at each address

    def _string(self, table_at, count, offset):
        start = table_at + 18 * count + offset
        return self.bytes[start:self.bytes.index(b"\0", start)].decode("latin-1")

    def read(self, address, size):
        for va, vsize, raw, rsize in self.sections.values():
            if va <= address < va + vsize:
                o = address - va
                return self.bytes[raw + o:raw + min(o + size, rsize, vsize)] if o < rsize else b""
        return b""


def fnv1a(name):
    h = 2166136261
    for c in name.encode("latin-1") if isinstance(name, str) else name:
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h


TAGS = (0xA5A5, 0x5A5C, 0x5A5A, 0x5A5B, 0xC3C3)


class Image:
    """An .exe's symbols as the fingerprint names them, to name places in the game's globals and decode normalized
    pointers."""

    def __init__(self, exe):
        self.pe = PE(exe)
        self.syms = self.pe.symbols
        self.data = self.pe.sections.get(".gdata", (0, 0))[:2]
        self.bss = self.pe.sections.get(".gbss", (0, 0))[:2]
        self.by_hash = {}
        for _, name in self.syms:
            self.by_hash.setdefault(fnv1a(name) & 0xFFFFFF, name)
        self.globals = []  # (offset in the globals as the fingerprint counts them, name)
        for addr, name in self.syms:
            if self.data[0] <= addr < self.data[0] + self.data[1]:
                self.globals.append((addr - self.data[0], name))
            elif self.bss[0] <= addr < self.bss[0] + self.bss[1]:
                self.globals.append((self.data[1] + addr - self.bss[0], name))
        self.globals.sort()
        self.offsets = [o for o, _ in self.globals]
        self.constants = None

    def global_at(self, offset):
        i = bisect.bisect_right(self.offsets, offset) - 1
        if i < 0:
            return "(before the first global)", offset
        return self.globals[i][1], offset - self.globals[i][0]

    def global_extent(self, name):
        """Where a global's bytes are: from its offset to the next global's."""
        if not hasattr(self, "extents"):
            ends = self.offsets[1:] + [self.data[1] + self.bss[1]]
            self.extents = {n: (o, e) for (o, n), e in zip(self.globals, ends)}
        return self.extents.get(name)

    def constant(self, h):
        """The text of a string literal in .rdata with that hash (the fingerprint's name for a constant), if any."""
        if getattr(self, "constants", None) is None:
            self.constants = {fnv1a(b""): '""'}
            va, size, raw, rsize = self.pe.sections.get(".rdata", (0, 0, 0, 0))
            rdata = self.pe.bytes[raw:raw + min(size, rsize)]
            for start in range(len(rdata)):
                if (start == 0 or rdata[start - 1] < 0x20 or rdata[start - 1] >= 0x7F) and 0x20 <= rdata[start] < 0x7F:
                    end = rdata.find(b"\0", start, start + 1024)
                    text = rdata[start:end] if end > 0 else b""
                    if text and all(0x20 <= c < 0x7F or c in b"\t\n\r" for c in text):
                        self.constants.setdefault(fnv1a(text), repr(text.decode())[1:-1].join('""'))
        return self.constants.get(h)

    def decode(self, v):
        tag = v >> 48
        low = v & 0xFFFFFFFFFFFF
        if tag == 0xA5A5:
            return "mem+0x%x" % low
        if tag == 0x5A5C:
            name, off = self.global_at(low)
            return "&%s+0x%x" % (name, off)
        if tag == 0x5A5A:
            return "&%s+0x%x" % (self.by_hash.get(low >> 24, "?%06x" % (low >> 24)), low & 0xFFFFFF)
        if tag == 0x5A5B:
            return self.constant(low & 0xFFFFFFFF) or "constant#%08x" % (low & 0xFFFFFFFF)
        if tag == 0xC3C3:
            return "host#%d" % low
        return "%08x %08x" % (v & 0xFFFFFFFF, v >> 32)  # two 32-bit words, in memory order


def words(data):
    n = len(data) // 8
    return struct.unpack("<%dQ" % n, data[:n * 8])


def diff_memory(a, b, img_a, img_b, limit=12):
    wa, wb = words(a), words(b)
    runs = []
    start = last = None
    for i in range(len(wa)):
        if wa[i] != wb[i]:
            if start is None or i > last + 4:
                if start is not None:
                    runs.append((start, last))
                start = i
            last = i
    if start is not None:
        runs.append((start, last))
    out = ["game memory: %d differing regions" % len(runs)]
    for s, e in runs[:limit]:
        out.append("  mem+0x%07x..0x%07x (%d bytes): %s" % (
            s * 8, e * 8 + 8, (e - s + 1) * 8,
            "; ".join("%s -> %s" % (img_a.decode(wa[i]), img_b.decode(wb[i])) for i in range(s, min(e + 1, s + 3))
                      if wa[i] != wb[i])))
    return out


def value_at(data, k):
    """The normalized value around byte k: the fingerprint writes a pointer's 8 bytes at any 4-byte boundary."""
    for at in (k & ~3, (k & ~3) - 4, k & ~7):
        if 0 <= at and at + 8 <= len(data) and struct.unpack_from("<Q", data, at)[0] >> 48 in TAGS:
            return at
    return k & ~7 if (k & ~7) + 8 <= len(data) else None


def diff_globals(a, b, img_a, img_b, limit=30):
    """What the fingerprint hashes of the globals: the normalized bytes of .gdata then .gbss, place by place. Each
    difference is named by the global it is in. If the globals moved (game code added or removed one), each name's
    bytes in one build are compared with its bytes in the other."""
    out = []
    layout_a = [(o, n) for o, n in img_a.globals]
    layout_b = [(o, n) for o, n in img_b.globals]
    if len(a) == len(b) and layout_a == layout_b:
        differing = {}  # name: (bytes that differ, first difference)
        for k in range(len(a)):
            if a[k] != b[k]:
                name, off = img_b.global_at(k)
                if name not in differing:
                    at = value_at(a, k)
                    at = at if at is not None else value_at(b, k)
                    what = "+0x%x: %s -> %s" % (
                        off - (k - at), img_a.decode(struct.unpack_from("<Q", a, at)[0]),
                        img_b.decode(struct.unpack_from("<Q", b, at)[0])) if at is not None else "+0x%x" % off
                    differing[name] = [0, what]
                differing[name][0] += 1
        out.append("the game's globals: %d symbols differ" % len(differing))
        out += ["  %s %s (%d bytes)" % (n, w, c) for n, (c, w) in list(differing.items())[:limit]]
        return out
    moved = [n for (o, n) in layout_b if img_a.global_extent(n) is not None and img_a.global_extent(n)[0] != o]
    out.append("the game's globals moved: %d bytes -> %d bytes, %d symbols at other offsets%s" % (
        len(a), len(b), len(moved), " (first: %s)" % ", ".join(moved[:5]) if moved else ""))
    differing = []
    for _, name in img_a.globals:
        ea, eb = img_a.global_extent(name), img_b.global_extent(name)
        if eb is None:
            differing.append((name, "only in the golden build"))
            continue
        ba, bb = a[ea[0]:ea[1]], b[eb[0]:eb[1]]
        if ba != bb:
            k = next((i for i in range(min(len(ba), len(bb))) if ba[i] != bb[i]), min(len(ba), len(bb)))
            k &= ~7
            va = img_a.decode(struct.unpack_from("<Q", ba, k)[0]) if k + 8 <= len(ba) else "-"
            vb = img_b.decode(struct.unpack_from("<Q", bb, k)[0]) if k + 8 <= len(bb) else "-"
            differing.append((name, "+0x%x: %s -> %s" % (k, va, vb)))
    for _, name in img_b.globals:
        if img_a.global_extent(name) is None:
            differing.append((name, "only in the build checked"))
    out.append("the game's globals by symbol: %d symbols differ" % len(differing))
    out += ["  %s %s" % d for d in differing[:limit]]
    return out


def explain(args, level, frames, frame):
    """Plays the reference build and the checked one to frame, and names what differs there."""
    base = os.path.join(args.runs, "explain-" + level)
    dumps = {}
    for which, exe in (("golden", args.reference_exe), ("checked", args.exe)):
        run = os.path.join(base, which)
        prefix = windows_path(base) + "\\" + which + "\\m"
        os.makedirs(base, exist_ok=True)
        run_level(args, exe, level, run, frames, extra=["--dump-memory", "%d,%s" % (frame, prefix)], stop=frame)
        dumps[which] = [open(os.path.join(run, "m%d%s" % (frame, ext)), "rb").read()
                        for ext in (".bin", ".gdata.bin", ".gbss.bin")]
    img_a, img_b = Image(args.reference_exe), Image(args.exe)
    ga = dumps["golden"][1] + dumps["golden"][2]
    gb = dumps["checked"][1] + dumps["checked"][2]
    return diff_globals(ga, gb, img_a, img_b) + diff_memory(dumps["golden"][0], dumps["checked"][0], img_a, img_b)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("action", choices=("record", "check", "script", "coverage"))
    ap.add_argument("--exe", help="moh_frontline.exe, a WSL path on a Windows drive")
    ap.add_argument("--disc", help="the disc image, as a Windows path")
    ap.add_argument("--runs", help="folder for the runs, on a Windows drive (WSL path)")
    ap.add_argument("--template", help="user folder to copy into each run (WSL path)")
    ap.add_argument("--levels", default=",".join(CAMPAIGN), help="levels: 1-19 or MISSION_STAGE, comma-separated")
    ap.add_argument("--frames", type=int, help="frames to record (default %d, more for %s; check uses the file's)"
                    % (FRAMES, ", ".join(LEVEL_FRAMES)))
    ap.add_argument("--golden", default=GOLDEN, help="folder of golden files (default tests/golden)")
    ap.add_argument("--jobs", type=int, default=4, help="games at once (at most 4)")
    ap.add_argument("--timeout", type=float, default=900, help="seconds before a run is ended")
    ap.add_argument("--reference-exe", help="check: a build of the golden files' commit, to name what differs")
    ap.add_argument("--extra", default="", help="more options for every run, space-separated (for example "
                    "'--window-size 1920x1080 --aspect fill': the same game state is expected)")
    ap.add_argument("--heading", type=float, help="coverage: every level's script turns this far (degrees, right) "
                    "at the start, instead of its own HEADING")
    args = ap.parse_args()
    levels = [level_id(t.strip()) for t in args.levels.split(",") if t.strip()]
    if args.action == "script":
        for level in levels:
            print("%s: %s" % (level, golden_script(level, args.frames or level_frames(level))))
        return 0
    for need in ("exe", "disc", "runs"):
        if getattr(args, need) is None:
            ap.error("%s needs --%s" % (args.action, need))
    args.exe = os.path.abspath(args.exe)
    args.runs = os.path.abspath(args.runs)
    if args.reference_exe:
        args.reference_exe = os.path.abspath(args.reference_exe)
    os.makedirs(args.runs, exist_ok=True)
    os.makedirs(args.golden, exist_ok=True)
    start = time.monotonic()
    if args.action == "coverage":
        return coverage_runs(args, levels)

    def one(level):
        if args.action == "record":
            frames = args.frames or level_frames(level)
        else:
            path = os.path.join(args.golden, level + ".txt")
            if not os.path.exists(path):
                return level, None, "no golden file (%s)" % path
            golden = read_golden(path)
            frames = int(golden["frames"])
            if golden.get("script") != script_id(level, frames):
                return level, None, "the golden file was recorded with another script: record it again"
        r = run_level(args, args.exe, level, os.path.join(args.runs, level), frames, extra=args.extra.split())
        r["frames"] = frames
        problem = r.get("crash") or r.get("killed")
        if problem:
            return level, r, "%s (after %d frames)" % (problem, len(r["fps"]))
        if args.action == "record":
            if len(r["fps"]) < frames:
                return level, r, "only %d frames" % len(r["fps"])
            with open(os.path.join(args.golden, level + ".txt"), "w", newline="\n") as f:
                f.write(golden_text(level, frames, r["fps"]))
            return level, r, "recorded"
        d = compare(golden, r["fps"])
        if d is None:
            return level, r, "identical"
        if "missing" in d:
            return level, r, "the run stopped at frame %d" % d["missing"]
        text = "differs from frame %s; at frame %d: %s" % (
            d["first"] if d["first"] is not None else "? (short hashes all match)", d["checkpoint"],
            "; ".join(d["differs"]))
        r["first"] = d["first"] or d["checkpoint"]
        return level, r, text

    results = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, min(args.jobs, 4))) as pool:
        for level, r, text in pool.map(one, levels):
            results[level] = (r, text)
            print("%s: %s%s" % (level, text, " (%.0f s)" % r["wall_s"] if r else ""), flush=True)
    failed = [l for l in levels if results[l][1] not in ("identical", "recorded")]
    if args.action == "check" and args.reference_exe:
        for level in failed:
            r = results[level][0]
            if r and r.get("first"):
                print("\n%s, frame %d, golden build -> checked build:" % (level, r["first"]), flush=True)
                for line in explain(args, level, r["frames"], r["first"]):
                    print(line, flush=True)
    print("\n%d of %d levels %s in %.0f s" % (len(levels) - len(failed), len(levels),
                                             "recorded" if args.action == "record" else "identical",
                                             time.monotonic() - start))
    pipeline_seed.report_missing(args.runs)
    return 1 if failed else 0


COVERAGE_COLUMNS = (("first_shot_frame", "First shot"), ("shots", "Rounds"), ("reloads", "Reloads"),
                    ("grenades", "Grenades"), ("distance_m", "Distance (m)"), ("ai_engaged", "Enemies met"),
                    ("ai_killed", "Enemies killed"), ("damage_taken", "Damage taken"), ("first_damage_frame", "First hit"),
                    ("deaths", "Deaths"))


def coverage_runs(args, levels):
    """Plays each level's script with the parity trace and reports what the player did (coverage)."""
    def one(level):
        frames = args.frames or level_frames(level)
        run = os.path.join(args.runs, level)
        os.makedirs(run, exist_ok=True)
        run_win = windows_path(run)
        r = run_level(args, args.exe, level, run, frames,
                      extra=["--trace", run_win + "\\trace.txt", "--trace-every", str(TRACE_EVERY),
                             "--frame-log", run_win + "\\frames.csv"],
                      script=golden_script(level, frames, args.heading))
        c = coverage(os.path.join(run, "trace.txt"), os.path.join(run, "frames.csv")) or {}
        c["problem"] = r.get("crash") or r.get("killed")
        return level, c

    results = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, min(args.jobs, 4))) as pool:
        for level, c in pool.map(one, levels):
            results[level] = c
            print("%s: %s" % (level, c), flush=True)
    lines = ["| Level | " + " | ".join(name for _, name in COVERAGE_COLUMNS) + " |",
             "|---|" + "---|" * len(COVERAGE_COLUMNS)]
    for level in levels:
        c = results[level]
        lines.append("| %s | %s |" % (level, " | ".join("-" if c.get(k) is None else str(c.get(k))
                                                         for k, _ in COVERAGE_COLUMNS)))
    text = "\n".join(lines) + "\n"
    with open(os.path.join(args.runs, "coverage.md"), "w") as f:
        f.write(text)
    with open(os.path.join(args.runs, "coverage.json"), "w") as f:
        json.dump(results, f, indent=1)
    print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
