#!/usr/bin/env python3
"""Controllers, checked in the game: play the start of a level with a virtual controller of each kind, headless and in
lockstep, and check from the parity trace (--trace) that each stick and button did its job.

    python3 tools/pad_check.py --exe /mnt/c/.../moh_frontline.exe --disc 'C:\\...\\disc.iso' --runs /mnt/c/.../pad-runs

The controllers are SDL's virtual ones (--press's pad= items): SDL takes them for the real thing by their USB ids, and
their events go the way a real one's do. What this can't show is a real controller's driver, rumble or feel. Four games
at a time; about half a minute. Exit code 1 if anything failed; each run's log, trace and pictures stay in its folder.
"""

import argparse
import concurrent.futures
import math
import os
import re
import shutil
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from level_smoke import windows_path, write_png  # noqa: E402

# The runs see only their virtual controllers: with a real one plugged in, the first push goes to changing between them.
NO_REAL = ["SDL_JOYSTICK_HIDAPI", "SDL_XINPUT_ENABLED", "SDL_JOYSTICK_RAWINPUT", "SDL_DIRECTINPUT_ENABLED",
           "SDL_JOYSTICK_GAMEINPUT", "SDL_JOYSTICK_WGI"]
os.environ.update({name: "0" for name in NO_REAL})
os.environ["WSLENV"] = ":".join(filter(None, [os.environ.get("WSLENV"), *NO_REAL]))

LEVEL = "1_1"
DEGREES = 180 / math.pi
GAMECUBE_TURN = 0.00035156251 * 127 * 59.94 * DEGREES  # the C stick all the way, degrees a second

# The Modern layout's script: (first frame, last, what). The trace counts from the program's start and frames don't, so
# the first turn, whose start the trace shows, lines the two up.
MODERN = [
    (300, 359, "rightx+"), (380, 399, "righty+"), (430, 449, "righty-"),
    (480, 539, "lefty-"), (560, 589, "drift"),
    (600, 605, "south"), (680, 685, "east"), (760, 765, "east"),
    (820, 870, "rt"), (900, 905, "west"),
    (1060, 1119, "lt"), (1080, 1109, "rightx+"),
    (1160, 1165, "start"), (1220, 1225, "back"), (1260, 1265, "rb"), (1300, 1305, "east"), (1340, 1345, "start"),
    (1400, 1429, "rightx-"),
]
FRAMES = 1500


class Trace:
    def __init__(self, path):
        self.player, self.pad = {}, {}
        for line in open(path, errors="replace"):
            part = line.split()
            if len(part) < 4 or part[0] != "PT" or part[2] not in ("P", "S"):
                continue
            fields = dict(f.split("=", 1) for f in part[3:] if "=" in f)
            (self.player if part[2] == "P" else self.pad)[int(part[1])] = fields
        self.updates = sorted(self.player)
        start = next((b for a, b in zip(self.updates, self.updates[1:])
                      if self.number(a, "yaw") != self.number(b, "yaw")), None)
        self.offset = None if start is None else start - MODERN[0][0]

    def number(self, update, name):
        text = self.player[update][name]
        if text.startswith("~"):
            return struct.unpack(">f", bytes.fromhex(text[1:]))[0]
        return int(text, 0)

    def at(self, frame, name):
        """The value at a script frame (the last record by then)."""
        want = frame + self.offset
        return self.number(max(u for u in self.updates if u <= want), name)

    def turned(self, first, last, name="yaw"):
        """Degrees turned from before frame `first` to after `last`, the way round that is less than half a turn a step."""
        total, before = 0.0, None
        for u in self.updates:
            if first - 6 <= u - self.offset <= last + 6:
                now = self.number(u, name)
                if before is not None:
                    total += math.remainder(now - before, 2 * math.pi)
                before = now
        return total * DEGREES

    def moved(self, first, last):
        a, b = ([self.at(f, axis) for axis in "xy"] for f in (first - 4, last + 4))
        return math.dist(a, b)

    def rise(self, first, last):
        z = [self.at(f, "z") for f in range(first, last)]
        return max(z) - z[0]


