// Prints a backtrace when the game crashes, for bug reports. The addresses are
// offsets into the executable:
//   llvm-symbolizer --relative-address --obj=moh_frontline.exe ADDRESS...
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

void printFrames(CONTEXT context) {
  const auto base = reinterpret_cast<DWORD64>(&__ImageBase);
  const DWORD64 size = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + __ImageBase.e_lfanew)->OptionalHeader.SizeOfImage;
  std::fprintf(stderr, "backtrace:");
  for (int i = 0; i < 48 && context.Rip != 0; ++i) {
    if (context.Rip - base < size) {
      std::fprintf(stderr, " 0x%llx", static_cast<unsigned long long>(context.Rip - base));
    } else {
      std::fprintf(stderr, " ?");  // a system or driver DLL
    }
    DWORD64 imageBase = 0;
    RUNTIME_FUNCTION* function = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr);
    if (function == nullptr) {  // a leaf function: the return address is on top of the stack
      MEMORY_BASIC_INFORMATION info;
      if (VirtualQuery(reinterpret_cast<void*>(context.Rsp), &info, sizeof info) == 0 || info.State != MEM_COMMIT) {
        break;
      }
      context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
      context.Rsp += 8;
      continue;
    }
    void* handlerData = nullptr;
    DWORD64 frame = 0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, function, &context, &handlerData, &frame, nullptr);
  }
  std::fprintf(stderr, "\n");
  std::fflush(stderr);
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
      if (got) {
        printFrames(context);  // the thread stays suspended meanwhile, so its stack holds still
      }
      ResumeThread(thread);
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
