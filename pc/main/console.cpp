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

}  // namespace

void setUpConsole() {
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
    if (console) {
      g_out = GetStdHandle(STD_OUTPUT_HANDLE);
      g_err = GetStdHandle(STD_ERROR_HANDLE);
    }
  }
  if (hasOut) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
  }
  if (hasErr) {
    g_err = GetStdHandle(STD_ERROR_HANDLE);
  }
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
  g_in = usable(in) ? in : nullptr;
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
