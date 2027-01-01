#!/usr/bin/env python3
"""Bad inputs: the port must answer each with a clear message, never a crash, and never lose a save.

    python3 tools/bad_input_check.py --exe /mnt/c/.../moh_frontline.exe --disc 'C:\\...\\disc.iso' \\
        --runs /mnt/c/.../bad-input-runs [--template /mnt/c/.../user-template] [--cases NAME,...]

Each case makes its own user folder (a copy of --template) under --runs, runs the game headless and checks its exit
code, its output and that it wrote no crash dump. The disc image is only read: a case that needs a damaged one
copies the start of it into the run folder and deletes the copy afterwards. The cases are what robustness testing
found to crash or to say the wrong thing; the settings and bindings files are tested in ctest (pc/main/tests).
"""

import argparse
import os
import shutil
import sqlite3
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from level_smoke import transition_script, windows_path  # noqa: E402

FRAMES = 600


def run(args, name, extra, frames=FRAMES, disc=None, setup=None, timeout=300):
    """Runs the game for a case; returns (exit code, output, the run folder)."""
    folder = os.path.join(args.runs, name)
    shutil.rmtree(folder, ignore_errors=True)
    user = os.path.join(folder, "user")
    if args.template:
        shutil.copytree(args.template, user)
    else:
        os.makedirs(user)
    if setup is not None:
        setup(folder, user)
    cmd = [args.exe, "--headless", "--lockstep", "--user", windows_path(user), "--exit-after", str(frames)]
    cmd += list(extra) + [disc or args.disc]
    try:
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
                           timeout=timeout)
        code, out = p.returncode, p.stdout
    except subprocess.TimeoutExpired as e:
        code, out = "timeout", e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
    with open(os.path.join(folder, "out.txt"), "w") as f:
        f.write(out)
    return code, out, folder


def crashed(out, folder):
    logs = os.path.join(folder, "user", "logs")
    dumps = [f for f in os.listdir(logs) if f.endswith(".dmp")] if os.path.isdir(logs) else []
    return bool(dumps) or "backtrace:" in out or "Access violation" in out


def disc_path(args):
    """The disc image as a WSL path, to copy the start of it."""
    return subprocess.check_output(["wslpath", "-u", args.disc], text=True).strip()


def case_truncated_disc(args):
    """A disc image cut short: the first read past its end stops the game with a message (it crashed)."""
    image = os.path.join(args.runs, "truncated.iso")
    os.makedirs(args.runs, exist_ok=True)
    with open(disc_path(args), "rb") as src, open(image, "wb") as dst:
        dst.write(src.read(100 << 20))
    try:
        code, out, folder = run(args, "truncated_disc", ["--level", "1_1"], frames=3000, disc=windows_path(image))
    finally:
        os.remove(image)
    ok = code == 2 and "can't read the disc image" in out and not crashed(out, folder)
    return ok, "exit %s" % code


def case_locked_disc(args):
    """A disc image another program holds open without sharing: says it can't open it, not that it isn't one."""
    image = os.path.join(args.runs, "locked.iso")
    os.makedirs(args.runs, exist_ok=True)
    with open(disc_path(args), "rb") as src, open(image, "wb") as dst:
        dst.write(src.read(1 << 20))
    holder = subprocess.Popen(["powershell.exe", "-NoProfile", "-Command",
                               "$f=[System.IO.File]::Open('%s','Open','Read','None'); Start-Sleep 60; $f.Close()"
                               % windows_path(image)])
    try:
        time.sleep(5)
        code, out, folder = run(args, "locked_disc", [], frames=60, disc=windows_path(image))
    finally:
        holder.kill()
        holder.wait()
        time.sleep(1)
        os.remove(image)
    ok = code == 2 and "can't open the disc image" in out and not crashed(out, folder)
    return ok, "exit %s" % code


def case_dump_frames_bad_folder(args):
    """--dump-frames into a folder that can't be made: a message (it threw and crashed)."""
    def setup(folder, user):
        with open(os.path.join(folder, "file"), "w") as f:
            f.write("x")
    blocked = windows_path(os.path.join(args.runs, "dump_frames_bad_folder", "file")) + "\\frames"
    code, out, folder = run(args, "dump_frames_bad_folder", ["--dump-frames", blocked], frames=60, setup=setup)
    return "--dump-frames: can't make" in out and not crashed(out, folder), "exit %s" % code


