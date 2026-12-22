"""Tests for the Python tools. Run: python3 -m unittest discover -s tests"""
import argparse
import json
import re
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import export_public  # noqa: E402
import game_flags  # noqa: E402
import game_src  # noqa: E402
import gen_sources  # noqa: E402
import golden  # noqa: E402
import layout_check  # noqa: E402
import level_smoke  # noqa: E402
import make_icon  # noqa: E402
import menu_mouse_check  # noqa: E402
import menu_screens  # noqa: E402
import monkey  # noqa: E402
import package  # noqa: E402
import parity_check  # noqa: E402
import pipeline_seed  # noqa: E402
import restart_soak  # noqa: E402
import proto_check  # noqa: E402
import route_bot  # noqa: E402
import sdk_surface  # noqa: E402
import trace_compare  # noqa: E402


class GenSources(unittest.TestCase):
    def generate(self, files, functions, data=()):
        """Runs gen_sources on a folder shaped like the decomp: sources and a port manifest."""
        manifest = {"schema_version": 1, "functions": functions, "data": list(data)}
        with tempfile.TemporaryDirectory() as d:
            for rel, text in {**files, "progress/GMFE69.port_manifest.json": json.dumps(manifest)}.items():
                path = Path(d, rel)
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text)
            return gen_sources.generate(Path(d))

    def test_lists_game_code_in_link_order(self):
        paths, errors = self.generate(
            {p: "" for p in ("src/game/a.cpp", "src/ea/b.c", "src/game/data.cpp", "src/game/asm.cpp",
                             "src/dolphin/os/OS.c", "src/msl/printf.c")},
            [[0x200, 4, "A", "verified", "src/game/a.cpp"],
             [0x100, 4, "B", "verified", "src/ea/b.c"],
             [0x10c, 4, "OSInit", "verified", "src/dolphin/os/OS.c"],
             [0x110, 4, "printf", "verified", "src/msl/printf.c"]],
            [[0x300, 4, "table", ".data", "src/game/data.cpp"],
             [0x304, 4, "@1", ".sdata2", "original"]])
        self.assertEqual(errors, [])
        self.assertEqual(paths, ["src/ea/b.c", "src/game/a.cpp", "src/game/data.cpp", "src/game/asm.cpp"])

    def test_functions_must_be_verified_and_have_a_source_file(self):
        _paths, errors = self.generate({"src/game/b.cpp": ""}, [
            [0x100, 4, "A", "verified", ""],
            [0x104, 4, "B", "consistent", "src/game/b.cpp"],
            [0x108, 4, "C", "verified", "src/game/c.cpp"]])
        self.assertEqual(errors, ["A @ 0x100: no source", "B in src/game/b.cpp: consistent, not verified",
                                  "src/game/c.cpp: listed in the manifest but not in the checkout"])

    def test_settings_the_port_cant_follow_fail(self):
        def unit(source, *flags):
            return json.dumps({"source": source, "compiler_flags": ["-O4,p", *flags]})
        _paths, errors = self.generate({
            "src/game/a.cpp": "", "src/game/b.cpp": "", "src/ea/c.c": "", "src/ea/d.c": "",
            "config/GMFE69/a.json": unit("src/game/a.cpp", "-char", "unsigned"),
            "config/GMFE69/b.json": unit("src/game/b.cpp"),
            "config/GMFE69/c.json": unit("src/ea/c.c"),
            "config/GMFE69/d.json": unit("src/ea/d.c", "-lang", "c++"),
        }, [])
        self.assertEqual(len(errors), 2)
        self.assertIn("src/game/a.cpp: built with -char unsigned", errors[0])
        self.assertIn("src/ea/c.c: built as C", errors[1])


class SdkSurfaceDefinitions(unittest.TestCase):
    def test_finds_definitions_stubs_and_aliases(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "lib").mkdir()
            (root / "lib/os.cpp").write_text(
                "void OSReal(u32 x,\n            void* p) {\n  work(x);\n}\n"
                "BOOL OSTodo(void) { UNIMPLEMENTED(); return 0; }\n"
                "void OSNothing() {}\n"
                "void OSDeclared(void);\n"
                "#if 0\nvoid OSDisabled(void) { work(1); }\n#endif\n"
                "void C_MTXIdentity(Mtx m) { m[0][0] = 1; }\n"
                "extern \"C\" BOOL OSDisableInterrupts(void) {\n  return save();\n}\n")
            (root / "lib/mtx.h").write_text("#define PSMTXIdentity C_MTXIdentity\n")
            defs = sdk_surface.definitions(root, ["lib"])
        self.assertEqual(defs["OSReal"][0], "ok")
        self.assertEqual(defs["OSTodo"][0], "stub")
        self.assertEqual(defs["OSNothing"][0], "empty")
        self.assertNotIn("OSDeclared", defs)
        self.assertNotIn("OSDisabled", defs)
        self.assertEqual(defs["PSMTXIdentity"][0], "ok")
        self.assertEqual(defs["OSDisableInterrupts"][0], "ok")

    def test_area(self):
        self.assertEqual(sdk_surface.area("src/dolphin/os/OS.c"), "sdk")
        self.assertEqual(sdk_surface.area("src/msl/printf.c"), "host")
        self.assertEqual(sdk_surface.area("src/game/a.cpp"), "game")


