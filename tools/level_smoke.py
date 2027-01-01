#!/usr/bin/env python3
"""Smoke-test campaign levels: start each with --level, play a simple script in lockstep, and report.

    python3 tools/level_smoke.py --exe /mnt/c/.../moh_frontline.exe --disc 'C:\\...\\disc.iso' \\
        --runs /mnt/c/.../level-runs [--template /mnt/c/.../user-template] [--levels 1,2,6_1...] \\
        [--frames 4000] [--jobs 4] [--dump-every 500] [--transition end,retry,death] [--at 600]

Run from WSL: the .exe runs through Windows interop, headless (no window, no sound) and with --lockstep, so a
run is reproducible and as fast as the PC allows. The run folder (--runs) must be on a Windows drive. Each level
gets RUNS/<level>/ with a fresh user folder (a copy of --template, or empty), the output (out.txt), the frame log
(frames.csv), frame dumps (dump/*.ppm, also as .png) and result.json; RUNS/summary.md and summary.json collect
them.

Per level it records whether the level started (the first game update in it), the frame and time that took,
how many frames ran, a crash (with the backtrace, symbolised when llvm-symbolizer is found: $LLVM_MINGW or
build/tools/llvm-mingw; source lines need moh_frontline.debug next to the .exe), a lockstep stall (the game stopped waiting: it hangs), warning and error lines, CPU
time per frame in play (median and 99th percentile, all threads), frames per second, peak memory, and, per
dumped frame, how much of it is black or magenta.

The input script: after the level starts, A every 100 frames for a while (intro and objective screens), then
the main stick forward, a turn left every 150 frames, a strafe every 400, and fire (Mouse1) every 45.

Multiplayer maps alone (--mp-solo; --levels then 7_1 ... 7_8, all eight by default): no --level, the game's own
menus instead: the Multiplayer screen from the main menu, player 1 joins alone, the map chosen on the match
settings and PLAY. Then the player walks, turns with the mouse, fires, reloads, jumps, crouches, hits, throws
grenades and switches weapons, and near the end pauses, chooses QUIT and YES, and on the battle report that follows,
Return to Main Menu. Passes when the log names the map with one player, the match plays (game state 4), the trace
shows the player walking and firing, the game starts again after QUIT (the battle report) and nothing crashed or hung.

Transitions (--transition, a list; each gets RUNS/<transition>/<level>/ and its own summary), --at N game updates
into the level (default 600):
- end: --end-level N, the level won. Then A and START in turn, every 100 frames: the results, the memory card
  save (the codename screen's own name, MOHFL, and SEND), the next level's briefing. Passes when the next level in
  the campaign (5_4: 6_1 again, as GetNextLevel says) starts and plays. A level end starts the game's process again
  (pc/main/restart.cpp); in a test run the first process waits for the next, so each run is two processes.
  Then save and load: a second run, RUNS/end/<level>/load/, boots the game with the first run's user folder, no
  --level, A every 150 frames: the boot loads the save from the card (the level won, complete) and the main menu's
  first choice, Next Mission, starts the next level. Passes when it does.
- retry: --retry-level N, the level lost and played again, in the same process. Passes when it starts again and
  plays.
- death: --kill-player N, a fatal hit. Passes when the player dies, the level starts again (in the same process)
  and the player is back with full health.
Each run writes the parity trace's events (--trace; trace.txt), which say what the game did: the level, the game
state (2: menus, 4: playing, 1: ending the level), the player's death and return, a level won.
"""

import argparse
import concurrent.futures
import csv
import json
import os
import re
import shutil
import statistics
import struct
import subprocess
import sys
import threading
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pipeline_seed  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The campaign in play order (start_level.cpp).
CAMPAIGN = ["6_1", "6_2", "1_1", "1_2", "1_3", "1_4", "2_1", "2_2", "2_3", "3_1",
            "3_2", "3_3", "4_1", "4_2", "4_3", "5_1", "5_2", "5_3", "5_4"]

START = 150  # where scripts start: past loading (the first update in a level is near frame 105)

