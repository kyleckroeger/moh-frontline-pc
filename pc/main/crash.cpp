// Prints a backtrace when the game crashes, for bug reports. The addresses are
// offsets into the executable:
//   llvm-symbolizer --relative-address --obj=moh_frontline.exe ADDRESS...
// The debug info is in moh_frontline.debug, which llvm-symbolizer finds next to
// the .exe; without it the backtrace still prints, but only names the build has.
//
// Installed by a constructor, so a crash in the game's static constructors,
// which run before main(), is reported too.

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <windows.h>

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

LONG WINAPI onException(EXCEPTION_POINTERS* info) {
  const EXCEPTION_RECORD& record = *info->ExceptionRecord;
  if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2) {
    std::fprintf(stderr, "\nAccess violation at address %p\n", reinterpret_cast<void*>(record.ExceptionInformation[1]));
  } else {
    std::fprintf(stderr, "\nException 0x%08lx\n", record.ExceptionCode);
  }
  printFrames(*info->ContextRecord);
  return EXCEPTION_CONTINUE_SEARCH;  // Windows ends the program
}

void onAbort(int) {
  std::fprintf(stderr, "\nAborted\n");
  CONTEXT context;
  RtlCaptureContext(&context);
  printFrames(context);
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
