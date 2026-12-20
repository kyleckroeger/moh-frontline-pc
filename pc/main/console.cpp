#include "console.hpp"

#include <cstdio>
#include <fcntl.h>
#include <io.h>

namespace pc {
namespace {

HANDLE g_in = nullptr;
HANDLE g_out = nullptr;
HANDLE g_err = nullptr;

// A handle the process can write to: a console, a pipe or a file. A Windows program started from Explorer has none.
bool usable(HANDLE handle) {
  return handle != nullptr && handle != INVALID_HANDLE_VALUE && GetFileType(handle) != FILE_TYPE_UNKNOWN;
}

// Gives stdout or stderr somewhere to go: the attached console, or else NUL. A Windows program started without
// handles has streams that the C runtime has marked as having no file at all, on which every write fails, so the log
// (which takes stderr over by its file descriptor) would get nothing. freopen gives the stream a real one.
void reopen(DWORD which, std::FILE* stream, bool console) {
  if (std::freopen(console ? "CONOUT$" : "NUL", "w", stream) == nullptr) {
    return;
  }
  SetStdHandle(which, reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stream))));
}

// A copy of the handle of its own, which stays open whatever later happens to the descriptor it came from (the log's
// _dup2 onto stderr's closes the handle that was there).
HANDLE keep(HANDLE handle) {
  HANDLE copy = nullptr;
  if (!usable(handle) ||
      !DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
    return nullptr;
  }
  return copy;
}

}  // namespace

void setUpConsole() {
  static bool done = false;  // vc_runtime.cpp may have called it already
  if (done) {
    return;
  }
  done = true;
  const bool hasOut = usable(GetStdHandle(STD_OUTPUT_HANDLE));
  const bool hasErr = usable(GetStdHandle(STD_ERROR_HANDLE));
  if (!hasOut || !hasErr) {
    // Started from a terminal (PowerShell, cmd): no handles of its own, so write to the terminal's console. Its
    // prompt has come back already, since a terminal doesn't wait for a Windows program; the output appears after it.
    const bool console = AttachConsole(ATTACH_PARENT_PROCESS) != 0;
    if (!hasOut) {
      reopen(STD_OUTPUT_HANDLE, stdout, console);
    }
    if (!hasErr) {
      reopen(STD_ERROR_HANDLE, stderr, console);
    }
    if (!console) {  // NUL is nowhere a person or script reads
      g_out = hasOut ? keep(GetStdHandle(STD_OUTPUT_HANDLE)) : nullptr;
      g_err = hasErr ? keep(GetStdHandle(STD_ERROR_HANDLE)) : nullptr;
      g_in = keep(GetStdHandle(STD_INPUT_HANDLE));
      return;
    }
  }
  g_out = keep(GetStdHandle(STD_OUTPUT_HANDLE));
  g_err = keep(GetStdHandle(STD_ERROR_HANDLE));
  g_in = keep(GetStdHandle(STD_INPUT_HANDLE));
}

HANDLE originalStdHandle(DWORD which) {
  switch (which) {
    case STD_INPUT_HANDLE:
      return g_in;
    case STD_OUTPUT_HANDLE:
      return g_out;
    case STD_ERROR_HANDLE:
      return g_err;
    default:
      return nullptr;
  }
}

bool hasOutput() { return g_err != nullptr || g_out != nullptr; }

}  // namespace pc
