// Tests for 32-bit game pointers (pc/game_types.h). Compiled the way game code
// will be: pc/game_prelude.h comes first. Game memory is a test buffer.

#include <pc/game_prelude.h>

#include <pc/script_ptr.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "test.hpp"

alignas(32) static unsigned char g_mem1[0x10000];
extern "C" uintptr_t OSBaseAddress = reinterpret_cast<uintptr_t>(g_mem1);

namespace {

// A loaded file as soundtable.cpp declares one: counts, then offset fields.
struct Record {
  short m_values[4];
};
struct File {
  int m_count;
  GAME_PTR32(Record) m_records;
  GAME_PTR32(Record) m_none;
};

}  // namespace

// Game memory for these tests is g_mem1 (pcGameMemorySize is set in each test).
static void useTestMemory() { pcGameMemorySize = sizeof g_mem1; }

TEST(ptr32, layout_matches_the_file) {
  CHECK(sizeof(File) == 12);
  CHECK(offsetof(File, m_records) == 4);
}

TEST(ptr32, round_trip_and_null) {
  useTestMemory();
  Record* r = reinterpret_cast<Record*>(g_mem1 + 0x100);
  GAME_PTR32(Record) p = r;
  CHECK(p.raw() == 0x100);
  CHECK(static_cast<Record*>(p) == r);
  p = nullptr;
  CHECK(p.raw() == 0 && static_cast<Record*>(p) == nullptr);
  CHECK(GAME_ADDR32(r) == 0x100);
  CHECK(GAME_FROM_ADDR32(Record, 0x100) == r);
  CHECK(GAME_FROM_ADDR32(Record, 0) == nullptr);
}

TEST(ptr32, relocates_a_loaded_file) {
  useTestMemory();
  // The file at MEM1 + 0x200 says: 2 records at file offset 12, no second table.
  File* file = reinterpret_cast<File*>(g_mem1 + 0x200);
  unsigned int offset = 12, none = 0;
  file->m_count = 2;
  std::memcpy(&file->m_records, &offset, 4);
  std::memcpy(&file->m_none, &none, 4);
  Record* records = reinterpret_cast<Record*>(g_mem1 + 0x200 + 12);
  records[1].m_values[2] = 7;

  int base = GAME_ADDR32(file);  // as the game does: int base = (int)m_file;
  offsetPtr(file->m_records, base);
  offsetPtr(file->m_none, base);
  CHECK(static_cast<Record*>(file->m_records) == records);
  CHECK(file->m_records[1].m_values[2] == 7);
  CHECK(file->m_records->m_values[0] == records[0].m_values[0]);
  CHECK(!file->m_none);
}

TEST(ptr32, outside_game_memory_aborts) {
  useTestMemory();
  static int notGameMemory;
  GAME_PTR32(int) p = &notGameMemory;
  (void)p;
}

TEST(be, fields_keep_the_file_bytes) {
  struct Raw {
    pc::BE<float> scale;
    pc::BE<short> count;
    pc::BEPtr32<Record> records;
  };
  const unsigned char bytes[12] = {0x3f, 0x80, 0, 0, 0xff, 0xfe, 0, 0, 0, 0, 0, 0x10};
  useTestMemory();
  Raw* raw = reinterpret_cast<Raw*>(g_mem1 + 0x300);
  std::memcpy(raw, bytes, sizeof bytes);
  CHECK(sizeof(Raw) == 12);
  CHECK(raw->scale == 1.0f);
  CHECK(raw->count == -2);
  raw->count += 3;
  CHECK(g_mem1[0x304] == 0 && g_mem1[0x305] == 1);
  offsetPtr(raw->records, GAME_ADDR32(raw));
  CHECK(static_cast<Record*>(raw->records) == reinterpret_cast<Record*>(g_mem1 + 0x310));
  CHECK(g_mem1[0x30a] == 0x03 && g_mem1[0x30b] == 0x10);
  CHECK(pc::readBE<unsigned int>(bytes) == 0x3f800000u);
}

TEST(script_ptr, round_trips) {
  useTestMemory();
  static int global;
  struct Event {
    pc::ScriptPtr<Record> sender;
    int damage;
  };
  CHECK(sizeof(Event) == 8);
  Record* inside = reinterpret_cast<Record*>(g_mem1 + 0x400);
  Event event = {inside, 3};
  CHECK(pc::scriptSlot(inside) == 0x400);
  CHECK(event.sender == inside);
  event.sender = nullptr;
  CHECK(!event.sender && pc::scriptSlot(nullptr) == 0);
  // A global is outside game memory: a handle, the same one each time.
  const int handle = pc::scriptSlot(&global);
  CHECK(static_cast<unsigned int>(handle) >= 0xf0000000u);
  CHECK(pc::scriptSlot(&global) == handle);
  CHECK(pc::scriptPointer<int>(handle) == &global);
  // Ints passed as void* event data come back unchanged, decoded or not.
  for (int value : {0, 1, 5, 0x300, -1, -2, -300, 0x3f800000, handle + 100})
    CHECK(pc::scriptSlot(pc::scriptPointer(value)) == value);
  CHECK(pc::scriptSlot(reinterpret_cast<void*>(static_cast<intptr_t>(-1))) == -1);
  CHECK(pc::scriptSlot(reinterpret_cast<void*>(static_cast<intptr_t>(5))) == 5);
  CHECK(pc::scriptPointer(-1) == reinterpret_cast<void*>(static_cast<intptr_t>(-1)));
}

// Game globals (this file's, which the prelude puts in .gdata and .gbss) count from those sections, which only game
// code fills; the rest of the program from its start, with the top two bits set.
static int g_zeroedGlobal;
static int g_setGlobal = 5;
static int notAGlobal() { return g_zeroedGlobal + g_setGlobal; }

TEST(stable_addr, game_globals_count_from_their_sections) {
  useTestMemory();
  const pc::GameGlobals& globals = pc::gameGlobals();
  const auto at = [](const void* p) { return reinterpret_cast<uintptr_t>(p); };
  CHECK(globals.data != nullptr && globals.bss != nullptr);
  CHECK(at(&g_setGlobal) - at(globals.data) < globals.dataSize);
  CHECK(at(&g_zeroedGlobal) - at(globals.bss) < globals.bssSize);
  CHECK(pc::stableAddr32(&g_setGlobal) == (0x80000000u | (at(&g_setGlobal) - at(globals.data))));
  CHECK(pc::stableAddr32(&g_zeroedGlobal) ==
        (0x80000000u | (globals.dataSize + at(&g_zeroedGlobal) - at(globals.bss))));
  CHECK((pc::stableAddr32(reinterpret_cast<const void*>(&notAGlobal)) & 0xC0000000u) == 0xC0000000u);
  CHECK(pc::stableAddr32(g_mem1 + 0x40) == 0x40);
  CHECK(notAGlobal() == 5);
}

// Host memory below 4 GB would be read back as ints: it stops the run.
TEST(script_ptr, low_host_memory_aborts) {
  useTestMemory();
  pc::checkScriptAddresses();  // this thread's stack and the test program: high, as Windows places them
  pc::checkScriptAddressRange("some memory", reinterpret_cast<void*>(0x10000), reinterpret_cast<void*>(0x20000));
}
