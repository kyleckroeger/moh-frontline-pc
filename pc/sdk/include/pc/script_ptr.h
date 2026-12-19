#ifndef PC_SCRIPT_PTR_H
#define PC_SCRIPT_PTR_H

/* Pointers in 32-bit script slots. Both script machines (the behaviour scripts' and the
 * shell's) work on 4-byte slots that hold an int, a float or a pointer, and scripts read
 * engine records word by word, so a pointer there must fit in 32 bits whatever it points to.
 *
 *   inside game memory (MEM1)    its distance from OSBaseAddress, as in Ptr32
 *   anywhere else (globals, ...) a handle, 0xF0000000 + index in a table that only grows
 *   an int kept in a pointer     the int itself ((void*)5 is 5, (void*)-1 is -1)
 *
 * The engine passes ints and pointers through the same void* event argument, so the
 * conversion also has to survive the wrong guess: any 32-bit value decoded to a pointer
 * encodes to the same value again. A host pointer below 4 GB would be taken for an int, so
 * the host memory game code points into must lie above it: the program's image and the stack
 * of every host thread that runs game code are checked (checkScriptAddresses), and the run
 * stops with a message if one doesn't. Windows places them high (ASLR); game memory itself
 * can be anywhere, as offsets are used for it. */

#include <pc/game_types.h>

#ifdef __cplusplus

namespace pc {

int scriptHandle(const void* pointer);       // pc/sdk/os/script_ptr.cpp
void* scriptHandleTarget(unsigned int slot);

/* Stops the run if [begin, end) reaches below 4 GB outside game memory: script slots would
 * take such addresses for ints. what names the memory in the message. */
void checkScriptAddressRange(const char* what, const void* begin, const void* end);

/* The same for the calling host thread's stack and the program's image, once each. Game
 * threads call it as they start, and interrupt handlers before they run. */
void checkScriptAddresses();

/* A pointer as a script slot. */
inline int scriptSlot(const void* pointer) {
  const __UINTPTR_TYPE__ value = reinterpret_cast<__UINTPTR_TYPE__>(pointer);
  const __UINTPTR_TYPE__ distance = value - OSBaseAddress;
  if (distance - 1 < pcGameMemorySize - 1u)
    return static_cast<int>(distance);
  if (value <= 0xffffffffu || value >= ~static_cast<__UINTPTR_TYPE__>(0x7fffffff))
    return static_cast<int>(value);
  return scriptHandle(pointer);
}

/* A script slot as a pointer. */
template <class T = void>
inline T* scriptPointer(int slot) {
  const unsigned int value = static_cast<unsigned int>(slot);
  if (value == 0)
    return nullptr;
  if (value < pcGameMemorySize)
    return reinterpret_cast<T*>(OSBaseAddress + value);
  if (value >= 0xf0000000u)
    return static_cast<T*>(scriptHandleTarget(value));
  return reinterpret_cast<T*>(static_cast<__INTPTR_TYPE__>(slot));  // an int, as (T*)slot
}

/* A pointer stored in a script slot, or in a record that scripts read by word. Reads and
 * writes like T*, as Ptr32 does. */
template <class T>
class ScriptPtr {
public:
  ScriptPtr() = default;
  ScriptPtr(T* pointer) : m_slot(scriptSlot(pointer)) {}
  ScriptPtr& operator=(T* pointer) {
    m_slot = scriptSlot(pointer);
    return *this;
  }
  operator T*() const { return scriptPointer<T>(m_slot); }
  T* operator->() const { return *this; }

private:
  int m_slot;
};

static_assert(sizeof(ScriptPtr<int>) == 4, "a script slot is 4 bytes");

/* The same in a big-endian slot: the shell's screen scripts (UISParam_t), whose pointers
 * reach both their stack and the raw screen file, so both hold big-endian words. */
template <class T>
class BEScriptPtr {
public:
  BEScriptPtr() = default;
  BEScriptPtr(T* pointer) : m_slot(scriptSlot(pointer)) {}
  BEScriptPtr& operator=(T* pointer) {
    m_slot = scriptSlot(pointer);
    return *this;
  }
  operator T*() const { return scriptPointer<T>(m_slot); }
  template <class U>
  explicit operator U*() const {
    return reinterpret_cast<U*>(scriptPointer<T>(m_slot));
  }
  T* operator->() const { return *this; }

private:
  BE<int> m_slot;
};

static_assert(sizeof(BEScriptPtr<int>) == 4, "a script slot is 4 bytes");

/* A function pointer in a slot: always a handle. */
template <class F>
inline unsigned int scriptCodeSlot(F* function) {
  return static_cast<unsigned int>(scriptHandle(reinterpret_cast<const void*>(function)));
}
template <class F>
inline F scriptCode(unsigned int slot) {
  return reinterpret_cast<F>(scriptHandleTarget(slot));
}

}  // namespace pc

#endif
#endif
