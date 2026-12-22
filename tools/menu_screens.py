#!/usr/bin/env python3
"""The game's menu screens as the mouse sees them (pc/main/menu_mouse.cpp).

Each UI Studio screen (a .scr file in shell.viv, or a level's pause screen) that takes the mouse is described here:
its selectable items, where the screen's script keeps the selection, the pad events that move it and, for screens
with two panels, which panel has the pad and how the pad moves there. Everything comes from the screens' scripts
(research/tools/uis_disasm.py in the decomp; docs/ShellScripts.md there) and was checked against the running game
with PC_MENU_VARS=1, which logs the script variables a press changes.

  menu_screens.py             write pc/main/menu_screens.inc from the descriptions below
  menu_screens.py --check     fail if pc/main/menu_screens.inc isn't what they give
  menu_screens.py --scripts DIR   also check them against the screen files in DIR (shell.viv's files, by lower-case
                              name, and the pause screen as lvl_pausescr.scr): the controls exist, and the
                              selection's control has handlers for its events that store to its variable

A description:

  Screen(file, groups): `file` is the screen file's name as the game loads it.
  Group(name, select, prev, next, items, show, focus, enter): a list on the screen.
    select   (control, offset): the selection, a big-endian word in that control's variables.
    prev, next: the pad events (2 up, 3 down, 4 left, 5 right) that make it smaller and larger.
    items    the list's items: Item(value, area, name), the selection's value when the item is selected.
    show     conditions under which the items can be pointed at (all must hold).
    focus    conditions under which the pad moves this list (the default: always while shown).
    enter    the steps that give the list the pad when it hasn't: Step(event, control, offset, value), the event
             sent until the word holds the value.
  Areas, where the pointer selects an item (from what the control draws in the frame):
    draws(c)  everything control c and the controls below it draw;
    texts(c)  the texts they draw;
    desk(c)   a desk object: control c's highlight picture (*_HL), where it would be drawn, in its shape;
    extra(n)  the port's own item n (the pause screen's SETTINGS).
  Conditions: Is(control, offset, value), IsNot(control, offset, value), Enabled(control) (it takes events).
"""
import argparse
import os
import struct
import sys
from collections import namedtuple

UP, DOWN, LEFT, RIGHT = 2, 3, 4, 5

Screen = namedtuple("Screen", "file about groups")
Group = namedtuple("Group", "name select prev next items show focus enter")
Item = namedtuple("Item", "value area name")
Step = namedtuple("Step", "event control offset value")
Cond = namedtuple("Cond", "kind control offset value")
Area = namedtuple("Area", "kind control")


def G(name, select, prev, next, items, show=(), focus=(), enter=()):
    return Group(name, select, prev, next, list(items), list(show), list(focus), list(enter))


def Is(control, offset, value):
    return Cond("is", control, offset, value)


def IsNot(control, offset, value):
    return Cond("isnot", control, offset, value)


def Enabled(control):
    return Cond("enabled", control, 0, 0)


def draws(c):
    return Area("draws", c)


def texts(c):
    return Area("texts", c)


def desk(c):
    return Area("desk", c)


def extra(n):
    return Area("extra", n)


def key(i):
    return Area("key", i)


SCREENS = [
    # The title and the main menu's desk are one screen; the desk is control 0 enabled. Control 0's events 4 and 5
    # (0x5635, 0x56de) step +0x74 round 0..5, past 3 (Next Mission) while there's no game (+0x828 clear); 0x5450
    # turns each value's object on: 0 control 1 ... 5 control 10.
    Screen("Master_Main.SCR", "the main menu's desk", [
        G("desk", (0, 0x74), LEFT, RIGHT, show=[Enabled(0)], items=[
            Item(0, desk(1), "Options"),
            Item(1, desk(26), "Multiplayer"),
            Item(2, desk(4), "Mission Log (Begin)"),
            Item(3, desk(13), "Next Mission"),
            Item(4, desk(7), "Personal Records"),
            Item(5, desk(10), "Gallery"),
        ]),
    ]),
    # Control 0's events 4 and 5 (0x3ae5, 0x3b68) step +0x74 round 0..5 (0x3908); 0x3947 turns each value's object
    # on: 0 control 1 ... 5 control 11.
    Screen("Options_Main.SCR", "the Options desk", [
        G("desk", (0, 0x74), LEFT, RIGHT, show=[Enabled(0)], items=[
            Item(0, desk(1), "Password"),
            Item(1, desk(3), "Bonus"),
            Item(2, desk(5), "Controller"),
            Item(3, desk(7), "Audio"),
            Item(4, desk(9), "Difficulty"),
            Item(5, desk(11), "Subtitles"),
        ]),
    ]),
    # Two panels: control 0's +0x74 is the one with the pad (events 4 and 5 at 0x1a022, 0x1a0ad: 0 the mission's
    # page on the left, 1 the note on the right). The page: control 2 flips through the missions (+0x78, events 2
    # and 3 at 0x17b49, 0x17c04, while +0x7c is set); it is one item, the page. The note: control 217's menu
    # (+0x74, events 2 and 3 at 0x1913c, 0x191ce) while +0x7c is set; NEW GAME clears +0x7c and asks YES or NO
    # with control 221 (+0x70, events 4 and 5 at 0x18b5f, 0x18be0).
    Screen("MissionLog.SCR", "the Mission Log", [
        G("page", (0, 0x74), LEFT, RIGHT, show=[Is(217, 0x7c, 1)], items=[
            Item(0, texts(2), "the mission's page"),
        ]),
        G("note", (217, 0x74), UP, DOWN, show=[Is(217, 0x7c, 1)], focus=[Is(0, 0x74, 1)],
          enter=[Step(RIGHT, 0, 0x74, 1)], items=[
            Item(0, texts(218), "SAVE GAME"),
            Item(1, texts(219), "LOAD GAME"),
            Item(2, texts(220), "NEW GAME"),
        ]),
        G("new game?", (221, 0x70), LEFT, RIGHT, show=[Is(217, 0x7c, 0)], items=[
            Item(0, texts(226), "YES"),
            Item(1, texts(227), "NO"),
        ]),
    ]),
]

