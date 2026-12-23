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
    textrow(c, x)  control c's texts, reaching right to x (the game's 640 by 448): a row whose boxes are in the
              backdrop;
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
Group = namedtuple("Group", "name select prev next items show focus enter cursor")
Item = namedtuple("Item", "value area name")
Step = namedtuple("Step", "event control offset value")
Cond = namedtuple("Cond", "kind control offset value")
Area = namedtuple("Area", "kind control")


def G(name, select, prev, next, items, show=(), focus=(), enter=(), cursor=None):
    return Group(name, select, prev, next, list(items), list(show), list(focus), list(enter), cursor)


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


def line(c, words):
    return Area("line", (c, words))


def rows(first, last):
    return Area("rows", (first, last))


def textrow(c, right):
    return Area("textrow", (c, right))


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
    # and 3 at 0x17b49, 0x17c04) while it is closed (+0x7c set); closed, it is one item. A opens it (+0x7c clear):
    # then the mission's page control (3, 32, 61, 90, 119, 148, 187 for missions 0 to 6) chooses its level (+0xa0,
    # events 2 and 3 at 0x14aa7, 0x14b55, shared by all seven); 0x147cc turns each value's level on: 1 to 4, the
    # page's controls at +0x264, +0x6cc, +0xb34 and +0xf9c from it. The note: control 217's menu (+0x74, events 2
    # and 3 at 0x1913c, 0x191ce) while +0x7c is set; NEW GAME clears +0x7c and asks YES or NO with control 221
    # (+0x70, events 4 and 5 at 0x18b5f, 0x18be0).
    Screen("MissionLog.SCR", "the Mission Log", [
        G("page", (0, 0x74), LEFT, RIGHT, show=[Is(217, 0x7c, 1), Is(2, 0x7c, 1)], items=[
            Item(0, texts(2), "the mission's page"),
        ]),
    ] + [
        G("levels of mission %d" % m, (page, 0xa0), UP, DOWN, show=[Is(217, 0x7c, 1), Is(2, 0x7c, 0), Is(2, 0x78, m)],
          focus=[Is(0, 0x74, 0)], enter=[Step(LEFT, 0, 0x74, 0)],
          items=[Item(v + 1, texts(c), "level %d" % (v + 1)) for v, c in enumerate(levels)])
        for m, (page, levels) in enumerate([
            (3, [4, 10, 16, 22]), (32, [33, 39, 45, 51]), (61, [62, 68, 74, 80]), (90, [91, 97, 103, 109]),
            (119, [120, 126, 132, 138]), (148, [149, 155, 161, 167]), (187, [188, 194, 200, 206])])
    ] + [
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
    # Control 0's +0x70 (events 2 and 3 at 0x347d, 0x3500), 1 to 3 round; each level's title and description are
    # drawn below one control.
    Screen("opt_Difficulty.SCR", "the difficulty", [
        G("level", (0, 0x70), UP, DOWN, items=[
            Item(1, texts(7), "EASY"),
            Item(2, texts(4), "NORMAL"),
            Item(3, texts(1), "HARD"),
        ]),
    ]),
    # Control 0's +0x78 (events 4 and 5 at 0x3e17, 0x3e9a), 0 to 2 round: the knobs; A turns the one selected.
    Screen("opt_Audio_Main.SCR", "the audio options", [
        G("knob", (0, 0x78), LEFT, RIGHT, items=[
            Item(0, draws(2), "Sound effects"),
            Item(1, draws(5), "Music"),
            Item(2, draws(8), "Stereo"),
        ]),
    ]),
    # The Bonus screen (Options, Bonus): a row for each cheat a password unlocked, with ON and OFF. Control 0's
    # +0xd8 is the row (events 2 and 3 at 0x52e7, 0x5395 step to the unlocked row before or after, round; A at
    # 0x5531 turns its cheat on or off). Row r's name is control r + 1, drawn once the cheat is unlocked; its ON and
    # OFF boxes are in the backdrop, so the row reaches right past them (to x 520). The rows are secrets 1 to 8, then
    # 10 (Snipe-o-Rama): the screen leaves out secret 9 (slow motion on jump).
    Screen("opt_SecretCodes.SCR", "the Bonus screen's cheats", [
        G("cheats", (0, 0xd8), UP, DOWN, items=[Item(r, textrow(r + 1, 520), name) for r, name in enumerate([
            "MOHton Torpedo", "Silver Bullet", "Bullet Shield", "Perfectionist", "Invisible Enemy", "Achilles Head",
            "Rubber Grenades", "Men With Hats", "Snipe-o-Rama"])]),
    ]),
    # A desk of two: control 0's +0x78 (events 2 and 3 at 0x38e4, 0x3967), 0 Player Stats (control 4), 1 Medals
    # (control 2).
    Screen("PersonalRecords_Main.SCR", "the Personal Records desk", [
        G("records", (0, 0x78), UP, DOWN, items=[
            Item(0, desk(4), "Player Stats"),
            Item(1, desk(2), "Medals"),
        ]),
    ]),
    # The name screens' typewriter: the key selected is control 0's +0x84 (Save_Main, CHOOSE CODENAME) or +0x7c
    # (the password); events 2 to 5 move it as name_entry.cpp's nameKeyMove knows.
    Screen("Save_Main.SCR", "the codename typewriter", [
        G("keys", (0, 0x84), 0, 0, items=[Item(k, key(k), "key %d" % k) for k in range(28)]),
    ]),
    Screen("opt_Password_Main.SCR", "the password typewriter", [
        G("keys", (0, 0x7c), 0, 0, items=[Item(k, key(k), "key %d" % k) for k in range(28)]),
    ]),
    # The pause screen: control 1's row (+0x74, events 4 and 5 at 0x1ec3, 0x1f95: 0 CONTINUE, 1 QUIT) with the
    # port's SETTINGS between; QUIT's A asks "Abort Mission?" with control 5 (+0x70, events 4 and 5 at 0x2b28,
    # 0x2b83: 0 YES, 1 NO).
    Screen("PauseScr.SCR", "the pause screen", [
        G("row", (1, 0x74), LEFT, RIGHT, show=[Enabled(1)], items=[
            Item(0, texts(2), "CONTINUE"),
            Item(-1, extra("SETTINGS"), "SETTINGS"),
            Item(1, texts(3), "QUIT"),
        ]),
        G("abort?", (5, 0x70), LEFT, RIGHT, show=[Enabled(5)], items=[
            Item(0, texts(7), "YES"),
            Item(1, texts(6), "NO"),
        ]),
    ]),
    # After a level: control 0's +0x7c (events 2 and 3 at 0x3ab6, 0x3bee), 0 to 3, while +0x8c is clear. Return to
    # War Room without saving sets +0x8c and asks with +0x94 (the same events; 0 highlights Yes, 1 No).
    Screen("SaveContinueReplay.SCR", "the after-mission menu", [
        G("menu", (0, 0x7c), UP, DOWN, show=[Is(0, 0x8c, 0)], items=[
            Item(0, texts(18), "Save"),
            Item(1, texts(17), "Continue"),
            Item(2, texts(16), "Replay Level"),
            Item(3, texts(15), "Return to War Room"),
        ]),
        G("without saving?", (0, 0x94), UP, DOWN, show=[Is(0, 0x8c, 1)], items=[
            Item(0, texts(2), "Yes"),
            Item(1, texts(1), "No"),
        ]),
    ]),
    # Saving: each message box is a control drawing its lines and choices. The card (control 2, +0x8c, events 2 and
    # 3 at 0x12fab, 0x13126); the files (control 5: +0x4d8 the file, from 0 NEW SAVE; +0x4f4 its row on the screen
    # of seven, the list scrolling while the row is the fourth, until its end; events 2 and 3 at 0x1aab8, 0x1ac34,
    # each move reading the file for about 12 updates, the list hidden and taking no presses; file k drawn by control
    # 6 + k mod 9, so a row is the r-th text of controls 6 to 14 from the top);
    # overwrite (control 18, +0x90, events 2 and 3 at 0x1d869, 0x1d910); exit without saving (control 19, +0x84,
    # events 2 and 3 at 0x1e541, 0x1e5e8).
    Screen("Save_MEM_Main.SCR", "saving: the card, the files, overwrite and exit", [
        G("card", (2, 0x8c), UP, DOWN, show=[Enabled(2)], items=[Item(0, line(2, "Slot A"), "Slot A")]),
        G("files", (5, 0x4d8), UP, DOWN, show=[Enabled(5)], cursor=(5, 0x4f4),
          items=[Item(r, rows(6, 14), "row %d" % r) for r in range(7)]),
        G("overwrite?", (18, 0x90), UP, DOWN, show=[Enabled(18)], items=[
            Item(0, line(18, "YES"), "YES"),
            Item(1, line(18, "NO"), "NO"),
        ]),
        G("exit without saving?", (19, 0x84), UP, DOWN, show=[Enabled(19)], items=[
            Item(0, line(19, "YES"), "YES"),
            Item(1, line(19, "NO"), "NO"),
        ]),
    ]),
    # Loading: the card (control 1, +0x8c, events 2 and 3 at 0xffb2, 0x1012d) and the files (control 4: +0x4d0 the
    # file, +0x4ec its row; events 2 and 3 at 0x16c7b, 0x16df7; as the saving screen's, file k drawn by control
    # 5 + k mod 9).
    Screen("Load_MEM_Main.SCR", "loading: the card and the files", [
        G("card", (1, 0x8c), UP, DOWN, show=[Enabled(1)], items=[Item(0, line(1, "Slot A"), "Slot A")]),
        G("files", (4, 0x4d0), UP, DOWN, show=[Enabled(4)], cursor=(4, 0x4ec),
          items=[Item(r, rows(5, 13), "row %d" % r) for r in range(7)]),
    ]),
]

KINDS = {"draws": 0, "texts": 1, "desk": 2, "extra": 3, "key": 4, "line": 5, "rows": 6, "textrow": 7}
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
                last = 0
                if isinstance(ctl, tuple) and isinstance(ctl[1], int):
                    number, last, text = ctl[0], ctl[1], "nullptr"
                elif isinstance(ctl, tuple):
                    number, text = ctl[0], cstr(ctl[1])
                elif isinstance(ctl, str):
                    number, text = 0, cstr(ctl)
                else:
                    number, text = ctl, "nullptr"
                out.append("    {%d, %d, %d, %d, %s, %s}," % (it.value, KINDS[it.area.kind], number, last, text,
                                                           cstr(it.name)))
            out.append("};")
        out.append("constexpr MenuGroupDesc s%d_groups[] = {" % si)
        for gi, g in enumerate(s.groups):
            p = "s%d_g%d" % (si, gi)
            arr = lambda what, xs: ("%s_%s, %d" % (p, what, len(xs))) if xs else "nullptr, 0"
            cursor = g.cursor or (0xffff, 0)
            out.append("    {%s, %d, %#x, %d, %d, %s, %s, %s, %s_items, %d, %#x, %#x}," % (
                cstr(g.name), g.select[0], g.select[1], g.prev, g.next, arr("show", g.show), arr("focus", g.focus),
                arr("enter", g.enter), p, len(g.items), cursor[0], cursor[1]))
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
            controls += [it.area.control for it in g.items if isinstance(it.area.control, int) and it.area.kind != "key"]
            controls += [c for it in g.items if isinstance(it.area.control, tuple)
                         for c in it.area.control[:1 if it.area.kind == "textrow" else None] if isinstance(c, int)]
            for c in controls:
                if c >= count:
                    print("%s %s: control %d, but the screen has %d" % (s.file, g.name, c, count))
                    bad += 1
            ctl, off = g.select
            for event in (g.prev, g.next) if g.prev else ():
                handlers = [e[0] for e in evs if e[1] == "ctl" and e[2] == ctl and e[5] == event]
                stores = False
                # The handlers, and the functions they call (two calls deep), up to their returns.
                todo = [(pc0, next((x for x in starts if x > pc0), len(d)), 0) for pc0 in handlers]
                done = set()
                while todo:
                    pc0, end, depth = todo.pop()
                    if pc0 in done:
                        continue
                    done.add(pc0)
                    for pc, op, a in uis_disasm.dis(d, pc0, end):
                        stores |= op == "storeoff" and a.startswith("%#x," % off)
                        if op == "call" and depth < 2:
                            todo.append((int(a, 16), len(d), depth + 1))
                        if op == "ret" and depth > 0:
                            break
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
