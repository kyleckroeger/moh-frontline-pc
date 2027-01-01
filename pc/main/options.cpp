#include "options.hpp"

#include "console.hpp"
#include "git_version.h"
#include "parity.hpp"
#include "start_level.hpp"
#include "version.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

/* Leaves without running the game's static destructors, which expect a game that started. */
[[noreturn]] static void quit(int status) {
  std::fflush(nullptr);
  std::_Exit(status);
}

namespace pc {
namespace {

constexpr char kUsage[] =
    R"(usage: moh_frontline [options] [DISC_IMAGE]

DISC_IMAGE is your own copy of Medal of Honor: Frontline (USA, GMFE69, revision 0): .iso, .rvz
and the other formats Dolphin writes. The environment variable MOH_FRONTLINE_DISC can name it too.
Without either, the game uses the one it was given before (disc in settings.ini in the user
folder), or asks for one. The first time it plays a disc image it checks the game's files are a
good dump, which takes a few seconds.

Keys and mouse buttons are set in bindings.ini in the user folder, written with the defaults on the
first run; the settings (F1, Controls) change them too.

  --version          print the version and the commit it was built from, and exit
  --user DIR         keep saves, settings and bindings.ini in DIR
  --fullscreen       start in full screen (the default for a player's run, not a test's; Alt+Enter
                     switches and the game remembers the choice)
  --verify-disc      check the disc image's game files against a good dump's, say what's wrong if
                     anything, and exit
  --resolution R     how sharp the picture is drawn: original (the game's 640x448), 720, 1080, 1440, 2160
                     or another height in pixels, or window (default: as high as the window or screen).
                     The picture keeps the game's shape, with black bars on wider screens. Also set by
                     resolution = R in settings.ini in the user folder
  --aspect A         the picture's shape: original (the game's, with black bars on wider or narrower
                     screens) or fill (the window's, the default: the 3D view sees more to the sides at
                     the same height, or more above and below on narrower screens, and menus, movies and
                     the HUD keep the game's shape). Only the picture changes, never the game. Also set
                     by aspect = A in settings.ini
  --wide-pass auto|on|off with --aspect fill: draw what the game's own culling leaves out at the sides
                     of a wider screen, from a throw-away pass the game never sees. on is the default;
                     off and auto (on with 6 or more logical cores, off with fewer) are for tests and
                     benchmarks
  --hud H            with --aspect fill, where the HUD goes on a wider screen: edges (the compass at the
                     left edge, the ammo at the right; the default) or center (where they are in the
                     game's shape). Also set by hud = H in settings.ini
  --backend B        the graphics API: d3d12, vulkan, or auto (the default: D3D12, else Vulkan). If it
                     can't start, the game tries the others. Also set by backend = B in settings.ini
  --msaa N           anti-aliasing: 1 (off, as the GameCube draws) or 4 samples a pixel (the default).
                     Also set by msaa = N in settings.ini
  --aniso N          anisotropic filtering, sharper textures at a slant: 1 (as the game asks), 2, 4, 8 or
                     16 (the default). Also set by aniso = N in settings.ini
  --warp             for tests: draw with WARP, Windows' software renderer, instead of the graphics card
  --skip-uncompiled-draws  for tests: leave out a draw until its pipeline has compiled, rather than
                     wait for it (objects can be missing for a few frames the first time they're drawn)
  --gpu-validation   for tests: check every graphics call (and with the D3D12 SDK layers or Vulkan's
                     validation layer installed, the driver calls) and log each error once
  --no-vsync         don't wait for the display: show frames as soon as they're drawn, letting them tear
  --fps N            present at most N frames a second (default: the display's refresh rate). Above 60,
                     frames between game updates turn the view with fresh stick input. max: no limit
                     but the display's refresh rate, or none with --no-vsync. display: the display's
                     refresh rate, whatever settings.ini says
  --latency          print how old the turning input is when frames are presented, and how far game frames
                     turn from the frame shown before them, every 5 seconds
  --smooth-motion    (the default) in frames between game updates, show soldiers, vehicles and props moving smoothly from
                     where the update before the last put them to where the last one did: they show up to
                     one update (16.7 ms) late. The game itself isn't blended, and turning stays immediate.
                     On foot the camera moves evenly towards where the next update will put it (known
                     exactly when the frame is drawn), kept short of walls; while something carries it (the
                     landing craft, a vehicle) it moves between updates as the objects do, so that what
                     carries it stays still in the view. Overrides settings.ini's smooth_motion
  --no-smooth-motion  don't (overrides settings.ini's smooth_motion)
  --extrapolate-motion  show the camera ahead of the last update, as if it kept moving the same way; no
                     delay, but it overshoots when the camera stops or turns
  --blend-camera     with --smooth-motion, for comparison: move the camera between updates too, as
                     objects (one update late), always, not only while riding
  --hold-camera      with --smooth-motion, for comparison: hold the camera's position even while riding
  --hold-camera-on-foot  with --smooth-motion, for comparison: hold the camera's position on foot (not
                     predicted), blending it only while riding
  --camera-log FILE  with --smooth-motion: write each game frame's camera position, predicted move and wall
                     tests to FILE, and each presented frame's camera position to FILE.present.csv
  --hold-vertices    with --smooth-motion, for comparison: leave particles, tracers and faces as each
                     update drew them (their vertices step 60 times a second)
  --motion-log FILE  write each game frame's camera position, how far it moved and any cut to FILE
  --block-log FILE   with --smooth-motion: write each game frame's draws, how many carry the object they
                     draw and match the frame before's, to FILE, and at exit how far objects moved
  --blend-test A,B,...  for tests: present every game frame as it is, then redraw it with the camera at
                     each alpha (0: the update before, 1: the frame's own), read each back and compare
                     them with the game's frames, into DIR/blend_test.csv (--dump-frames DIR; pictures
                     every --dump-every frames). Slow
  --blend-test-from N  start the blend test at frame N
  --blend-test-what W,...  what the blend test moves to each alpha: objects, camera (its position),
                     turn (its rotation), or none (default objects,camera,turn, so that alpha 0 should
                     look like the frame before)
  --mouse-sensitivity N  how far the mouse turns the view: 0.022 degrees per count for each unit, as in
                     Quake and Source games, so the same number turns the same (default 1.5). Also set by
                     mouse_sensitivity = N in settings.ini
  --aim-sensitivity N, --scope-sensitivity N  the turn while aiming and through a scope, times the turn when
                     not aiming (default 0.75). Also set in settings.ini. The checks pin these and the mouse's
                     to the values their recordings were made with (2.5, 1, 1)
  --invert-mouse     moving the mouse forward looks down. The game's own inverted look setting flips it too.
                     Also set by invert_mouse = on in settings.ini
  --prompts P        the buttons the menus and hints show: auto (keys and mouse buttons as bindings.ini binds
                     them while the keyboard and mouse are in use, the GameCube's buttons once a controller
                     is), keyboard, or gamecube (the game's own). Also set by button_prompts = P in
                     settings.ini
  --no-pause-on-focus-loss  keep playing when the window loses focus (Alt+Tab). By default the game's
                     pause screen opens, as if START were pressed. Also set by pause_on_focus_loss = off in
                     settings.ini in the user folder
  --screen-skip      for tests: go past the new game's controller layout pick as real play does (with
                     keyboard prompts), with --press or --lockstep
  --check-disc-reads  for tests: keep each disc read's bytes and check that game memory still holds them when the
                     game sees the read end; a read whose bytes changed is logged ("dvd: a read's bytes changed")
  --restart-every N[:LEVEL,...]  for tests: every N frames, start campaign level LEVEL (default 1), or the
                     next of several in turn, as the settings' level select does: the game's program starts
                     again (tools/restart_soak.py)
  --focus-loss-at N  for tests: at frame N, act as if the window lost focus (even with --lockstep or --press)
  --crash-test N[,abort]  for tests: crash at frame N (an access violation, or abort()), to check the
                     log, the crash dump and the message
  --window-test N    for tests: from frame N, switch to full screen and back as Alt+Enter does,
                     minimise and restore without taking focus, move the window, check frames keep
                     coming, and exit
  --restart-mode M   how a level's end starts the game's program again: inplace (the default) in this
                     process, as the GameCube loads it again over itself; process, in a new process, to compare
  --headless         draw without a window, and play no sound
  --window-size WxH  the window's size (default: as last time, else 1280x960), or with --headless the
                     picture's (default 640x448; 1920x1080 tests --aspect fill at 16:9)
  --wide-stats FILE  for tests: write per game frame what the scene draw drew, what its culling left out
                     that the whole screen would show, and what the wide pass cost, to FILE as CSV
  --lockstep         for tests: game time moves only when the game waits, so the same presses give the same
                     game every run, as fast as the PC can go. Plays no sound
  --fingerprint FILE for tests: write a hash of game state (game memory and the game's globals) to FILE
                     every frame, the same in builds that play the same
  --fingerprint-full for tests: hash all of game memory every frame, not only what was written since the
                     frame before; the fingerprint must come out the same
  --dump-memory F+F...,PREFIX  for tests: write game state at frames F to PREFIX<F>.bin (game memory),
                     PREFIX<F>.gdata.bin and .gbss.bin (the game's globals), as the fingerprint sees it, to
                     find where two runs differ
  --dump-frames DIR  write frames to DIR as .ppm files
  --dump-every N     write every Nth frame (default 60)
  --dump-audio FILE  write the sound to FILE as a .wav (the game's mix, before master_volume)
  --audio-output O   shared (the default): Windows' shared mode, the sound mixed just in time for the device;
                     exclusive: the sound device for the game alone, at its shortest period (other programs
                     go quiet while the game runs); sdl: SDL's output with a 20 ms queue, as before.
                     Or audio_output = O in settings.ini
  --audio-buffer MS  shared and exclusive: start mixing MS milliseconds before the device needs the sound
                     (default 4); sdl: keep at least MS queued (default 20). Less is a shorter wait from a
                     shot to its sound. Each underrun (a gap, heard as a crackle) or near miss adds 1 to 3 ms
                     (sdl: 5), up to 30 (sdl: 100), and each 10 s without one takes some off again
  --audio-stats      print the sound's timing every 10 s: what is queued, the device's buffer, underruns
  --audio-probe      for tests, with --audio-stats: replace the sound with quiet clicks and measure when each
                     leaves Windows' mixer (a loopback capture); nothing else may play meanwhile
  --audio-gap-probe  for tests, with --audio-stats: replace the sound with a quiet steady tone and count the
                     gaps in it as it leaves Windows' mixer: the underruns as heard
  --play-sound       for tests: play sound on the sound device even with --headless
  --exit-after N     stop after N frames
  --press LIST       press controller buttons at given frames, for tests: FRAME:BUTTON,..., or hold them
                     from one frame through another: FROM-TO:BUTTON (a press lasts 6 frames)
                     (start a b x y z l r up down left right lookleft lookright lookup lookdown, and
                     forward back strafeleft straferight on the main stick), keys and mouse buttons
                     through their bindings: FRAME:key=NAME (R, Left Ctrl, Mouse1, Wheel Up...), and
                     move the mouse: FRAME:mousex=N or FRAME:mousey=N, N counts at once (x right, y down),
                     and drive the settings overlay: FRAME:ui=ACTION (open, close, tab:Video, click:X/Y,
                     set:KEY=VALUE, game:OPTION=VALUE, rebind:play.reload:0, hear:KEY,
                     clear:play.reload:1, reset-keys, reset-settings, dump; see settings_overlay.hpp),
                     and plug in a virtual controller: FRAME:pad=attach:KIND (xbox ps5 ps4 switch
                     gamecube), FRAME:pad=BUTTON (south east west north start back up down left right
                     lb rb ls rs lt rt, leftx+ lefty- rightx+..., drift), FRAME:pad=detach; pad2= is
                     a second one.
                     @FILE reads the list from FILE, items on lines or separated by commas
  --ui-dump DIR      for tests: draw the settings overlay (F1) in software over the frames --dump-frames
                     writes, into DIR as ui_FRAME.png at 1920x1080 (or --window-size's size), so it can
                     be tested with --headless
  --dump-presented   for tests: --dump-frames and --picture-updates write the picture as presented to a
                     window of --window-size's size (scaled, the deflicker filter, sharpening, brightness
                     and the look applied; without the black bars) instead of the game's frame
  --level L          for tests: skip the intro movies and menus and start campaign level L: 1 to 19 in
                     the order the campaign is played, or MISSION_STAGE as the game numbers them (6_1,
                     D-Day, is first). --level list prints them and exits. A level the game goes on to
                     afterwards (it starts itself again) starts as the game says
  --end-level N      for tests, with --level: end the level as completed after N game updates, as its
                     script does, and go on to the results screen
  --retry-level N    for tests, with --level: end the level after N game updates and play it again, as
                     after dying
  --kill-player N    for tests, with --level: after N game updates (or once he carries a weapon) a bullet
                     kills the player, and the game goes on as it does after any death
  --repeat-every M   for soak tests, with --end-level, --retry-level or --kill-player: do it again every M
                     game updates after the first, in whatever level is playing then (tools/monkey.py soak)
  --frame-log FILE   for tests: write each presented frame's time, the process's CPU time and memory, and
                     the game updates into a --level level, to FILE as CSV
  --loading-waits    for comparison: each step of the loading screen waits for the next retrace, as on the
                     GameCube, instead of going on at once (about 1.7 s a level)
  --cpu-cores N      for benchmarks: run on only N of the PC's cores (the last N), as a slower PC would
  --perf-log FILE    for benchmarks: write the CPU time of the game's threads for each game update, the
                     render worker's for each presented frame, and each frame's GPU time, to FILE at exit
                     (tools/bench.py reads it)
  --input-script FILE  for parity tests: play the decomp's route script FILE (research/movies/route_*.txt)
                     on the controllers, one step per game update, as its input probe does in Dolphin.
                     It also sets --frame-vsyncs 3 and --seed 0x1234, as its clock probe does
  --bot FILE         for making routes: after the --input-script's last step a bot plays the level (pc/parity/bot.cpp),
                     deciding the pad from the game's state, and FILE gets the route it played (the script, then a
                     `pad` line per change), which replays the same without the bot, in the port and in Dolphin.
                     The run ends when the level is complete, the player dies or the bot gives up
  --bot-plan FILE    the bot's plan for the level: places to go and what to do there, in order
  --bot-from N       the bot takes over at update N instead of the script's end: the script (a route made
                     before) plays until then, and the bot only watches
  --bot-prefix FILE  the boot and menus the route starts with (default: the --input-script); the route is
                     recorded from their end
  --trace FILE       for parity tests: write the decomp's parity trace (player, AI, objectives, random
                     generators, level events) to FILE (tools/trace_compare.py compares two)
  --trace-sound      the trace also gets, every update, each sound voice that changed: what it plays, its
                     pitch, volume and pan, and its AX voice (the decomp's PT_SOUND)
  --trace-timing     the trace also gets, every update, when things came in game time: the retraces, AX
                     frames, the 100 Hz timer, disc reads issued, the game's sound calls (the decomp's
                     PT_TIMING). With a --dvd-schedule that has them, the game waits for those times
  --trace-every N    a state record every N updates (default: the script's trace N, or 30)
  --frame-vsyncs N   for parity tests: every game frame lasts exactly N retraces and the game is told N
  --seed S           seed the game's rand with S instead of the clock at boot (decimal or 0x hex). rand
                     is always the GameCube C library's generator
  --dvd-schedule F   for parity tests, with --lockstep: end each disc read at the update and retrace it
                     ended at in F, a trace of the original in Dolphin (its PT D lines), so that loads
                     and streams take as many game updates as there, and hold each frame that took
                     longer there (its SLIP lines) as long, so that the sound system's clocks stand
                     where they stood there at every update
  --picture-updates U,U...  for picture tests, with --dump-frames DIR and --trace: write the frame shown at
                     the pad read after each update U (the last one the game copied out since update U's)
                     to DIR/pic_B_U.ppm, B counting the program's starts, as the decomp's parity trace
                     prints it from Dolphin (PT_PICTURES; tools/picture_check.py compares them)
  --route-level L    for parity tests: the decomp's level probe: the new game the menus start is level L
                     (MISSION_STAGE, 7_1 to 7_8 a two-player match, or MISSION_STAGE_carry: with the
                     level before it won, its health and ammunition carried, as 1_3_carry)
  --profile FILE     sample every thread's stack about every millisecond and write where they spend
                     CPU time to FILE at exit (tools/profile_report.py reads it)
  --profile-from N   start sampling at frame N, past loading
  --verbose          log everything Aurora reports
)";

[[noreturn]] void fail(const char* format, const char* what) {
  std::fprintf(stderr, format, what);
  std::fputs("\n\n", stderr);
  std::fputs(kUsage, stderr);
  if (!hasOutput()) {  // started from a shortcut, say: nowhere to print, so say it in a message
    char message[1024];
    std::snprintf(message, sizeof message, format, what);
    std::strncat(message, "\n\nmoh_frontline --help in a terminal lists the options.",
                 sizeof message - std::strlen(message) - 1);
    MessageBoxA(nullptr, message, "Medal of Honor Frontline", MB_OK | MB_ICONERROR);
  }
  quit(2);
}

}  // namespace

int parseResolution(const std::string& text) {
  if (text == "window") {
    return 0;
  }
  if (text == "original") {
    return kOriginalHeight;
  }
  char* end = nullptr;
  const long n = std::strtol(text.c_str(), &end, 10);
  if (text.empty() || *end != '\0' || n < kOriginalHeight || n > 4320) {
    return -1;
  }
  return static_cast<int>(n);
}

int parseAspect(const std::string& text) {
  if (text == "original") {
    return 0;
  }
  if (text == "fill") {
    return 1;
  }
  return -1;
}

int parseOnOff(const std::string& text) {
  if (text == "on") {
    return 1;
  }
  if (text == "off") {
    return 0;
  }
  return -1;
}

int parseWidePass(const std::string& text) {
  return text == "auto" ? 2 : parseOnOff(text);
}

bool resolveWidePass(int choice) {
  if (choice == 2) {
    // The pass draws the scene a second time (about 2.5 to 3.5 ms of CPU a game update in the heaviest levels).
    // With fewer than 6 cores, as on 15 W laptops, that is the one cost that can take a busy level below 140 fps.
    return std::thread::hardware_concurrency() >= 6;
  }
  return choice == 1;
}

int parseHud(const std::string& text) {
  if (text == "center" || text == "centre") {
    return 0;
  }
  if (text == "edges") {
    return 1;
  }
  return -1;
}

int parseBackend(const std::string& text) {
  if (text == "auto") {
    return 0;
  }
  if (text == "d3d12") {
    return 1;
  }
  if (text == "vulkan") {
    return 2;
  }
  return -1;
}

int parseMsaa(const std::string& text) {
  if (text == "1" || text == "off") {
    return 1;
  }
  if (text == "4") {
    return 4;
  }
  return -1;
}

int parseAniso(const std::string& text) {
  for (const int n : {1, 2, 4, 8, 16}) {
    if (text == std::to_string(n)) {
      return n;
    }
  }
  return text == "off" ? 1 : -1;
}

Options parseOptions(int argc, char** argv) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    const auto value = [&]() -> const char* {
      if (i + 1 >= argc) {
        fail("%s needs a value", arg.c_str());
      }
      return argv[++i];
    };
    const auto number = [&] {
      const char* text = value();
      char* end = nullptr;
      const long n = std::strtol(text, &end, 10);
      if (*text == '\0' || *end != '\0' || n < 1 || n > 1'000'000'000) {
        fail("not a positive number: %s", text);
      }
      return static_cast<int>(n);
    };
    if (arg == "--user") {
      o.userPath = value();
    } else if (arg == "--dump-frames") {
      o.dumpDir = value();
    } else if (arg == "--dump-every") {
      o.dumpEvery = number();
    } else if (arg == "--dump-audio") {
      o.dumpAudio = value();
    } else if (arg == "--audio-buffer") {
      const char* text = argv[i + 1];
      const int n = number();
      if (n < 1 || n > 500) {
        fail("--audio-buffer: not 1 to 500 ms: %s", text);
      }
      o.audioBufferMs = n;
    } else if (arg == "--audio-stats") {
      o.audioStats = true;
    } else if (arg == "--play-sound") {
      o.playSound = true;
    } else if (arg == "--audio-probe") {
      o.audioProbe = 1;
    } else if (arg == "--audio-gap-probe") {
      o.audioProbe = 2;
    } else if (arg == "--audio-output") {
      o.audioOutput = value();
    } else if (arg == "--exit-after") {
      o.exitAfter = number();
    } else if (arg == "--press") {
      o.presses = value();
      if (!o.presses.empty() && o.presses[0] == '@') {  // @FILE: the list from a file, items on lines or commas
        std::FILE* f = std::fopen(o.presses.c_str() + 1, "rb");
        if (f == nullptr) {
          fail("--press: can't read %s", o.presses.c_str() + 1);
        }
        std::string list;
        for (int c; (c = std::fgetc(f)) != EOF;) {
          if (c == '\r') {
            continue;
          }
          list += c == '\n' ? ',' : static_cast<char>(c);
        }
        std::fclose(f);
        std::string joined;  // without empty items (blank lines, a trailing newline)
        for (size_t at = 0; at <= list.size();) {
          size_t end = list.find(',', at);
          end = end == std::string::npos ? list.size() : end;
          if (end > at) {
            joined += (joined.empty() ? "" : ",") + list.substr(at, end - at);
          }
          at = end + 1;
        }
        o.presses = joined;
      }
    } else if (arg == "--restart-state") {  // internal: restart.cpp passes it
      o.restartState = value();
    } else if (arg == "--restart-supervised") {  // internal: restart.cpp passes it in test runs
      o.restartSupervised = true;
    } else if (arg == "--restart-mode") {
      const std::string mode = value();
      if (mode != "inplace" && mode != "process") {
        fail("--restart-mode is inplace or process, not %s", mode.c_str());
      }
      o.restartInPlace = mode == "inplace";
    } else if (arg == "--restart-handover") {  // internal: restart.cpp passes it to a player's next process
      o.restartHandover = std::strtoull(value(), nullptr, 10);
    } else if (arg == "--headless") {
      o.headless = true;
    } else if (arg == "--fullscreen") {
      o.fullscreen = true;
    } else if (arg == "--resolution") {
      o.renderHeight = parseResolution(value());
      if (o.renderHeight < 0) {
        fail("--resolution: not original, window or a height from 448 to 4320: %s", argv[i]);
      }
    } else if (arg == "--aspect") {
      o.aspect = parseAspect(value());
      if (o.aspect < 0) {
        fail("--aspect: not original or fill: %s", argv[i]);
      }
    } else if (arg == "--wide-pass") {
      o.widePass = parseWidePass(value());
      if (o.widePass < 0) {
        fail("--wide-pass: not auto, on or off: %s", argv[i]);
      }
    } else if (arg == "--wide-stats") {
      o.wideStats = value();
    } else if (arg == "--hud") {
      o.hud = parseHud(value());
      if (o.hud < 0) {
        fail("--hud: not edges or center: %s", argv[i]);
      }
    } else if (arg == "--window-size") {
      const std::string size = value();  // NOLINT
      // Up to 16384, the largest picture graphics cards draw (larger ones abort in the graphics library).
      if (std::sscanf(size.c_str(), "%dx%d", &o.windowWidth, &o.windowHeight) != 2 || o.windowWidth < 64 ||
          o.windowHeight < 64 || o.windowWidth > 16384 || o.windowHeight > 16384) {
        fail("--window-size: not WIDTHxHEIGHT, 64 to 16384 each: %s", size.c_str());
      }
    } else if (arg == "--backend") {
      o.backend = value();
      if (parseBackend(o.backend) < 0) {
        fail("--backend: not d3d12, vulkan or auto: %s", o.backend.c_str());
      }
    } else if (arg == "--msaa") {
      o.msaa = parseMsaa(value());
      if (o.msaa < 0) {
        fail("--msaa: not 1 or 4: %s", argv[i]);
      }
    } else if (arg == "--aniso") {
      o.aniso = parseAniso(value());
      if (o.aniso < 0) {
        fail("--aniso: not 1, 2, 4, 8 or 16: %s", argv[i]);
      }
    } else if (arg == "--skip-uncompiled-draws") {
      o.skipUncompiledDraws = true;
    } else if (arg == "--warp") {
      o.warp = true;
    } else if (arg == "--gpu-validation") {
      o.gpuValidation = true;
    } else if (arg == "--no-vsync") {
      o.vsync = false;
      o.vsyncGiven = true;
    } else if (arg == "--fps") {
      if (i + 1 < argc && std::string(argv[i + 1]) == "max") {
        ++i;
        o.fps = 0;
      } else if (i + 1 < argc && std::string(argv[i + 1]) == "display") {  // as settings.ini's fps = display
        ++i;
        o.fps = kFpsDisplay;
      } else {
        o.fps = number();
      }
    } else if (arg == "--latency") {
      o.latency = true;
    } else if (arg == "--smooth-motion" || arg == "--no-smooth-motion") {
      o.smoothMotion = arg == "--smooth-motion";
      o.smoothMotionGiven = true;
    } else if (arg == "--extrapolate-motion") {
      o.extrapolateMotion = true;
    } else if (arg == "--hold-vertices") {
      o.holdVertices = true;
    } else if (arg == "--blend-camera") {
      o.blendCamera = true;
      o.smoothMotion = true;
    } else if (arg == "--hold-camera") {
      o.holdCamera = true;
      o.smoothMotion = true;
    } else if (arg == "--hold-camera-on-foot") {
      o.holdCameraOnFoot = true;
      o.smoothMotion = true;
    } else if (arg == "--camera-log") {
      o.cameraLog = value();
    } else if (arg == "--blend-test-what") {
      const std::string list = value();
      o.blendTestObjects = o.blendTestCamera = o.blendTestTurn = false;
      size_t start = 0;
      while (start <= list.size()) {
        const size_t comma = std::min(list.find(',', start), list.size());
        const std::string what = list.substr(start, comma - start);
        if (what == "objects") {
          o.blendTestObjects = true;
        } else if (what == "camera") {
          o.blendTestCamera = true;
        } else if (what == "turn") {
          o.blendTestTurn = true;
        } else if (what != "none") {
          fail("--blend-test-what: a list of objects, camera and turn, or none, not %s", list.c_str());
        }
        start = comma + 1;
      }
    } else if (arg == "--blend-test-from") {
      o.blendTestFrom = number();
    } else if (arg == "--motion-log") {
      o.motionLog = value();
    } else if (arg == "--block-log") {
      o.blockLog = value();
    } else if (arg == "--blend-test") {
      const std::string list = value();
      size_t start = 0;
      while (start <= list.size()) {
        const size_t comma = std::min(list.find(',', start), list.size());
        const std::string item = list.substr(start, comma - start);
        char* end = nullptr;
        const double alpha = std::strtod(item.c_str(), &end);
        if (item.empty() || *end != '\0' || !(alpha >= -1.0 && alpha <= 2.0)) {
          fail("--blend-test: not a list of alphas: %s", list.c_str());
        }
        o.blendTest.push_back(static_cast<float>(alpha));
        start = comma + 1;
      }
    } else if (arg == "--mouse-sensitivity") {
      const char* text = value();
      char* end = nullptr;
      const double n = std::strtod(text, &end);
      if (*text == '\0' || *end != '\0' || !(n > 0.0 && n <= 1000.0)) {
        fail("not a positive number: %s", text);
      }
      o.mouseSensitivity = n;
    } else if (arg == "--aim-sensitivity" || arg == "--scope-sensitivity") {
      const char* text = value();
      char* end = nullptr;
      const double n = std::strtod(text, &end);
      if (*text == '\0' || *end != '\0' || !(n > 0.0 && n <= 1000.0)) {
        fail("not a positive number: %s", text);
      }
      (arg == "--aim-sensitivity" ? o.aimSensitivity : o.scopeSensitivity) = n;
    } else if (arg == "--invert-mouse") {
      o.invertMouse = 1;
    } else if (arg == "--prompts") {
      o.prompts = value();
      if (o.prompts != "auto" && o.prompts != "keyboard" && o.prompts != "gamecube") {
        fail("--prompts: auto, keyboard or gamecube, not %s", o.prompts.c_str());
      }
    } else if (arg == "--ui-dump") {
      o.uiDump = value();
    } else if (arg == "--dump-presented") {
      o.dumpPresented = true;
    } else if (arg == "--no-pause-on-focus-loss") {
      o.pauseOnFocusLoss = 0;
    } else if (arg == "--verify-disc") {
      o.verifyDisc = true;
    } else if (arg == "--crash-test") {
      std::string text = value();
      const size_t comma = text.find(',');
      if (comma != std::string::npos) {
        if (text.substr(comma + 1) != "abort") {
          fail("--crash-test: not N or N,abort: %s", text.c_str());
        }
        o.crashTestAbort = true;
        text.resize(comma);
      }
      char* end = nullptr;
      const long n = std::strtol(text.c_str(), &end, 10);
      if (text.empty() || *end != '\0' || n < 1) {
        fail("--crash-test: not N or N,abort: %s", text.c_str());
      }
      o.crashTest = static_cast<int>(n);
    } else if (arg == "--window-test") {
      o.windowTest = number();
    } else if (arg == "--screen-skip") {
      o.screenSkip = true;
    } else if (arg == "--check-disc-reads") {
      o.checkDiscReads = true;
    } else if (arg == "--restart-every") {
      const std::string text = value();
      char* end = nullptr;
      o.restartEvery = static_cast<int>(std::strtol(text.c_str(), &end, 10));
      o.restartLevels = {1};
      bool ok = o.restartEvery > 0;
      if (*end == ':') {
        o.restartLevels.clear();
        do {
          const int level = static_cast<int>(std::strtol(end + 1, &end, 10));
          ok = ok && level >= 1 && level <= 19;
          o.restartLevels.push_back(level);
        } while (*end == ',');
      }
      if (!ok || *end != '\0') {
        fail("--restart-every is N or N:LEVEL[,LEVEL...] (1-19), not %s", text.c_str());
      }
    } else if (arg == "--focus-loss-at") {
      o.focusLossAt = number();
    } else if (arg == "--lockstep") {
      o.lockstep = true;
    } else if (arg == "--fingerprint") {
      o.fingerprint = value();
    } else if (arg == "--fingerprint-full") {
      o.fingerprintFull = true;
    } else if (arg == "--dump-memory") {
      o.dumpMemory = value();
    } else if (arg == "--profile") {
      o.profile = value();
    } else if (arg == "--profile-from") {
      o.profileFrom = number();
    } else if (arg == "--level") {
      o.level = value();
      int mission = 0;
      int stage = 0;
      if (!parseLevel(o.level, &mission, &stage)) {
        fail("--level: not list, 1 to 19 or MISSION_STAGE (6_1...): %s", o.level.c_str());
      }
    } else if (arg == "--loading-waits") {
      o.loadingWaits = true;
    } else if (arg == "--cpu-cores") {
      o.cpuCores = std::atoi(value());
      if (o.cpuCores < 1) {
        fail("--cpu-cores: not a number of cores: %s", argv[i]);
      }
    } else if (arg == "--perf-log") {
      o.perfLog = value();
    } else if (arg == "--frame-log") {
      o.frameLog = value();
    } else if (arg == "--end-level") {
      o.endLevel = number();
    } else if (arg == "--retry-level") {
      o.retryLevel = number();
    } else if (arg == "--kill-player") {
      o.killPlayer = number();
    } else if (arg == "--repeat-every") {
      o.repeatEvery = number();
    } else if (arg == "--input-script") {
      o.inputScript = value();
    } else if (arg == "--trace") {
      o.trace = value();
    } else if (arg == "--bot") {
      o.bot = value();
    } else if (arg == "--bot-plan") {
      o.botPlan = value();
    } else if (arg == "--bot-prefix") {
      o.botPrefix = value();
    } else if (arg == "--bot-from") {
      o.botFrom = number();
    } else if (arg == "--trace-every") {
      o.traceEvery = number();
    } else if (arg == "--frame-vsyncs") {
      o.frameVsyncs = number();
    } else if (arg == "--seed") {
      const char* text = value();
      char* end = nullptr;
      const long long n = std::strtoll(text, &end, 0);
      if (*text == '\0' || *end != '\0' || n < 0 || n > 0xffffffffLL) {
        fail("--seed: not a number from 0 to 0xffffffff: %s", text);
      }
      o.seed = n;
    } else if (arg == "--dvd-schedule") {
      o.dvdSchedule = value();
    } else if (arg == "--trace-timing") {
      o.traceTiming = true;
    } else if (arg == "--trace-sound") {
      o.traceSound = true;
    } else if (arg == "--picture-updates") {
      const std::string list = value();
      size_t at = 0;
      while (at <= list.size()) {
        const size_t comma = std::min(list.find(',', at), list.size());
        const std::string item = list.substr(at, comma - at);
        char* end = nullptr;
        const unsigned long n = std::strtoul(item.c_str(), &end, 10);
        if (item.empty() || *end != '\0') {
          fail("--picture-updates: not a list of update numbers: %s", list.c_str());
        }
        o.pictureUpdates.push_back(static_cast<unsigned>(n));
        at = comma + 1;
      }
    } else if (arg == "--route-level") {
      o.routeLevel = value();
      int kind = 0;
      int mission = 0;
      int stage = 0;
      if (!parseRouteLevel(o.routeLevel, &kind, &mission, &stage)) {
        fail("--route-level: not MISSION_STAGE (1_2 ... 7_8) or MISSION_STAGE_carry: %s", o.routeLevel.c_str());
      }
    } else if (arg == "--verbose") {
      o.verbose = true;
    } else if (arg == "--version") {
      std::printf("%s %s (%s)\n", PC_PRODUCT_NAME, PC_VERSION_STRING, PC_GIT_HASH);
      quit(0);
    } else if (arg == "--help" || arg == "-h") {
      std::fputs(kUsage, stdout);
      quit(0);
    } else if (arg.size() > 1 && arg[0] == '-') {
      fail("unknown option: %s", arg.c_str());
    } else if (o.disc.empty()) {
      o.disc = arg;
    } else {
      fail("more than one disc image: %s", arg.c_str());
    }
  }
  if (o.disc.empty()) {
    if (const char* env = std::getenv("MOH_FRONTLINE_DISC")) {
      o.disc = env;
    }
  }
  if (o.repeatEvery != 0 && o.endLevel == 0 && o.retryLevel == 0 && o.killPlayer == 0) {
    fail("%s", "--repeat-every needs --end-level, --retry-level or --kill-player");
  }
  if ((o.endLevel != 0 || o.retryLevel != 0 || o.killPlayer != 0) && o.level.empty()) {
    fail("%s", "--end-level, --retry-level and --kill-player need --level");
  }
  if (!o.blendTest.empty() && (o.dumpDir.empty() || o.headless)) {
    fail("%s", "--blend-test needs --dump-frames DIR, and a window");
  }
  std::error_code ec;
  if (!o.disc.empty() && !std::filesystem::is_regular_file(std::filesystem::path(o.disc), ec)) {
    fail("can't find the disc image: %s", o.disc.c_str());
  }
  if (o.verifyDisc && o.disc.empty()) {
    fail("%s", "--verify-disc needs a disc image");
  }
  if (o.windowTest != 0 && o.headless) {
    fail("%s", "--window-test needs a window");
  }
  return o;
}

}  // namespace pc
