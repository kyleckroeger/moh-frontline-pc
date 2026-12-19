#ifndef PC_GAME_TYPES_H
#define PC_GAME_TYPES_H

/* Fields of loaded game data on a 64-bit, little-endian host.
 *
 * The game uses loaded files in place, through structs whose pointer fields are 32 bits
 * wide. The decomp declares those GAME_PTR32(T) and relocates them with GAME_ADDR32 and
 * GAME_FROM_ADDR32 (its include/game/GamePtr32.h). Here a 32-bit address is the distance
 * from the start of game memory (Aurora's MEM1, OSBaseAddress), and 0 is null: the game's
 * arena starts above MEM1's first page. Every pointer stored in such a field must point
 * into game memory; debug builds check.
 *
 * Included in every game file by pc/game_prelude.h; it includes nothing. */

#ifdef __cplusplus

extern "C" __UINTPTR_TYPE__ OSBaseAddress;  // Aurora, dolphin/os.h
extern "C" unsigned int pcGameMemorySize;   // MEM1's size (pc/sdk/os/game_types.cpp)

namespace pc {

typedef unsigned int Addr32;

[[noreturn]] void badAddr32(const void* pointer);  // pc/sdk/os/game_types.cpp

inline Addr32 toAddr32(const void* pointer) {
  if (!pointer)
    return 0;
  const __UINTPTR_TYPE__ distance = reinterpret_cast<__UINTPTR_TYPE__>(pointer) - OSBaseAddress;
#ifndef NDEBUG
  if (reinterpret_cast<__UINTPTR_TYPE__>(pointer) < OSBaseAddress || distance == 0 ||
      distance >= pcGameMemorySize)
    badAddr32(pointer);
#endif
  return static_cast<Addr32>(distance);
}

inline void* fromAddr32(Addr32 address) {
  return address ? reinterpret_cast<void*>(OSBaseAddress + address) : nullptr;
}

/* The game's globals, which pc/game_prelude.h puts in sections of their own: .gdata (initialised) and .gbss (zeroed).
 * Only game code adds to them, so a global's place in them changes only when game code does. Empty where there are
 * none (the SDK's tests). */
struct GameGlobals {
  unsigned char* data;
  __SIZE_TYPE__ dataSize;
  unsigned char* bss;
  __SIZE_TYPE__ bssSize;
};
const GameGlobals& gameGlobals();  // pc/sdk/os/game_types.cpp

/* stableAddr32 for a pointer outside game memory. */
unsigned int stableImageAddr32(const void* pointer);  // pc/sdk/os/game_types.cpp

/* A pointer as a 32-bit number that is the same every run, for code that hashes or orders pointers the way the
 * GameCube's fixed addresses allowed: its place in game memory; for a game global, 0x80000000 plus its place in the
 * game's globals (.gdata, then .gbss), which also stays the same in builds that change only the port's code; else
 * anything else in the program, 0xC0000000 plus its place there. Other host memory has no fixed place; it keeps its
 * low 32 bits. */
inline unsigned int stableAddr32(const void* pointer) {
  const __UINTPTR_TYPE__ p = reinterpret_cast<__UINTPTR_TYPE__>(pointer);
  if (p - OSBaseAddress < pcGameMemorySize)
    return static_cast<unsigned int>(p - OSBaseAddress);
  return stableImageAddr32(pointer);
}

template <int Size>
struct Swapped;
template <>
struct Swapped<2> {
  typedef unsigned short Word;
  static Word swap(Word w) { return __builtin_bswap16(w); }
};
template <>
struct Swapped<4> {
  typedef unsigned int Word;
  static Word swap(Word w) { return __builtin_bswap32(w); }
};
template <>
struct Swapped<8> {
  typedef unsigned long long Word;
  static Word swap(Word w) { return __builtin_bswap64(w); }
};

/* A big-endian number: the files the game doesn't byte-swap itself stay as they are on the
 * disc, and a BE field converts on each read and write. It doesn't convert to T*, so code
 * that takes its address as a plain T* fails to compile instead of reading swapped bytes. */
template <class T>
class BE {
  typedef Swapped<sizeof(T)> Swap;

public:
  BE() = default;
  BE(T value) { set(value); }
  BE& operator=(T value) {
    set(value);
    return *this;
  }
  operator T() const { return get(); }
  T get() const { return __builtin_bit_cast(T, Swap::swap(m_word)); }
  void set(T value) { m_word = Swap::swap(__builtin_bit_cast(typename Swap::Word, value)); }
  template <class U> BE& operator+=(U v) { return *this = static_cast<T>(get() + v); }
  template <class U> BE& operator-=(U v) { return *this = static_cast<T>(get() - v); }
  template <class U> BE& operator*=(U v) { return *this = static_cast<T>(get() * v); }
  template <class U> BE& operator/=(U v) { return *this = static_cast<T>(get() / v); }
  template <class U> BE& operator%=(U v) { return *this = static_cast<T>(get() % v); }
  template <class U> BE& operator|=(U v) { return *this = static_cast<T>(get() | v); }
  template <class U> BE& operator&=(U v) { return *this = static_cast<T>(get() & v); }
  T operator++(int) {
    const T old = get();
    set(static_cast<T>(old + 1));
    return old;
  }
  T operator--(int) {
    const T old = get();
    set(static_cast<T>(old - 1));
    return old;
  }

private:
  typename Swap::Word m_word;
};

/* A pointer field stored in 32 bits, in Word's byte order. It reads and writes like T* and is
 * trivially copyable, so structs that hold it keep their file layout and copy as bytes. */
template <class T, class Word = Addr32>
class Ptr32 {
public:
  Ptr32() = default;
  Ptr32(T* pointer) : m_address(toAddr32(pointer)) {}
  Ptr32& operator=(T* pointer) {
    m_address = toAddr32(pointer);
    return *this;
  }
  operator T*() const { return static_cast<T*>(fromAddr32(m_address)); }
  template <class U>
  explicit operator U*() const requires(__is_void(T)) {
    return static_cast<U*>(fromAddr32(m_address));
  }
  T* operator->() const { return *this; }
  template <class U = T>
  U& operator*() const {
    return *static_cast<U*>(*this);
  }