class ProtoCheck(unittest.TestCase):
    def test_only_harmful_declarations_are_reported(self):
        harm = proto_check.harm
        self.assertIn("returns i8", harm(("i8", []), "i32", [], True))
        self.assertIsNone(harm(("i8", []), "i32", [], False))          # nobody reads it
        self.assertIsNone(harm(("i32", []), "i8", [], True))           # a narrower read
        self.assertIsNone(harm(("i1", []), "i8", [], True))
        self.assertIn("returns nothing", harm(("void", []), "i32", [], True))
        self.assertIn("argument 2", harm(("void", ["i32", "ptr"]), "void", ["i32", "i32"], False))
        self.assertIn("takes 2", harm(("void", ["i32", "i32"]), "void", ["i32"], False))
        self.assertIsNone(harm(("void", ["ptr", "..."]), "void", ["ptr"], False))

    def test_calls_are_read_from_ir(self):
        ir = ("define dso_local signext i8 @f(i32 noundef %0) #0 {\n  ret i8 1\n}\n"
              "define dso_local i32 @g() #0 {\n  %1 = call i32 @f(i32 noundef 1)\n"
              "  %2 = call noundef i32 @f(i32 noundef 2)\n  ret i32 %2\n}\n")
        defines, calls = proto_check.parse(ir)
        self.assertEqual(defines["f"], ("i8", ["i32"]))
        self.assertEqual(calls, [("f", "i32", ["i32"], False), ("f", "i32", ["i32"], True)])


class GameSource(unittest.TestCase):
    def test_long_becomes_32_bits(self):
        cases = {
            "unsigned long a; long b;": "unsigned int a; int b;",
            "long int a; unsigned long *p;": "int a; unsigned int *p;",
            "long long a; unsigned long long b; long double c;": "long long a; unsigned long long b; long double c;",
            'f("a long way"); // so long\n/* long */ long x;': 'f("a long way"); // so long\n/* long */ int x;',
            "x = 0x10UL + 5L + 7LL;": "x = 0x10U + 5 + 7LL;",
            "int longest, belong;": "int longest, belong;",
            "void* operator new(unsigned long size, long tag);": "void* operator new(__SIZE_TYPE__ size, int tag);",
            "void* operator new[](unsigned int size);": "void* operator new[](__SIZE_TYPE__ size);",
        }
        for before, after in cases.items():
            self.assertEqual(game_src.rewrite(before), after)

    def test_patches_round_trip_and_unsaved_edits_are_kept(self):
        with tempfile.TemporaryDirectory() as d:
            decomp, gen, patches = Path(d, "decomp"), Path(d, "gen"), Path(d, "patches")
            src = decomp / "src/game/a.cpp"
            src.parent.mkdir(parents=True)
            src.write_text("long a;\nint b;\n")
            game_src.prepare(decomp, gen, patches)
            out = gen / "game/src/game/a.cpp"
            self.assertEqual(out.read_text(), "int a;\nint b;\n")
            out.write_text("int a;\nint c;\n")
            with self.assertRaises(SystemExit):
                game_src.prepare(decomp, gen, patches)
            game_src.save([], gen, patches)
            game_src.prepare(decomp, gen, patches)
            self.assertEqual(out.read_text(), "int a;\nint c;\n")
            src.write_text("long a;\nint changed;\n")
            with self.assertRaises(SystemExit):
                game_src.prepare(decomp, gen, patches)


class LayoutCheck(unittest.TestCase):
    def test_a_missed_pointer_field_is_reported(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "include/game").mkdir(parents=True)
            (root / "include/game/GamePtr32.h").write_text(
                "#ifndef GAME_PTR32\n#define GAME_PTR32(T) T*\n#endif\n")
            source = root / "src/game/f.cpp"
            source.parent.mkdir(parents=True)
            source.write_text(
                '#include "game/GamePtr32.h"\n'
                "struct Good { int n; GAME_PTR32(int) p; short s; };\n"
                "struct Missed { GAME_PTR32(int) p; const char* name; int n; };\n"
                "struct Native { const char* name; int n; };\n"
                "Good g; Missed m; Native n;\n")
            gc = layout_check.gamecube_layouts("src/game/f.cpp", root)
            pc, error = layout_check.dump(game_flags.compile_args(root, root), source)
        self.assertEqual(error, "")
        self.assertEqual([n for n in ("Good", "Missed", "Native") if layout_check.is_file_record(n, pc[n][1])],
                         ["Good", "Missed"])
        self.assertEqual(layout_check.differences("Good", pc["Good"], gc["Good"]), [])
        self.assertEqual([what for _n, what in layout_check.differences("Missed", pc["Missed"], gc["Missed"])],
                         ["24 bytes on PC, 12 on the GameCube", "name at 8 on PC, 4 on the GameCube"])

    def test_only_values_of_the_ports_types_count(self):
        field = layout_check.FILE_FIELD.match
        self.assertTrue(field("class pc::BE<short> width"))
        self.assertTrue(field("pc::BEPtr32<CPTNode>[2] m_children"))
        self.assertTrue(field("class pc::Ptr32<const char *> m_name"))
        self.assertFalse(field("pc::BE<int> * envelope"))
        self.assertFalse(field("pc::GxTexture * m_gx"))

