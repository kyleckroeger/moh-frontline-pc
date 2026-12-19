// Prints a backtrace when the game crashes, for bug reports. The addresses are
// offsets into the executable:
//   llvm-symbolizer --relative-address --obj=moh_frontline.exe ADDRESS...
// The debug info is in moh_frontline.debug, which llvm-symbolizer finds next to
// the .exe; without it the backtrace still prints, but only names the build has.
//
// Installed by a constructor, so a crash in the game's static constructors,
// which run before main(), is reported too.
//
// Once the log has started (setCrashReport), a crash also writes a minidump beside the log, and in a player's run
// shows a message saying where they are and how to report the crash.

#include "crash.hpp"

#include "log_file.hpp"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <windows.h>
#include <dbghelp.h>
#include <shellapi.h>

#include <pc/os.h>

// Like windows.h's GetModuleHandle(nullptr), but a constant the handler can use.
extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {

constexpr int kMaxFrames = 48;

// The return addresses on a thread's stack, from `context` up. Takes no locks the thread might hold, so it can walk a
// suspended thread's stack; printing waits until that thread runs again.
int walkFrames(CONTEXT context, DWORD64 (&frames)[kMaxFrames]) {
  int n = 0;
  for (; n < kMaxFrames && context.Rip != 0; ++n) {
    frames[n] = context.Rip;
    DWORD64 imageBase = 0;
    RUNTIME_FUNCTION* function = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr);
    if (function == nullptr) {  // a leaf function: the return address is on top of the stack
      MEMORY_BASIC_INFORMATION info;
      if (VirtualQuery(reinterpret_cast<void*>(context.Rsp), &info, sizeof info) == 0 || info.State != MEM_COMMIT) {
        return n + 1;
      }
      context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
      context.Rsp += 8;
      continue;
    }
    void* handlerData = nullptr;
    DWORD64 frame = 0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, function, &context, &handlerData, &frame, nullptr);
  }
  return n;
}

void printFrames(const DWORD64 (&frames)[kMaxFrames], int n) {
  const auto base = reinterpret_cast<DWORD64>(&__ImageBase);
  const DWORD64 size = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + __ImageBase.e_lfanew)->OptionalHeader.SizeOfImage;
  std::fprintf(stderr, "backtrace:");
  for (int i = 0; i < n; ++i) {
    if (frames[i] - base < size) {
      std::fprintf(stderr, " 0x%llx", static_cast<unsigned long long>(frames[i] - base));
    } else {
      std::fprintf(stderr, " ?");  // a system or driver DLL
    }
  }
  std::fprintf(stderr, "\n");
  std::fflush(stderr);
}

void printFrames(const CONTEXT& context) {
  DWORD64 frames[kMaxFrames];
  printFrames(frames, walkFrames(context, frames));
}

wchar_t g_dumpDir[1024];  // empty: no dumps yet
bool g_dialog = false;
HWND g_window = nullptr;
std::atomic<bool> g_crashing{false};

struct DumpJob {
  EXCEPTION_POINTERS* info;
  DWORD threadId;
  const wchar_t* path;
  bool written;
};

// Only the .exe's globals (the port's and the game's, about a megabyte): the graphics DLLs' would make a dump 30 MB.
BOOL CALLBACK dumpFilter(void*, const PMINIDUMP_CALLBACK_INPUT input, PMINIDUMP_CALLBACK_OUTPUT output) {
  if (input->CallbackType == ModuleCallback &&
      input->Module.BaseOfImage != reinterpret_cast<ULONG64>(&__ImageBase)) {
    output->ModuleWriteFlags &= ~ModuleWriteDataSeg;
  }
  return TRUE;
}

// On a thread of its own, as MiniDumpWriteDump's documentation asks: the crashed thread's stack may be nearly gone.
DWORD WINAPI writeDump(void* param) {
  auto& job = *static_cast<DumpJob*>(param);
  HANDLE file = CreateFileW(job.path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    return 0;
  }
  MINIDUMP_EXCEPTION_INFORMATION exception{job.threadId, job.info, FALSE};
  // Every thread's stack and registers, what their stacks point to, and the .exe's globals (dumpFilter). Not the
  // heap or game memory, so dumps stay small.
  const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithDataSegs |
                                               MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
  MINIDUMP_CALLBACK_INFORMATION callback{dumpFilter, nullptr};
  job.written = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, type, &exception, nullptr,
                                  &callback) != FALSE;
  CloseHandle(file);
  if (!job.written) {
    DeleteFileW(job.path);
  }
  return 0;
}