  Addr32 raw() const { return m_address; }
  void setRaw(Addr32 address) { m_address = address; }

private:
  Word m_address;
};

/* The same in data used as it is on the disc. */
template <class T>
using BEPtr32 = Ptr32<T, BE<Addr32>>;

static_assert(sizeof(Ptr32<int>) == 4 && sizeof(BEPtr32<void>) == 4);
static_assert(sizeof(BE<float>) == 4 && alignof(BE<float>) == 4);

/* Relocates a field that holds an offset from the file's start: adds the file's 32-bit
 * address (GAME_ADDR32), and keeps null as it is. */
template <class T, class Word>
inline void offsetPtr(Ptr32<T, Word>& field, int base) {
  if (field.raw())
    field.setRaw(field.raw() + static_cast<Addr32>(base));
}

/* A big-endian value at any address, for loose reads of file bytes. */
template <class T>
inline T readBE(const void* at) {
  BE<T> v;
  __builtin_memcpy(static_cast<void*>(&v), at, sizeof(T));
  return v;
}

}  // namespace pc

using pc::offsetPtr;

#define GAME_PTR32(T) ::pc::Ptr32<T>
#define GAME_ADDR32(pointer) (static_cast<int>(::pc::toAddr32(pointer)))
#define GAME_FROM_ADDR32(T, address) (static_cast<T*>(::pc::fromAddr32(static_cast<::pc::Addr32>(address))))

#endif

/* The files the game swaps itself (with ChangeEndian) are little-endian on the disc, which is
 * the host's order, so the decomp skips those swaps where this is defined. */
#define GAME_LITTLE_ENDIAN 1

#endif