def case_window_size(args):
    """--window-size far too large: refused (Aurora aborted)."""
    code, out, folder = run(args, "window_size", ["--window-size", "100000x100000"], frames=60)
    return code not in (0, "timeout") and "--window-size" in out and not crashed(out, folder), "exit %s" % code


def case_damaged_pipeline_cache(args):
    """Pipeline cache rows whose config was damaged on disk are skipped (a bad TEV argument was fatal)."""
    code, out, folder = run(args, "pipeline_cache_first", ["--level", "1_1"])
    db = os.path.join(folder, "user", "pipeline_cache.db")
    if code != 0 or not os.path.isfile(db):
        return False, "first run: exit %s, cache %s" % (code, os.path.isfile(db))
    con = sqlite3.connect(db)
    # Each row is keyed by its config's hash, and the start merges in the seed's rows (initial_pipeline_cache.db)
    # by that key, which mends a damaged row the seed has too. These are moved to another key, as rows the seed
    # lacks.
    rows = con.execute("SELECT rowid, hash, config FROM pipeline_cache WHERE length(config) > 64").fetchall()
    for rowid, key, config in rows:
        damaged = bytearray(config)
        for i in range(16, len(damaged), 7):
            damaged[i] ^= 0xFF
        con.execute("UPDATE pipeline_cache SET config = ?, hash = ? WHERE rowid = ?",
                    (bytes(damaged), key ^ 0x5A5A, rowid))
    con.commit()
    con.close()
    damaged_user = os.path.join(args.runs, "damaged_user")
    shutil.rmtree(damaged_user, ignore_errors=True)
    shutil.copytree(os.path.join(folder, "user"), damaged_user)
    shutil.rmtree(os.path.join(damaged_user, "logs"), ignore_errors=True)

    def setup(_, user):
        shutil.rmtree(user)
        shutil.copytree(damaged_user, user)
    code, out, folder = run(args, "pipeline_cache_damaged", ["--level", "1_1"], setup=setup)
    shutil.rmtree(damaged_user, ignore_errors=True)
    ok = code == 0 and "damaged pipeline cache rows" in out and not crashed(out, folder)
    return ok, "exit %s, %d rows damaged" % (code, len(rows))


def case_restart_file_unwritable(args):
    """A level's end in a new process when restart.bin can't be written in the user folder: the next
    level still starts, by way of the temporary folder (the game quit)."""
    def setup(_, user):
        os.makedirs(os.path.join(user, "restart.bin", "blocked"))
    frames, at = 2500, 300
    code, out, folder = run(args, "restart_file_unwritable",
                            ["--restart-mode", "process", "--level", "1_1", "--end-level", str(at), "--press",
                             transition_script("end", frames, at)],
                            frames=frames, setup=setup, timeout=600)
    card = os.path.join(folder, "user", "USA", "Card A")
    saved = os.path.isdir(card) and any(f.endswith("x000.gci") for f in os.listdir(card))
    ok = code == 0 and "restart.bin" in out and saved and not crashed(out, folder)
    return ok, "exit %s, saved %s" % (code, saved)


CASES = {
    "truncated_disc": case_truncated_disc,
    "locked_disc": case_locked_disc,
    "dump_frames_bad_folder": case_dump_frames_bad_folder,
    "window_size": case_window_size,
    "damaged_pipeline_cache": case_damaged_pipeline_cache,
    "restart_file_unwritable": case_restart_file_unwritable,
}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True, help="moh_frontline.exe, a WSL path on a Windows drive")
    ap.add_argument("--disc", required=True, help="the disc image, as a Windows path")
    ap.add_argument("--runs", required=True, help="folder for the runs, on a Windows drive (WSL path)")
    ap.add_argument("--template", help="user folder to copy into each run (WSL path)")
    ap.add_argument("--cases", default=",".join(CASES), help="cases, comma-separated: " + ", ".join(CASES))
    args = ap.parse_args()
    failed = 0
    for name in args.cases.split(","):
        ok, detail = CASES[name](args)
        print("%-26s %s  (%s)" % (name, "ok" if ok else "FAILED", detail), flush=True)
        failed += not ok
    print("%d of %d cases failed" % (failed, len(args.cases.split(","))) if failed else "all cases ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