def check_modern(trace, log, sensitivity=1.5):
    full = GAMECUBE_TURN * sensitivity
    near = lambda value, want: abs(value - want) < 0.05 * abs(want)  # noqa: E731
    clip = lambda f: trace.at(f, "clip")  # noqa: E731
    yield "the right stick turns right at the set speed", near(-trace.turned(300, 359), full)
    # Short of the game's limit, 83 degrees; within two updates' turn.
    down, up = trace.turned(380, 399, "pitch"), trace.turned(430, 449, "pitch")
    yield "and looks down, then as far up", abs(down) > 20 and abs(down + up) < 6
    yield "the left stick moves", trace.moved(480, 539) > 2
    yield "a stick resting off centre does nothing", trace.moved(560, 589) < 0.05 and not trace.turned(560, 589)
    yield "the south button jumps", trace.rise(598, 640) > 0.3
    yield "the east one crouches", trace.at(720, "flags") & 2
    yield "and stands again", not trace.at(810, "flags") & 2
    yield "the right trigger fires", clip(880) < clip(815)
    yield "the west button reloads", clip(1135) > clip(895)
    aimed = -trace.turned(1080, 1109)
    yield "the left trigger aims: the stick turns slower", 0.05 * full / 2 < aimed < 0.9 * full / 2
    yield "after the pause and the settings the game goes on", near(trace.turned(1400, 1429), full / 2)
    yield "in play nothing reaches the game as a GameCube pad", all(
        int(p["pad"], 16) == 0 and p["stick"] == "0,0" and p["cstick"] == "0,0"
        for u, p in trace.pad.items() if u - trace.offset < 1150)


def check_original(trace, log):
    yield "the C stick turns at the GameCube's speed", abs(-trace.turned(300, 359) - GAMECUBE_TURN) < 8
    yield "the Control Stick moves", trace.moved(480, 539) > 2
    yield "a stick resting off centre does nothing", trace.moved(560, 589) < 0.05
    yield "R fires", trace.at(880, "clip") < trace.at(815, "clip")
    yield "the game reads it as a GameCube pad", any(int(p["pad"], 16) != 0 for p in trace.pad.values())


def check_southpaw(trace, log):
    yield "the left stick turns", abs(-trace.turned(300, 359) - 1.5 * GAMECUBE_TURN) < 12
    yield "the right stick moves", trace.moved(480, 539) > 2


def check_mixed(trace, log):
    full = GAMECUBE_TURN * 1.5
    alone, both = -trace.turned(300, 359), -trace.turned(420, 479)
    yield "the mouse turns further with the stick held", both > alone + 10 and abs(alone - full) < 12
    yield "a key and the stick move together", trace.moved(540, 569) > 1
    yield "the mouse's button fires while the stick turns", trace.at(680, "clip") < trace.at(620, "clip")
    yield "the controller crouches", trace.at(760, "flags") & 2
    yield "and the mouse moving doesn't stand you up", trace.at(820, "flags") & 2
    yield "the key does", not trace.at(900, "flags") & 2


def check_crouch_hold(trace, log):
    yield "holding the button crouches", trace.at(560, "flags") & 2
    yield "letting go stands up", not trace.at(680, "flags") & 2


def check_unplugged(trace, log):
    yield "unplugging in play is seen", "the one in use is gone" in log
    yield "and pauses the game: a stick plugged in again does nothing", abs(trace.turned(480, 539)) < 1


def check_pick(trace, log):
    yield "the layout chosen in the Controller screen replaces the Modern one", "pad_layout = original" in log


def check_new_game(trace, log):
    yield "a new game goes past the layout pick", "screen skip: showing again" in log
    yield "and keeps the Modern layout", "pad_layout = original" not in log


def other_stick(script):
    swap = {"rightx": "leftx", "righty": "lefty", "leftx": "rightx", "lefty": "righty"}
    return [(a, b, swap.get(what[:-1], what[:-1]) + what[-1] if what[:-1] in swap else what) for a, b, what in script]


CROUCH_HOLD = [(300, 359, "rightx+"), (500, 600, "east")]
UNPLUG = [(300, 359, "rightx+"), (400, 400, "detach"), (460, 460, "attach:xbox"), (480, 539, "rightx+")]
# Both at once; raw: items as --press has them.
MIXED = [(300, 359, "rightx+"), (420, 479, "rightx+"), (540, 569, "leftx+"), (640, 699, "righty+"), (720, 725, "east")]
MIXED_KEYS = (["%d:mousex=40" % f for f in range(425, 475, 5)] + ["540-569:key=W", "660-665:key=Mouse1"] +
              ["%d:mousex=5" % f for f in range(780, 800, 2)] + ["850-855:key=C"])
# Choosing a layout in the game's own Controller screen, by controller: it replaces the Modern one.
PICK = [(905 + 60 * i, 910 + 60 * i, what)
        for i, what in enumerate("left left south right right south south right south east east".split())]
