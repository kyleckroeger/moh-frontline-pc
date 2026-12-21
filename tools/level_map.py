#!/usr/bin/env python3
"""A level's objects and behaviour scripts joined by their messages: for planning the route bot's routes.

    python3 tools/level_map.py --level 6_2 --disc DISC.iso --log RUNS/NAME/route.txt.log [--decomp DECOMP]
        [--cache DIR] (objectives | sends MSG... | handles MSG... | class NAME... | objects [PATTERN] | chain MSG)

The level's scripts come from the disc's DATA/M/M_S/level.viv (extracted with the decomp's gcdisc.py into --cache)
and are decoded with the decomp's bs_disasm.py and the original ELF. The objects come from the bot's log: at the
level's start the bot lists the trigger object table (`object I type=... id=... at X,Y,Z ... class=SCRIPT obj=...
enter=MSG,...`).

- objectives: the objective script's message handlers (which message completes which objective), and for each
  message what sends it: objects entered or used (their enter/activate lists) and scripts (SendMessage).
- sends MSG: what sends a message; handles MSG: the classes with a handler for it, and the objects of those classes.
- class NAME: a class's handlers and what each sends and calls (SetObjective, EndLevel, DisplayPrompt...).
- objects [PATTERN]: the objects whose class or object name contains PATTERN.
- chain MSG: back from a message to the objects a player enters, uses or damages, a few steps deep.

Output is derived from game data: don't commit it.
"""
import argparse
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NOTABLE = ("SetObjective", "AddObjective", "EndLevel", "DisplayPrompt", "DestroyObject", "SendEvent", "CreateChild",
           "AddPlayerAmmo", "PlayerForceToWeapon", "StartMotionPlayback", "AttachPlayerToMountedMachineGun",
           "GetPropById", "SetObjInfo", "TogglePlayerVsTriggerChecks", "ChangePlayersTeam", "IsPlayerDisguised",
           "FadeOut", "ModifyTotalKillableEnemyCount", "BuddyDied")


def load_scripts(decomp, viv):
    sys.path.insert(0, os.path.join(decomp, "research", "tools"))
    import bs_disasm as B
    elf = B.Elf(os.path.join(decomp, "orig", "GMFE69", "Moh2RelGC.elf"))
    files = B.read_viv(viv)
    opcodes = B.opcode_table(elf)
    builtins = B.builtin_table(elf, files["bsbifunc.dat"])
    classes = {}
    for name in sorted(n[:-4] for n in files if n.endswith(".cbs")):
        try:
            levels, _ = B.parse_sin(files[name + ".sin"])
            functions = B.parse_cbs(files[name + ".cbs"])
            chain = B.class_chain(name, files)
        except Exception as e:  # noqa: BLE001
            print("# %s: %s" % (name, e), file=sys.stderr)
            continue
        own = len(chain) - 1
        handlers = []  # (machine, state, what, message or event, kind, value, code)
        for machine, level in enumerate(levels):
            for number, state in enumerate(level["states"]):
                if not state:
                    continue
                handlers.append((machine, number, "enter", None, None, None, state["code"]))
                for code, event, flags in state["events"]:
                    handlers.append((machine, number, "event", event, flags, None, code))
                for code, kind, message in state["messages"]:
                    handlers.append((machine, number, "message", message & 0xFFFF, kind >> 16, kind & 0xFFFF, code))
        # The code of this class's own machines, as blocks from one handler label to the next.
        blocks = {}  # (machine, position) -> list of (position, text)
        for machine, words in enumerate(functions):
            starts = sorted({h[6] & 0xFFFFFF for h in handlers if h[0] == machine and h[6] != 0xFFFFFFFF and
                             (h[6] >> 24) == own})
            try:
                code = list(B.decode(words, opcodes, builtins))
            except Exception as e:  # noqa: BLE001
                print("# %s: %s" % (name, e), file=sys.stderr)
                continue
            current = None
            for position, _, text in code:
                if position in starts:
                    current = (machine, position)
                    blocks[current] = []
                if current:
                    blocks[current].append((position, text))
        classes[name] = dict(chain=chain, own=own, handlers=handlers, blocks=blocks)
    return classes


def block_of(classes, name, machine, code):
    """The code a handler runs: the block in the class of the chain the code's depth names."""
    if code == 0xFFFFFFFF:
        return []
    chain = classes[name]["chain"]
    depth = code >> 24
    if depth >= len(chain) or chain[depth] not in classes:
        return []
    return classes[chain[depth]]["blocks"].get((machine, code & 0xFFFFFF), [])


def summarize(block):
    """What a block sends and calls: SendMessage's message, NEXTSTATE's state, notable calls with constant arguments."""
    out = []
    pushes = []
    for _, text in block:
        m = re.match(r"PUSH (-?\d+)", text)
        if m:
            pushes.append(int(m.group(1)))
            continue
        m = re.match(r"CALL (\w+)", text)
        if m:
            fn = m.group(1)
            if fn == "SendMessage" and len(pushes) >= 2:
                out.append("send %d" % pushes[-2])
            elif fn == "SendMessage":
                out.append("send ?")
            elif fn in NOTABLE:
                out.append("%s(%s)" % (fn, ",".join(str(p) for p in pushes[-3:])))
            pushes = []
            continue
        if text == "NEXTSTATE" and pushes:
            out.append("->state %d" % pushes[-1])
        pushes = [] if not text.startswith("PUSH") else pushes
    return out