CRASH = re.compile(r"^(Access violation at address|Exception 0x|Aborted)")
STALL = "lockstep: the game hasn't waited"


# The multiplayer maps, in the order the match settings' MAP choice offers them.
MP_MAPS = ["7_%d" % n for n in range(1, 9)]


def level_id(text):
    """'3' or '1_1' -> '1_1'."""
    if text in MP_MAPS:
        return text
    if text.isdigit() and 1 <= int(text) <= len(CAMPAIGN):
        return CAMPAIGN[int(text) - 1]
    if text in CAMPAIGN:
        return text
    raise argparse.ArgumentTypeError("not a level: %s" % text)


def crosshair_state(lines):
    """The game's crosshair status as the player's crosshair was first drawn (the port's "crosshair:" log line):
    {"on", "difficulty", "locked"}, or None. A level started with --level is on Easy, the shell's default, with what
    choosing Easy does: its crosshair shown when not aiming (on)."""
    for l in lines:
        m = re.match(r"crosshair: the game's own (on|off).*\(difficulty (\d+), (locked|not locked)\)", l.strip())
        if m:
            return {"on": m.group(1) == "on", "difficulty": int(m.group(2)), "locked": m.group(3) == "locked"}
    return None


def windows_path(path):
    return subprocess.run(["wslpath", "-w", path], capture_output=True, text=True, check=True).stdout.strip()


def press_script(frames, start=START):
    """The scripted input, from `start`: presented frames; a press lasts 6, FROM-TO holds."""
    p = []
    for f in range(start, min(frames, start + 1200), 100):
        p.append((f, "%d:a" % f))
    walk = start + 300
    p.append((walk, "%d-%d:forward" % (walk, frames)))
    for f in range(walk + 100, frames, 150):
        p.append((f, "%d:lookleft" % f))
    for f in range(walk + 200, frames, 400):
        p.append((f, "%d-%d:strafeleft" % (f, min(f + 59, frames))))
    for f in range(walk + 50, frames, 45):
        p.append((f, "%d:key=Mouse1" % f))
    return ",".join(text for _, text in sorted(p))


def find_tool(name):
    for folder in (os.environ.get("LLVM_MINGW"), os.path.join(ROOT, "build", "tools", "llvm-mingw")):
        if folder and os.path.exists(os.path.join(folder, "bin", name)):
            return os.path.join(folder, "bin", name)
    return shutil.which(name)


def symbolise(exe, offsets):
    """Names for backtrace offsets, from the debug info in moh_frontline.debug next to the .exe."""
    tool = find_tool("llvm-symbolizer")
    if tool is None or not offsets:
        return []
    if not os.path.exists(os.path.splitext(exe)[0] + ".debug"):
        print("(no %s.debug next to the .exe: backtraces get function names but no source lines)"
              % os.path.splitext(os.path.basename(exe))[0], file=sys.stderr)
    out = subprocess.run([tool, "--relative-address", "--obj=" + exe, "--functions=short", "--no-inlines"]
                         + offsets, capture_output=True, text=True).stdout
    names, lines = [], out.split("\n")
    i = 0
    while i < len(lines):
        if lines[i].strip():
            names.append("%s (%s)" % (lines[i].strip(), os.path.basename(lines[i + 1].strip()) if i + 1 < len(lines) else ""))
            i += 2
        else:
            i += 1
    return names


def write_png(ppm, png):
    """A .ppm frame dump as .png, and how much of it is black, magenta and its mean brightness."""
    with open(ppm, "rb") as f:
        data = f.read()
    parts = data.split(None, 4)  # P6 WIDTH HEIGHT 255, then the pixels
    width, height = int(parts[1]), int(parts[2])
    pixels = data[len(data) - width * height * 3:]
    raw = b"".join(b"\0" + pixels[y * width * 3:(y + 1) * width * 3] for y in range(height))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xffffffff)

    with open(png, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))
    n = width * height
    step = 7  # sample every 7th pixel: enough for fractions
    black = magenta = total = 0
    luma = 0
    for i in range(0, n, step):
        r, g, b = pixels[3 * i], pixels[3 * i + 1], pixels[3 * i + 2]
        total += 1
        luma += (r * 3 + g * 6 + b) / 10
        if r < 8 and g < 8 and b < 8:
            black += 1
        if r > 200 and g < 60 and b > 200:
            magenta += 1
    return {"black": round(black / total, 3), "magenta": round(magenta / total, 4), "luma": round(luma / total, 1)}


