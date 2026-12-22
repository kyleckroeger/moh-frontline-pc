// The handle table behind pc/script_ptr.h: pointers outside game memory, as 32-bit values.

#include "os_internal.hpp"

#include <pc/script_ptr.h>

#include <atomic>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <windows.h>

namespace pc {

namespace {
constexpr unsigned int kFirst = 0xf0000000u;
std::vector<void*> g_targets;
std::unordered_map<const void*, unsigned int> g_indices;
}  // namespace

// Only game threads run scripts, one at a time, so the table needs no lock. It holds one entry
// per distinct address (globals, mostly), so it stays small.
int scriptHandle(const void* pointer) {
  const auto [it, added] = g_indices.try_emplace(pointer, static_cast<unsigned int>(g_targets.size()));
  if (added) {
    if (g_targets.size() >= 0x0f000000u)
      os::fatal("script pointers: too many pointers outside game memory");
    g_targets.push_back(const_cast<void*>(pointer));
  }
  return static_cast<int>(kFirst + it->second);
}

// A value past the table is an int (a small negative number), not a handle.
void* scriptHandleTarget(unsigned int slot) {
  const unsigned int index = slot - kFirst;
  if (index < g_targets.size())
    return g_targets[index];
  return reinterpret_cast<void*>(static_cast<intptr_t>(static_cast<int>(slot)));
}

void checkScriptAddressRange(const char* what, const void* begin, const void* end) {
  const uintptr_t low = reinterpret_cast<uintptr_t>(begin);
  const uintptr_t high = reinterpret_cast<uintptr_t>(end);
  const bool inGameMemory = low >= OSBaseAddress && high <= OSBaseAddress + pcGameMemorySize;
  if (low <= 0xffffffffu && !inGameMemory)
    os::fatal("%s is at %p-%p, below 4 GB: script slots would take pointers into it for ints "
              "(pc/script_ptr.h)",
              what, begin, end);
}

void checkScriptAddresses() {
  // Once per stack: a thread's, or the fiber the game's main() runs on (pc/main/inplace_restart.cpp), new at each
  // in-place restart.
  thread_local const void* checked = nullptr;
  const void* base = reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase;
  if (checked == base)
    return;
  checked = base;
  // The stack's whole reservation: from its allocation base up to the TEB's stack base.
  MEMORY_BASIC_INFORMATION stack{};
  VirtualQuery(&stack, &stack, sizeof stack);
  checkScriptAddressRange("a game thread's stack", stack.AllocationBase,
                          reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase);
  static std::atomic_bool imageChecked = false;
  if (!imageChecked.exchange(true)) {
    const auto* image = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + dos->e_lfanew);
    checkScriptAddressRange("the program's image", image, image + nt->OptionalHeader.SizeOfImage);
  }
}

}  // namespace pc

// pc/reboot.h: the table starts empty, as in a new process: the game keeps the handles in its memory.
void pc::os::rebootScriptHandles() {
  g_targets.clear();
  g_indices.clear();
}
