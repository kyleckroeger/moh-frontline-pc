#!/usr/bin/env python3
"""Build the pipeline cache the game ships with, from the caches that test runs leave.

    python3 tools/pipeline_seed.py [--seed pc/aurora/initial_pipeline_cache.db] RUNS_OR_DB...

Aurora keeps every graphics pipeline the game has needed in pipeline_cache.db in the user folder, and at start
compiles them all in the background, so nothing waits for a compile (or is missing) the first time it's drawn.
A new install has no such file, so the game ships initial_pipeline_cache.db next to the .exe: Aurora merges it
into the user's cache at start. This collects the pipelines from the given pipeline_cache.db files, or from every
pipeline_cache.db under the given folders (test runs: tools/level_smoke.py and tools/golden.py keep each run's
user folder), adds them to the seed's own, and writes the seed again. A pipeline is its configuration (the GX
state Aurora compiles a shader from), not compiled code, so the seed works on every graphics card and driver.

Run it after level runs on a new build when the game draws something new; the seed only grows.
"""

import argparse
import glob
import os
import sqlite3
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCHEMA = 1  # Aurora's PipelineCacheSchema (lib/gfx/pipeline_cache.cpp)


def read_rows(path):
    db = sqlite3.connect("file:%s?mode=ro" % path, uri=True)
    try:
        if db.execute("SELECT 1 FROM aurora_schema WHERE value = ?", (SCHEMA,)).fetchone() is None:
            print("%s: not pipeline cache schema %d, skipped" % (path, SCHEMA), file=sys.stderr)
            return []
        return db.execute("SELECT type, hash, config_version, config_size, config, first_frame_used "
                          "FROM pipeline_cache").fetchall()
    finally:
        db.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seed", default=os.path.join(ROOT, "pc", "aurora", "initial_pipeline_cache.db"))
    ap.add_argument("sources", nargs="+", help="pipeline_cache.db files, or folders to search for them")
    args = ap.parse_args()

    files = []
    for source in args.sources:
        if os.path.isdir(source):
            files += sorted(glob.glob(os.path.join(source, "**", "pipeline_cache.db"), recursive=True))
        else:
            files.append(source)
    rows = {}
    if os.path.exists(args.seed):
        files.insert(0, args.seed)
    for path in files:
        for row in read_rows(path):
            key = (row[0], row[1])
            old = rows.get(key)
            if old is None or (row[2] > old[2]):  # a newer configuration version replaces the old
                rows[key] = row
            elif row[2] == old[2] and row[5] < old[5]:
                rows[key] = old[:5] + (row[5],)
    before = len(read_rows(args.seed)) if os.path.exists(args.seed) else 0
    # Aurora drops configurations older than its own version: keep only each type's newest.
    newest = {}
    for kind, _, version, _, _, _ in rows.values():
        newest[kind] = max(newest.get(kind, 0), version)
    rows = {k: r for k, r in rows.items() if r[2] == newest[r[0]]}

    tmp = args.seed + ".tmp"
    if os.path.exists(tmp):
        os.remove(tmp)
    db = sqlite3.connect(tmp)
    db.executescript("""
CREATE TABLE aurora_schema(value INTEGER);
CREATE TABLE pipeline_cache (
  type INTEGER NOT NULL,
  hash INTEGER NOT NULL,
  config_version INTEGER NOT NULL,
  config_size INTEGER NOT NULL,
  config BLOB NOT NULL,
  first_frame_used INTEGER NOT NULL,
  PRIMARY KEY (type, hash)
);
""")
    db.execute("INSERT INTO aurora_schema VALUES (?)", (SCHEMA,))
    db.executemany("INSERT INTO pipeline_cache VALUES (?, ?, ?, ?, ?, ?)", [rows[k] for k in sorted(rows)])
    db.commit()
    db.execute("VACUUM")
    db.close()
    os.replace(tmp, args.seed)
    print("%s: %d pipelines (%d new), from %d caches" % (args.seed, len(rows), len(rows) - before, len(files)))


if __name__ == "__main__":
    main()
