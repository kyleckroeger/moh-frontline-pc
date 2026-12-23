#!/usr/bin/env python3
"""Walk every described menu screen with the mouse, headless, and check the selection from game memory.

  menu_mouse_check.py [--route NAME ...] [--disc ISO] [--exe EXE] [--work DIR] [--keep]

For each route (below) the game runs twice, headless and in lockstep (the same presses give the same frames), with
PC_MENU_MOUSE_LOG=1, whose "menu check:" lines give the screen that has the pad, whether it is described
(tools/menu_screens.py), the items that can be pointed at (with a point in each that is in no other item), the
selected item (read from the screen's script variables) and the item under the pointer.

  1. The route's key presses alone, to learn which items each checkpoint's screen shows and where.
  2. The same presses, and at each checkpoint the pointer on every item in turn, then on empty space, then back on
     the item that was selected (so the route goes on as in run 1). A route's "click" presses are a left click on
     the selected item instead of A.

After each move the selected item must be the one pointed at (or, for an item the game can't select now, such as
the desk's Next Mission without a game, unchanged: the game logs that its jump didn't get there), and empty space
must change nothing. Each checkpoint must be on the screen the route expects, so a click that didn't act fails the
next one. Exit status 0 when every check passes; a table of the screens and their results is printed.

The disc comes from --disc or MOH_FRONTLINE_DISC. Each route gets a fresh user folder under --work (the default:
build/menu-check, which must be on a Windows drive when run from WSL), so no saves or settings of the player's are
touched.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys

STEP = 6         # frames from one pointer move to the next; the selection is read 2 frames before the next
WALK = 300       # frames a checkpoint keeps for its walk

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

# Routes: (name, game arguments, user folder, steps). The user folder: a name (the route's own name: made fresh;
# another's: shared with an earlier route), or ("cards", n): a fresh folder whose memory card has n saves, copies of
# the one the save route made. Steps: ("at", frame) moves to that frame; ("press", key) a --press key at the
# current frame then 100 frames on; ("click",) a left click on the selected item (A in run 1) then 400 frames on;
# ("clickat", x, y[, wait]) a left click there in both runs, then wait (100) frames on; ("check", screen[, step[,
# walk]]) a checkpoint (step: frames from one pointer move to the next, more where a list takes one press an update,
# as the memory card's files do while reading each file), then walk (WALK) frames on; ("wait", n) n frames on;
# ("point", x, y[, wait]) the pointer there in both runs, then wait (0) frames on; ("expect", item, what) the
# selected item must be that one (as "menu check:" names it: group.item, or none) 2 frames before this frame.
# A checkpoint's walk points at the first item, then the last (a long way, as a player does), then every item in
# turn, then empty space, then back.
ROUTES = [
    # The front end, from a new player's folder.
    ("menu", [], "menu", [
        ("at", 1900), ("press", "start"), ("wait", 300),
        ("check", "Master_Main.SCR"),
        ("click",),                                   # the desk's Mission Log
        ("check", "MissionLog.SCR"),                  # the page and the note
        ("press", "right"), ("press", "down"), ("press", "down"), ("press", "a"), ("wait", 200),
        ("check", "MissionLog.SCR"),                  # NEW GAME's YES and NO
        ("press", "b"), ("wait", 200), ("press", "left"), ("press", "a"), ("wait", 300),
        ("check", "MissionLog.SCR"),                  # the mission's levels
        ("click",),                                   # its first level
        ("check", "opt_Difficulty.SCR"),
        ("press", "b"), ("wait", 300), ("press", "b"), ("wait", 300),
        ("press", "left"), ("press", "left"), ("wait", 100),
        ("click",),                                   # the desk's Options
        ("check", "Options_Main.SCR"),
        ("press", "right"), ("press", "right"), ("press", "right"), ("wait", 100),
        ("click",),                                   # Audio
        ("check", "opt_Audio_Main.SCR"),
        ("press", "b"), ("wait", 300), ("press", "right"), ("wait", 100),
        ("click",),                                   # Difficulty
        ("check", "opt_Difficulty.SCR"),
        ("press", "b"), ("wait", 300), ("press", "right"), ("wait", 100),
        ("click",),                                   # Subtitles
        ("check", "Subtitle.SCR"),
        ("press", "b"), ("wait", 300), ("press", "right"), ("wait", 100),
        ("click",),                                   # Password
        ("check", "opt_Password_Main.SCR"),
        ("press", "b"), ("wait", 300), ("press", "b"), ("wait", 300),
        ("press", "right"), ("press", "right"), ("press", "right"), ("wait", 100),
        ("click",),                                   # the desk's Personal Records (past Next Mission: no game)
        ("check", "PersonalRecords_Main.SCR"),
        ("click",),                                   # Player Stats
        ("check", "PR_PlayerStats.SCR"),
        ("press", "b"), ("wait", 300), ("press", "down"), ("wait", 100),
        ("click",),                                   # Medals
        ("check", "PR_Medals.SCR"),
        ("press", "b"), ("wait", 300), ("press", "b"), ("wait", 300),
    ]),
    # The Bonus screen, from a new player's folder: BALLOWAX on the password typewriter unlocks every cheat, so all
    # its rows can be pointed at; a click turns the selected one on.
    ("bonus", [], "bonus", [
        ("at", 1900), ("press", "start"), ("wait", 300),
        ("press", "left"), ("press", "left"), ("wait", 100),
        ("click",),                                   # the desk's Options
        ("click",),                                   # Password
        ("wait", 200),
    ] + [("press", "key=" + letter) for letter in "BALLOWAX"] + [
        ("press", "key=Enter"), ("wait", 400),        # the green lights, then back to the Options desk
        ("press", "right"), ("wait", 100),
        ("click",),                                   # Bonus
        ("check", "opt_SecretCodes.SCR"),
        ("click",),                                   # the selected cheat on
        ("press", "b"), ("wait", 300), ("press", "b"), ("wait", 300),
    ]),
    # A level's end, from a new player's folder: the after-mission menu, Return to War Room's question, and saving
    # a new file.
    ("save", ["--level", "1", "--end-level", "300"], "save", [
        ("at", 1000),
        ("check", "SaveContinueReplay.SCR"),
        ("press", "down"), ("press", "down"), ("press", "down"), ("press", "a"), ("wait", 200),
        ("check", "SaveContinueReplay.SCR"),          # continue without saving?
        ("press", "b"), ("wait", 200), ("press", "up"), ("press", "up"), ("press", "up"), ("wait", 100),
        ("click",),                                   # Save
        ("check", "Save_MEM_Main.SCR"),               # the card
        ("click",),                                   # Slot A
        ("check", "Save_MEM_Main.SCR", 40),           # the files: NEW SAVE
        ("click",),                                   # NEW SAVE
        ("check", "Save_Main.SCR"),                   # the codename's typewriter (moving clears the name)
        ("clickat", 505, 417), ("clickat", 554, 416),  # M, SEND
        ("wait", 600),
    ]),
    # The same with that save (named M): overwrite, and exit without saving.
    ("resave", ["--level", "1", "--end-level", "300"], "save", [
        ("at", 1000), ("click",),                     # Save
        ("click",),                                   # Slot A
        ("check", "Save_MEM_Main.SCR", 40),           # the files: NEW SAVE and M
        ("press", "down"), ("wait", 100),
        ("click",),                                   # M
        ("check", "Save_MEM_Main.SCR"),               # overwrite?
        ("press", "b"), ("wait", 300), ("press", "b"), ("wait", 300), ("press", "b"), ("wait", 300),
        ("check", "Save_MEM_Main.SCR"),               # exit without saving?
        ("press", "b"), ("wait", 300),
    ]),
    # Loading that save from the Mission Log.
    ("load", [], "save", [
        ("at", 1900), ("press", "start"), ("wait", 300),
        ("press", "left"), ("wait", 100),
        ("click",),                                   # the desk's Mission Log
        ("press", "right"), ("press", "down"), ("wait", 100),
        ("click",),                                   # LOAD GAME
        ("check", "Load_MEM_Main.SCR"),               # the card
        ("click",),                                   # Slot A
        ("check", "Load_MEM_Main.SCR", 40),           # the files
        ("press", "b"), ("wait", 300), ("press", "b"), ("wait", 300),
    ]),
    # The same with 14 saves: the list scrolls and goes round its controls.
    ("load14", [], ("cards", 14), [
        ("at", 1900), ("press", "start"), ("wait", 300),
        ("press", "left"), ("wait", 100),            # Mission Log, from Next Mission
        ("click",),
        ("press", "right"), ("press", "down"), ("wait", 100),
        ("click",),                                   # LOAD GAME
        ("click",),                                   # Slot A
        ("check", "Load_MEM_Main.SCR", 15 * 14 + 70, 11 * (15 * 14 + 70) + 100),  # the files
        ("press", "b"), ("wait", 300), ("press", "b"), ("wait", 300),
    ]),
    # A level's end with a card full of saves, as a player has: the after-mission menu, Save, the card, the files
    # (pointed at one by one and from the first to the last), overwriting the last with a click, YES.
] + [
    ("aftermission%d" % n, ["--level", "1", "--end-level", "300"], ("cards", n), [
        ("at", 1000),
        ("check", "SaveContinueReplay.SCR"),
        ("click",),                                   # Save
        ("check", "Save_MEM_Main.SCR"),               # the card
        ("click",),                                   # Slot A
        ("check", "Save_MEM_Main.SCR", 15 * n + 70, 11 * (15 * n + 70) + 100),  # the files
        ("clickat", 256, 355, 800),                   # the last row's file
        ("check", "Save_MEM_Main.SCR"),               # overwrite?
        ("clickat", 150, 262, 900),                   # YES
        ("check", "Master_Main.SCR"),                 # saved: on to the main menu
    ])
    # 6 saves fill the list's seven rows with NEW SAVE; 7 scroll it; 14 go round its nine controls.
    for n in (6, 7, 14)
] + [
    # How a player comes to the files: the pointer already resting on the last row as the list opens (nothing
    # selected until it moves), the keys, the list opened again (the game opens it on NEW SAVE), straight to the
    # last row and back.
    ("aftermissionstart", ["--level", "1", "--end-level", "300"], ("cards", 8), [
        ("at", 1000), ("press", "a"), ("wait", 300),  # Save
        ("press", "a"), ("point", 254, 355, 600),     # Slot A, and the pointer on the last row as the files appear
        ("expect", "1.0", "files: pointer resting"),
        ("point", 256, 356, 400),                     # it moves a little
        ("expect", "1.6", "files: nudged"),
        ("point", 30, 30), ("press", "up"), ("press", "up"), ("wait", 200),
        ("expect", "1.4", "files: keys"),
        ("press", "b"), ("wait", 300), ("press", "a"), ("wait", 600),  # the card, and the files again
        ("expect", "1.0", "files: again (on NEW SAVE)"),
        ("point", 254, 355, 400),                     # straight to the last row
        ("expect", "1.6", "files: straight"),
        ("point", 254, 217, 400),                     # straight back to the top
        ("expect", "1.0", "files: back to the top"),
    ]),
] + [
    # The pause screen in the first level: CONTINUE, the port's SETTINGS and QUIT, and QUIT's question.
    ("pause", ["--level", "1"], "pause", [
        ("at", 300), ("press", "a"), ("at", 450), ("press", "a"), ("at", 600), ("press", "a"), ("at", 750), ("press", "a"), ("at", 900), ("press", "a"), ("at", 1050), ("press", "a"), ("at", 1200), ("press", "a"), ("at", 1350), ("press", "a"), ("at", 2000), ("press", "start"), ("wait", 300),
        ("check", "PauseScr.SCR"),
        ("press", "right"), ("press", "right"), ("wait", 100),
        ("click",),                                   # QUIT
        ("check", "PauseScr.SCR"),                    # Abort Mission?
        ("press", "b"), ("wait", 300), ("press", "start"), ("wait", 300),
    ]),
]


def wsl():
    return shutil.which("wslpath") is not None


def winpath(path):
    if not wsl():
        return path
    return subprocess.run(["wslpath", "-w", path], capture_output=True, text=True, check=True).stdout.strip()


def build_presses(steps, walks=None):
    """The --press list and the checkpoints [(frame, screen)]; with walks ({checkpoint index: [(frame, what)]})
    the pointer moves and clicks of run 2."""
    frame = 0
    presses = ["100:pointer=1/1"]
    checks = []
    clicks = []
    expects = build_presses.expects = []
    for step in steps:
        kind = step[0]
        if kind == "at":
            frame = step[1]
        elif kind == "wait":
            frame += step[1]
        elif kind == "press":
            presses.append("%d:%s" % (frame, step[1]))
            frame += 100
        elif kind == "click":
            clicks.append(frame)
            presses.append("%d:a" % frame if walks is None else None)
            frame += 400
        elif kind == "clickat":
            presses.append("%d:pointer=%d/%d" % (frame, step[1], step[2]))
            presses.append("%d:key=Mouse1" % (frame + 2))
            frame += step[3] if len(step) > 3 else 100
        elif kind == "point":
            presses.append("%d:pointer=%d/%d" % (frame, step[1], step[2]))
            frame += step[3] if len(step) > 3 else 0
        elif kind == "expect":
            expects.append((frame, step[1], step[2]))
        elif kind == "check":
            checks.append((frame, step[1], step[2] if len(step) > 2 else STEP))
            frame += step[3] if len(step) > 3 else WALK
    presses = [p for p in presses if p]
    if walks is not None:
        for moves in walks.values():
            for f, x, y, _ in moves:
                presses.append("%d:pointer=%d/%d" % (f, x, y))
        for f in clicks:
            presses.append("%d:key=Mouse1" % (f + 2))
    presses.sort(key=lambda p: int(p.split(":")[0]))
    return presses, checks, clicks, frame + 100


class Log:
    def __init__(self, text):
        self.screens, self.items, self.selected, self.under, self.missed = [], [], [], [], []
        self.lists = []
        for line in text.splitlines():
            m = re.match(r"menu check: (-?\d+) (\w+) ?(.*)", line)
            if m:
                f, kind, rest = int(m.group(1)), m.group(2), m.group(3)
                if kind == "screen":
                    self.screens.append((f, rest))
                elif kind == "items":
                    items = []
                    for part in rest.split(";"):
                        p = part.split()
                        if len(p) == 7:
                            items.append((p[0], [float(v) for v in p[1:]]))
                    self.items.append((f, items))
                elif kind == "missed":
                    pass
                elif kind == "lists":
                    self.lists.append((f, rest.split()))
                elif kind == "selected":
                    self.selected.append((f, rest.split(" ")[0]))
                elif kind == "under":
                    self.under.append((f, rest.split(" ")[0]))
            m = re.match(r"menu check: (-?\d+) missed (\S+)", line)
            if m:
                self.missed.append((int(m.group(1)), m.group(2)))

    @staticmethod
    def at(series, frame, default=None):
        value = default
        for f, v in series:
            if f > frame:
                break
            value = v
        return value


def run_game(args, route_args, user, presses, end, log_path):
    exe = args.exe
    env = dict(os.environ)
    env["PC_MENU_MOUSE_LOG"] = "1"
    env["PC_PAUSE_SETTINGS"] = "1"
    env["WSLENV"] = "PC_MENU_MOUSE_LOG:PC_PAUSE_SETTINGS"
    cmd = [exe, "--user", winpath(user), "--headless", "--lockstep", "--press", ",".join(presses),
           "--exit-after", str(end)] + route_args + [args.disc]
    with open(log_path[:-4] + ".press", "w") as f:
        f.write(",".join(presses) + "\n")
    with open(log_path, "w") as out:
        subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT, cwd=os.path.dirname(exe), env=env, timeout=1800)
    with open(log_path, errors="replace") as f:
        return Log(f.read())


def empty_point(items):
    for y in range(16, 440, 8):
        for x in range(16, 630, 8):
            if all(not (r[0] - 4 <= x <= r[2] + 4 and r[1] - 4 <= y <= r[3] + 4) for _, r in items):
                return x, y
    return None


def make_cards(work, user, count):
    """A memory card with `count` saves: copies of the save route's, each under the next file name."""
    card = os.path.join(work, "user-save", "USA", "Card A")
    names = sorted(f for f in os.listdir(card) if re.match(r"69-GMFE-MOHFLx\d{3}\.gci$", f)) if os.path.isdir(card) else []
    if not names:
        return False
    with open(os.path.join(card, names[0]), "rb") as f:
        save = bytearray(f.read())
    out = os.path.join(user, "USA", "Card A")
    os.makedirs(out)
    shutil.copy(os.path.join(card, "69-GMFE-MOHFLprefs.gci"), out)
    for i in range(count):
        save[0x0e:0x11] = b"%03d" % i  # the card's file name, MOHFLx000 on (a save's name in it stays)
        with open(os.path.join(out, "69-GMFE-MOHFLx%03d.gci" % i), "wb") as f:
            f.write(save)
    return True


