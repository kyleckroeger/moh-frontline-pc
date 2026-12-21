// stderr goes into a pipe (named, for its overlapped read end); a thread copies what arrives to the log file and to the stderr the port started with
// (a console, or the pipe of a test script; none when started from Explorer: console.cpp), so every message anywhere in the port, Aurora or the game is in the log
// without each of them knowing. When the process ends (_Exit, exit, abort) a TLS callback copies what the thread hadn't
// yet, since Windows has stopped it by then; a crash handler calls flushLog().

#include "log_file.hpp"

#include "console.hpp"

#include "git_version.h"
#include "version.h"

#include <cpuid.h>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <ctime>
#include <fcntl.h>
#include <io.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <system_error>
#include <vector>

namespace pc {
namespace {

constexpr int kKept = 4;  // moh_frontline.1.log to .4.log
constexpr int kDumpsKept = 5;

std::filesystem::path g_dir;
HANDLE g_file = INVALID_HANDLE_VALUE;     // the log, opened to append
HANDLE g_console = INVALID_HANDLE_VALUE;  // the stderr the process started with, if any
HANDLE g_pipe = nullptr;                  // the read end
std::atomic<bool> g_busy{false};          // the thread has read a chunk and is writing it out

// The chunk the copying thread is writing, so the exit drain can finish it if the thread was stopped mid-way.
char g_chunk[4096];
std::atomic<DWORD> g_chunkLen{0};
std::atomic<int> g_chunkStage{0};  // 0: nothing pending; 1: not in the log yet; 2: in the log, not on the console

void writeAll(HANDLE handle, const char* data, DWORD size) {
  if (handle == INVALID_HANDLE_VALUE || handle == nullptr) {
    return;
  }
  while (size > 0) {
    DWORD written = 0;
    if (!WriteFile(handle, data, size, &written, nullptr) || written == 0) {
      return;  // a console closed, or a full disk: the game goes on regardless
    }
    data += written;
    size -= written;
  }
}

void finishChunk() {
  const DWORD n = g_chunkLen.load();
  if (g_chunkStage.load() == 1) {
    writeAll(g_file, g_chunk, n);
    g_chunkStage = 2;
  }
  if (g_chunkStage.load() == 2) {
    writeAll(g_console, g_chunk, n);
  }
  g_chunkStage = 0;
}

// The read end is overlapped: a synchronous handle would make flushLog's PeekNamedPipe wait behind the copying
// thread's ReadFile, which waits for more output, forever.
bool readPipe(HANDLE event, DWORD* n) {
  OVERLAPPED overlapped{};
  overlapped.hEvent = event;
  if (!ReadFile(g_pipe, g_chunk, sizeof g_chunk, nullptr, &overlapped) && GetLastError() != ERROR_IO_PENDING) {
    return false;
  }
  return GetOverlappedResult(g_pipe, &overlapped, n, TRUE) && *n > 0;
}

DWORD WINAPI copyThread(void*) {
  HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  for (;;) {
    DWORD n = 0;
    if (!readPipe(event, &n)) {
      return 0;
    }
    g_busy = true;
    g_chunkLen = n;
    g_chunkStage = 1;
    finishChunk();
    g_busy = false;
  }
}

// What the copying thread hadn't copied when the process ended. Windows has stopped every other thread by then.
void drain() {
  if (g_pipe == nullptr) {
    return;
  }
  finishChunk();
  HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  DWORD available = 0;
  while (PeekNamedPipe(g_pipe, nullptr, 0, nullptr, &available, nullptr) && available > 0) {
    DWORD n = 0;
    if (!readPipe(event, &n)) {
      break;
    }
    g_chunkLen = n;
    g_chunkStage = 1;
    finishChunk();
  }
}

void NTAPI onTls(void*, DWORD reason, void*) {
  if (reason == DLL_PROCESS_DETACH) {
    std::fflush(stderr);
    drain();
  }
}

std::filesystem::path numbered(int n) {
  return g_dir / (n == 0 ? std::string("moh_frontline.log") : "moh_frontline." + std::to_string(n) + ".log");
}

void rotate() {
  std::error_code ec;
  std::filesystem::remove(numbered(kKept), ec);
  for (int n = kKept - 1; n >= 0; --n) {
    MoveFileExW(numbered(n).c_str(), numbered(n + 1).c_str(), MOVEFILE_REPLACE_EXISTING);
  }
}

// Crash dumps beyond the newest few.
void pruneDumps() {
  std::error_code ec;
  std::vector<std::filesystem::path> dumps;
  for (const auto& entry : std::filesystem::directory_iterator(g_dir, ec)) {
    if (entry.path().extension() == ".dmp") {
      dumps.push_back(entry.path());
    }
  }
  std::sort(dumps.begin(), dumps.end());  // crash-YYYYMMDD-HHMMSS: oldest first
  for (size_t i = 0; i + kDumpsKept < dumps.size(); ++i) {
    std::filesystem::remove(dumps[i], ec);
  }
}

std::string windowsVersion() {
  using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
  const auto get = reinterpret_cast<RtlGetVersionFn>(
      reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
  OSVERSIONINFOW info{};
  info.dwOSVersionInfoSize = sizeof info;
  if (get == nullptr || get(&info) != 0) {
    return "unknown";
  }
  char text[64];
  std::snprintf(text, sizeof text, "%lu.%lu.%lu", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber);
  return text;
}

std::string cpuName() {
  unsigned int regs[12] = {};
  for (unsigned int i = 0; i < 3; ++i) {
    __get_cpuid(0x80000002u + i, &regs[i * 4], &regs[i * 4 + 1], &regs[i * 4 + 2], &regs[i * 4 + 3]);
  }
  std::string name(reinterpret_cast<const char*>(regs), sizeof regs);
  name = name.c_str();  // up to the NUL
  const size_t first = name.find_first_not_of(' ');
  return first == std::string::npos ? std::string("unknown") : name.substr(first);
}

}  // namespace

void startLog(const std::filesystem::path& userDir, bool append) {
  g_dir = userDir / "logs";
  std::error_code ec;
  std::filesystem::create_directories(g_dir, ec);
  if (!append) {
    rotate();
    pruneDumps();
  }
  g_file = CreateFileW(numbered(0).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (g_file == INVALID_HANDLE_VALUE) {
    std::fprintf(stderr, "can't write the log file in %s\n", g_dir.string().c_str());
    return;
  }

  // Header lines for bug reports.
  char when[64];
  const std::time_t now = std::time(nullptr);
  std::strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", std::localtime(&now));
  MEMORYSTATUSEX memory{};
  memory.dwLength = sizeof memory;
  GlobalMemoryStatusEx(&memory);
  logOnly("%s %s (%s, built %s %s), %s", PC_PRODUCT_NAME, PC_VERSION_STRING, PC_GIT_HASH, __DATE__, __TIME__,
          when);
  logOnly("Windows %s, %s, %llu MB of memory", windowsVersion().c_str(), cpuName().c_str(),
          static_cast<unsigned long long>(memory.ullTotalPhys >> 20));
  int argc = 0;
  if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
    std::string line = "command line:";
    for (int i = 0; i < argc; ++i) {
      // Any length: a path can be longer than MAX_PATH, and each character up to 3 bytes.
      const int n = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr);
      std::string arg(n > 0 ? n - 1 : 0, '\0');
      if (n > 0) {
        WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, arg.data(), n, nullptr, nullptr);
      }
      line += " \"" + arg + "\"";
    }
    LocalFree(argv);
    logOnly("%s", line.c_str());
  }