// The dump, the log flushed, and the message. The first crashing thread reports; any other waits for the end.
void report(EXCEPTION_POINTERS* info) {
  if (g_crashing.exchange(true)) {
    Sleep(INFINITE);
  }
  if (g_dumpDir[0] == L'\0') {
    return;
  }
  SYSTEMTIME now;
  GetLocalTime(&now);
  wchar_t dumpName[64];
  std::swprintf(dumpName, 64, L"crash-%04u%02u%02u-%02u%02u%02u.dmp", now.wYear, now.wMonth, now.wDay, now.wHour,
                now.wMinute, now.wSecond);
  wchar_t dumpPath[1100];
  std::swprintf(dumpPath, 1100, L"%ls\\%ls", g_dumpDir, dumpName);
  DumpJob job{info, GetCurrentThreadId(), dumpPath, false};
  if (HANDLE thread = CreateThread(nullptr, 256 * 1024, writeDump, &job, 0, nullptr)) {
    WaitForSingleObject(thread, 30000);
    CloseHandle(thread);
  }
  char dir[2048];
  WideCharToMultiByte(CP_UTF8, 0, g_dumpDir, -1, dir, sizeof dir, nullptr, nullptr);
  char name[64];
  WideCharToMultiByte(CP_UTF8, 0, dumpName, -1, name, sizeof name, nullptr, nullptr);
  if (job.written) {
    std::fprintf(stderr, "crash dump: %s\\%s\n", dir, name);
  } else {
    std::fprintf(stderr, "couldn't write a crash dump (error %lu)\n", GetLastError());
  }
  std::fprintf(stderr, "log: %s\\moh_frontline.log\n", dir);
  pc::flushLog(2000);
  if (!g_dialog) {
    return;
  }
  // Out of the way of the message: the cursor freed, the window minimised. Brought to the front only if the game was.
  const bool front = g_window != nullptr && GetForegroundWindow() == g_window;
  ClipCursor(nullptr);
  if (g_window != nullptr) {
    ShowWindowAsync(g_window, SW_MINIMIZE);
  }
  wchar_t message[3000];
  std::swprintf(message, 3000,
                L"Medal of Honor Frontline has crashed, sorry.\n\n"
                L"%ls in this folder:\n%ls\n\n"
                L"To report the crash, open an issue at github.com/kyleckroeger/moh-frontline-pc/issues, say what "
                L"you were doing, and attach moh_frontline.log%ls%ls%ls.\n\n"
                L"Open the folder now?",
                job.written ? L"The log and a crash dump are" : L"The log is", g_dumpDir, job.written ? L" and " : L"",
                job.written ? dumpName : L"",
                job.written ? L" (zipped: GitHub doesn't take .dmp files)" : L"");
  const UINT flags = MB_YESNO | MB_ICONERROR | MB_TOPMOST | (front ? MB_SETFOREGROUND : 0u);
  if (MessageBoxW(nullptr, message, L"Medal of Honor Frontline", flags) == IDYES) {
    ShellExecuteW(nullptr, L"open", g_dumpDir, nullptr, nullptr, SW_SHOWNORMAL);
  }
}

LONG WINAPI onException(EXCEPTION_POINTERS* info) {
  const EXCEPTION_RECORD& record = *info->ExceptionRecord;
  if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2) {
    std::fprintf(stderr, "\nAccess violation at address %p\n", reinterpret_cast<void*>(record.ExceptionInformation[1]));
  } else {
    std::fprintf(stderr, "\nException 0x%08lx\n", record.ExceptionCode);
  }
  printFrames(*info->ContextRecord);
  report(info);
  // Ended with the exception's code, as Windows would, without its own crash report on top of this one.
  TerminateProcess(GetCurrentProcess(), record.ExceptionCode);
  return EXCEPTION_CONTINUE_SEARCH;
}

void onAbort(int) {
  std::fprintf(stderr, "\nAborted\n");
  CONTEXT context;
  RtlCaptureContext(&context);
  printFrames(context);
  EXCEPTION_RECORD record{};
  record.ExceptionCode = 0x40000015;  // STATUS_FATAL_APP_EXIT, as abort() reports itself
  record.ExceptionAddress = reinterpret_cast<void*>(context.Rip);
  EXCEPTION_POINTERS info{&record, &context};
  report(&info);
  std::_Exit(3);
}

// Lockstep's stall report (pc/os.h): where a thread that never waits is, sampled a few times.
void printStalled(unsigned long threadId) {
  HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, threadId);
  if (thread == nullptr) {
    return;
  }
  for (int i = 0; i < 3; ++i) {
    if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
      CONTEXT context{};
      context.ContextFlags = CONTEXT_FULL;
      const bool got = GetThreadContext(thread, &context) != 0;
      DWORD64 frames[kMaxFrames];
      const int n = got ? walkFrames(context, frames) : 0;  // the thread stays suspended meanwhile, so its stack holds still
      ResumeThread(thread);
      // Only now: the thread may hold stderr's lock, e.g. stuck writing to a pipe nobody reads fast enough.
      if (got) {
        printFrames(frames, n);
      }
    }
    Sleep(50);
  }
  CloseHandle(thread);
}

__attribute__((constructor(101))) void install() {
  SetUnhandledExceptionFilter(onException);
  std::signal(SIGABRT, onAbort);
  pcOSSetStallHook(printStalled);
}

}  // namespace

namespace pc {

void setCrashReport(const std::filesystem::path& dir, bool dialog) {
  const std::wstring path = dir.wstring();
  std::wcsncpy(g_dumpDir, path.c_str(), std::size(g_dumpDir) - 1);
  g_dialog = dialog;
}

void setCrashWindow(void* hwnd) { g_window = static_cast<HWND>(hwnd); }

}  // namespace pc