def kill_leftovers(run_dir_win):
    """Ends this run's game processes (found by the run folder in their command line), nothing else."""
    needle = run_dir_win.replace("'", "''")
    script = ("Get-CimInstance Win32_Process -Filter \"Name='moh_frontline.exe'\" | "
              "Where-Object { $_.CommandLine -like '*%s*' } | "
              "ForEach-Object { Stop-Process -Id $_.ProcessId -Force; $_.ProcessId }" % needle)
    out = subprocess.run(["powershell.exe", "-NoProfile", "-Command", script], capture_output=True, text=True)
    return [l.strip() for l in out.stdout.split("\n") if l.strip()]


def percentile(values, p):
    if not values:
        return None
    s = sorted(values)
    return s[min(len(s) - 1, int(round(p / 100 * (len(s) - 1))))]


def transition_script(transition, frames, at):
    """The input for a transition test: the usual script up to the event, then, after a level end, A and START in
    turn every 100 frames through the results, the save (the codename screen starts on SEND with the name MOHFL;
    START is SEND too, should an A have typed a letter) and the next briefing."""
    event = START + at  # the level starts near frame 105: a little after the event
    if transition != "end":
        return press_script(frames)
    p = [x for x in press_script(event).split(",") if x]
    for f in range(event + 50, frames, 100):
        p.append("%d:a" % f)
        if f + 50 < frames:
            p.append("%d:start" % (f + 50))
    return ",".join(p)


def load_script(frames):
    """Booting with a save: A every 150 frames through the movies, the main menu's Next Mission and the briefing."""
    return ",".join("%d:a" % f for f in range(300, frames, 150))


