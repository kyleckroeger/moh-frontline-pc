#!/usr/bin/env python3
"""Chaos testing: play the real game with random but plausible input, seeded and reproducible, and report what broke.

    python3 tools/monkey.py run --exe /mnt/c/.../moh_frontline.exe --disc 'C:\\...\\disc.iso' \\
        --runs /mnt/c/.../chaos-runs [--seeds 1-50] [--jobs 3] [--frames 20000] [--template DIR] \\
        [--scenario boot,level,mp,transition] [--levels 1,6_1,...] [--window]
    python3 tools/monkey.py replay RUNS/seed-17 [--exe ...]     # the same run again, into RUNS/seed-17/replay
    python3 tools/monkey.py show RUNS/seed-17                   # what it found, and the command to run it by hand
    python3 tools/monkey.py soak --exe ... --disc ... --runs DIR --kind deaths|ends|retries|saves|play [--cycles 50]

Each seed picks a scenario and makes an input script from it (tools/monkey.py's generators, from Python's
random.Random(seed), so the same seed always makes the same script):
- boot: no --level; the intro movies, then the menus mashed: the pad's buttons and the menu keys (arrows, Return,
  Escape, Backspace, P), weighted towards accept so it gets somewhere: options, load, multiplayer, cheats, mission
  select, and a level when it starts one.
- level: --level L (any of the 19); after loading, stretches of play (moving, turning with the mouse, firing,
  reloading, jumping, crouching, grenades, weapon keys, the wheel, hints), the pause screen and its menus (abort
  included), and the settings overlay (F1).
- mp: the multiplayer screen, player 1 alone on a map, then play as above.
- transition: --level L with --end-level, --retry-level or --kill-player at a random update, then the menus that
  follow (results, the memory card's save screens, the next briefing) mashed.
In every scenario the settings overlay opens now and then: its tabs, every setting set to a valid or a bad value,
keys rebound (also to F1 and Escape, which it must refuse or cancel), removed and reset, all reset, and clicks
anywhere in it.

The script goes to the game in a file (--press @FILE: a long script would overflow Windows' 32767-character
command line). Runs are headless and in lockstep (reproducible); --window plays them in real time in a window that
doesn't take focus instead, to reach the window's own paths (the overlay drawn by ImGui, resizes, full screen).

What counts as a finding, per run (RUNS/seed-N/result.json, all in RUNS/summary.md):
- crash: the backtrace lines, or an exit code other than 0 (a crash dump in the user folder's logs);
- hang: lockstep's stall report, or no progress (the frame log stops growing) for --hang seconds;
- the log's errors: PANIC, fatal, assert, and [error] lines other than the expected ones (EXPECTED_ERRORS);
- the parity trace: the player's position or view NaN, infinite or far outside any level (|x| > 1e6);
- memory: private memory growing more than --leak-mb per 10,000 frames over the run's second half (runs of 20,000
  frames or more: loading a level takes memory) and still over the last third of the same seed run for
  --confirm-frames (60,000: the texture caches and the driver's upload memory fill as the player reaches new places,
  menus and levels, for 20,000 frames or so, then stop; a leak goes on), or the handle count growing more than
  --leak-handles. The frame log's heap_mb (the heaps' bytes in use) says whether the growth is in the heaps;
- short: the run ended before --frames (exit code 0 but frames missing);
- nondeterminism (replay): a replay whose trace differs from the run's.
"""

import argparse
import concurrent.futures
import csv
import json
import math
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import level_smoke  # noqa: E402

CAMPAIGN = level_smoke.CAMPAIGN
MP_MAPS = level_smoke.MP_MAPS
START = level_smoke.START

CRASH = re.compile(r"^(Access violation at address|Exception 0x|Aborted|crash:|.*\bcrash dump\b)")
STALL = level_smoke.STALL
ERROR = re.compile(r"PANIC|\[fatal\]|\[critical\]|assert|Assertion|\[error\]|OSPanic|OSFatal|terminate called", re.I)
# [error] lines every run prints, which aren't findings: an empty memory card, a missing save.
EXPECTED_ERRORS = [
    re.compile(r"aurora::card: Failed to open file at idx"),
    re.compile(r"aurora::card: Failed to open file: MOHFLx-01"),  # the game looks for a second save
]

# Inputs, by the names bindings.ini and --press use.
MENU_PAD = ["up", "down", "left", "right", "a", "b", "start"]
MENU_KEYS = ["Up", "Down", "Left", "Right", "Return", "Escape", "Backspace", "P", "W", "S", "A", "D", "Space",
             "Keypad Enter", "X", "Y", "Z", "Q", "E"]
PLAY_KEYS = ["R", "E", "Q", "F", "Space", "Left Ctrl", "C", "V", "Tab", "Mouse1", "Mouse2", "Wheel Up", "Wheel Down",
             "1", "2", "3", "4", "5", "6", "7", "8", "9", "Right Ctrl", "Mouse4"]