def load_objects(log):
    objects = []
    for line in open(log, errors="replace"):
        words = line.split()
        if len(words) < 3 or words[1] != "object":
            continue
        o = dict(index=int(words[2]))
        for w in words[3:]:
            if "=" in w:
                k, v = w.split("=", 1)
                o[k] = v
        m = re.search(r" at (-?[\d.]+),(-?[\d.]+),(-?[\d.]+)", line)
        o["pos"] = tuple(float(v) for v in m.groups()) if m else None
        for k in ("enter", "leave", "activate", "deactivate"):
            o[k] = [int(v) for v in o[k].split(",")] if k in o else []
        objects.append(o)
    return objects


def obj_text(o):
    extra = " ".join("%s=%s" % (k, ",".join(map(str, o[k]))) for k in ("enter", "activate", "leave") if o[k])
    return "object %d type=%s id=%s at %s class=%s obj=%s %s" % (
        o["index"], o.get("type"), o.get("id"), "%.1f,%.1f,%.1f" % o["pos"] if o["pos"] else "?", o.get("class"),
        o.get("obj"), extra)


def senders(classes, objects, msg):
    out = []
    for o in objects:
        for k in ("enter", "activate", "leave", "deactivate"):
            if msg in o[k]:
                out.append("%s: %s" % (k, obj_text(o)))
    for name, c in classes.items():
        for (machine, position), block in c["blocks"].items():
            if "send %d" % msg in summarize(block):
                labels = [h for h in c["handlers"] if h[0] == machine and h[6] == ((c["own"] << 24) | position)]
                out.append("script %s at %d (%s)" % (name, position, "; ".join(handler_text(h) for h in labels)))
    return out


def handler_text(h):
    machine, state, what, number, kind, value, _ = h
    if what == "enter":
        return "m%d state %d enter" % (machine, state)
    if what == "event":
        return "m%d state %d event %d" % (machine, state, number)
    return "m%d state %d message %d (kind %d value %d)" % (machine, state, number, kind, value)


def handlers_of(classes, msg):
    out = []
    for name, c in classes.items():
        for h in c["handlers"]:
            if h[2] == "message" and h[3] == msg:
                out.append((name, h))
    return out


def class_users(objects, name):
    return [o for o in objects if o.get("class", "").lower() == name or o.get("obj", "").lower() == name]


def show_class(classes, name):
    c = classes[name]
    print("class %s (chain %s)" % (name, " > ".join(c["chain"])))
    for h in c["handlers"]:
        block = block_of(classes, name, h[0], h[6])
        print("  %s: %s" % (handler_text(h), " ".join(summarize(block))))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--level", required=True)
    ap.add_argument("--disc", required=True)
    ap.add_argument("--log", help="a bot log with the level's object lines")
    ap.add_argument("--decomp", default=os.path.join(ROOT, "extern", "decomp"))
    ap.add_argument("--cache", default=os.path.join(ROOT, "build", "level_map"))
    ap.add_argument("what", nargs="+")
    args = ap.parse_args()
    mission = args.level.split("_")[0]
    viv = os.path.join(args.cache, "DATA", mission, args.level, "level.viv")
    if not os.path.exists(viv):
        subprocess.run([sys.executable, os.path.join(args.decomp, "research", "tools", "gcdisc.py"), args.disc,
                        args.cache, "/DATA/%s/%s/level.viv" % (mission, args.level)], check=True)
    classes = load_scripts(args.decomp, viv)
    objects = load_objects(args.log) if args.log else []
    what, rest = args.what[0], args.what[1:]
    if what == "objectives":
        for name in classes:
            if not name.startswith("mobjective"):
                continue
            show_class(classes, name)
        for name in classes:
            if name.startswith("mobjective") and class_users(objects, name):
                for o in class_users(objects, name):
                    print("  used by " + obj_text(o))
    elif what == "sends":
        for m in rest:
            print("message %s sent by:" % m)
            for s in senders(classes, objects, int(m)):
                print("  " + s)
    elif what == "handles":
        for m in rest:
            print("message %s handled by:" % m)
            for name, h in handlers_of(classes, int(m)):
                block = block_of(classes, name, h[0], h[6])
                print("  %s %s: %s" % (name, handler_text(h), " ".join(summarize(block))))
                for o in class_users(objects, name)[:6]:
                    print("      " + obj_text(o))
    elif what == "class":
        for n in rest:
            show_class(classes, n.lower())
            for o in class_users(objects, n.lower()):
                print("  used by " + obj_text(o))
    elif what == "objects":
        pat = rest[0].lower() if rest else ""
        for o in objects:
            if pat in o.get("class", "").lower() or pat in o.get("obj", "").lower():
                print(obj_text(o))
    elif what == "chain":
        seen = set()
        todo = [(int(m), 0) for m in rest]
        while todo:
            m, depth = todo.pop(0)
            if m in seen or depth > 4:
                continue
            seen.add(m)
            print("%smessage %d:" % ("  " * depth, m))
            for s in senders(classes, objects, m):
                print("%s  %s" % ("  " * depth, s))
                ms = re.match(r"script (\S+) at \d+ \((.*)\)", s)
                if ms:
                    for part in ms.group(2).split("; "):
                        mm = re.search(r"message (\d+)", part)
                        if mm:
                            todo.append((int(mm.group(1)), depth + 1))
                    for o in class_users(objects, ms.group(1))[:4]:
                        print("%s      %s" % ("  " * depth, obj_text(o)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
