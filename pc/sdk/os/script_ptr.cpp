// The handle table behind pc/script_ptr.h: pointers outside game memory, as 32-bit values.

#include "os_internal.hpp"

#include <pc/script_ptr.h>

#include <unordered_map>
#include <vector>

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

}  // namespace pc
