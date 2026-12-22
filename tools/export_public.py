#!/usr/bin/env python3
"""Export the public tree: what it takes to build the port and package a release, without the dev tooling.

    python3 tools/export_public.py [--ref REV] [--branch public] [--message TEXT] [--fresh] [--list]

Reads the tree of REV (default HEAD; uncommitted changes don't count), keeps only the paths in INCLUDE (less
EXCLUDE), swaps in the public versions of a few files (pc/public/: the CI workflow without the dev tests, a short
docs/BUILDING.md; CMakeLists.txt with PC_BUILD_TESTS off; .gitignore without the private folders), checks that
nothing dev-only or personal leaks in, and makes one commit on BRANCH whose parent is BRANCH's previous commit, so
the public history grows by one commit a release and carries none of this repository's. --fresh makes an orphan
commit instead. The commit message is "Version X" (PC_VERSION_STRING in pc/main/version.h at REV) unless
--message gives one. It never touches the working tree, the index, or any other branch, and never pushes.

--list prints the files the export would hold and exits without committing.

Then: check out BRANCH in a fresh worktree, build and package it (RELEASE_CHECKLIST.md), push it to the public
repository's main and tag the release there.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# What the public tree holds: whole files, or folders ending in "/". Submodules (extern/...) are kept as links.
INCLUDE = [
    ".github/ISSUE_TEMPLATE/",
    ".gitignore",
    ".gitmodules",
    "CMakeLists.txt",
    "LICENSE",
    "README.md",
    "THIRD_PARTY_NOTICES.md",
    "cmake/",
    "extern/aurora",
    "extern/decomp",
    "pc/",
    # The build runs these (pc/main/CMakeLists.txt; gen_sources.py imports sdk_surface's area()); CI packages.
    "tools/game_src.py",
    "tools/gen_sources.py",
    "tools/game_flags.py",
    "tools/game_object.py",
    "tools/sdk_surface.py",
    "tools/package.py",
]
# Inside INCLUDE, left out: the tests (PC_BUILD_TESTS is off in the public build), dev data, and pc/public itself.
EXCLUDE = [
    "pc/main/tests/",
    "pc/sdk/tests/",
    "pc/sdk_surface.tsv",
    "pc/public/",
]
# Files of the public tree that come from elsewhere: path in the export -> path in REV.
REPLACE = {
    ".github/workflows/build.yml": "pc/public/build.yml",
    "docs/BUILDING.md": "pc/public/BUILDING.md",
}
# Must be there, or the export can't build or package.
REQUIRED = [
    "CMakeLists.txt", "README.md", "LICENSE", "THIRD_PARTY_NOTICES.md", ".github/workflows/build.yml",
    "docs/BUILDING.md", "pc/release/PLAYING.txt", "pc/main/CMakeLists.txt", "pc/aurora/aurora.patch",
    "tools/game_src.py", "tools/package.py", "extern/aurora", "extern/decomp",
]
# Never in the export, whatever INCLUDE says.
FORBIDDEN_PATH = re.compile(
    r"^(tests/|reports/|research_notes/|pc/public/|RELEASE_CHECKLIST\.md$|docs/(TESTING|TECHNICAL|SETTINGS)\.md$)"
    r"|(^|/)tools/(golden|parity_check|level_smoke|monkey|restart_soak|bad_input_check|menu_mouse_check|"
    r"menu_screens|route_bot|picture_check|sound_check|trace_compare|bench|export_public)\b"
    r"|\.(iso|gcm|rvz|wia|gcz|ciso|wbfs|dol|elf|viv|dmp)$", re.I)
# Never in a file's text: local paths.
FORBIDDEN_TEXT = re.compile(rb"/mnt/[a-z]/|[A-Za-z]:\\+Users\\|/home/", re.I)
# The private folders .gitignore names on main.
PRIVATE_IGNORES = {"reports/", "research_notes/", "# Private planning documents"}


def git(*args, data=None, env=None):
    out = subprocess.run(["git", "-C", ROOT, *args], input=data, capture_output=True, env=env)
    if out.returncode != 0:
        sys.exit("git %s: %s" % (" ".join(args), out.stderr.decode(errors="replace").strip()))
    return out.stdout


def tree_entries(ref):
    """{path: (mode, type, sha)} of every file and submodule link in ref."""
    entries = {}
    for item in git("ls-tree", "-r", "-z", ref).split(b"\0"):
        if not item:
            continue
        meta, path = item.split(b"\t", 1)
        mode, kind, sha = meta.decode().split()
        entries[path.decode()] = (mode, kind, sha)
    return entries


def wanted(path):
    def under(rules):
        return any(path == r or (r.endswith("/") and path.startswith(r)) for r in rules)
    return under(INCLUDE) and not under(EXCLUDE)


def blob(text):
    return git("hash-object", "-w", "--stdin", data=text).decode().strip()


def public_cmakelists(text):
    old = b"option(PC_BUILD_TESTS \"Build the PC SDK's tests\" ON)"
    if old not in text:
        sys.exit("CMakeLists.txt: the PC_BUILD_TESTS option changed; update public_cmakelists() in this script")
    return text.replace(old, b"option(PC_BUILD_TESTS \"Build the PC SDK's tests (their sources aren't in this tree)\" OFF)")


def public_gitignore(text):
    lines = [l for l in text.decode().split("\n") if l.strip() not in PRIVATE_IGNORES]
    return "\n".join(lines).lstrip("\n").encode()


def version(ref):
    text = git("show", "%s:pc/main/version.h" % ref).decode()
    m = re.search(r'#define PC_VERSION_STRING "([^"]+)"', text)
    if not m:
        sys.exit("pc/main/version.h: no PC_VERSION_STRING")
    return m.group(1)


def build_export(ref):
    """{path: (mode, sha)} of the public tree."""
    source = tree_entries(ref)
    out = {p: (m, s) for p, (m, _, s) in source.items() if wanted(p)}
    for dest, src in REPLACE.items():
        if src not in source:
            sys.exit("%s isn't in %s" % (src, ref))
        out[dest] = ("100644", source[src][2])
    out["CMakeLists.txt"] = ("100644", blob(public_cmakelists(git("cat-file", "blob", source["CMakeLists.txt"][2]))))
    out[".gitignore"] = ("100644", blob(public_gitignore(git("cat-file", "blob", source[".gitignore"][2]))))
    return out


def check(files):
    problems = []
    for path in REQUIRED:
        if path not in files:
            problems.append("missing: " + path)
    for path, (mode, sha) in sorted(files.items()):
        if FORBIDDEN_PATH.search(path):
            problems.append("dev-only or game data: " + path)
        if mode == "160000":
            continue
        text = git("cat-file", "blob", sha)
        for m in FORBIDDEN_TEXT.finditer(text):
            line = text.count(b"\n", 0, m.start()) + 1
            problems.append("local path in %s:%d: %s" % (path, line, m.group().decode(errors="replace")))
        if path.endswith(".gitignore") and re.search(rb"^(reports|research_notes)/", text, re.M):
            problems.append(".gitignore names the private folders")
    if problems:
        sys.exit("export_public: refusing to export:\n  " + "\n  ".join(problems))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ref", default="HEAD", help="the commit to export (default HEAD)")
    parser.add_argument("--branch", default="public", help="the branch to commit to (default public)")
    parser.add_argument("--message", help='the commit message (default "Version X")')
    parser.add_argument("--fresh", action="store_true", help="an orphan commit, not one on top of BRANCH")
    parser.add_argument("--list", action="store_true", help="print the files and exit")
    args = parser.parse_args()

    ref = git("rev-parse", "--verify", args.ref + "^{commit}").decode().strip()
    files = build_export(ref)
    check(files)
    if args.list:
        print("\n".join(sorted(files)))
        return

    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, GIT_INDEX_FILE=os.path.join(tmp, "index"))
        info = "".join("%s %s\t%s\n" % (mode, sha, path) for path, (mode, sha) in sorted(files.items()))
        git("update-index", "--index-info", data=info.encode(), env=env)
        tree = git("write-tree", env=env).decode().strip()

    branch = "refs/heads/" + args.branch
    parent = subprocess.run(["git", "-C", ROOT, "rev-parse", "--verify", "-q", branch], capture_output=True,
                            text=True).stdout.strip()
    if parent and not args.fresh and git("rev-parse", parent + "^{tree}").decode().strip() == tree:
        print("%s already holds this tree (%s); nothing to commit" % (args.branch, parent[:10]))
        return
    message = args.message or "Version %s" % version(ref)
    command = ["commit-tree", tree, "-m", message]
    if parent and not args.fresh:
        command += ["-p", parent]
    commit = git(*command).decode().strip()
    git("update-ref", "-m", "export_public from " + ref[:10], branch, commit, parent or "0" * 40)
    print("%s: %s %s (%d files, from %s%s)" % (args.branch, commit[:10], message.split("\n")[0], len(files),
                                              ref[:10], ", orphan" if args.fresh or not parent else
                                              ", parent " + parent[:10]))


if __name__ == "__main__":
    main()