def mp_solo_script(level, frames):
    """--mp-solo's input (lockstep frames): the title (START), the main menu's Multiplayer (left of Play), player 1
    joins (START) and picks PLAY on his dossier; on the match settings MAP is two down, each right is the next map,
    then up to PLAY and A. The match starts about 150 frames later. Then play, and 2000 frames before the end: pause
    (START), QUIT (right), A, YES (left), A; the battle report's Return to Main Menu (four down), A."""
    p = ["1900:start", "2100:left", "2300:a", "2700:start", "3000:a", "3300:down", "3400:down"]
    f = 3500
    for _ in range(MP_MAPS.index(level)):
        p.append("%d:right" % f)
        f += 100
    p += ["%d:up" % f, "%d:up" % (f + 100), "%d:a" % (f + 200)]
    play, quit_at = f + 600, frames - 2000
    p.append("%d-%d:forward" % (play, quit_at - 300))
    for i, g in enumerate(range(play + 60, quit_at - 300, 40)):
        p.append("%d:key=Mouse1" % g)
        if i % 4 == 0:
            p.append("%d:mousex=%d" % (g + 20, 400 if (i // 4) % 3 else -900))
    for i, g in enumerate(range(play + 300, quit_at - 300, 500)):
        p.append("%d:key=%s" % (g, ("R", "Space", "Left Ctrl", "Q", "Left Ctrl", "F", "Wheel Down")[i % 7]))
        p.append("%d-%d:strafeleft" % (g + 100, g + 160))
    q = quit_at
    p += ["%d:start" % q, "%d:right" % (q + 200), "%d:a" % (q + 300), "%d:left" % (q + 450), "%d:a" % (q + 550)]
    p += ["%d:down" % (q + 1000 + 100 * i) for i in range(4)] + ["%d:a" % (q + 1500)]
    return ",".join(p)


def check_mp_solo(level, run, programs):
    """Whether --mp-solo's run played the map alone and got back to the menus: (passed, what happened, coverage)."""
    import golden  # noqa: E402 (golden imports nothing of this file's)
    try:
        with open(os.path.join(run, "out.txt"), errors="replace") as f:
            log = f.read()
    except OSError:
        log = ""
    if "multiplayer: map %s, 1 player(s)" % level not in log:
        return False, "the log doesn't name map %s with one player" % level, None
    if len(programs) < 2:
        return False, "the game didn't start again after QUIT", None
    played = [i for i, (u, what, v) in enumerate(programs[0]) if what == "gamestate" and int(v["to"], 16) & 4]
    if not played:
        return False, "the match never played", None
    cov = golden.coverage(os.path.join(run, "trace.txt"))
    if not cov or cov["distance_m"] < 1.0 or cov["shots"] < 1:
        return False, "the player didn't walk and fire (%s)" % cov, cov
    return True, "played alone: %.1f m walked, %d shots, %d grenades; QUIT to the battle report" % (
        cov["distance_m"], cov["shots"], cov["grenades"]), cov


def read_trace(path):
    """The parity trace's events (pc/parity/parity_trace.cpp): a list per process (a level's end starts the game
    again), each a list of (update, what, {key: value})."""
    programs = []
    try:
        with open(path, errors="replace") as f:
            for line in f:
                p = line.split()
                if len(p) < 3 or p[0] != "PT":
                    continue
                if p[2] == "B":
                    programs.append([])
                elif p[2] == "E" and programs and len(p) >= 4:
                    values = dict(kv.split("=", 1) for kv in p[4:] if "=" in kv)
                    programs[-1].append((int(p[1]), p[3], values))
    except OSError:
        pass
    return programs


def next_level(level):
    """The level the campaign goes on to (CShellMenu::GetNextLevel): after 5_4, 6_1 again."""
    return CAMPAIGN[(CAMPAIGN.index(level) + 1) % len(CAMPAIGN)]


def plays(events, level, after=-1):
    """The update at which `level` is played (game state 4) after event index `after`, or None."""
    current = None
    for i, (update, what, v) in enumerate(events):
        if what == "level":
            current = "%s_%s" % (v["mission"], v["stage"])
        elif what == "gamestate" and i > after and current == level and int(v["to"], 16) & 4:
            return i
    return None


def check_transition(transition, level, programs):
    """Whether the trace shows the transition working: (passed, what happened)."""
    events = [e for program in programs for e in program]
    start = plays(events, level)
    if start is None:
        return False, "the level never played"
    if transition == "end":
        won = next((i for i, e in enumerate(events) if i > start and e[1] == "complete" and e[2].get("to") == "1"),
                   None)
        if won is None:
            return False, "the level never ended won"
        if len(programs) < 2:
            return False, "the level ended but the game didn't start again"
        nxt = next_level(level)
        at = plays(events, nxt, won)
        if at is None:
            return False, "won; %d processes; %s never played" % (len(programs), nxt)
        return True, "won; the game started again; %s plays" % nxt
    if transition == "retry":
        ended = next((i for i, e in enumerate(events) if i > start and e[1] == "gamestate"
                      and int(e[2]["to"], 16) & 1), None)
        if ended is None:
            return False, "the level never ended"
        if plays(events, level, ended) is None:
            return False, "ended; never played again"
        return True, "ended; %s plays again%s" % (level, "" if len(programs) == 1 else " (%d processes)" % len(programs))
    if transition == "death":
        died = next((i for i, e in enumerate(events) if i > start and e[1] == "death"), None)
        if died is None:
            return False, "the player never died"
        back = next((i for i, e in enumerate(events) if i > died and e[1] == "respawn"), None)
        if back is None:
            return False, "died; never came back"
        health = [e[2]["to"] for e in events[back:] if e[1] == "health"]
        if plays(events, level, died) is None:
            return False, "died; the level never played again"
        return True, "died; the level started again with %s health" % (health[0] if health else "full")
    raise ValueError(transition)


def first_weapons(path, level):
    """The player's weapons (slot: rounds, clip and reserve) at the first record after `level` starts playing,
    in the last process: what the level begins with, carried over or handed out."""
    current, playing, out = None, False, None
    try:
        with open(path, errors="replace") as f:
            for line in f:
                p = line.split()
                if len(p) < 4 or p[0] != "PT":
                    continue
                if p[2] == "B":
                    current, playing, out = None, False, out
                elif p[2] == "E" and p[3] == "level":
                    current = "%s_%s" % (p[4].split("=")[1], p[5].split("=")[1])
                elif p[2] == "E" and p[3] == "gamestate" and current == level and int(p[5].split("=")[1], 16) & 4:
                    playing, out = True, {}
                elif p[2] == "W" and playing and out is not None:
                    v = dict(kv.split("=", 1) for kv in p[3:])
                    out[int(v["slot"])] = int(v["clip"]) + int(v["reserve"])
                elif p[2] == "S" and playing and out:
                    playing = False  # one record only
    except OSError:
        pass
    return out


def check_load(level, programs):
    """The boot with the save: the card's progress says the level was won, and the next level plays."""
    if not programs:
        return False, "no trace"
    events = programs[0]
    current, loaded = None, None
    for i, (update, what, v) in enumerate(events):
        if what == "level":
            current = "%s_%s" % (v["mission"], v["stage"])
        elif what == "complete" and v.get("to") == "1" and loaded is None:
            loaded = i if current == level else -1
    won = loaded is not None and loaded >= 0
    if not won:
        return False, "the save didn't load as %s won" % level
    nxt = next_level(level)
    if plays(events, nxt, loaded) is None:
        return False, "loaded; %s never played" % nxt
    return True, "loaded %s won; %s plays" % (level, nxt)


def run_level(args, level, presses, run=None, extra=(), with_level=True, template=None, frames=None):
    run = run or os.path.join(args.runs, level)
    frames = frames or args.frames
    shutil.rmtree(run, ignore_errors=True)
    os.makedirs(os.path.join(run, "dump"))
    template = template or args.template
    if template:
        shutil.copytree(template, os.path.join(run, "user"))
    else:
        os.makedirs(os.path.join(run, "user"))
    run_win = windows_path(run)
    cmd = [args.exe, "--headless", "--lockstep", "--user", run_win + "\\user"]
    cmd += ["--level", level] if with_level else []
    cmd += ["--exit-after", str(frames), "--frame-log", run_win + "\\frames.csv",
            "--dump-frames", run_win + "\\dump", "--dump-every", str(args.dump_every), "--press", presses]
    if args.transition_tests or args.mp_solo:
        cmd += ["--trace", run_win + "\\trace.txt", "--trace-every", "300"]
    cmd += list(extra)
    cmd += args.extra.split() if args.extra else []
    cmd.append(args.disc)
    start = time.monotonic()
    result = {"level": level, "index": (CAMPAIGN + MP_MAPS).index(level) + 1}
    stalled_at = None
    lines = []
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
            if stalled_at is None and any(STALL in l for l in lines[-50:]):
                stalled_at = elapsed
            if (stalled_at is not None and elapsed - stalled_at > 10) or elapsed > args.timeout:
                result["killed"] = kill_leftovers(run_win)
                result["timed_out"] = stalled_at is None
                proc.wait(30)
                break
        reader.join(5)
    result["exit_code"] = proc.returncode
    result["wall_s"] = round(time.monotonic() - start, 2)

    # Output.
    crash = None
    for i, l in enumerate(lines):
        if CRASH.match(l.strip()):
            trace = next((x for x in lines[i + 1:i + 4] if x.startswith("backtrace:")), "")
            offsets = [t for t in trace.split()[1:] if t.startswith("0x")]
            crash = {"what": l.strip(), "backtrace": trace, "symbols": symbolise(args.exe_wsl, offsets[:16])}
            break
    result["crash"] = crash
    stall = None
    for i, l in enumerate(lines):
        if l.startswith("lockstep:"):
            traces = [x for x in lines[i + 1:i + 40] if x.startswith("backtrace:")]
            offsets = [t for t in (traces[0].split()[1:] if traces else []) if t.startswith("0x")]
            stall = {"what": l, "symbols": symbolise(args.exe_wsl, offsets[:16])}
            break
    result["stall"] = stall
    result["crosshair"] = crosshair_state(lines)
    counts = {}
    for l in lines:
        s = l.strip()
        if not s or s.startswith("backtrace:") or s.startswith("  thread ") or s.startswith("--"):
            continue
        if re.search(r"warning|error|fatal|incompatible|failed|can't|assert", s, re.I):
            key = re.sub(r"idx: \d+", "idx: N", s)
            counts[key] = counts.get(key, 0) + 1
    result["messages"] = counts

    # Frame log.
    rows = []
    try:
        with open(os.path.join(run, "frames.csv")) as f:
            for r in csv.DictReader(f):
                rows.append({k: float(v) for k, v in r.items()})
    except (OSError, ValueError):
        pass
    result["frames"] = int(rows[-1]["frame"]) if rows else 0
    first = next((r for r in rows if r["level_updates"] > 0), None)
    result["loaded"] = first is not None
    result["first_play_frame"] = int(first["frame"]) if first else None
    result["time_to_play_ms"] = round(first["wall_ms"]) if first else None
    play = [r for r in rows if first and r["frame"] > first["frame"] + 30]
    cpu = [b["cpu_ms"] - a["cpu_ms"] for a, b in zip(play, play[1:])]
    wall = [b["wall_ms"] - a["wall_ms"] for a, b in zip(play, play[1:])]
    result["play_frames"] = len(play)
    result["cpu_ms_median"] = round(statistics.median(cpu), 2) if cpu else None
    result["cpu_ms_p99"] = round(percentile(cpu, 99), 2) if cpu else None
    result["fps"] = round(1000 * len(wall) / sum(wall), 1) if wall and sum(wall) > 0 else None
    result["peak_working_set_mb"] = max((r["working_set_mb"] for r in rows), default=None)
    result["peak_private_mb"] = max((r["private_mb"] for r in rows), default=None)
    result["level_updates"] = int(rows[-1]["level_updates"]) if rows else 0

    # Frame dumps.
    images = {}
    for name in sorted(os.listdir(os.path.join(run, "dump"))):
        if name.endswith(".ppm"):
            png = os.path.join(run, "dump", name[:-4] + ".png")
            try:
                images[name[:-4]] = write_png(os.path.join(run, "dump", name), png)
            except (OSError, ValueError, IndexError) as e:
                images[name[:-4]] = {"error": str(e)}
    result["images"] = images
    with open(os.path.join(run, "result.json"), "w") as f:
        json.dump(result, f, indent=1)
    return result


def summary(results):
    out = ["| # | Level | Loads | Frames | First play frame | Time to play | Crash / hang | CPU ms/frame (median, p99) "
           "| fps | Peak MB (ws/private) | Warnings |", "|---|---|---|---|---|---|---|---|---|---|---|"]
    for r in results:
        problem = "crash: " + r["crash"]["what"] if r["crash"] else ("hang: " + r["stall"]["what"] if r["stall"] else
                                                                    ("timeout" if r.get("timed_out") else "-"))
        warn = "; ".join("%s x%d" % (k[:70], v) for k, v in sorted(r["messages"].items(), key=lambda kv: -kv[1])
                         if "aurora::card" not in k) or "-"
        out.append("| %d | %s | %s | %d | %s | %s | %s | %s, %s | %s | %s/%s | %s |" % (
            r["index"], r["level"], "yes" if r["loaded"] else "no", r["frames"], r["first_play_frame"],
            "%d ms" % r["time_to_play_ms"] if r["time_to_play_ms"] is not None else "-", problem,
            r["cpu_ms_median"], r["cpu_ms_p99"], r["fps"], r["peak_working_set_mb"], r["peak_private_mb"], warn))
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", required=True, help="moh_frontline.exe, a WSL path on a Windows drive")
    ap.add_argument("--disc", required=True, help="the disc image, as a Windows path")
    ap.add_argument("--runs", required=True, help="folder for the runs, on a Windows drive (WSL path)")
    ap.add_argument("--template", help="user folder to copy into each run (WSL path)")
    ap.add_argument("--levels", default=",".join(CAMPAIGN), help="levels: 1-19 or MISSION_STAGE, comma-separated")
    ap.add_argument("--frames", type=int, default=4000)
    ap.add_argument("--dump-every", type=int, default=500)
    ap.add_argument("--jobs", type=int, default=4, help="games at once (at most 4)")
    ap.add_argument("--timeout", type=float, default=900, help="seconds before a run is ended")
    ap.add_argument("--no-input", action="store_true", help="no scripted input (the game idles)")
    ap.add_argument("--extra", default="", help="more options for the game")
    ap.add_argument("--transition", default="", help="transition tests, comma-separated: end (with save and load), "
                    "retry, death")
    ap.add_argument("--at", type=int, default=600, help="game updates into the level for the transition")
    ap.add_argument("--load-frames", type=int, default=5000, help="frames for the boot with the save")
    ap.add_argument("--mp-solo", action="store_true", help="the multiplayer maps (7_1 ... 7_8), each played alone "
                    "from the game's Multiplayer menu (--frames counts from boot: 12000 by default)")
    args = ap.parse_args()
    if args.mp_solo:
        if args.levels == ",".join(CAMPAIGN):
            args.levels = ",".join(MP_MAPS)
        if args.frames == 4000:
            args.frames = 12000
        bad = [t for t in args.levels.split(",") if t.strip() and t.strip() not in MP_MAPS]
        if bad or args.transition:
            ap.error("--mp-solo plays the multiplayer maps (%s), without --transition" % ", ".join(MP_MAPS))
    args.exe_wsl = os.path.abspath(args.exe)
    args.runs = os.path.abspath(args.runs)
    levels = [level_id(t.strip()) for t in args.levels.split(",") if t.strip()]
    presses = "" if args.no_input else press_script(args.frames)
    if args.no_input:
        presses = "%d:lookleft" % (args.frames + 100)  # scripted, so the real keyboard and mouse stay out
    os.makedirs(args.runs, exist_ok=True)
    transitions = [t.strip() for t in args.transition.split(",") if t.strip()] if args.transition else []
    for t in transitions:
        if t not in TRANSITIONS:
            ap.error("not a transition: %s (%s)" % (t, ", ".join(TRANSITIONS)))
    args.transition_tests = bool(transitions)
    if args.mp_solo:
        results = run_all(args, levels, lambda level: run_mp_solo(args, level))
        write_summary(args.runs, results, summary(results) + "\n" + mp_solo_summary(results))
        pipeline_seed.report_missing(args.runs)
        sys.exit(0 if all(r["passed"] for r in results) else 1)
    if not transitions:
        results = run_all(args, levels, lambda level: run_level(args, level, presses))
        write_summary(args.runs, results, summary(results))
        pipeline_seed.report_missing(args.runs)
        return
    root = args.runs
    failed = 0
    for t in transitions:
        args.runs = os.path.join(root, t)
        os.makedirs(args.runs, exist_ok=True)
        results = run_all(args, levels, lambda level, t=t: run_transition(args, level, t))
        failed += sum(1 for r in results if not r["passed"])
        write_summary(args.runs, results, summary(results) + "\n" + transition_summary(t, results))
    pipeline_seed.report_missing(root)
    sys.exit(1 if failed else 0)


TRANSITIONS = ("end", "retry", "death")


def run_all(args, levels, one):
    results = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, min(args.jobs, 4))) as pool:
        futures = {pool.submit(one, level): level for level in levels}
        for fut in concurrent.futures.as_completed(futures):
            r = fut.result()
            results.append(r)
            print("%s: %s, %d frames, %s%s" % (
                r["level"], "started" if r["loaded"] else "did not start", r["frames"],
                "crash" if r["crash"] else "hang" if r["stall"] else "ok",
                "" if "passed" not in r else "; %s: %s" % ("passed" if r["passed"] else "FAILED", r["what"])),
                flush=True)
    results.sort(key=lambda r: r["index"])
    return results


def write_summary(runs, results, text):
    with open(os.path.join(runs, "summary.json"), "w") as f:
        json.dump(results, f, indent=1)
    with open(os.path.join(runs, "summary.md"), "w") as f:
        f.write(text)
    print(text)


# Levels whose start can't have the transition: in 6_1 the player rides the landing craft, where nothing hurts
# him, until near update 6000 (he is armed on the beach); there --at counts from update 6500.
PLAY_FROM = {"6_1": 6500}


def run_transition(args, level, transition):
    at = args.at + PLAY_FROM.get(level, 0)
    frames = args.frames + PLAY_FROM.get(level, 0)
    flag = {"end": "--end-level", "retry": "--retry-level", "death": "--kill-player"}[transition]
    r = run_level(args, level, transition_script(transition, frames, at), extra=[flag, str(at)], frames=frames)
    run = os.path.join(args.runs, level)
    ok = not r["crash"] and not r["stall"] and not r.get("timed_out")
    passed, what = check_transition(transition, level, read_trace(os.path.join(run, "trace.txt")))
    r["passed"], r["what"] = passed and ok, what if ok else "crash or hang; " + what
    r["transition_passed"] = r["passed"]
    if transition == "end":
        # Save and load: boot with the user folder the level end saved to.
        user = os.path.join(run, "user")
        for name in ("restart.bin",):
            if os.path.exists(os.path.join(user, name)):
                os.remove(os.path.join(user, name))
        saves = [n for n in os.listdir(os.path.join(user, "USA", "Card A"))
                 if n.endswith(".gci")] if os.path.isdir(os.path.join(user, "USA", "Card A")) else []
        load = run_level(args, level, load_script(args.load_frames), run=os.path.join(run, "load"),
                         with_level=False, template=user, frames=args.load_frames)
        lok = not load["crash"] and not load["stall"] and not load.get("timed_out")
        lpassed, lwhat = check_load(level, read_trace(os.path.join(run, "load", "trace.txt")))
        r["saves"] = saves
        r["load_passed"] = lpassed and lok and bool(saves)
        r["load_what"] = (lwhat if lok else "crash or hang; " + lwhat) if saves else "no save on the card"
        r["passed"] = r["passed"] and r["load_passed"]
        r["carried"] = first_weapons(os.path.join(run, "trace.txt"), next_level(level))
    with open(os.path.join(run, "result.json"), "w") as f:
        json.dump(r, f, indent=1)
    return r


def run_mp_solo(args, level):
    r = run_level(args, level, mp_solo_script(level, args.frames), with_level=False)
    run = os.path.join(args.runs, level)
    ok = not r["crash"] and not r["stall"] and not r.get("timed_out")
    passed, what, cov = check_mp_solo(level, run, read_trace(os.path.join(run, "trace.txt")))
    r["passed"], r["what"], r["coverage"] = passed and ok, what if ok else "crash or hang; " + what, cov
    with open(os.path.join(run, "result.json"), "w") as f:
        json.dump(r, f, indent=1)
    return r


def mp_solo_summary(results):
    out = ["| # | Map | Alone |", "|---|---|---|"]
    for r in results:
        out.append("| %d | %s | %s: %s |" % (r["index"], r["level"], "pass" if r["passed"] else "FAIL", r["what"]))
    return "\n".join(out) + "\n"


def transition_summary(transition, results):
    out = ["| # | Level | %s | %s |" % (transition, "Save and load" if transition == "end" else ""),
           "|---|---|---|---|"]
    for r in results:
        out.append("| %d | %s | %s: %s | %s |" % (
            r["index"], r["level"], "pass" if r.get("transition_passed") else "FAIL",
            r.get("what"), ("%s: %s" % ("pass" if r.get("load_passed") else "FAIL", r.get("load_what")))
            if transition == "end" else ""))
    if transition == "end":
        out.append("")
        out.append("The next level's weapons when it starts (slot: rounds), carried over from the level won:")
        for r in results:
            out.append("- %s -> %s: %s" % (r["level"], next_level(r["level"]), r.get("carried")))
    passed = sum(1 for r in results if r.get("passed"))
    out.append("")
    out.append("%s: %d of %d levels passed" % (transition, passed, len(results)))
    return "\n".join(out) + "\n"


if __name__ == "__main__":
    main()