KINDS = {"draws": 0, "texts": 1, "desk": 2, "extra": 3, "key": 4}
CONDS = {"is": 0, "isnot": 1, "enabled": 2}


def cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def generate():
    out = ["// Generated by tools/menu_screens.py from its descriptions: don't edit, run it again.",
           "// The menu screens the mouse knows (menu_screens.hpp).", ""]
    for si, s in enumerate(SCREENS):
        for gi, g in enumerate(s.groups):
            p = "s%d_g%d" % (si, gi)
            for what, conds in (("show", g.show), ("focus", g.focus)):
                if conds:
                    out.append("constexpr MenuCond %s_%s[] = {%s};" % (p, what, ", ".join(
                        "{%d, %d, %#x, %d}" % (CONDS[c.kind], c.control, c.offset, c.value) for c in conds)))
            if g.enter:
                out.append("constexpr MenuStep %s_enter[] = {%s};" % (p, ", ".join(
                    "{%d, %d, %#x, %d}" % (e.event, e.control, e.offset, e.value) for e in g.enter)))
            out.append("constexpr MenuItemDesc %s_items[] = {" % p)
            for it in g.items:
                ctl = it.area.control
                number, text = (0, cstr(ctl)) if isinstance(ctl, str) else (ctl, "nullptr")
                out.append("    {%d, %d, %d, %s, %s}," % (it.value, KINDS[it.area.kind], number, text, cstr(it.name)))
            out.append("};")
        out.append("constexpr MenuGroupDesc s%d_groups[] = {" % si)
        for gi, g in enumerate(s.groups):
            p = "s%d_g%d" % (si, gi)
            arr = lambda what, xs: ("%s_%s, %d" % (p, what, len(xs))) if xs else "nullptr, 0"
            out.append("    {%s, %d, %#x, %d, %d, %s, %s, %s, %s_items, %d}," % (
                cstr(g.name), g.select[0], g.select[1], g.prev, g.next, arr("show", g.show), arr("focus", g.focus),
                arr("enter", g.enter), p, len(g.items)))
        out.append("};")
    out.append("constexpr MenuScreenDesc kMenuScreens[] = {")
    for si, s in enumerate(SCREENS):
        out.append("    {%s, %s, s%d_groups, %d}," % (cstr(s.file), cstr(s.about), si, len(s.groups)))
    out.append("};")
    return "\n".join(out) + "\n"


def u32(d, o):
    return struct.unpack_from(">I", d, o)[0]


def check_scripts(folder):
    sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "extern", "decomp", "research", "tools"))
    import uis_disasm
    bad = 0
    for s in SCREENS:
        name = s.file.lower() if s.file != "PauseScr.SCR" else "lvl_pausescr.scr"
        path = os.path.join(folder, name)
        if not os.path.exists(path):
            print("%s: no %s" % (s.file, path))
            bad += 1
            continue
        d = open(path, "rb").read()
        count = u32(d, 0)
        evs = uis_disasm.events(d)
        starts = sorted(set(e[0] for e in evs))
        for g in s.groups:
            controls = [g.select[0]] + [c.control for c in g.show + g.focus] + [e.control for e in g.enter]
            controls += [it.area.control for it in g.items if isinstance(it.area.control, int)]
            for c in controls:
                if c >= count:
                    print("%s %s: control %d, but the screen has %d" % (s.file, g.name, c, count))
                    bad += 1
            ctl, off = g.select
            for event in (g.prev, g.next):
                handlers = [e[0] for e in evs if e[1] == "ctl" and e[2] == ctl and e[5] == event]
                stores = False
                for pc0 in handlers:
                    end = next((x for x in starts if x > pc0), len(d))
                    for pc, op, a in uis_disasm.dis(d, pc0, end):
                        stores |= op == "storeoff" and a.startswith("%#x," % off)
                if not stores:
                    print("%s %s: control %d's event %d doesn't store +%#x" % (s.file, g.name, ctl, event, off))
                    bad += 1
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--scripts")
    args = ap.parse_args()
    target = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "pc", "main", "menu_screens.inc")
    text = generate()
    bad = 0
    if args.scripts:
        bad += check_scripts(args.scripts)
    if args.check:
        if not os.path.exists(target) or open(target).read() != text:
            print("pc/main/menu_screens.inc is out of date: run tools/menu_screens.py")
            bad += 1
    else:
        with open(target, "w", newline="\n") as f:
            f.write(text)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
