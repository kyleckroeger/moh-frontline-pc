// The game's operator new and delete under the names pc/game_prelude.h gives them, for the tests
// that include it without the game's memory.cpp.

#include <cstdlib>

extern "C" {
void* pcGameNew(size_t size) { return std::malloc(size); }
void* pcGameNewArray(size_t size) { return std::malloc(size); }
void pcGameDelete(void* memory) { std::free(memory); }
void pcGameDeleteArray(void* memory) { std::free(memory); }
}