# A new game by controller: past the layout pick, and still in the Modern layout.
NEW_GAME = [(905 + 60 * i, 910 + 60 * i, "south") for i in range(8)]
# name: the controller, settings.ini, the script, the check
RUNS = {
    "xbox": ("xbox", {}, MODERN, check_modern),
    "ps5": ("ps5", {}, MODERN, check_modern),
    "ps4": ("ps4", {}, MODERN, check_modern),
    "switch": ("switch", {}, MODERN, check_modern),
    "gamecube": ("gamecube", {}, MODERN, check_original),
    "original": ("xbox", {"pad_layout": "original"}, MODERN, check_original),
    "southpaw": ("xbox", {"pad_sticks": "southpaw"}, other_stick(MODERN), check_southpaw),
    "mixed": ("xbox", {}, MIXED, check_mixed),
    "crouch_hold": ("xbox", {"crouch_mode": "hold"}, CROUCH_HOLD, check_crouch_hold),
    "pick": ("xbox", {}, PICK, check_pick),
    "new_game": ("xbox", {}, NEW_GAME, check_new_game),
    "unplugged": ("xbox", {}, UNPLUG, check_unplugged),
}


def play(args, name):
    kind, settings, script, check = RUNS[name]
    run = os.path.join(args.runs, name)
    shutil.rmtree(run, ignore_errors=True)
    os.makedirs(os.path.join(run, "user"))
    with open(os.path.join(run, "user", "settings.ini"), "w") as f:
        f.writelines("%s = %s\n" % item for item in settings.items())
    win = windows_path(run)
    presses = ",".join(["100:pad=attach:" + kind] + ["%d-%d:pad=%s" % item for item in script] + (MIXED_KEYS if name == "mixed" else []))
    cmd = [args.exe, "--headless", "--lockstep", "--user", win + "\\user"]
    if script in (PICK, NEW_GAME):  # from the title screen
        presses = ",".join("%d:pad=start" % f for f in (300, 500, 700)) + "," + presses
        cmd += ["--screen-skip"]
    else:
        cmd += ["--level", LEVEL]
    cmd += ["--exit-after", str(FRAMES + 200 if script in (PICK, NEW_GAME) else FRAMES),
           "--trace", win + "\\trace.txt", "--trace-every", "2", "--dump-frames", win + "\\dump", "--dump-every", "20",
           "--ui-dump", win + "\\ui", "--prompts", "auto", "--press", presses, args.disc]
    try:
        out = subprocess.run(cmd, cwd=run, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=args.timeout)
    except subprocess.TimeoutExpired:
        return [("the run ends in %d seconds" % args.timeout, False)]
    log = out.stdout.decode(errors="replace")
    with open(os.path.join(run, "log.txt"), "w") as f:
        f.write(log)
    dump = os.path.join(run, "dump")
    for picture in os.listdir(dump):
        frame = int(re.search(r"(\d+)\.ppm$", picture).group(1))
        if frame in (600, 1100, 1200, 1240, 1280, 1320):
            write_png(os.path.join(dump, picture), os.path.join(run, "frame_%d.png" % frame))
        os.remove(os.path.join(dump, picture))
    with open(os.path.join(run, "user", "settings.ini")) as f:
        log += f.read()
    results = [("the game ends well", out.returncode == 0)]
    try:
        trace = Trace(os.path.join(run, "trace.txt"))
        if script in (PICK, NEW_GAME):
            return results + [(what, bool(ok)) for what, ok in check(trace, log)]
        if trace.offset is None:
            return results + [("the first turn is seen", False)]
        return results + [(what, bool(ok)) for what, ok in check(trace, log)]
    except (OSError, ValueError, KeyError) as error:
        return results + [("the trace reads: %r" % error, False)]


# The menus: the same presses by the game's own GameCube pad and by another controller must show the same screens.
RAW = {"a": "south", "b": "east", "x": "west", "y": "north", "z": "rb", "l": "lt", "r": "rt", "start": "start",
       "up": "up", "down": "down", "left": "left", "right": "right",
       "forward": "lefty-", "back": "lefty+", "strafeleft": "leftx-", "straferight": "leftx+"}