class Monkey(unittest.TestCase):
    """tools/monkey.py's memory finding: a leak goes on, caches filling level off."""

    @staticmethod
    def rows(frames, private):
        return [(f, f * 10.0, private(f), 0.0, 400, 4, private(f) / 4) for f in range(1, frames + 1)]

    @staticmethod
    def args():
        return argparse.Namespace(leak_mb=20.0, leak_handles=200, underruns=3, hitch_ms=1e9)

    def finding(self, r):
        return [x for x in monkey.findings(r, {"frames": 20000}, self.args()) if x.startswith("memory")]

    def test_steady_growth_leaves_out_loading_steps(self):
        # A level loaded at 15000 (+40 MB), otherwise flat: no growth.
        flat = self.rows(20000, lambda f: 700.0 + (40.0 if f >= 15000 else 0.0))
        self.assertEqual(monkey.steady_growth(flat, 10000), 0.0)
        # 3 MB every 1000 frames: over --leak-mb (20) less the two biggest steps.
        leak = self.rows(20000, lambda f: 700.0 + 3.0 * (f // 1000))
        self.assertGreater(monkey.steady_growth(leak, 10000), 20.0)
        self.assertGreater(monkey.steady_growth(leak, 10000, 6), 5.0)  # the heaps' column
        self.assertIsNone(monkey.steady_growth(leak, 15000))  # under 10,000 frames

    def test_growth_that_levels_off_in_the_longer_run_is_not_a_finding(self):
        r = {"private_growth_mb_per_10k": 26.7, "heap_growth_mb_per_10k": 22.0}
        self.assertEqual(len(self.finding(r)), 1)  # not confirmed (--confirm-frames 0): reported as before
        filling = self.rows(60000, lambda f: 700.0 + 3.0 * min(f, 25000) // 1000)
        r["longer"] = {"frames": 60000, "growth_mb_per_10k": monkey.steady_growth(filling, 40000)}
        self.assertEqual(self.finding(r), [])
        leak = self.rows(60000, lambda f: 700.0 + 3.0 * (f // 1000))
        r["longer"] = {"frames": 60000, "growth_mb_per_10k": monkey.steady_growth(leak, 40000)}
        self.assertEqual(len(self.finding(r)), 1)
        self.assertIn("still", self.finding(r)[0])

    def test_frame_logs_without_the_heap_column(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d, "frames.csv")
            path.write_text("frame,wall_ms,private_mb,working_set_mb,handles,gdi_objects\n1,1.0,700.0,600.0,400,4\n")
            self.assertEqual(monkey.read_frames(str(path)), [(1, 1.0, 700.0, 600.0, 400, 4, None)])
            path.write_text("frame,wall_ms,private_mb,working_set_mb,handles,gdi_objects,heap_mb\n"
                            "1,1.0,700.0,600.0,400,4,170.5\n")
            self.assertEqual(monkey.read_frames(str(path))[0][6], 170.5)


class RestartSoak(unittest.TestCase):
    def test_pool_steps_are_left_out_of_private_bytes_but_not_a_leak(self):
        # A pool that grows twice (512 KB, 128 KB) and stays: within the limit once the two steps are left out.
        pool = [(i, 700 << 20 | (512 << 10 if i >= 44 else 0) + (128 << 10 if i >= 130 else 0), 480, 0, 0, 0, 0)
                for i in range(1, 202)]
        self.assertEqual(restart_soak.growth(pool, 20, 1), 640 << 10)
        self.assertEqual(restart_soak.growth(pool, 20, 1, 2), 0)
        # 8 KB at every restart: 1.4 MB over 180 restarts, still over 1 MB without its two biggest steps.
        leak = [(i, (700 << 20) + i * (8 << 10), 480, 0, 0, 0, 0) for i in range(1, 202)]
        self.assertGreater(restart_soak.growth(leak, 20, 1, 2), 1 << 20)


class LevelSmoke(unittest.TestCase):
    def test_levels_by_number_or_name(self):
        self.assertEqual(level_smoke.level_id("1"), "6_1")
        self.assertEqual(level_smoke.level_id("19"), "5_4")
        self.assertEqual(level_smoke.level_id("2_3"), "2_3")
        with self.assertRaises(Exception):
            level_smoke.level_id("2_4")
        self.assertEqual(len(level_smoke.CAMPAIGN), 19)

    def test_crosshair_state_from_the_log(self):
        line = "crosshair: the game's own on (difficulty 1, locked), the setting While aiming (original)"
        self.assertEqual(level_smoke.crosshair_state(["x", line]), {"on": True, "difficulty": 1, "locked": True})
        off = "crosshair: the game's own off (while aiming) (difficulty 2, not locked), the setting Always"
        self.assertEqual(level_smoke.crosshair_state([off]), {"on": False, "difficulty": 2, "locked": False})
        self.assertIsNone(level_smoke.crosshair_state(["nothing"]))

    def test_press_script_is_in_frame_order(self):
        frames = [int(p.split(":")[0].split("-")[0]) for p in level_smoke.press_script(2000).split(",")]
        self.assertEqual(frames, sorted(frames))
        self.assertLess(frames[-1], 2000)

    def test_png_and_picture_stats(self):
        with tempfile.TemporaryDirectory() as d:
            ppm = Path(d, "f.ppm")
            ppm.write_bytes(b"P6\n4 2\n255\n" + bytes([255, 0, 255]) * 4 + bytes(3 * 4))
            stats = level_smoke.write_png(str(ppm), str(Path(d, "f.png")))
            self.assertTrue(Path(d, "f.png").read_bytes().startswith(b"\x89PNG"))
            self.assertGreater(stats["magenta"], 0)
            self.assertGreater(stats["black"], 0)


    TRACE = """PT 0 B
PT 0 E gamestate from=0xffffffff to=0x0
PT 0 E level mission=6 stage=1
PT 0 E complete from=-1 to=0
PT 1973 E level mission=1 stage=1
PT 2010 E gamestate from=0x0 to=0x4
PT 2311 E health from=100 to=0
PT 2344 E death from=0 to=1
PT 2524 E gamestate from=0x4 to=0x1
PT 2525 E gamestate from=0x1 to=0x4
PT 2525 E respawn from=1 to=0
PT 2525 E health from=0 to=100
PT 2610 E gamestate from=0x4 to=0x1
PT 2610 E complete from=0 to=1
PT 0 B
PT 0 E level mission=6 stage=1
PT 1969 E level mission=1 stage=1
PT 1971 E gamestate from=0x0 to=0x2
PT 2466 E level mission=1 stage=2
PT 2601 E gamestate from=0x2 to=0x4
"""

    def test_transitions_read_from_the_trace(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d, "trace.txt")
            path.write_text(self.TRACE)
            programs = level_smoke.read_trace(str(path))
        self.assertEqual(len(programs), 2)
        self.assertTrue(level_smoke.check_transition("end", "1_1", programs)[0])
        self.assertTrue(level_smoke.check_transition("death", "1_1", programs)[0])
        self.assertTrue(level_smoke.check_transition("retry", "1_1", programs)[0])
        self.assertFalse(level_smoke.check_transition("end", "1_1", programs[:1])[0])
        self.assertFalse(level_smoke.check_transition("death", "1_2", programs)[0])
        self.assertEqual(level_smoke.next_level("5_4"), "6_1")
        self.assertEqual(level_smoke.next_level("6_2"), "1_1")

    def test_transition_script_is_in_frame_order(self):
        for t in ("end", "retry", "death"):
            frames = [int(p.split(":")[0].split("-")[0])
                      for p in level_smoke.transition_script(t, 5000, 600).split(",")]
            self.assertEqual(frames, sorted(frames))
            self.assertLess(frames[-1], 5000)


class Golden(unittest.TestCase):
    def fingerprints(self, frames, change_at=None, what=1):
        """Made-up fp.txt contents; from change_at on, game memory (what=1) or the globals (what=2) differ."""
        out = {}
        for f in range(1, frames + 1):
            changed = change_at is not None and f >= change_at
            memory = f * 7919 + (1 if changed and what == 1 else 0)
            globals_ = f * 104729 + (1 if changed and what == 2 else 0)
            out[f] = (golden.combine(memory, globals_), memory, globals_,
                      ["%04x" % ((memory + g) & 0xFFFF if g == 3 else g) for g in range(16)])
        return out

    def test_script_is_fixed_in_frame_order_and_fits_a_command_line(self):
        for level in level_smoke.CAMPAIGN:
            script = golden.golden_script(level)
            self.assertEqual(script, golden.golden_script(level))
            frames = [int(p.split(":")[0].split("-")[0]) for p in script.split(",")]
            self.assertEqual(frames, sorted(frames))
            self.assertLess(frames[-1], golden.level_frames(level))
            self.assertLess(len(script), 16000)
        self.assertNotEqual(golden.golden_script("1_1"), golden.golden_script("1_2"))

    def test_coverage_from_a_trace(self):
        def f(x):
            return "~%08x" % struct.unpack("<I", struct.pack("<f", x))[0]
        lines = ["PT 0 B", "PT 10 E gamestate from=0x0 to=0x4"]
        for i, (x, clip, reserve, grenades, hp) in enumerate(
                [(0.0, 8, 20, 5, 100), (3.0, 6, 20, 5, 100), (6.0, 8, 18, 4, 90), (9.0, 8, 18, 4, 0)]):
            u = 15 + 5 * i
            lines.append("PT %d P x=%s y=%s z=%s yaw=%s pitch=%s vx=%s vy=%s vz=%s hp=100 flags=0x0 weapon=6 clip=%d "
                         "reserve=%d" % (u, f(x), f(0.0), f(0.0), f(0.0), f(0.0), f(0.0), f(0.0), f(0.0), clip, reserve))
            lines.append("PT %d W slot=6 clip=%d reserve=%d" % (u, clip, reserve))
            lines.append("PT %d W slot=33 clip=1 reserve=%d" % (u, grenades - 1))
            lines.append("PT %d A i=0 kind=4 id=7 team=2 x=%s y=%s z=%s hp=%s flags=0x0 status=0x0 target=-1"
                         % (u, f(x + 10.0), f(0.0), f(0.0), f(float(hp))))
        lines.append("PT 31 E health from=100 to=60")
        with tempfile.TemporaryDirectory() as d:
            path = Path(d, "trace.txt")
            path.write_text("\n".join(lines) + "\n")
            c = golden.coverage(str(path))
        self.assertEqual(c["shots"], 2)
        self.assertEqual(c["reloads"], 1)
        self.assertEqual(c["grenades"], 1)
        self.assertEqual(c["distance_m"], 9.0)
        self.assertEqual(c["ai_engaged"], 1)
        self.assertEqual(c["ai_killed"], 1)
        self.assertEqual(c["damage_taken"], 40)
        self.assertIsNotNone(c["first_shot_frame"])

    def test_same_run_matches_and_a_change_is_found(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d, "1_1.txt")
            path.write_text(golden.golden_text("1_1", 1200, self.fingerprints(1200)))
            g = golden.read_golden(str(path))
            self.assertEqual(int(g["frames"]), 1200)
            self.assertIsNone(golden.compare(g, self.fingerprints(1200)))
            d1 = golden.compare(g, self.fingerprints(1200, change_at=700, what=1))
            self.assertEqual((d1["first"], d1["checkpoint"]), (700, 1000))
            self.assertIn("game memory (12-16 MB)", d1["differs"])
            d2 = golden.compare(g, self.fingerprints(1200, change_at=1100, what=2))
            self.assertEqual((d2["first"], d2["checkpoint"]), (1100, 1200))
            self.assertEqual(d2["differs"], ["the game's globals"])
            self.assertEqual(golden.compare(g, self.fingerprints(800))["missing"], 801)

    def test_pointers_decode_by_name(self):
        image = golden.Image.__new__(golden.Image)
        image.by_hash = {golden.fnv1a("g_scene") & 0xFFFFFF: "g_scene"}
        image.globals, image.offsets = [(0x40, "g_camera")], [0x40]
        self.assertEqual(image.decode(0xA5A5000000001234), "mem+0x1234")
        self.assertEqual(image.decode((golden.fnv1a("g_scene") & 0xFFFFFF) << 24 | 0xE0 | 0x5A5A << 48),
                         "&g_scene+0xe0")
        self.assertEqual(image.decode(0x5A5C << 48 | 0x48), "&g_camera+0x8")
        self.assertEqual(image.decode(0xC3C3 << 48 | 2), "host#2")
        image.constants = {golden.fnv1a(b""): '""'}
        self.assertEqual(image.decode(0x5A5B << 48 | golden.fnv1a(b"")), '""')

    def test_globals_differences_are_what_the_fingerprint_hashes(self):
        """Byte for byte, place by place, each difference named by its global, a pointer at a 4-byte boundary too."""
        image = golden.Image.__new__(golden.Image)
        image.by_hash = {golden.fnv1a("g_scene") & 0xFFFFFF: "g_scene"}
        image.data, image.bss = (0, 24), (0, 0)
        image.globals, image.offsets = [(0, "g_a"), (4, "g_b"), (16, "g_c")], [0, 4, 16]
        a = bytearray(24)
        struct.pack_into("<Q", a, 4, 0x5A5A << 48 | (golden.fnv1a("g_scene") & 0xFFFFFF) << 24 | 0x10)
        b = bytearray(a)
        struct.pack_into("<Q", b, 4, 0x5A5A << 48 | (golden.fnv1a("g_scene") & 0xFFFFFF) << 24 | 0x18)
        b[20] = 1
        out = golden.diff_globals(bytes(a), bytes(b), image, image)
        self.assertEqual(out[0], "the game's globals: 2 symbols differ")
        self.assertIn("  g_b +0x0: &g_scene+0x10 -> &g_scene+0x18 (1 bytes)", out)
        self.assertIn("  g_c +0x0: 00000000 00000000 -> 00000000 00000001 (1 bytes)", out)
        self.assertEqual(golden.diff_globals(bytes(a), bytes(a), image, image), ["the game's globals: 0 symbols differ"])


class Release(unittest.TestCase):
    def test_icon_is_the_scripts(self):
        self.assertEqual((ROOT / "pc/main/moh_frontline.ico").read_bytes(), make_icon.build(),
                         "pc/main/moh_frontline.ico isn't tools/make_icon.py's: run it, or drop this test for your own icon")

    def test_notices_name_every_license_text(self):
        notices = (ROOT / "THIRD_PARTY_NOTICES.md").read_text()
        cmake = (ROOT / "pc/main/CMakeLists.txt").read_text()
        for kept in (ROOT / "pc/licenses").iterdir():
            self.assertIn("`%s`" % kept.name, notices)
            self.assertIn(kept.stem, cmake)


    def test_package_finds_what_the_exe_loads(self):
        exe = ROOT / "build/windows/moh-frontline/moh_frontline.exe"
        if not exe.exists():
            self.skipTest("not built")
        loads = package.imports(str(exe))
        self.assertIn("kernel32.dll", loads)
        self.assertNotIn("sdl3.dll", loads)  # loaded after the Visual C++ runtime check
        self.assertIn("sdl3.dll", package.PE(str(exe)).delay_imports())
        package.check_imports(str(exe.parent))  # exits if a DLL is missing
        delayed, built, need = package.check_runtime_first(str(exe.parent))  # exits if the runtime loads first
        self.assertIn("webgpu_dawn.dll", delayed)
        self.assertLessEqual(built, need)

    def test_package_reads_vc_runtime_cpp(self):
        dlls, need = package.vc_runtime_check()
        self.assertIn("vcruntime140.dll", dlls)
        self.assertGreaterEqual(need, (14, 40))  # std::mutex's constexpr constructor (Visual C++ 17.10)

    def test_package_version_is_version_h(self):
        self.assertRegex(package.version(), r"^\d+\.\d+\.\d+")


class Docs(unittest.TestCase):
    """The player and release docs: links to files and headings that exist, and PLAYING.txt fit for Notepad."""

    DOCS = ("README.md", "RELEASE_CHECKLIST.md", "THIRD_PARTY_NOTICES.md", "docs/BUILDING.md", "docs/SETTINGS.md",
            "docs/TECHNICAL.md", "docs/TESTING.md")
    REPO = "https://github.com/kyleckroeger/moh-frontline-pc/blob/main/"

    @staticmethod
    def anchors(path):
        """GitHub's anchors for a Markdown file's headings: lower case, punctuation dropped, spaces to dashes, and
        -1, -2... after repeats."""
        seen, out = {}, set()
        fenced = False
        for line in path.read_text(encoding="utf-8").splitlines():
            if line.startswith("```"):
                fenced = not fenced
            m = None if fenced else re.match(r"^#{1,6} +(.*?) *#*$", line)
            if m:
                slug = re.sub(r"[^\w\- ]", "", m.group(1).lower()).replace(" ", "-")
                n = seen.get(slug, 0)
                seen[slug] = n + 1
                out.add(slug if n == 0 else "%s-%d" % (slug, n))
        return out

    def links(self, text):
        text = re.sub(r"```.*?```", "", text, flags=re.S)
        return re.findall(r"\]\(([^)\s]+)\)", text)

    def test_relative_links_and_anchors_resolve(self):
        for doc in self.DOCS:
            for link in self.links((ROOT / doc).read_text(encoding="utf-8")):
                if re.match(r"^[a-z]+:", link):
                    continue
                target, _, anchor = link.partition("#")
                path = (ROOT / doc).parent / target if target else ROOT / doc
                self.assertTrue(path.exists(), "%s links to %s, which isn't there" % (doc, link))
                if anchor:
                    self.assertIn(anchor, self.anchors(path), "%s links to %s: no such heading" % (doc, link))

    def test_links_to_this_repository_name_files_in_it(self):
        texts = {p: (ROOT / p).read_text(encoding="utf-8") for p in
                 self.DOCS + ("pc/release/PLAYING.txt", ".github/ISSUE_TEMPLATE/problem.yml")}
        for name, text in texts.items():
            for target in re.findall(re.escape(self.REPO) + r"([\w./-]+)", text):
                self.assertTrue((ROOT / target.rstrip(".")).exists(), "%s links to %s, which isn't there" % (name, target))

    def test_playing_txt_reads_in_notepad(self):
        text = (ROOT / "pc/release/PLAYING.txt").read_text(encoding="utf-8")
        self.assertIn("@VERSION@", text.splitlines()[0])  # tools/package.py fills it in
        for n, line in enumerate(text.splitlines(), 1):
            self.assertLessEqual(len(line), 116, "PLAYING.txt line %d is longer than 116 characters" % n)
            self.assertNotIn("`", line, "PLAYING.txt line %d: Markdown in a text file" % n)


class ExportPublic(unittest.TestCase):
    """tools/export_public.py: the public tree builds from HEAD's files and leaks nothing dev-only or personal."""

    def test_head_exports_cleanly(self):
        files = export_public.build_export("HEAD")
        export_public.check(files)  # exits if anything leaks
        self.assertIn("tools/package.py", files)
        self.assertIn("extern/decomp", files)
        for path in files:
            self.assertFalse(path.startswith(("tests/", "pc/main/tests/", "pc/public/")), path)
        self.assertNotIn("RELEASE_CHECKLIST.md", files)
        self.assertNotIn("tools/golden.py", files)

    def test_forbidden_paths_and_text(self):
        for path in ("tests/golden/1_1.txt", "tools/golden.py", "tools/parity_check.py", "RELEASE_CHECKLIST.md",
                     "reports/x.md", "docs/TESTING.md", "game.iso", "tools/export_public.py"):
            self.assertTrue(export_public.FORBIDDEN_PATH.search(path), path)
        for path in ("tools/package.py", "pc/main/main.cpp", "docs/BUILDING.md", "README.md"):
            self.assertFalse(export_public.FORBIDDEN_PATH.search(path), path)
        for text in (b"/mnt/c/x", b"C:\\Users\\someone", b"c:\\users\\x", b"/home/someone"):
            self.assertTrue(export_public.FORBIDDEN_TEXT.search(text), text)
        self.assertFalse(export_public.FORBIDDEN_TEXT.search(b"C:\\path\\to\\disc image.iso"))

    def test_public_gitignore_drops_private_folders(self):
        text = export_public.public_gitignore(b"# Private planning documents\nreports/\nresearch_notes/\n\n*.iso\n")
        self.assertEqual(text, b"*.iso\n")


class PipelineSeed(unittest.TestCase):
    @staticmethod
    def cache(path, rows):
        import sqlite3
        db = sqlite3.connect(path)
        db.executescript("CREATE TABLE aurora_schema(value INTEGER); CREATE TABLE pipeline_cache (type INTEGER, "
                         "hash INTEGER, config_version INTEGER, config_size INTEGER, config BLOB, "
                         "first_frame_used INTEGER)")
        db.execute("INSERT INTO aurora_schema VALUES (?)", (pipeline_seed.SCHEMA,))
        db.executemany("INSERT INTO pipeline_cache VALUES (?, ?, ?, 1, x'00', 0)", rows)
        db.commit()
        db.close()

    def test_counts_pipelines_the_seed_lacks(self):
        with tempfile.TemporaryDirectory() as d:
            seed = Path(d, "seed.db")
            self.cache(seed, [(1, 10, 13), (1, 11, 13)])
            run = Path(d, "runs", "3_3", "user")
            run.mkdir(parents=True)
            self.cache(run / "pipeline_cache.db", [(1, 10, 13), (1, 12, 13), (0, 10, 5), (1, 11, 14)])
            # 12 and type 0's 10 are new; 11 is there in an older configuration version
            self.assertEqual(pipeline_seed.missing_from_seed([str(Path(d, "runs"))], str(seed)), 3)
            self.assertEqual(pipeline_seed.missing_from_seed([str(seed)], str(seed)), 0)


class TraceCompare(unittest.TestCase):
    TRACE = """PT 0 B
PT 0 E level mission=6 stage=1
PT 30 S pad=0x0000 gs=0x0
PT 40 E level mission=1 stage=2
PT 60 P x=~3f800000 y=~40000000 hp=100
PT 61 E health from=100 to=99
"""

    def run_compare(self, a, b, **tol):
        with tempfile.TemporaryDirectory() as tmp:
            pa, pb = Path(tmp) / "a.txt", Path(tmp) / "b.txt"
            pa.write_text(a)
            pb.write_text(b)
            import contextlib, io
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                status = trace_compare.compare(str(pa), str(pb), tol, 0.0, 2, False)
            return status, out.getvalue()

    def test_equal_traces(self):
        self.assertEqual(self.run_compare(self.TRACE, self.TRACE)[0], 0)

    def test_dolphin_log_prefixes_are_skipped(self):
        log = "".join("12:00:01:000 Core/EXI_DeviceIPL.cpp:306 N[OSREPORT]: " + l + "\n" for l in self.TRACE.splitlines())
        self.assertEqual(self.run_compare(self.TRACE, log)[0], 0)

    def test_float_within_tolerance_and_beyond(self):
        moved = self.TRACE.replace("x=~3f800000", "x=~3f800001")
        status, out = self.run_compare(self.TRACE, moved)
        self.assertEqual(status, 1)
        self.assertIn("P.x", out)
        self.assertEqual(self.run_compare(self.TRACE, moved, x=1e-6)[0], 0)

    def test_a_marker_late_shifts_the_segment(self):
        late = self.TRACE.replace("PT 40 E", "PT 45 E").replace("PT 60 P", "PT 65 P").replace("PT 61 E", "PT 66 E")
        status, out = self.run_compare(self.TRACE, late)
        self.assertEqual(status, 0)
        self.assertIn("shift +5", out)

    def test_a_shift_off_the_state_period_compares_events_in_order(self):
        # The menus appear 6 updates later (movies pace by CPU time), the level starts at the same update.
        a = "PT 0 B\nPT 1827 E gamestate from=0x0 to=0x2\nPT 1830 S gs=0x2\nPT 2681 E shell from=1 to=0\n" \
            "PT 2681 E level mission=1 stage=2\nPT 2700 S gs=0x0\n"
        b = "PT 0 B\nPT 1833 E gamestate from=0x0 to=0x2\nPT 1860 S gs=0x2\nPT 2681 E shell from=1 to=0\n" \
            "PT 2681 E level mission=1 stage=2\nPT 2700 S gs=0x0\n"
        status, out = self.run_compare(a, b)
        self.assertEqual(status, 0, out)
        self.assertIn("events only", out)

    def test_a_trace_that_stops_early_is_no_difference(self):
        self.assertEqual(self.run_compare(self.TRACE, self.TRACE.rsplit("PT 61", 1)[0])[0], 0)

    def test_integers_are_exact(self):
        status, out = self.run_compare(self.TRACE, self.TRACE.replace("to=99", "to=98"))
        self.assertEqual(status, 1)
        self.assertIn("update 61", out)


class ParityCheck(unittest.TestCase):
    TRACE = ["PT 0 B", "PT 0 E level mission=6 stage=1", "PT 1 D n=0 vi=4", "PT 30 S pad=0x0000 gs=0x0",
             "PT 40 E level mission=1 stage=2", "PT 41 D n=1 vi=0", "PT 60 S pad=0x0000 gs=0x4",
             "PT 60 P x=~3f800000 hp=100", "PT 90 S pad=0x0000 gs=0x4"]

    def test_every_route_has_a_script_in_the_decomp(self):
        for name, (script, level) in parity_check.ROUTES.items():
            path = ROOT / "extern/decomp" / script
            if not path.exists():
                self.skipTest("no decomp checked out")
            self.assertGreater(parity_check.script_end(str(path)), 1900, name)
        self.assertEqual(len(parity_check.ROUTES), 29)

    def test_script_end_counts_the_release_after_a_press(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "r.txt"
            path.write_text("trace 30\nat 100\npress A\nwait 10\nstick 0 72 20 # walk\n")
            self.assertEqual(parity_check.script_end(str(path)), 100 + 12 + 10 + 20)

    def test_dolphin_prefixes_go_and_trim_keeps_whole_updates(self):
        log = ["12:00:01:000 Core/EXI_DeviceIPL.cpp:306 N[OSREPORT]: " + l for l in self.TRACE] + ["other line"]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "a.log"
            path.write_text("\n".join(log) + "\n")
            lines = parity_check.pt_lines(str(path))
        self.assertEqual(lines, self.TRACE)
        self.assertEqual(parity_check.trim(lines, 60)[-1], "PT 60 P x=~3f800000 hp=100")

    def test_digest_keeps_the_schedule_and_segment_hashes(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "route_1_2.txt"
            parity_check.write_digest(str(path), "route_1_2", self.TRACE, 90)
            d = parity_check.read_digest(str(path))
        self.assertEqual(d["schedule"].split("\n")[:3], ["PT 0 B", "PT 1 D n=0 vi=4", "PT 41 D n=1 vi=0"])
        self.assertEqual([s[:3] for s in d["segs"]], [(m, u, c) for m, u, c, _ in parity_check.segment_hashes(self.TRACE)])
        moved = [l.replace("x=~3f800000", "x=~3f800001") for l in self.TRACE]
        self.assertNotEqual(parity_check.segment_hashes(moved)[-1], parity_check.segment_hashes(self.TRACE)[-1])
        # A read's retraces differ by design: they don't count.
        late = [l.replace("vi=0", "vi=2") for l in self.TRACE]
        self.assertEqual(parity_check.segment_hashes(late), parity_check.segment_hashes(self.TRACE))

    def test_expected_allows_listed_shifts_and_later_differences(self):
        expected = dict(shifts={3: 5}, first=(6, 3330))
        shift = dict(segment=3, marker="E gamestate to=0x2", shift=5)
        first = dict(segment=6, update_a=3360, detail="x")
        self.assertEqual(parity_check.unexpected(dict(shifts=[shift], first_divergence=first), expected), [])
        sooner = dict(segment=6, update_a=3300, detail="x")
        self.assertEqual(len(parity_check.unexpected(dict(shifts=[shift], first_divergence=sooner), expected)), 1)
        other = dict(shift, shift=6)
        self.assertEqual(len(parity_check.unexpected(dict(shifts=[other], first_divergence=None), expected)), 1)
        # A digest names only the segment, at its start.
        digest = dict(shifts=[shift], first_divergence=dict(segment=6, update_a=2768), digest=True)
        self.assertEqual(parity_check.unexpected(digest, expected), [])
        digest["first_divergence"]["segment"] = 5
        self.assertEqual(len(parity_check.unexpected(digest, expected)), 1)

    def test_schedule_keeps_the_frames_that_slipped(self):
        # The port holds those frames as long (--dvd-schedule), so game time matches after a load.
        lines = ["PT 0 B", "SLIP 2 207", "PT 1 D n=0 vi=4", "PT 1 S pad=0x0000", "SLIP 65 16"]
        self.assertEqual(parity_check.dvd_schedule(lines), "PT 0 B\nSLIP 2 207\nPT 1 D n=0 vi=4\nSLIP 65 16\n")


class RouteBot(unittest.TestCase):
    def test_a_schedule_from_another_route_is_refused(self):
        # A bot run loads on a Dolphin log's disc reads only while that log's route has the same pad (6_2_carry: a
        # pause the reference route hadn't moved its streams' reads).
        decomp = ROOT / "extern/decomp"
        if not (decomp / "research/tools/input_script.py").exists():
            self.skipTest("no decomp")
        with tempfile.TemporaryDirectory() as tmp:
            route = Path(tmp) / "route.txt"
            route.write_text("at 40\nhold A 10\n")
            same = Path(tmp) / "same.log"
            same.write_text("x PT 0 S pad=0x0000 stick=0,0 cstick=0,0 trig=0,0\n"
                            "x PT 45 S pad=0x0100 stick=0,0 cstick=0,0 trig=0,0\n"
                            "x PT 60 S pad=0x0000 stick=0,0 cstick=0,0 trig=0,0\n")
            other = Path(tmp) / "other.log"
            other.write_text("PT 0 S pad=0x0000 stick=0,0 cstick=0,0 trig=0,0\n"
                             "PT 45 S pad=0x1000 stick=0,0 cstick=0,0 trig=0,0\n")
            self.assertIsNone(route_bot.schedule_parts(str(decomp), str(route), str(same), 100))
            self.assertEqual(route_bot.schedule_parts(str(decomp), str(route), str(other), 100), 45)
            self.assertIsNone(route_bot.schedule_parts(str(decomp), str(route), str(other), 45))


class ParityTraceCopy(unittest.TestCase):
    def test_the_copy_matches_the_decomp_once_it_has_the_file(self):
        # pc/parity/parity_trace.cpp is the decomp's research/probes/parity_trace.cpp, kept here until the pin
        # moves past the commit that adds it; then the two must be the same.
        ours = ROOT / "pc/parity/parity_trace.cpp"
        theirs = ROOT / "extern/decomp/research/probes/parity_trace.cpp"
        if not theirs.exists():
            self.skipTest("the pinned decomp has no parity_trace.cpp yet")
        self.assertEqual(ours.read_text(), theirs.read_text())



class MenuScreens(unittest.TestCase):
    def test_generated_table_is_current(self):
        inc = ROOT / "pc" / "main" / "menu_screens.inc"
        self.assertEqual(inc.read_text(), menu_screens.generate(), "run tools/menu_screens.py")

    def test_descriptions_are_whole(self):
        files = [s.file.lower() for s in menu_screens.SCREENS]
        self.assertEqual(len(files), len(set(files)))
        for s in menu_screens.SCREENS:
            for g in s.groups:
                self.assertTrue(g.items, (s.file, g.name))
                values = [it.value for it in g.items if it.area.kind != "extra"]
                self.assertEqual(len(values), len(set(values)), (s.file, g.name))
                # A list moved by the control pad names both events; the typewriter's keys move by name_entry.cpp.
                self.assertEqual(bool(g.prev), bool(g.next), (s.file, g.name))
                if not g.prev:
                    self.assertTrue(all(it.area.kind == "key" for it in g.items), (s.file, g.name))


class MenuMouseCheck(unittest.TestCase):
    def test_presses_and_checkpoints(self):
        steps = [("at", 100), ("press", "a"), ("check", "X.SCR"), ("click",), ("check", "Y.SCR", 40)]
        presses, checks, clicks, end = menu_mouse_check.build_presses(steps)
        self.assertEqual(checks, [(200, "X.SCR", menu_mouse_check.STEP), (900, "Y.SCR", 40)])
        self.assertEqual(clicks, [500])
        self.assertIn("500:a", presses)
        presses, _, _, _ = menu_mouse_check.build_presses(steps, {"click500": [(500, 10, 20, "0.1")]})
        self.assertNotIn("500:a", presses)
        self.assertIn("500:pointer=10/20", presses)
        self.assertIn("502:key=Mouse1", presses)
        self.assertEqual(end, 1300)

    def test_log_and_empty_space(self):
        log = menu_mouse_check.Log("menu check: 5 screen A.SCR described\n"
                                   "menu check: 5 items 0.0 10 10 50 30 30 20; 0.1 10 40 50 60 30 50;\n"
                                   "menu check: 7 selected 0.1 \"b\"\nmenu check: 9 missed 0.0\n")
        self.assertEqual(log.at(log.screens, 6), "A.SCR described")
        self.assertEqual(log.at(log.selected, 6, "none"), "none")
        self.assertEqual(log.at(log.selected, 8), "0.1")
        self.assertEqual(log.missed, [(9, "0.0")])
        items = log.at(log.items, 5)
        x, y = menu_mouse_check.empty_point(items)
        self.assertFalse(any(r[0] - 4 <= x <= r[2] + 4 and r[1] - 4 <= y <= r[3] + 4 for _, r in items))


if __name__ == "__main__":
    unittest.main()