MOVE_KEYS = ["W", "A", "S", "D", "Left", "Right", "Up", "Down"]
MOVE_STICK = ["forward", "back", "strafeleft", "straferight", "lookleft", "lookright", "lookup", "lookdown"]
HEAR_KEYS = (["%c" % c for c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ"] + ["%d" % d for d in range(10)]
             + ["F%d" % n for n in range(1, 13)]
             + ["Return", "Escape", "Space", "Tab", "Backspace", "Left Shift", "Right Shift", "Left Ctrl", "Left Alt",
                "Up", "Down", "Left", "Right", "Keypad 1", "Keypad Enter", "Home", "Delete", "Mouse1", "Mouse2",
                "Mouse3", "Mouse4", "Mouse5", "Wheel Up", "Wheel Down"])
PLAY_ACTIONS = ["forward", "back", "strafe_left", "strafe_right", "turn_left", "turn_right", "look_up", "look_down",
                "fire", "aim", "jump", "crouch", "use", "reload", "melee", "next_weapon",
                "previous_weapon", "weapon_1", "weapon_3", "weapon_4", "zoom_in", "zoom_out", "center_view", "hint",
                "pause"]
MENU_ACTIONS = ["up", "down", "left", "right", "accept", "back", "start", "x", "y", "z", "l", "r"]
TABS = ["Video", "Sound", "Controls", "Controller", "Cheats", "Game", "Nope"]
# Each setting's values: valid ones, and some it must refuse.
SETTINGS = {
    "preset": ["modern", "gamecube", "custom", "ps2"],
    "resolution": ["window", "original", "720", "896", "1080", "1344", "1440", "448", "600", "1792", "2160", "447",
                   "4321", "x", ""],
    "deflicker": ["on", "off", "maybe"],
    "sharpen": ["0", "0.5", "1", "1.5", "-0.1", "x"],
    "brightness": ["0.5", "1", "1.3", "2", "0.4", "2.5", "nan"],
    "look": ["off", "newsreel", "sepia", "warfilm", "vivid", "tv", "dlss"],
    "look_strength": ["0", "50", "100", "101", "-5"],
    "vsync": ["on", "off", "1", "maybe"],
    "fps": ["display", "60", "120", "144", "240", "360", "max", "30", "1000", "0", "29", "1001", "-5", "abc"],
    "smooth_motion": ["on", "off"],
    "motion_blur": ["off", "low", "high", "medium"],
    "msaa": ["1", "4", "off", "2", "8"],
    "aniso": ["1", "2", "4", "8", "16", "3", "off"],
    "backend": ["auto", "d3d12", "vulkan", "metal"],
    "aspect": ["original", "fill", "fill", "wide"],
    "hud": ["edges", "center", "left"],
    "wide_pass": ["auto", "on", "off", "sometimes"],
    "master_volume": ["0", "1", "50", "100", "37", "-1", "101", "nan", "inf", "1e3", " 70 "],
    "mouse_sensitivity": ["0.1", "2.5", "20", "0.05", "25", "nan", "-1", "1e-9", "7.33"],
    "aim_sensitivity": ["0.05", "1", "2", "0.5", "0.01", "3", "nan"],
    "scope_sensitivity": ["0.05", "1", "2", "0.25", "0", "2.5", "x"],
    "invert_mouse": ["on", "off", "yes", "no", "2"],
    "keyboard_layout": ["classic", "nolean", "lean", "sideways"],
    "crouch_mode": ["toggle", "hold", "Hold", "press"],
    "pad_layout": ["modern", "original", "classic"],
    "pad_sensitivity": ["0.25", "1", "1.5", "4", "0", "5", "x"],
    "pad_aim_sensitivity": ["0.1", "0.75", "2", "3"],
    "pad_scope_sensitivity": ["0.1", "1", "4", "-1"],
    "pad_deadzone": ["0", "12", "40", "41", "nan"],
    "pad_invert": ["on", "off"],
    "pad_sticks": ["default", "southpaw", "left"],
    "pad_crouch": ["toggle", "hold"],
    "pad_vibration": ["0", "50", "100", "101"],
    "button_prompts": ["auto", "keyboard", "gamecube", "xbox"],
    "pause_on_focus_loss": ["on", "off"],
    "fullscreen": ["on", "off"],
    "nonexistent": ["1"],
}
WINDOW_SIZES = ["640x480", "1280x720", "1920x1080", "800x800", "2560x1080", "1024x768", "720x1280", "3440x1440"]


def windows_path(path):
    return level_smoke.windows_path(path)


class Script:
    """Press items, made frame by frame; a press lasts 6 frames, holds are FROM-TO."""

    def __init__(self, rng):
        self.rng = rng
        self.items = []

    def add(self, frame, what, hold=None):
        if hold:
            self.items.append((frame, "%d-%d:%s" % (frame, frame + hold - 1, what)))
        else:
            self.items.append((frame, "%d:%s" % (frame, what)))

    def text(self):
        return "\n".join(t for _, t in sorted(self.items, key=lambda x: x[0])) + "\n"

    # Segments: each fills [f, end) and returns.
    def menus(self, f, end, keys=True):
        r = self.rng
        while f < end:
            if keys and r.random() < 0.5:
                self.add(f, "key=" + r.choices(MENU_KEYS, weights=[3, 3, 2, 2, 5, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1, 1,
                                                                    1, 1])[0])
            else:
                self.add(f, r.choices(MENU_PAD, weights=[3, 3, 2, 2, 6, 2, 2])[0])
            f += r.choice([8, 10, 15, 20, 30, 45, 60, 90, 120])

    def play(self, f, end, pause=True):
        """Playing: moving, turning, firing, the play keys; with pause, now and then the pause screen and its menus
        (which can abort the mission)."""
        r = self.rng
        while f < end:
            k = r.random()
            if k < 0.25:  # move a while
                n = r.randint(10, 240)
                if r.random() < 0.5:
                    self.add(f, "key=" + r.choice(MOVE_KEYS), hold=n)
                else:
                    self.add(f, r.choice(MOVE_STICK), hold=n)
            elif k < 0.5:
                self.add(f, "mousex=%d" % r.randint(-3000, 3000))
                if r.random() < 0.4:
                    self.add(f, "mousey=%d" % r.randint(-800, 800))
            elif k < 0.85:
                key = r.choice(PLAY_KEYS)
                self.add(f, "key=" + key, hold=r.choice([None, None, 2, 30, 90]))
            elif k < 0.92:
                self.add(f, r.choice(["a", "b", "x", "y", "z", "l", "r"]), hold=r.choice([None, 40]))
            elif k < 0.97 and pause:  # the pause screen and its menus, then back
                self.add(f, "key=Escape")
                g = f + 40
                self.menus(g, g + r.randint(30, 400))
                f = g + 400
                self.add(f, "key=Escape")
                f += 30
                continue
            else:  # call HQ / center view / long fire
                self.add(f, "key=Mouse1", hold=r.randint(30, 300))
            f += r.choice([3, 5, 10, 15, 20, 30, 60])

    def overlay(self, f, window=False):
        """Opens the settings overlay, changes things, closes it. Returns the frame after."""
        r = self.rng
        self.add(f, "ui=open")
        f += r.randint(1, 20)
        for _ in range(r.randint(1, 15)):
            k = r.random()
            if k < 0.12:
                self.add(f, "ui=tab:" + r.choice(TABS))
            elif k < 0.55:
                key = r.choice(list(SETTINGS))
                if key == "fullscreen" and not window:
                    key = "aspect"
                if key == "fullscreen":  # full screen briefly, on the user's display: back to a window soon
                    self.add(f, "ui=set:fullscreen=on")
                    f += r.randint(20, 120)
                    self.add(f, "ui=set:fullscreen=off")
                else:
                    self.add(f, "ui=set:%s=%s" % (key, r.choice(SETTINGS[key])))
            elif k < 0.75:
                s = r.random() < 0.75
                action = r.choice(PLAY_ACTIONS if s else MENU_ACTIONS)
                self.add(f, "ui=rebind:%s.%s:%d" % ("play" if s else "menu", action, r.randint(0, 3)))
                if r.random() < 0.85:  # else it's left listening: what happens then?
                    f += r.randint(1, 30)
                    self.add(f, "ui=hear:" + r.choice(HEAR_KEYS))
            elif k < 0.83:
                s = r.random() < 0.75
                self.add(f, "ui=clear:%s.%s:%d" % ("play" if s else "menu",
                                                     r.choice(PLAY_ACTIONS if s else MENU_ACTIONS), r.randint(0, 3)))
            elif k < 0.88:
                self.add(f, "ui=reset-keys")
            elif k < 0.90:
                self.add(f, "ui=reset-settings")
            else:
                self.add(f, "ui=click:%d/%d" % (r.randint(-50, 1970), r.randint(-50, 1130)))
            f += r.randint(1, 40)
        if r.random() < 0.3:  # play on with it open a while: input must not reach the game
            self.play(f, f + r.randint(20, 200))
            f += 200
        self.add(f, "ui=close")
        if r.random() < 0.5:
            self.add(f + 2, "ui=reset-keys")  # so the next segments' keys work as named
        return f + r.randint(5, 60)


def make_run(seed, args):
    """The run's scenario, options and script, all from the seed."""
    r = random.Random(seed)
    scenarios = args.scenario.split(",")
    scenario = r.choice(scenarios)
    frames = args.frames
    opts = []
    level = None
    if scenario in ("level", "transition"):
        level = r.choice(args.levels or CAMPAIGN)
        opts += ["--level", level]
    if scenario == "mp":
        level = r.choice(MP_MAPS)
    if r.random() < 0.5:
        opts += ["--aspect", "fill"]
    if r.random() < 0.4:
        opts += ["--hud", r.choice(["edges", "center"])]
    if not args.window and r.random() < 0.5:
        opts += ["--window-size", r.choice(WINDOW_SIZES)]
    if r.random() < 0.3:
        opts += ["--prompts", r.choice(["keyboard", "gamecube", "auto"])]
    if r.random() < 0.3:
        opts += ["--smooth-motion"]
    if r.random() < 0.2:
        opts += ["--invert-mouse"]
    if r.random() < 0.25:  # the window loses focus (in a level: the pause screen opens), or doesn't pause for it
        opts += ["--focus-loss-at", str(r.randint(200, frames - 100))]
        if r.random() < 0.3:
            opts += ["--no-pause-on-focus-loss"]
    if r.random() < 0.2:
        opts += ["--mouse-sensitivity", r.choice(["0.1", "1", "20"])]
    if args.window:
        # Real time: the frame rate and pacing, the graphics API and the sound output, at random.
        fps = r.choice(["60", "144", "240", "max", "display"])
        opts += ["--fps", fps] + (["--no-vsync"] if fps == "max" or r.random() < 0.3 else [])
        opts += ["--audio-stats", "--audio-output", r.choice(["shared", "shared", "sdl"])]
        if r.random() < 0.3:
            opts += ["--backend", r.choice(["d3d12", "vulkan"])]
        if r.random() < 0.3:
            opts += ["--msaa", "4"]
        if r.random() < 0.3:
            opts += ["--aniso", r.choice(["2", "16"])]
    s = Script(r)
    if scenario == "transition":
        at = r.randint(60, 3000)
        kind = r.choice(["--end-level", "--retry-level", "--kill-player"])
        opts += [kind, str(at)]
    f = START if level and scenario != "mp" else 0
    if scenario == "mp":
        # level_smoke's way into the match, up to PLAY; then chaos.
        mp = level_smoke.mp_solo_script(level, 100000).split(",")
        prefix = [x for x in mp if int(x.split(":")[0].split("-")[0]) < 4600]
        for item in prefix:
            s.items.append((int(item.split(":")[0].split("-")[0]), item))
        f = max(int(x.split(":")[0].split("-")[0]) for x in prefix) + 400
    elif scenario == "boot":
        f = r.randint(200, 1500)  # sometimes skip the movies, sometimes not
    while f < frames - 100:
        k = r.random()
        n = r.randint(150, 2500)
        if scenario == "boot":
            weights = (0.7, 0.85)  # mostly menus
        elif scenario == "transition":
            weights = (0.45, 0.85)
        else:
            weights = (0.15, 0.85)
        if k < weights[0]:
            s.menus(f, min(f + n, frames))
            f += n
        elif k < weights[1]:
            s.play(f, min(f + n, frames))
            f += n
        else:
            f = s.overlay(f, args.window)
    plan = {"seed": seed, "scenario": scenario, "level": level, "frames": frames, "options": opts,
            "script": s.text()}
    if args.save_template and scenario in ("boot", "mp") and r.random() < 0.6:
        plan["template"] = args.save_template  # a memory card with a save: Load, Next Mission, the card screens
    return plan


def find_dumps(user):
    logs = os.path.join(user, "logs")
    try:
        return sorted(n for n in os.listdir(logs) if n.endswith(".dmp"))
    except OSError:
        return []


def float_bits(text):
    """A trace float, ~XXXXXXXX: its bits."""
    try:
        return struct.unpack(">f", bytes.fromhex(text.lstrip("~")))[0]
    except (ValueError, struct.error):
        return None


def check_trace(path):
    """Bad player state in the parity trace: NaN, infinite, far away. And a summary of what was played."""
    bad = []
    states, levels, deaths, positions = set(), [], 0, 0
    try:
        f = open(path, errors="replace")
    except OSError:
        return bad, None
    with f:
        for line in f:
            p = line.split()
            if len(p) < 3 or p[0] != "PT":
                continue
            if p[2] == "P":
                positions += 1
                v = dict(kv.split("=", 1) for kv in p[3:] if "=" in kv)
                for key in ("x", "y", "z", "yaw", "pitch", "vx", "vy", "vz"):
                    x = float_bits(v.get(key, ""))
                    if x is None:
                        continue
                    if not math.isfinite(x) or abs(x) > 1e6:
                        if len(bad) < 20:
                            bad.append("update %s: player %s = %r" % (p[1], key, x))
            elif p[2] == "E" and len(p) >= 4:
                if p[3] == "level":
                    levels.append("%s_%s" % (p[4].split("=")[1], p[5].split("=")[1]))
                elif p[3] == "gamestate":
                    states.add(p[5].split("=")[1])
                elif p[3] == "death":
                    deaths += 1
    return bad, {"levels": levels, "gamestates": sorted(states), "deaths": deaths, "player_records": positions}


def read_frames(path):
    """The frame log's rows: (frame, wall_ms, private_mb, working_set_mb, handles, gdi_objects, heap_mb); heap_mb is
    None in logs from builds before the column."""
    rows = []
    try:
        with open(path) as f:
            for row in csv.DictReader(f):
                try:
                    heap = row.get("heap_mb")
                    rows.append((int(row["frame"]), float(row["wall_ms"]), float(row["private_mb"]),
                                 float(row["working_set_mb"]), int(row.get("handles") or 0),
                                 int(row.get("gdi_objects") or 0), float(heap) if heap else None))
                except (ValueError, KeyError, TypeError):
                    pass
    except OSError:
        pass
    return rows


def steady_growth(rows, start, column=2):
    """MB per 10,000 frames that a column rises from frame `start` to the end, as steady growth rather than a step:
    the rises between the 1000-frame marks without the two biggest (a level loaded, the resolution raised). None if
    the stretch is under 10,000 frames."""
    part = [r for r in rows if r[0] >= start and r[column] is not None]
    if len(part) <= 100 or part[-1][0] - part[0][0] < 10000:
        return None
    n = len(part)
    a, b = part[n // 10], part[-1]
    frames = max(1, b[0] - a[0])
    marks = [x for x in part[n // 10:] if x[0] % 1000 == 0]
    steps = sorted(marks[i + 1][column] - marks[i][column] for i in range(len(marks) - 1))
    rise = sum(steps[:-2]) if len(steps) > 2 else 0.0
    return round(rise * 10000 / frames, 2)


def check_frames(path, args):
    """Memory and handle growth, and the last frame, from the frame log."""
    rows = read_frames(path)
    if not rows:
        return {}
    out = {"last_frame": rows[-1][0], "peak_private_mb": max(r[2] for r in rows),
           "peak_working_set_mb": max(r[3] for r in rows), "handles_first": rows[len(rows) // 10][4],
           "handles_last": rows[-1][4], "handles_peak": max(r[4] for r in rows), "gdi_last": rows[-1][5]}
    # Over the run's second half: loading the first level takes memory.
    half = rows[-1][0] / 2
    growth = steady_growth(rows, half)
    if growth is not None:
        out["private_growth_mb_per_10k"] = growth
        part = [r for r in rows if r[0] >= half]
        out["handles_growth"] = part[-1][4] - part[len(part) // 10][4]
        # The heaps' bytes in use (what malloc and new hold), beside private memory, which also holds the graphics
        # driver's and Dawn's memory and the game's memory: where the growth is.
        heap = steady_growth(rows, half, 6)
        if heap is not None:
            out["heap_growth_mb_per_10k"] = heap
    # The biggest gap between frames: a hitch or a stall (real-time runs).
    gaps = [(rows[i + 1][1] - rows[i][1], rows[i][0]) for i in range(len(rows) - 1)]
    if gaps:
        g = max(gaps)
        out["max_frame_gap_ms"] = round(g[0], 1)
        out["max_frame_gap_at"] = g[1]
    return out


def run_game(args, run, plan, extra=(), timeout=None):
    """Plays a plan into run/: out.txt, trace.txt, frames.csv, result.json."""
    shutil.rmtree(run, ignore_errors=True)
    os.makedirs(run)
    user = os.path.join(run, "user")
    template = plan.get("template") or args.template
    if template:
        shutil.copytree(template, user)
    else:
        os.makedirs(user)
    with open(os.path.join(run, "press.txt"), "w") as f:
        f.write(plan["script"])
    with open(os.path.join(run, "plan.json"), "w") as f:
        json.dump(plan, f, indent=1)
    run_win = windows_path(run)
    cmd = [args.exe]
    if args.window:
        cmd += ["--window-size", plan.get("window_size", "960x540")]
    else:
        cmd += ["--headless", "--lockstep"]
    cmd += ["--user", run_win + "\\user", "--exit-after", str(plan["frames"]), "--frame-log", run_win + "\\frames.csv",
            "--trace", run_win + "\\trace.txt", "--trace-every", "60", "--press", "@" + run_win + "\\press.txt"]
    if getattr(args, "dump_every", 0):
        os.makedirs(os.path.join(run, "dump"))
        cmd += ["--dump-frames", run_win + "\\dump", "--dump-every", str(args.dump_every)]
    cmd += plan["options"] + list(extra)
    if args.extra:
        cmd += args.extra.split()
    cmd.append(args.disc)
    with open(os.path.join(run, "command.txt"), "w") as f:
        f.write(subprocess.list2cmdline(cmd) + "\n")
    start = time.monotonic()
    timeout = timeout or args.timeout or (plan["frames"] / (60 if args.window else 150) + 180)
    lines = []
    result = {"seed": plan["seed"], "scenario": plan["scenario"], "level": plan["level"], "options": plan["options"]}
    stalled_at = None
    last_size, last_change = -1, start
    frames_csv = os.path.join(run, "frames.csv")
    with open(os.path.join(run, "out.txt"), "w") as out:
        proc = subprocess.Popen(cmd, cwd=run, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                errors="replace", bufsize=1)

        def pump():
            for line in proc.stdout:
                out.write(line)
                lines.append(line.rstrip("\n"))
        reader = threading.Thread(target=pump, daemon=True)
        reader.start()
        chaos = None
        if args.window and not args.no_window_chaos:
            ps1 = windows_path(os.path.join(os.path.dirname(os.path.abspath(__file__)), "monkey_window.ps1"))
            chaos = subprocess.Popen(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", ps1,
                                      "-Needle", run_win, "-Seed", str(plan["seed"]), "-Log", run_win + "\\window.txt"],
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        while proc.poll() is None:
            time.sleep(1.0)
            now = time.monotonic()
            if stalled_at is None and any(STALL in l for l in lines[-50:]):
                stalled_at = now
            try:
                size = os.path.getsize(frames_csv)
            except OSError:
                size = -1
            if size != last_size:
                last_size, last_change = size, now
            hung = now - last_change > args.hang
            if (stalled_at is not None and now - stalled_at > 10) or now - start > timeout or hung:
                result["killed"] = level_smoke.kill_leftovers(run_win)
                result["hang"] = ("lockstep stall" if stalled_at is not None else
                                  "no frames for %d s" % args.hang if hung else "timeout after %d s" % timeout)
                proc.wait(30)
                break
        reader.join(5)
        if chaos is not None:
            chaos.kill()
    result["exit_code"] = proc.returncode
    result["seconds"] = round(time.monotonic() - start, 1)
    crash = [l for l in lines if CRASH.match(l)]
    if crash:
        i = lines.index(crash[0])
        result["crash"] = lines[i:i + 30]
    errors = {}
    for l in lines:
        if ERROR.search(l) and not any(e.search(l) for e in EXPECTED_ERRORS):
            key = re.sub(r"\d+", "N", l)[:160]
            errors.setdefault(key, [0, l])[0] += 1
    result["errors"] = {k: v for k, v in sorted(errors.items(), key=lambda kv: -kv[1][0])}
    underruns = [int(m.group(1)) for l in lines for m in [re.search(r"underruns (\d+)", l)] if m]
    if underruns:
        result["audio_underruns"] = sum(underruns)
        result["audio_reports"] = len(underruns)
    result["dumps"] = find_dumps(user)
    bad, played = check_trace(os.path.join(run, "trace.txt"))
    result["trace_bad"] = bad
    result["played"] = played
    result.update(check_frames(frames_csv, args))
    if getattr(args, "dump_every", 0):
        # The pictures: magenta is the graphics library's colour for what it couldn't draw.
        pictures = {}
        folder = os.path.join(run, "dump")
        for name in sorted(os.listdir(folder)):
            if name.endswith(".ppm"):
                ppm = os.path.join(folder, name)
                stats = level_smoke.write_png(ppm, ppm[:-4] + ".png")
                os.remove(ppm)
                pictures[name[:-4]] = stats
        result["pictures"] = pictures
        result["magenta_frames"] = [k for k, v in pictures.items() if v["magenta"] > 0.002]
    result["findings"] = findings(result, plan, args)
    with open(os.path.join(run, "result.json"), "w") as f:
        json.dump(result, f, indent=1)
    return result


def findings(r, plan, args):
    out = []
    if r.get("crash"):
        out.append("crash: " + r["crash"][0])
    if r.get("hang"):
        out.append("hang: " + r["hang"])
    if r.get("exit_code") not in (0, None) and not r.get("hang"):
        out.append("exit code %s" % r["exit_code"])
    if r.get("dumps"):
        out.append("crash dump: " + ", ".join(r["dumps"]))
    for key, (n, line) in r.get("errors", {}).items():
        out.append("log (%dx): %s" % (n, line[:200]))
    for b in r.get("trace_bad", [])[:3]:
        out.append("trace: " + b)
    if r.get("audio_underruns", 0) > args.underruns:
        out.append("sound: %d underruns in %d reports" % (r["audio_underruns"], r["audio_reports"]))
    if r.get("max_frame_gap_ms", 0) > args.hitch_ms:
        out.append("hitch: %.0f ms between frames at frame %d" % (r["max_frame_gap_ms"], r["max_frame_gap_at"]))
    if r.get("magenta_frames"):
        out.append("picture: magenta in %s" % ", ".join(r["magenta_frames"][:6]))
    last = r.get("last_frame")
    if not r.get("hang") and r.get("exit_code") == 0 and last is not None and last < plan["frames"] - 5:
        out.append("short: ended at frame %d of %d" % (last, plan["frames"]))
    growth = r.get("private_growth_mb_per_10k")
    if growth is not None and growth > args.leak_mb:
        longer = r.get("longer")
        if longer is None or longer.get("growth_mb_per_10k") is None:
            out.append("memory: private memory grows %.1f MB per 10k frames%s" % (growth, heap_note(r)))
        elif longer["growth_mb_per_10k"] > args.leak_mb:
            out.append("memory: private memory grows %.1f MB per 10k frames%s, and still %.1f over the last third of "
                       "%d frames" % (growth, heap_note(r), longer["growth_mb_per_10k"], longer["frames"]))
    if r.get("handles_growth") is not None and r["handles_growth"] > args.leak_handles:
        out.append("handles: +%d over the second half" % r["handles_growth"])
    return out


def heap_note(r):
    heap = r.get("heap_growth_mb_per_10k")
    return " (the heaps %.1f)" % heap if heap is not None else ""


def confirm_growth(args, run, plan, r):
    """Memory that grows over a run's second half: a leak, or caches and pools filling (the graphics library's
    texture caches, Dawn's and the driver's upload memory, as the player reaches new places and menus), which stop.
    The same seed again for --confirm-frames (its script starts the same way, and goes on), into run/longer: a leak
    still grows over that run's last third, a cache has levelled off. The finding stays only if it still grows."""
    growth = r.get("private_growth_mb_per_10k")
    frames = getattr(args, "confirm_frames", 0)
    if growth is None or growth <= args.leak_mb or not frames or frames <= plan["frames"]:
        return r
    longer_plan = make_run(plan["seed"], argparse.Namespace(**{**vars(args), "frames": frames}))
    longer_plan.update({k: plan[k] for k in ("template", "window_size") if k in plan})
    lr = run_game(args, os.path.join(run, "longer"), longer_plan)
    rows = read_frames(os.path.join(run, "longer", "frames.csv"))
    last = rows[-1][0] if rows else 0
    r["longer"] = {"frames": last, "growth_mb_per_10k": steady_growth(rows, last * 2 / 3) if rows else None,
                   "heap_growth_mb_per_10k": steady_growth(rows, last * 2 / 3, 6) if rows else None,
                   "findings": lr["findings"]}
    r["findings"] = findings(r, plan, args) + ["longer run: " + x for x in lr["findings"]
                                               if not x.startswith("memory:")]
    with open(os.path.join(run, "result.json"), "w") as f:
        json.dump(r, f, indent=1)
    return r


def parse_seeds(text):
    seeds = []
    for part in text.split(","):
        if "-" in part:
            a, b = part.split("-")
            seeds += list(range(int(a), int(b) + 1))
        elif part:
            seeds.append(int(part))
    return seeds


def summarize(args, results):
    lines = ["| Seed | Scenario | Level | Frames | s | Peak MB | Handles | Findings |", "|---|---|---|---|---|---|---|---|"]
    for r in sorted(results, key=lambda r: r["seed"]):
        lines.append("| %d | %s | %s | %s | %s | %s | %s | %s |" % (
            r["seed"], r["scenario"], r["level"] or "-", r.get("last_frame", "-"), r.get("seconds"),
            r.get("peak_private_mb", "-"), "%s->%s" % (r.get("handles_first", "-"), r.get("handles_last", "-")),
            "<br>".join(x.replace("|", "/") for x in r["findings"]) or "-"))
    bad = sum(1 for r in results if r["findings"])
    text = "%d runs, %d with findings\n\n" % (len(results), bad) + "\n".join(lines) + "\n"
    with open(os.path.join(args.runs, "summary.md"), "w") as f:
        f.write(text)
    return text


def cmd_run(args):
    os.makedirs(args.runs, exist_ok=True)
    seeds = parse_seeds(args.seeds)
    results = []
    lock = threading.Lock()

    def one(seed):
        plan = make_run(seed, args)
        if args.window:
            plan["window_size"] = random.Random(seed * 7919).choice(["960x540", "800x600", "1280x720"])
        run = os.path.join(args.runs, "seed-%d" % seed)
        r = confirm_growth(args, run, plan, run_game(args, run, plan))
        with lock:
            results.append(r)
            print("seed %d (%s %s): %s, %s s%s" % (seed, r["scenario"], r["level"] or "", r.get("last_frame"),
                                                   r["seconds"],
                                                   "".join("\n    " + x for x in r["findings"]) or " ok"), flush=True)
            if r.get("longer") and not any(x.startswith("memory") for x in r["findings"]):
                print("    memory grew %.1f MB per 10k frames, then levelled off: %s over the last third of %d frames"
                      % (r["private_growth_mb_per_10k"], r["longer"]["growth_mb_per_10k"], r["longer"]["frames"]),
                      flush=True)
        return r

    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, min(args.jobs, 3))) as pool:
        list(pool.map(one, seeds))
    print(summarize(args, results))
    return 1 if any(r["findings"] for r in results) else 0


def cmd_replay(args):
    with open(os.path.join(args.dir, "plan.json")) as f:
        plan = json.load(f)
    if args.frames:
        plan["frames"] = args.frames
    if args.script:
        with open(args.script) as f:
            plan["script"] = f.read()
    run = os.path.join(args.dir, "replay")
    r = run_game(args, run, plan)
    print("\n".join(r["findings"]) or "no findings")
    if not args.frames and not args.script:
        a = [l for l in open(os.path.join(args.dir, "trace.txt"), errors="replace") if l.startswith("PT ")]
        b = [l for l in open(os.path.join(run, "trace.txt"), errors="replace") if l.startswith("PT ")]
        same = a == b
        if not same:
            first = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
            print("traces differ from line %d:\n  %s  %s" % (first, a[first] if first < len(a) else "(end)\n",
                                                             b[first] if first < len(b) else "(end)\n"))
        else:
            print("trace identical (%d lines)" % len(a))
    return 1 if r["findings"] else 0


def cmd_show(args):
    with open(os.path.join(args.dir, "result.json")) as f:
        r = json.load(f)
    print(json.dumps({k: v for k, v in r.items() if k != "errors"}, indent=1))
    for k, (n, line) in r.get("errors", {}).items():
        print("%5d  %s" % (n, line))
    print(open(os.path.join(args.dir, "command.txt")).read())
    return 0


def soak_plan(kind, cycles, seed, level=None):
    """A long run of one kind: the way between levels again and again, or plain play.
    deaths: --kill-player every 1500 updates; retries: --retry-level every 1200; ends: --end-level every 3000
    (results, save, the next level: the campaign in order, a new process each time); play: chaos in one level.
    The script plays between the events, and presses A (and START after a level's end) through the screens."""
    r = random.Random(seed)
    s = Script(r)
    level = level or r.choice(CAMPAIGN)
    every = {"deaths": 1500, "retries": 1200, "ends": 3000, "play": 0}[kind]
    first = 400
    opts = ["--level", level]
    if kind == "deaths":
        opts += ["--kill-player", str(first), "--repeat-every", str(every)]
    elif kind == "retries":
        opts += ["--retry-level", str(first), "--repeat-every", str(every)]
    elif kind == "ends":
        opts += ["--end-level", str(first), "--repeat-every", str(every)]
    # Frames: an event's screens and the loading take frames that aren't level updates.
    # play: --cycles hours at 60 frames a second.
    frames = (first + every * cycles) * (2 if kind == "ends" else 1) + 2000 if every else 216000 * cycles
    f = START
    if kind == "ends":
        # Through the screens (results, the save, the briefing) by a random walk of the menu buttons, mostly A and
        # START: the save's file list and codename screen need more than A and START once the card has a save.
        # Fire in the level. Now and then this pauses and aborts the mission; the main menu then goes on.
        for g in range(f, frames, 50):
            s.add(g, r.choices(["a", "start", "down", "up", "left", "right", "b"], weights=[8, 5, 2, 1, 2, 1, 1])[0])
            s.add(g + 25, "key=Mouse1")
        f = frames
    while f < frames:
        n = r.randint(300, 1500)
        # Not in the loops, nor in a plain play soak (game time must follow the clock there): the pause screen's
        # abort would end them, and the overlay pauses the game.
        s.play(f, f + n, pause=False)
        if kind != "play":
            # Through the screens: A, and after a level's end START too (the save's SEND)
            for g in range(f, f + n, 97):
                s.add(g, "a")
                if kind == "ends" and (g // 97) % 2:
                    s.add(g + 48, "start")
        f += n
    return {"seed": seed, "scenario": "soak-" + kind, "level": level, "frames": frames, "options": opts,
            "script": s.text()}


def series(path, column, every=1000):
    """A frame-log column sampled every `every` frames: [(frame, value)]."""
    out = []
    try:
        with open(path) as f:
            for row in csv.DictReader(f):
                try:
                    fr = int(row["frame"])
                    if fr % every == 0:
                        out.append((fr, float(row[column])))
                except (ValueError, KeyError, TypeError):
                    pass
    except OSError:
        pass
    return out


def cmd_soak(args):
    os.makedirs(args.runs, exist_ok=True)
    plan = soak_plan(args.kind, args.cycles, args.seed, args.level)
    if args.frames:
        plan["frames"] = args.frames
    run = os.path.join(args.runs, "soak-%s-%d" % (args.kind, args.seed))
    extra = []
    if args.window:
        plan["window_size"] = "960x540"
        extra += ["--perf-log", windows_path(run) + "\\perf.csv"]
    r = run_game(args, run, plan, extra=extra, timeout=args.timeout or 4 * 3600)
    frames_csv = os.path.join(run, "frames.csv")
    for column in ("private_mb", "working_set_mb", "handles", "gdi_objects", "wall_ms"):
        r["series_" + column] = series(frames_csv, column, args.sample)
    with open(os.path.join(run, "result.json"), "w") as f:
        json.dump(r, f, indent=1)
    played = r.get("played") or {}
    print("%s: %s frames, %s s; levels %d (%s...), deaths %d" % (
        plan["scenario"], r.get("last_frame"), r["seconds"], len(played.get("levels", [])),
        " ".join(played.get("levels", [])[:12]), played.get("deaths", 0)))
    for column in ("private_mb", "handles", "gdi_objects"):
        v = r["series_" + column]
        if v:
            print("  %s: %s" % (column, " ".join("%g" % x for _, x in v[:: max(1, len(v) // 16)])))
    print("\n".join("  " + x for x in r["findings"]) or "  no findings")
    return 1 if r["findings"] else 0


# Regression checks for what the chaos tests found: each is a short headless run and what it must show.
REGRESSIONS = [
    {"name": "rebind-mouse-click",
     "why": "binding a mouse button by clicking listened again (left) or removed it at once (right)",
     "args": ["--level", "1_1", "--exit-after", "380", "--dump-every", "10",
              "--press", "200:ui=open,210:ui=tab:Controls,220:ui=click:743/846,240:ui=click:743/846,"
                         "260:ui=hear:K,300:ui=click:957/846,320:ui=rclick:957/846,340:ui=hear:J"],
     "ui_dump": True,
     "bindings": {"forward": "Mouse1, Mouse2"}},
    {"name": "kill-in-landing-craft",
     "why": "--kill-player in the D-Day landing craft crashed the game's death code",
     "args": ["--level", "6_1", "--kill-player", "30", "--exit-after", "7500"],
     "trace_events": {"death": 1, "respawn": 1}},
    {"name": "death-loop",
     "why": "dying again and again in one process",
     "args": ["--level", "3_3", "--kill-player", "300", "--repeat-every", "700", "--exit-after", "6000",
              "--press", ",".join("%d:a" % f for f in range(200, 6000, 97))],
     "trace_events": {"death": 6, "respawn": 6}},
    {"name": "fps-display",
     "why": "--fps display was refused",
     "args": ["--fps", "display", "--level", "1_1", "--exit-after", "150"]},
]


def cmd_regress(args):
    failed = 0
    for check in REGRESSIONS:
        if args.only and check["name"] not in args.only.split(","):
            continue
        run = os.path.join(args.runs, check["name"])
        shutil.rmtree(run, ignore_errors=True)
        os.makedirs(os.path.join(run, "dump"))
        user = os.path.join(run, "user")
        if args.template:
            shutil.copytree(args.template, user)
        else:
            os.makedirs(user)
        run_win = windows_path(run)
        cmd = [args.exe, "--headless", "--lockstep", "--user", run_win + "\\user", "--trace", run_win + "\\trace.txt"]
        if check.get("ui_dump"):
            os.makedirs(os.path.join(run, "ui"))
            cmd += ["--dump-frames", run_win + "\\dump", "--ui-dump", run_win + "\\ui"]
        cmd += check["args"] + [args.disc]
        out = subprocess.run(cmd, cwd=run, capture_output=True, text=True, errors="replace", timeout=900)
        with open(os.path.join(run, "out.txt"), "w") as f:
            f.write(out.stdout + out.stderr)
        problems = []
        if out.returncode != 0:
            problems.append("exit code %d" % out.returncode)
        for line in (out.stdout + out.stderr).splitlines():
            if CRASH.match(line):
                problems.append(line)
                break
        for key, want in check.get("bindings", {}).items():
            try:
                text = open(os.path.join(user, "bindings.ini")).read()
            except OSError:
                text = ""
            got = re.search(r"^%s = (.*)$" % re.escape(key), text, re.M)
            if not got or got.group(1).strip() != want:
                problems.append("bindings.ini: %s = %s, not %s" % (key, got.group(1) if got else "?", want))
        events = {}
        try:
            for line in open(os.path.join(run, "trace.txt"), errors="replace"):
                p = line.split()
                if len(p) >= 4 and p[0] == "PT" and p[2] == "E":
                    events[p[3]] = events.get(p[3], 0) + 1
        except OSError:
            pass
        for key, least in check.get("trace_events", {}).items():
            if events.get(key, 0) < least:
                problems.append("trace: %d %s events, wanted %d or more" % (events.get(key, 0), key, least))
        failed += bool(problems)
        print("%s: %s (%s)" % (check["name"], "FAILED: " + "; ".join(problems) if problems else "ok", check["why"]),
              flush=True)
    return 1 if failed else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="command", required=True)

    def common(p):
        p.add_argument("--exe", default=os.environ.get("MOH_EXE"))
        p.add_argument("--disc", default=os.environ.get("MOH_FRONTLINE_DISC"))
        p.add_argument("--template", help="a user folder to copy for each run")
        p.add_argument("--window", action="store_true", help="real time, in a window that doesn't take focus")
        p.add_argument("--extra", help="more options for the game, one string")
        p.add_argument("--no-window-chaos", action="store_true",
                       help="with --window: don't resize, move and minimise the window (tools/monkey_window.ps1)")
        p.add_argument("--timeout", type=float, default=0)
        p.add_argument("--hang", type=float, default=60, help="seconds without a frame that count as a hang")
        p.add_argument("--leak-mb", type=float, default=20.0)
        p.add_argument("--confirm-frames", type=int, default=60000,
                       help="memory growing more than --leak-mb: the seed again for this many frames, and a finding "
                            "only if it still grows over the last third (0: no second run)")
        p.add_argument("--leak-handles", type=int, default=200)
        p.add_argument("--underruns", type=int, default=3, help="sound underruns in a run that count as a finding")
        p.add_argument("--hitch-ms", type=float, default=1e9, help="a gap between frames that counts as a finding")

    p = sub.add_parser("run")
    common(p)
    p.add_argument("--runs", required=True)
    p.add_argument("--seeds", default="1-12")
    p.add_argument("--jobs", type=int, default=3)
    p.add_argument("--frames", type=int, default=20000)
    p.add_argument("--scenario", default="boot,level,level,mp,transition")
    p.add_argument("--levels", type=lambda t: [level_smoke.level_id(x) for x in t.split(",")])
    p.add_argument("--dump-every", type=int, default=0, help="write a picture every N frames, and check it")
    p.add_argument("--save-template", help="a user folder with a saved game, for some boot and mp runs")
    p = sub.add_parser("replay")
    common(p)
    p.add_argument("dir")
    p.add_argument("--frames", type=int, default=0)
    p.add_argument("--script", help="another press file (a shortened one, to minimise)")
    p = sub.add_parser("soak")
    common(p)
    p.add_argument("--runs", required=True)
    p.add_argument("--kind", choices=["deaths", "retries", "ends", "play"], required=True)
    p.add_argument("--cycles", type=int, default=50, help="events (play: hours of game time)")
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--level", type=level_smoke.level_id)
    p.add_argument("--frames", type=int, default=0)
    p.add_argument("--sample", type=int, default=1000, help="frames between samples of memory and handles")
    p = sub.add_parser("regress", help="re-run the checks for what the chaos tests found")
    common(p)
    p.add_argument("--runs", required=True)
    p.add_argument("--only", help="a list of check names")
    p = sub.add_parser("show")
    p.add_argument("dir")
    args = ap.parse_args()
    if args.command == "show":
        return cmd_show(args)
    if not args.exe or not args.disc:
        ap.error("--exe and --disc (or MOH_EXE and MOH_FRONTLINE_DISC) are needed")
    if args.command == "run":
        return cmd_run(args)
    if args.command == "soak":
        return cmd_soak(args)
    if args.command == "regress":
        return cmd_regress(args)
    return cmd_replay(args)


if __name__ == "__main__":
    sys.exit(main())
