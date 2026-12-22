// Command line of the game executable.
#pragma once

#include <string>
#include <vector>

namespace pc {

constexpr int kFpsDisplay = -2;  // --fps display: the display's rate, whatever settings.ini says

struct Options {
  std::string disc;          // the player's disc image; empty: settings.ini's, or ask (disc_check.hpp)
  bool verifyDisc = false;   // hash the disc image's game files, say whether it's a good dump, and exit
  int crashTest = 0;         // for tests: crash at this frame
  bool crashTestAbort = false;  // by abort() rather than an access violation
  int windowTest = 0;        // for tests: from this frame, toggle full screen, minimise and restore (window_state.hpp)
  std::string userPath;      // saves and settings; empty: under %APPDATA%
  std::string dumpDir;       // write frames here as .ppm
  std::string dumpAudio;     // write the sound here as a .wav
  int audioBufferMs = -1;    // sound kept queued on the device; -1: the default (audio_output.hpp)
  bool audioStats = false;   // print the sound's timing every 10 s
  bool playSound = false;    // for tests: play sound even with --headless
  int audioProbe = 0;        // for tests: 1 measure the delay from AX's mix to Windows' mixer's output, 2 gaps
  std::string audioOutput;   // shared, exclusive or sdl; empty: settings.ini's, else shared
  std::string restartState;  // the block the last run left (restart.cpp)
  bool restartSupervised = false;  // a test run's first process started this one and waits for it
  bool restartInPlace = true;  // --restart-mode: a level's end restarts the program in this process (inplace_restart.cpp)
  unsigned long long restartHandover = 0;  // the event the process before waits on to close its window (restart.cpp)
  std::string presses;       // scripted input (keyboard.hpp)
  int dumpEvery = 60;
  int exitAfter = 0;  // frames; 0 runs until the window closes
  bool headless = false;
  bool fullscreen = false;
  int renderHeight = -1;  // the 3D picture's height in pixels; 0: the window's; -1: settings.ini, else 0
  int aspect = -1;        // the picture's shape: 0 original, 1 fill; -1: settings.ini, else original
  int hud = -1;           // with aspect fill, the HUD: 0 centred, 1 at the edges; -1: settings.ini, else edges
  int widePass = -1;      // with aspect fill, complete the sides (wide_pass.cpp): 1 on, 0 off; -1: on
  std::string wideStats;  // --wide-stats FILE
  int windowWidth = 0;    // the window's size (or with --headless the picture's); 0: the default
  int windowHeight = 0;
  bool vsync = true;
  bool vsyncGiven = false;  // --no-vsync; else settings.ini's vsync
  std::string backend;    // d3d12, vulkan or auto; empty: settings.ini, else auto
  bool warp = false;      // Windows' software renderer (WARP) instead of the graphics card
  bool gpuValidation = false;  // validate every graphics call; errors are logged, not fatal
  int msaa = -1;          // anti-aliasing samples, 1 or 4; -1: settings.ini, else 1
  bool skipUncompiledDraws = false;  // leave out draws until their pipeline compiles, as Aurora does by default
  int aniso = -1;         // anisotropic filtering, 1 to 16; -1: settings.ini, else as the game asks
  bool verbose = false;
  int fps = -1;  // -1: the display's refresh rate (or settings.ini's fps); 0: no limit; kFpsDisplay: --fps display
  bool latency = false;
  bool smoothMotion = false;       // show the camera partway between updates (smooth_view.cpp)
  bool smoothMotionGiven = false;  // on the command line; else settings.ini's smooth_motion
  bool extrapolateMotion = false;  // the camera ahead of the last update
  bool blendCamera = false;        // the camera blended too, for comparison
  bool holdVertices = false;       // particles, tracers and faces not blended, for comparison
  bool holdCamera = false;         // the camera held even while riding, for comparison
  bool holdCameraOnFoot = false;   // the camera held on foot (blended riding), for comparison
  std::string cameraLog;           // write each frame's predicted camera, and each presented frame's camera, here
  bool blendTestObjects = true;    // what --blend-test moves (--blend-test-what)
  bool blendTestCamera = true;
  bool blendTestTurn = true;
  std::string motionLog;           // write each frame's camera position and cuts here
  std::string blockLog;            // write each frame's block statistics here (draw_tags.cpp)
  std::vector<float> blendTest;    // redraw every frame at these alphas and compare (smooth_view.hpp)
  int blendTestFrom = 0;           // from this frame on
  double mouseSensitivity = -1;  // mouse.hpp: 0.022 degrees a count for each unit; -1: settings.ini, else 2.5
  double aimSensitivity = -1;    // --aim-sensitivity, --scope-sensitivity: -1: settings.ini (the checks pin them)
  double scopeSensitivity = -1;
  int invertMouse = -1;          // flip the mouse's up and down, on top of the game's inverted look setting;
                                 // -1: settings.ini, else off
  std::string prompts;           // button prompts: auto, keyboard or gamecube; empty: settings.ini, else auto
  std::string uiDump;            // for tests: draw the settings overlay in software, pictures here
  bool dumpPresented = false;    // for tests: frame dumps are the picture as presented, not the game's frame
  int pauseOnFocusLoss = -1;      // open the pause screen when the window loses focus; -1: settings.ini, else on
  bool screenSkip = false;        // for tests: go past the screens a keyboard player skips, as in real play
  bool checkDiscReads = false;    // for tests: a read's bytes must be unchanged when the game sees it end
  int restartEvery = 0;           // for tests: every N frames, the level select starts the next of restartLevels
  std::vector<int> restartLevels{1};
  int focusLossAt = 0;            // for tests: act as if the window lost focus at this frame
  bool lockstep = false;    // reproducible runs (pcOSSetLockstep); no sound output
  std::string fingerprint;  // write a hash of game state here every frame
  bool fingerprintFull = false;  // hash all of game memory every frame (fingerprint.hpp)
  std::string dumpMemory;   // FRAME+FRAME...,PREFIX: write those frames' game memory (fingerprint.hpp)
  std::string profile;      // sample the threads' stacks and write them here (profiler.hpp)
  int profileFrom = 0;      // start sampling at this frame
  std::string level;        // start this campaign level, skipping the menus (start_level.hpp)
  int endLevel = 0;         // end that level as completed after this many game updates
  int retryLevel = 0;       // or play it again
  int killPlayer = 0;       // the player dies after this many game updates
  int repeatEvery = 0;      // and again every this many game updates after that, across level ends too
  bool loadingWaits = false;  // --loading-waits: loading screen steps wait for retraces, for comparison
  int cpuCores = 0;          // run on only this many of the PC's cores (the last ones), for benchmarks
  std::string perfLog;      // CPU time per thread per update and frame, and GPU time per frame (perf_log.hpp)
  std::string frameLog;     // write each frame's time, CPU time and memory here (frame_log.hpp)
  std::string inputScript;  // play this route script on the pad, one step per pad update (parity.hpp)
  std::string trace;        // write the parity trace here (parity.hpp)
  std::string bot;          // the bot plays from the script's end and writes the route it played here (parity.hpp)
  std::string botPlan;      // the bot's plan for the level: places to go, in order (pc/parity/bot.cpp)
  std::string botPrefix;    // the boot and menus the bot's route starts with; default the --input-script
  int botFrom = -1;         // the update the bot takes over at; -1: the script's last step
  int traceEvery = 0;       // a state record every N updates; 0: the script's, or 30
  int frameVsyncs = -1;     // every frame N retraces long; -1: 3 with --input-script, else as the game runs
  long long seed = -1;      // rand's seed; -1: 0x1234 with --input-script, else the game's (the clock at boot)
  std::string routeLevel;   // the decomp's level probe: the new game starts this level (parity.hpp)
  std::string dvdSchedule;  // a reference trace whose disc reads' ends the lockstep run repeats (parity.hpp)
  bool traceTiming = false;  // the parity trace gets the retraces' and AX frames' timing (X lines)
  bool traceSound = false;  // the parity trace gets the sound system's voices (N lines)
  std::vector<unsigned> pictureUpdates;  // dump the frame shown after these updates (frame_dump.hpp)
};

constexpr int kOriginalHeight = 448;  // the game's EFB: 640x448 (NTSC 480 lines less 16 each side)

// "original", "window" or a height: the height (0 for window), or -1 if it's none of them.
int parseResolution(const std::string& text);

// --aspect's and settings.ini's aspect: 0 original, 1 fill, or -1 if it's neither.
int parseAspect(const std::string& text);

// on or off (settings.ini's toggles): 1 on, 0 off, or -1 if it's neither.
int parseOnOff(const std::string& text);
// wide_pass: 1 on, 0 off, 2 auto (on with 6 or more logical cores), -1 not one of them.
int parseWidePass(const std::string& text);
bool resolveWidePass(int choice);

// --hud's and settings.ini's hud: 0 center, 1 edges, or -1 if it's neither.
int parseHud(const std::string& text);

// --backend's and settings.ini's backend: 0 auto, 1 d3d12, 2 vulkan, or -1 if it's none of them.
int parseBackend(const std::string& text);

// --msaa: 1 or 4 (1 also as off), or -1.
int parseMsaa(const std::string& text);

// --aniso: 1, 2, 4, 8 or 16 (1 also as off), or -1.
int parseAniso(const std::string& text);

// Fills options from the command line, then MOH_FRONTLINE_DISC. Prints a
// message and exits if it can't. No disc image is fine: main() finds one.
Options parseOptions(int argc, char** argv);

}  // namespace pc