  // stderr into the pipe. The console handle is duplicated so it stays valid whatever the C runtime does with fd 2.
  HANDLE original = originalStdHandle(STD_ERROR_HANDLE);  // null when started from Explorer
  if (original != nullptr) {
    DuplicateHandle(GetCurrentProcess(), original, GetCurrentProcess(), &g_console, 0, FALSE, DUPLICATE_SAME_ACCESS);
  }
  wchar_t name[96];
  std::swprintf(name, 96, L"\\\\.\\pipe\\moh_frontline_log_%lu_%llu", GetCurrentProcessId(),
                static_cast<unsigned long long>(GetTickCount64()));
  g_pipe = CreateNamedPipeW(name, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0,
                            64 * 1024, 0, nullptr);
  if (g_pipe == INVALID_HANDLE_VALUE) {
    g_pipe = nullptr;
    return;
  }
  HANDLE write = CreateFileW(name, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (write == INVALID_HANDLE_VALUE) {
    CloseHandle(g_pipe);
    g_pipe = nullptr;
    return;
  }
  std::fflush(stderr);
  // stderr's descriptor is 2, or with no console another that console.cpp gave it.
  const int err = _fileno(stderr);
  const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(write), _O_WRONLY | _O_TEXT);
  if (fd < 0 || err < 0 || _dup2(fd, err) != 0) {
    return;
  }
  _close(fd);
  SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(err)));
  std::setvbuf(stderr, nullptr, _IONBF, 0);
  HANDLE thread = CreateThread(nullptr, 64 * 1024, copyThread, nullptr, 0, nullptr);
  if (thread != nullptr) {
    SetThreadDescription(thread, L"log");
    CloseHandle(thread);
  }
}

const std::filesystem::path& logDir() { return g_dir; }

void logOnly(const char* format, ...) {
  if (g_file == INVALID_HANDLE_VALUE) {
    return;
  }
  char line[2048];
  va_list args;
  va_start(args, format);
  int n = std::vsnprintf(line, sizeof line - 2, format, args);
  va_end(args);
  if (n < 0) {
    return;
  }
  n = std::min(n, static_cast<int>(sizeof line) - 3);
  line[n++] = '\r';
  line[n++] = '\n';
  writeAll(g_file, line, static_cast<DWORD>(n));
}

void flushLog(unsigned timeoutMs) {
  std::fflush(stderr);
  if (g_pipe == nullptr) {
    return;
  }
  const ULONGLONG until = GetTickCount64() + timeoutMs;
  int quiet = 0;
  while (GetTickCount64() < until && quiet < 2) {
    DWORD available = 0;
    if (!PeekNamedPipe(g_pipe, nullptr, 0, nullptr, &available, nullptr)) {
      return;
    }
    quiet = available == 0 && !g_busy ? quiet + 1 : 0;
    Sleep(5);
  }
}

}  // namespace pc

// Runs at process exit, after Windows has stopped the other threads (the copying thread too).
extern "C" __attribute__((section(".CRT$XLY"), used)) const PIMAGE_TLS_CALLBACK pcLogTlsCallback = pc::onTls;
