#include "restart.hpp"

#include "cheats.hpp"
#include "inplace_restart.hpp"
#include "console.hpp"
#include "window_state.hpp"

#include <pc/game_options.h>
#include <pc/os.h>
#include <pc/restart.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <windows.h>
#include <psapi.h>

namespace {
alignas(32) unsigned char g_block[PC_RESTART_BLOCK_SIZE];
std::vector<std::string> g_arguments;
std::string g_statePath;
bool g_supervise = false;  // a test run: wait for the next process (restart.hpp)
bool g_supervised = false; // this process is one a test run's first process started
pc::RestartCounters g_counters;
pc::RestartCounters (*g_countersNow)() = nullptr;
int g_level = 0;      // the level select's level, for the next process (restartIntoLevel)
int g_levelRead = 0;  // the one the last process left
PCGameOptions g_gameOptions{};      // the level select's: the options of the game being played
PCGameOptions g_gameOptionsRead{};  // the ones the last process left

// After the block in the state file: what a test run counts across restarts.
struct Trailer {
  char magic[8];
  int frames;
  int levelUpdates;
  double logWallMs;
  double logCpuMs;
  unsigned cheats;  // the cheats on (cheats.hpp)
  int level;        // the level select's level, or 0
  PCGameOptions gameOptions;
};
constexpr char kTrailerMagic[8] = {'P', 'C', 'R', 'S', 'T', 'C', 'N', '4'};

// What a supervised process's exit code says: it ended a level, and the first process starts the next.
constexpr DWORD kRestartExitCode = 0x52535452;  // "RSTR"

// A player's next process (restart.hpp): the event it sets once it shows frames, and how many it has presented.
HANDLE g_handover = nullptr;
int g_handoverFrames = 0;
constexpr int kHandoverFrames = 3;  // presented ones: the first may still be on its way to the screen
constexpr DWORD kHandoverWaitMs = 30000;  // a first run's pipelines can take long; never longer than this

// The process before's side: its window, with the last picture, stays above everything (topmost) while the next
// process starts, opens its window under it and draws its first frames, then this one ends and shows that window.
// Without this the screen showed the desktop for the seconds between the two (it looked like the game minimised)
// and then the next window before its first frame. The next process may take the focus (it would be refused once
// this one has gone). Messages are answered meanwhile, so Windows never marks the window as not responding.
void handOver(const PROCESS_INFORMATION& process, HANDLE ready) {
  AllowSetForegroundWindow(process.dwProcessId);
  if (HWND window = static_cast<HWND>(pc::windowNativeHandle())) {
    SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  const HANDLE handles[2] = {ready, process.hProcess};  // shown its frames, or gone
  const ULONGLONG deadline = GetTickCount64() + kHandoverWaitMs;
  for (;;) {
    const ULONGLONG now = GetTickCount64();
    if (now >= deadline) {
      break;
    }
    const DWORD result =
        MsgWaitForMultipleObjects(2, handles, FALSE, static_cast<DWORD>(deadline - now), QS_ALLINPUT);
    if (result != WAIT_OBJECT_0 + 2) {
      break;
    }
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }
}

// One argument as the C runtime's command-line parser reads it back.
std::string quoted(const std::string& argument) {
  std::string out = "\"";
  size_t backslashes = 0;
  for (char c : argument) {
    if (c == '"') {
      out.append(backslashes + 1, '\\');  // double the run before a quote, and escape the quote
    }
    backslashes = c == '\\' ? backslashes + 1 : 0;
    out += c;
  }
  out.append(backslashes, '\\');
  return out + '"';
}
}  // namespace

namespace pc {

void loadRestartState(const Options& options) {
  if (options.restartState.empty()) {
    return;
  }
  std::FILE* f = std::fopen(options.restartState.c_str(), "rb");
  if (f == nullptr) {
    std::fprintf(stderr, "can't read %s: starting fresh\n", options.restartState.c_str());
    return;
  }
  if (std::fread(g_block, 1, sizeof g_block, f) != sizeof g_block) {
    std::memset(g_block, 0, sizeof g_block);
  }
  Trailer trailer{};
  if (std::fread(&trailer, 1, sizeof trailer, f) == sizeof trailer &&
      std::memcmp(trailer.magic, kTrailerMagic, sizeof kTrailerMagic) == 0) {
    g_counters.frames = trailer.frames;
    g_counters.levelUpdates = trailer.levelUpdates;
    g_counters.logWallMs = trailer.logWallMs;
    g_counters.logCpuMs = trailer.logCpuMs;
    pc::restoreCheatFlags(trailer.cheats);
    g_levelRead = trailer.level;
    g_gameOptionsRead = trailer.gameOptions;
  }
  std::fclose(f);
  std::error_code ec;
  std::filesystem::remove(options.restartState, ec);
}

void setRestartArguments(int argc, char** argv, const char* userPath, bool supervise, bool supervised,
                         RestartCounters (*counters)()) {
  for (int i = 0; i < argc; ++i) {
    if (std::strcmp(argv[i], "--restart-state") == 0) {
      ++i;
      continue;
    }
    if (std::strcmp(argv[i], "--restart-supervised") == 0) {
      continue;
    }
    if (std::strcmp(argv[i], "--restart-handover") == 0) {
      ++i;
      continue;
    }
    g_arguments.emplace_back(argv[i]);
  }
  g_statePath = (std::filesystem::path(userPath) / "restart.bin").string();
  g_supervise = supervise;
  g_supervised = supervised;
  g_countersNow = counters;
}

RestartCounters restartCounters() { return g_counters; }

int restartLevel() { return g_levelRead; }

void setRestartHandover(unsigned long long event) {
  g_handover = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(event));
}

void restartFramePresented(void* window) {
  if (g_handover == nullptr || ++g_handoverFrames < kHandoverFrames) {
    return;
  }
  if (window != nullptr) {
    SetForegroundWindow(static_cast<HWND>(window));  // the process before allowed it
  }
  SetEvent(g_handover);
  CloseHandle(g_handover);
  g_handover = nullptr;
}

void resetGame() {
  std::memset(g_block, 0, sizeof g_block);
  pcRestartGame();
}

void restartIntoLevel(int n) {
  g_level = n;
  pcGetGameOptions(&g_gameOptions);
  resetGame();
}

}  // namespace pc