def check_route(args, route, results):
    name, route_args, user_name, steps = route
    user = os.path.join(args.work, "user-" + (name if isinstance(user_name, tuple) else user_name))
    if (user_name == name or isinstance(user_name, tuple)) and os.path.exists(user):
        shutil.rmtree(user)  # a route that makes its folder starts it fresh
    os.makedirs(user, exist_ok=True)
    if isinstance(user_name, tuple):
        if not make_cards(args.work, user, user_name[1]):
            results.append((name, 0, "(cards)", "no save to copy: run the save route first", False))
            return
    if args.settings:  # a player's settings (not their disc or window lines)
        with open(args.settings) as f, open(os.path.join(user, "settings.ini"), "w") as out:
            out.writelines(l for l in f if not re.match(r"\s*(disc|disc_check|window_\w+|fullscreen)\s*=", l))
    start = user + ".start"  # both runs start from the same saves
    if os.path.exists(start):
        shutil.rmtree(start)
    shutil.copytree(user, start)
    presses, checks, clicks, end = build_presses(steps)
    log1 = run_game(args, route_args, user, presses, end, os.path.join(args.work, name + "-1.log"))
    walks = {}
    plan = []
    for i, (frame, screen, step) in enumerate(checks):
        shown = Log.at(log1.screens, frame, "none")
        items = Log.at(log1.items, frame, [])
        selected = Log.at(log1.selected, frame, "none")
        moves = []
        if shown.startswith(screen + " ") and "undescribed" not in shown:
            f = frame
            at = {ref: (int(r[4]), int(r[5])) for ref, r in items if r[4] >= 0}
            order = [ref for ref, _ in items if ref in at]
            for ref in order[:1] + order[-1:] + order:
                if ref in at:
                    moves.append((f, at[ref][0], at[ref][1], ref))
                    f += step
            spot = empty_point(items)
            if spot:
                moves.append((f, spot[0], spot[1], "empty"))
                f += step
            # Back: each list to the item it had (the selected item's list last), so the route goes on as in run 1.
            lists = Log.at(log1.lists, frame, [])
            for ref in [r for r in lists if r != selected] + ([selected] if selected in at else []):
                if ref in at:
                    moves.append((f, at[ref][0], at[ref][1], ref))
                    f += step
            walks[i] = moves
        plan.append((frame, screen, step, moves))
    for frame in clicks:  # a click points at the selected item, then presses the left button
        sel = Log.at(log1.selected, frame, "none")
        items = dict(Log.at(log1.items, frame, []))
        if sel in items and items[sel][4] >= 0:
            walks["click%d" % frame] = [(frame, int(items[sel][4]), int(items[sel][5]), sel)]
        else:
            results.append((name, frame, "(click)", "nothing selected to click in run 1", False))
    presses2, _, _, _ = build_presses(steps, walks)
    shutil.rmtree(user)
    shutil.copytree(start, user)
    log2 = run_game(args, route_args, user, presses2, end, os.path.join(args.work, name + "-2.log"))
    for frame, ref, what in build_presses.expects:
        got = Log.at(log2.selected, frame - 2, "none")
        results.append((name, frame, what, "selected %s" % got + ("" if got == ref else ", not " + ref), got == ref))
    for frame, screen, step, moves in plan:
        shown = Log.at(log2.screens, frame, "none")
        if not shown.startswith(screen + " "):
            results.append((name, frame, screen, "not reached (on %s)" % shown, False))
            continue
        if "undescribed" in shown:
            results.append((name, frame, screen, "not described: clicks, right button and wheel only", True))
            continue
        bad = []
        for f, x, y, ref in moves:
            before = Log.at(log2.selected, f - 1, "none")
            after = Log.at(log2.selected, f + step - 2, "none")
            if ref == "empty":
                if after != before:
                    bad.append("empty space at %d,%d moved the selection %s -> %s" % (x, y, before, after))
            elif after != ref:
                missed = any(f <= mf <= f + step - 2 and mref == ref for mf, mref in log2.missed)
                if not (missed and after == before):
                    bad.append("%s at %d,%d: selected %s" % (ref, x, y, after))
        names = len(set(m[3] for m in moves if m[3] != "empty"))
        if not moves:
            bad.append("nothing to point at")
        results.append((name, frame, screen, "; ".join(bad) if bad else "%d items pointed at, empty space, back" % names,
                        not bad))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--route", action="append", help="only these routes (by name)")
    ap.add_argument("--disc", default=os.environ.get("MOH_FRONTLINE_DISC"))
    ap.add_argument("--exe", default=os.path.join(ROOT, "build", "windows", "moh-frontline", "moh_frontline.exe"))
    ap.add_argument("--settings", help="a settings.ini to run with (copied into each run's user folder)")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "menu-check"))
    args = ap.parse_args()
    if not args.disc:
        sys.exit("menu_mouse_check.py: no disc (--disc or MOH_FRONTLINE_DISC)")
    os.makedirs(args.work, exist_ok=True)
    results = []
    for route in ROUTES:
        if args.route and route[0] not in args.route:
            continue
        check_route(args, route, results)
    width = max([len(r[2]) for r in results] + [6])
    print("%-8s %6s  %-*s  %-4s  %s" % ("route", "frame", width, "screen", "", "what"))
    for name, frame, screen, what, good in results:
        print("%-8s %6d  %-*s  %-4s  %s" % (name, frame, width, screen, "ok" if good else "FAIL", what))
    failed = [r for r in results if not r[4]]
    print("%d checkpoints, %d failed" % (len(results), len(failed)))
    sys.exit(1 if failed or not results else 0)


if __name__ == "__main__":
    main()
