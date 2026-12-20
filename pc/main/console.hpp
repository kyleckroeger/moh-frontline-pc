// Standard output and error for a program with no console window of its own. The .exe is a Windows (GUI) program, so
// starting it from Explorer opens no console. Started from a terminal, it writes to that terminal; started with its
// output redirected (a pipe or a file, as test scripts do), it writes there, as a console program would.
#pragma once

#include <windows.h>

namespace pc {

// Call first thing in main(). Keeps the handles the process was given; where it was given none, attaches to the
// console of the process that started it, if that has one, and writes there.
void setUpConsole();

// stdout or stderr as the process had it after setUpConsole, before the log took stderr over
// (STD_OUTPUT_HANDLE, STD_ERROR_HANDLE or STD_INPUT_HANDLE): what a process started in this one's place should write to.
// Null if there is none.
HANDLE originalStdHandle(DWORD which);

// Whether output goes anywhere a person or script reads it (a console, a pipe or a file), not only the log.
bool hasOutput();

}  // namespace pc