STEP = 40  # frames from press to press
# name: the presses. OPTIONS walks the desk to each of its places and into them; PAUSE ends in the menus by Quit.
MENUS = {
    "desk": "right a down down right left up y x b right a right a down a b b left left a down z l r b",
    "options": "left left a right a down left b right a down left down a down a b right a down left b right a b left b",
    "passwords": "left left a a down down right a a forward straferight a left a b b",
    "versus": "left a down a right right left b down a up down right a b b down down a down b b",
    "sticks": "straferight a back back forward a back straferight b b strafeleft strafeleft a back a b b",
    "join": "left a start 2start down 2down a 2up 2right a 2a down 2b b b",
    "pause": "start down up right left x y z l r straferight a left right a",
}


def menu_runs(args, name):
    """Plays MENUS[name] both ways; the results as play gives them."""
    words = MENUS[name].split()
    level = name == "pause"
    begin = 285 if level else 885  # so a picture comes just before the next press, when the screen has settled
    frames = begin + STEP * (len(words) + 3)
    shots = {}

    def one(pad):
        run = os.path.join(args.runs, "menu_%s_%s" % (name, pad))
        shutil.rmtree(run, ignore_errors=True)
        os.makedirs(run)
        win = windows_path(run)
        presses = [] if level else [(300, "start"), (500, "start"), (700, "start")]
        presses += [(begin + STEP * i, word) for i, word in enumerate(words)]
        if pad == "raw":
            items = ["%d:%s" % item for item in presses if item[1][0] != "2"]
            if any(w[0] == "2" for w in words):  # an idle one in port 1, so the second is player 2's
                items += ["100:pad=attach:ps4", "110:pad2=attach:ps4"]
            items += ["%d:pad2=%s" % (f, RAW[word[1:]]) for f, word in presses if word[0] == "2"]
        else:
            items = ["100:pad=attach:" + pad] + ["110:pad2=attach:ps5"] * any(w[0] == "2" for w in words)
            items += ["%d:pad%s=%s" % (f, "2" * (word[0] == "2"), RAW[word.lstrip("2")]) for f, word in presses]
        cmd = [args.exe, "--headless", "--lockstep", "--user", win + "\\user"] + (["--level", LEVEL] if level else [])
        cmd += ["--exit-after", str(frames), "--prompts", "gamecube", "--dump-frames", win + "\\dump", "--dump-every",
                str(STEP), "--press", ",".join(items), args.disc]
        out = subprocess.run(cmd, cwd=run, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=args.timeout)
        with open(os.path.join(run, "log.txt"), "wb") as f:
            f.write(out.stdout)
        shots[pad] = {}
        for picture in sorted(os.listdir(os.path.join(run, "dump"))):
            frame = int(re.search(r"(\d+)\.ppm$", picture).group(1))
            path = os.path.join(run, "dump", picture)
            if frame >= begin and frame % STEP == 0:
                with open(path, "rb") as f:
                    shots[pad][frame] = f.read()[20:][::97]
                write_png(path, os.path.join(run, "frame_%d.png" % frame))
            os.remove(path)
        return out.returncode == 0

    ends = one("raw") and one("xbox")
    apart = {f: sum(abs(a - b) for a, b in zip(shots["raw"][f], shots["xbox"].get(f, b""))) / len(shots["raw"][f])
             for f in shots["raw"]}
    worst = max(apart, key=apart.get)
    distinct = len(set(shots["raw"].values()))
    return [("the game ends well", ends), ("every screen is the same (frame %d is %.1f apart)" % (worst, apart[worst]),
                                           apart[worst] < 3), ("the presses change the screen", distinct > len(words) / 3)]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True, help="moh_frontline.exe, a WSL path on a Windows drive")
    ap.add_argument("--disc", required=True, help="the disc image, as a Windows path")
    ap.add_argument("--runs", required=True, help="folder for the runs, on a Windows drive (WSL path)")
    ap.add_argument("--only", default=",".join([*RUNS, *MENUS]),
                    help="runs, comma-separated: " + ", ".join([*RUNS, *MENUS]))
    ap.add_argument("--jobs", type=int, default=4, help="games at once (at most 4)")
    ap.add_argument("--timeout", type=float, default=120)
    args = ap.parse_args()
    args.exe, args.runs = os.path.abspath(args.exe), os.path.abspath(args.runs)
    names = args.only.split(",")
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(min(max(args.jobs, 1), 4)) as pool:
        for name, results in zip(names, pool.map(lambda n: (menu_runs if n in MENUS else play)(args, n), names)):
            bad = [what for what, ok in results if not ok]
            failed += len(bad)
            print("%-10s %s" % (name, "ok, %d checks" % len(results) if not bad else "FAILED: " + "; ".join(bad)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
