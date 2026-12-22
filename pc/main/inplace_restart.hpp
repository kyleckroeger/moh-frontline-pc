// The in-place restart: at a level's end the game's program starts again in this process.
//
// On the GameCube a level's end loads the next program from the disc over the running one, which starts from nothing
// and finds the shell's state in a block of memory the loader keeps (restart.hpp). The port did that by starting a new
// process (--restart-mode process); that one shows a new window and takes the focus again. In place, the window, the
// graphics device, the sound output, the settings and the overlay stay, and the game's own state goes back to exactly
// what a new process has as main() starts:
//
// - The game runs on a fiber of the main thread. A restart switches back to the main fiber and deletes the game's,
//   with its stack: nothing on it is unwound, as nothing is when a process ends.
// - Game memory (MEM1), the game's globals (.gdata and .gbss) and the port's statics in game code (.pchost,
//   PC_HOST_STATIC) are put back from a copy taken as main() first started, before any game code ran.
// - The PC SDK (pc/reboot.h) and what Aurora keeps for it (the arena, the OS heaps, ARAM, the memory cards) go back to
//   how they were then; the game's other threads are abandoned, and their host threads end.
// - The port's own state that follows the game (MSL's rand, the scripted input, the menus' mouse, the level events of
//   test runs and so on) goes back too, each module the way its new process would have it (rebootHostState).
//
// The restart block (restart.cpp) stays where it is, as the GameCube's stays in memory.
#pragma once

namespace pc {

// Runs the game's main() on the game fiber, and again after each in-place restart; returns what main() returned.
int runGame(int (*gameMain)());

// Whether a level's end restarts in place (--restart-mode); with process, it starts a new process (restart.cpp).
void setRestartInPlace(bool inPlace);
// Whether this one can: in place is chosen, and the call is on the game's main thread, outside an interrupt handler.
// Otherwise (a reset from another game thread, say) the restart starts a new process, as before.
bool restartInPlace();
bool canRestartInPlace();

// Called on the main fiber: first, before anything is put back (what draws between frames stops using the program's
// last frame, whose textures go); then once the SDK and game memory are back as the program found them, for the
// port's own state that follows the game (main.cpp).
void setRebootHost(void (*first)(), void (*rebootHost)());

// From pcRestartGame, on the game fiber, when canRestartInPlace(): the program starts again. Doesn't return.
[[noreturn]] void restartProgramInPlace();

}  // namespace pc
