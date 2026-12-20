// Standard output and error for a program with no console window of its own. The .exe is a Windows (GUI) program, so
// starting it from Explorer opens no console. Started from a terminal, it writes to that terminal; started with its
// output redirected (a pipe or a file, as test scripts do), it writes there, as a console program would.
#pragma once

#include <windows.h>

namespace pc {

// Call first thing in main(). Keeps the handles the process was given; where it was given none, attaches to the
// console of the process that started it, if that has one, and writes there.
void setUpConsole();

// A copy of stdin, stdout or stderr (STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE) as setUpConsole left them,
// before the log took stderr over: where this process's output goes, and where a process started in its place should
// write. Null if there is none (or only NUL).
HANDLE originalStdHandle(DWORD which);

// Whether output goes anywhere a person or script reads it (a console, a pipe or a file), not only the log.
bool hasOutput();

}  // namespace pc
