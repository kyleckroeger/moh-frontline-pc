// The out-of-line half of pc/game_types.h.

#include "os_internal.hpp"

#include <pc/game_types.h>

extern "C" unsigned int pcGameMemorySize = 24u * 1024 * 1024;

namespace pc {

void badAddr32(const void* pointer) {
  os::fatal("32-bit game pointer: %p is outside game memory (%p, %u bytes); only MEM1 addresses "
            "fit a GAME_PTR32 field",
            pointer, reinterpret_cast<const void*>(OSBaseAddress), pcGameMemorySize);
}

}  // namespace pc