extern "C" {

void* pcRestartBlock(void) { return g_block; }

const PCGameOptions* pcCarriedGameOptions(void) { return g_gameOptionsRead.valid != 0 ? &g_gameOptionsRead : nullptr; }

void pcRestartGame(void) {
  std::fprintf(stderr, "frame %d: the game's program starts again (%s)\n",
               g_countersNow != nullptr ? g_countersNow().frames : -1,
               pc::canRestartInPlace() ? "in place" : "a new process");
  if (pc::canRestartInPlace()) {
    // The program starts again in this process (inplace_restart.hpp), with the block where it is, as a new process
    // would find it in restart.bin with the trailer's counts.
    if (g_countersNow != nullptr) {
      g_counters = g_countersNow();
    }
    g_levelRead = g_level;
    g_level = 0;
    g_gameOptionsRead = g_gameOptions;
    g_gameOptions = {};
    pc::restartProgramInPlace();
  }
  Trailer trailer{};
  std::memcpy(trailer.magic, kTrailerMagic, sizeof kTrailerMagic);
  if (g_countersNow != nullptr) {
    const pc::RestartCounters now = g_countersNow();
    trailer.frames = now.frames;
    trailer.levelUpdates = now.levelUpdates;
    trailer.logWallMs = now.logWallMs;
    trailer.logCpuMs = now.logCpuMs;
  }
  trailer.cheats = pc::cheatFlags();
  trailer.level = g_level;
  trailer.gameOptions = g_gameOptions;
  // In the user folder; if that can't be written (read-only, full), in the temporary folder, so that a level's end
  // never quits the game.
  const auto write = [&](const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    const bool saved = f != nullptr && std::fwrite(g_block, 1, sizeof g_block, f) == sizeof g_block &&
                       std::fwrite(&trailer, 1, sizeof trailer, f) == sizeof trailer;
    if (f == nullptr || std::fclose(f) != 0 || !saved) {
      std::fprintf(stderr, "can't write %s: %s\n", path.c_str(), std::strerror(errno));
      if (f != nullptr) {  // a part written: not a state to start from
        std::error_code ec;
        std::filesystem::remove(path, ec);
      }
      return false;
    }
    return true;
  };
  if (!write(g_statePath)) {
    std::error_code ec;
    const std::string temp =
        (std::filesystem::temp_directory_path(ec) / ("moh_frontline_restart_" + std::to_string(GetCurrentProcessId()) +
                                                     ".bin")).string();
    if (ec || !write(temp)) {
      std::fflush(nullptr);
      if (!g_supervise && !g_supervised) {
        const std::string message = "The game can't go on to the next level: it can't write " + g_statePath +
                                    " or a file in the temporary folder. Is the disk full?";
        MessageBoxA(nullptr, message.c_str(), "Medal of Honor Frontline", MB_OK | MB_ICONERROR);
      }
      std::_Exit(1);
    }
    g_statePath = temp;
  }
  pc::saveWindowSettings();  // the next process opens its window where this one is
  std::fflush(nullptr);
  if (g_supervised) {
    std::_Exit(static_cast<int>(kRestartExitCode));  // the first process starts the next one
  }
  std::vector<std::string> args = g_arguments;
  args.insert(args.begin() + 1, {"--restart-state", g_statePath});
  if (g_supervise) {
    args.insert(args.begin() + 1, "--restart-supervised");
  }
  // A player's game, with a window: the next process says when it shows frames (handOver).
  HANDLE ready = nullptr;
  if (!g_supervise && pc::windowNativeHandle() != nullptr) {
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    ready = CreateEventW(&inherit, TRUE, FALSE, nullptr);
    if (ready != nullptr) {
      const auto value = static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ready));
      args.insert(args.begin() + 1, {"--restart-handover", std::to_string(value)});
    }
  }
  // _execv would split arguments at spaces, and paths have them.
  std::string line;
  for (const std::string& a : args) {
    line += line.empty() ? "" : " ";
    line += quoted(a);
  }
  char self[32768];
  if (GetModuleFileNameA(nullptr, self, sizeof self) == 0) {
    std::fprintf(stderr, "GetModuleFileName failed: error %lu\n", GetLastError());
    std::fflush(nullptr);
    std::_Exit(1);
  }
  // The next process writes where this one's output went before the log took stderr over: a Windows program
  // inherits no standard handles unless it is given them. Inheritable copies, which CreateProcess passes on.
  HANDLE stdHandles[3] = {};
  constexpr DWORD kWhich[3] = {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE};
  for (int i = 0; i < 3; ++i) {
    if (HANDLE original = pc::originalStdHandle(kWhich[i])) {
      DuplicateHandle(GetCurrentProcess(), original, GetCurrentProcess(), &stdHandles[i], 0, TRUE,
                      DUPLICATE_SAME_ACCESS);
    }
  }
  for (;;) {
    STARTUPINFOA startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = stdHandles[0];
    startup.hStdOutput = stdHandles[1];
    startup.hStdError = stdHandles[2];
    PROCESS_INFORMATION process{};
    std::string command = line;  // CreateProcess may write to it
    if (!CreateProcessA(self, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process)) {
      std::fprintf(stderr, "CreateProcess failed: error %lu\n", GetLastError());
      std::fflush(nullptr);
      std::_Exit(1);
    }
    CloseHandle(process.hThread);
    if (!g_supervise) {
      if (ready != nullptr) {
        handOver(process, ready);
      }
      std::_Exit(0);
    }
    // A test run: whatever runs it waits for this process, and reads its output, so it stays until the game
    // ends, out of the way (its memory paged out), and ends with the game's exit code. Each level end starts
    // the next process from here, so there are never more than two.
    pcOSStopStallReports();
    EmptyWorkingSet(GetCurrentProcess());
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    if (code != kRestartExitCode) {
      std::_Exit(static_cast<int>(code));
    }
  }
}

}  // extern "C"
