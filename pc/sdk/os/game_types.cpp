// The out-of-line half of pc/game_types.h.

#include "os_internal.hpp"

#include <pc/game_types.h>

#include <cstring>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

extern "C" unsigned int pcGameMemorySize = 24u * 1024 * 1024;
extern "C" IMAGE_DOS_HEADER __ImageBase;  // the linker's: the program's first byte

namespace pc {

void badAddr32(const void* pointer) {
  os::fatal("32-bit game pointer: %p is outside game memory (%p, %u bytes); only MEM1 addresses "
            "fit a GAME_PTR32 field",
            pointer, reinterpret_cast<const void*>(OSBaseAddress), pcGameMemorySize);
}

namespace {

GameGlobals findGameGlobals() {
  auto* image = reinterpret_cast<unsigned char*>(&__ImageBase);
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + __ImageBase.e_lfanew);
  const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
  GameGlobals globals{};
  for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
    char name[9] = {};
    std::memcpy(name, section->Name, 8);
    if (std::strcmp(name, ".gdata") == 0) {
      globals.data = image + section->VirtualAddress;
      globals.dataSize = section->Misc.VirtualSize;
    } else if (std::strcmp(name, ".gbss") == 0) {
      globals.bss = image + section->VirtualAddress;
      globals.bssSize = section->Misc.VirtualSize;
    }
  }
  return globals;
}

}  // namespace

const GameGlobals& gameGlobals() {
  static const GameGlobals globals = findGameGlobals();
  return globals;
}

unsigned int stableImageAddr32(const void* pointer) {
  const GameGlobals& globals = gameGlobals();
  const auto value = reinterpret_cast<__UINTPTR_TYPE__>(pointer);
  const auto data = reinterpret_cast<__UINTPTR_TYPE__>(globals.data);
  const auto bss = reinterpret_cast<__UINTPTR_TYPE__>(globals.bss);
  if (value - data < globals.dataSize)
    return 0x80000000u | static_cast<unsigned int>(value - data);
  if (value - bss < globals.bssSize)
    return 0x80000000u | static_cast<unsigned int>(globals.dataSize + (value - bss));
  const auto image = reinterpret_cast<__UINTPTR_TYPE__>(&__ImageBase);
  if (value - image < 0x40000000u)
    return 0xC0000000u | static_cast<unsigned int>(value - image);
  return static_cast<unsigned int>(value);
}

}  // namespace pc
