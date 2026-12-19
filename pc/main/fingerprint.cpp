#include "fingerprint.hpp"

#include "game_memory.hpp"

#include <dolphin/os.h>
#include <pc/game_types.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace pc {

namespace {

// Game state is game memory (MEM1) and the game's globals (.gdata and .gbss, pc/game_prelude.h). Host-side code keeps
// full 64-bit pointers in both (SDK and Aurora objects, C++ vtables, callbacks, the heap's links), and where things
// land differs from run to run and from build to build. So state is hashed as a normalized copy, a 64 KB block at a
// time. 8 bytes at any 4-byte boundary of a block whose upper half could be one count as a pointer:
//  - into game memory: its offset there;
//  - into the game's globals: its offset there, which only game code changes;
//  - into the rest of the program, by what it points to, so that a build that moves code and data around, but plays
//    the same, gives the same fingerprint (imagePointer): a symbol's name, or a constant's bytes;
//  - anything else, at an 8-byte boundary (above 4 GB, below the top of user space, 8-byte aligned): the order in
//    which that value first appears in the block.
// Data can pass for a pointer too. Game memory is at the same address every run (game_memory.cpp) and the program
// far above 4 GB (ASLR), so data that passes for one does so every run, and very rarely at that.
constexpr size_t kBlock = 64u * 1024;
constexpr size_t kBlocks = kGameMemory / kBlock;
constexpr size_t kGroup = 4u * 1024 * 1024;  // the line shows a short hash per 4 MB of game memory
constexpr size_t kPage = 4096;

std::FILE* g_file = nullptr;
std::vector<int> g_dumpFrames;
std::string g_dumpPrefix;
bool g_full = false;  // hash all of game memory every frame, not only what was written

uintptr_t g_imageBase = 0;
uintptr_t g_imageEnd = 0;
uintptr_t g_rdata = 0;
uintptr_t g_rdataEnd = 0;
GameGlobals g_globals{};

// The program's symbols, by address: the address and a 24-bit hash of the name.
std::vector<uintptr_t> g_symbolAddress;
std::vector<uint32_t> g_symbolName;
// The addresses in .rdata that hold a pointer (the .exe's base relocations): virtual tables, type records, tables of
// pointers.
std::vector<uintptr_t> g_rdataPointers;

uint64_t g_blockHash[kBlocks];
bool g_haveBlocks = false;
std::vector<void*> g_written(kGameMemory / kPage);
std::unordered_map<uint64_t, uint64_t> g_seen;
unsigned char g_scratch[kBlock];

uint32_t fnv1a(const char* s, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; ++i) {
    h = (h ^ static_cast<unsigned char>(s[i])) * 16777619u;
  }
  return h;
}

// The .exe's COFF symbol table (kept when its debug info is split off, CMakeLists.txt), read from the file: it
// isn't loaded with the program.
void loadSymbols(const IMAGE_NT_HEADERS* nt) {
  const DWORD tableAt = nt->FileHeader.PointerToSymbolTable;
  const DWORD count = nt->FileHeader.NumberOfSymbols;
  if (tableAt == 0 || count == 0) {
    std::fprintf(stderr, "the .exe has no symbol table: fingerprints differ between builds\n");
    return;
  }
  wchar_t path[MAX_PATH * 2];
  if (GetModuleFileNameW(nullptr, path, MAX_PATH * 2) == 0) {
    return;
  }
  std::FILE* f = _wfopen(path, L"rb");
  if (f == nullptr) {
    return;
  }
  std::vector<unsigned char> table(static_cast<size_t>(count) * IMAGE_SIZEOF_SYMBOL + 4);
  uint32_t stringsSize = 0;
  if (std::fseek(f, static_cast<long>(tableAt), SEEK_SET) != 0 ||
      std::fread(table.data(), 1, table.size(), f) != table.size()) {
    std::fclose(f);
    return;
  }
  std::memcpy(&stringsSize, table.data() + count * IMAGE_SIZEOF_SYMBOL, 4);
  std::vector<char> strings(std::max<uint32_t>(stringsSize, 4) + 1, '\0');
  if (stringsSize > 4 && std::fread(strings.data() + 4, 1, stringsSize - 4, f) != stringsSize - 4) {
    std::fclose(f);
    return;
  }
  std::fclose(f);
  const IMAGE_SECTION_HEADER* sections = IMAGE_FIRST_SECTION(nt);
  struct Symbol {
    uintptr_t address;
    std::string name;
  };
  std::vector<Symbol> symbols;
  for (DWORD i = 0; i < count; ++i) {
    IMAGE_SYMBOL s;
    std::memcpy(&s, table.data() + i * IMAGE_SIZEOF_SYMBOL, IMAGE_SIZEOF_SYMBOL);
    const DWORD aux = s.NumberOfAuxSymbols;
    const bool named = s.StorageClass == IMAGE_SYM_CLASS_EXTERNAL ||
                       (s.StorageClass == IMAGE_SYM_CLASS_STATIC && aux == 0);
    if (named && s.SectionNumber > 0 && s.SectionNumber <= nt->FileHeader.NumberOfSections) {
      std::string name;
      if (s.N.Name.Short != 0) {
        name.assign(reinterpret_cast<const char*>(s.N.ShortName), strnlen(reinterpret_cast<const char*>(s.N.ShortName), 8));
      } else if (s.N.Name.Long < strings.size()) {
        name = strings.data() + s.N.Name.Long;
      }
      // lld's names for unnamed data ($R...) are numbered in link order, and section names aren't symbols.
      if (!name.empty() && name[0] != '$' && name[0] != '.') {
        symbols.push_back({g_imageBase + sections[s.SectionNumber - 1].VirtualAddress + s.Value, std::move(name)});
      }
    }
    i += aux;
  }
  // Several names for one address: the first by name, the same in every build that has them all.
  std::sort(symbols.begin(), symbols.end(), [](const Symbol& a, const Symbol& b) {
    return a.address != b.address ? a.address < b.address : a.name < b.name;
  });
  for (const Symbol& s : symbols) {
    if (!g_symbolAddress.empty() && g_symbolAddress.back() == s.address) {
      continue;
    }
    g_symbolAddress.push_back(s.address);
    g_symbolName.push_back(fnv1a(s.name.data(), s.name.size()) & 0xFFFFFF);
  }
}

// The .exe's base relocations, kept in memory with it: where it holds absolute addresses.
void loadRdataPointers(const IMAGE_NT_HEADERS* nt) {
  const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
  const auto* at = reinterpret_cast<const unsigned char*>(g_imageBase + dir.VirtualAddress);
  const unsigned char* end = at + dir.Size;
  while (dir.VirtualAddress != 0 && at + sizeof(IMAGE_BASE_RELOCATION) <= end) {
    const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(at);
    if (block->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) {
      break;
    }
    const auto* entry = reinterpret_cast<const uint16_t*>(block + 1);
    const size_t entries = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / 2;
    for (size_t i = 0; i < entries; ++i) {
      const uintptr_t p = g_imageBase + block->VirtualAddress + (entry[i] & 0xFFF);
      if ((entry[i] >> 12) == IMAGE_REL_BASED_DIR64 && p >= g_rdata && p < g_rdataEnd) {
        g_rdataPointers.push_back(p);
      }
    }
    at += block->SizeOfBlock;
  }
  std::sort(g_rdataPointers.begin(), g_rdataPointers.end());
}

// The pointer in .rdata at or after p, or the end of .rdata.
uintptr_t nextRdataPointer(uintptr_t p) {
  const auto at = std::lower_bound(g_rdataPointers.begin(), g_rdataPointers.end(), p);
  return at == g_rdataPointers.end() ? g_rdataEnd : *at;
}

// A pointer into the program as a value that only depends on what it points to. In order:
//  - into the game's globals: its offset there, which only game code changes;
//  - to a symbol: its name;
//  - into .rdata, to anything but a pointer stored there: the bytes from there to a NUL (at most 1 KB, and never
//    into a stored pointer, whose value is the build's). Most of .rdata has no symbols: string literals (named by
//    their text, "" too) and other unnamed constants, so the nearest symbol before them, and the offset from it,
//    change whenever a constant is added before them, anywhere in the file;
//  - anything else (into a function, a virtual table or the port's data): the nearest symbol before it and the
//    offset from it, which change only when that function or object does.
uint64_t imagePointer(uint64_t v) {
  const uintptr_t data = reinterpret_cast<uintptr_t>(g_globals.data);
  const uintptr_t bss = reinterpret_cast<uintptr_t>(g_globals.bss);
  if (v - data < g_globals.dataSize) {
    return (v - data) ^ 0x5A5C000000000000ull;
  }
  if (v - bss < g_globals.bssSize) {
    return (g_globals.dataSize + (v - bss)) ^ 0x5A5C000000000000ull;
  }
  const auto at = std::upper_bound(g_symbolAddress.begin(), g_symbolAddress.end(), v);
  const bool exact = at != g_symbolAddress.begin() && at[-1] == v;
  if (!exact && v >= g_rdata && v < g_rdataEnd) {
    const uintptr_t pointer = nextRdataPointer(v > g_rdata + 7 ? v - 7 : g_rdata);
    if (pointer > v || pointer + 8 <= v) {  // not inside a stored pointer
      const uintptr_t limit = std::min<uintptr_t>({nextRdataPointer(v), v + 1024, g_rdataEnd});
      const char* s = reinterpret_cast<const char*>(v);
      const size_t length = strnlen(s, limit - v);
      return fnv1a(s, length) ^ 0x5A5B000000000000ull;
    }
  }
  if (at == g_symbolAddress.begin()) {
    return (v - g_imageBase) ^ 0x5A5A000000000000ull;
  }
  const size_t i = static_cast<size_t>(at - g_symbolAddress.begin()) - 1;
  return (static_cast<uint64_t>(g_symbolName[i]) << 24 | ((v - g_symbolAddress[i]) & 0xFFFFFF)) ^
         0x5A5A000000000000ull;
}

// Copies [p, p + size) to out, pointers normalized.
void normalize(const unsigned char* p, size_t size, unsigned char* out) {
  std::memcpy(out, p, size);
  if (!g_seen.empty()) {
    g_seen.clear();
  }
  const uint64_t base = OSBaseAddress;
  for (size_t i = 0; i + 8 <= size;) {
    uint32_t high;
    std::memcpy(&high, p + i + 4, 4);
    if (high - 1 >= 0x7FFFu) {  // not between 4 GB and the top of user space
      i += 4;
      continue;
    }
    uint64_t v;
    std::memcpy(&v, p + i, 8);
    uint64_t value;
    if (v - base < kGameMemory) {
      value = (v - base) ^ 0xA5A5000000000000ull;
    } else if (v - g_imageBase < g_imageEnd - g_imageBase) {
      value = imagePointer(v);
    } else if ((i & 7) == 0 && (v & 7) == 0) {
      value = g_seen.try_emplace(v, g_seen.size()).first->second ^ 0xC3C3000000000000ull;
    } else {
      i += 4;
      continue;
    }
    std::memcpy(out + i, &value, 8);
    i += 8;
  }
}

uint64_t hashBlock(const unsigned char* p, size_t size) {
  uint64_t h = 0x9E3779B97F4A7C15ull ^ size;
  size_t i = 0;
  for (; i + 8 <= size; i += 8) {
    uint64_t v;
    std::memcpy(&v, p + i, 8);
    h = (h ^ v) * 0xFF51AFD7ED558CCDull;
    h ^= h >> 32;
  }
  for (; i < size; ++i) {
    h = (h ^ p[i]) * 0xFF51AFD7ED558CCDull;
    h ^= h >> 32;
  }
  return h;
}

uint64_t combine(uint64_t h, uint64_t v) { return (h ^ v) * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull; }

// Updates the hashes of the blocks of game memory written since the last frame (all of them the first time, or
// with --fingerprint-full).
void hashGameMemory() {
  const auto* memory = reinterpret_cast<const unsigned char*>(OSBaseAddress);
  bool dirty[kBlocks];
  const bool all = !g_haveBlocks || g_full || !gameMemoryWriteWatched();
  std::fill(dirty, dirty + kBlocks, all);
  ULONG_PTR count = g_written.size();
  DWORD pageSize = 0;
  if (gameMemoryWriteWatched()) {
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, const_cast<unsigned char*>(memory), kGameMemory, g_written.data(),
                      &count, &pageSize) != 0) {
      std::fill(dirty, dirty + kBlocks, true);
    } else if (!all) {
      for (ULONG_PTR i = 0; i < count; ++i) {
        dirty[(static_cast<const unsigned char*>(g_written[i]) - memory) / kBlock] = true;
      }
    }
  }
  for (size_t b = 0; b < kBlocks; ++b) {
    if (dirty[b]) {
      normalize(memory + b * kBlock, kBlock, g_scratch);
      g_blockHash[b] = hashBlock(g_scratch, kBlock);
    }
  }
  g_haveBlocks = true;
}

// The globals, all of them every frame: they're small.
uint64_t hashGlobals(unsigned char* section, size_t size, std::vector<unsigned char>* copy) {
  if (copy != nullptr) {
    copy->resize(size);
  }
  uint64_t h = 0;
  for (size_t at = 0; at < size; at += kBlock) {
    const size_t n = std::min(kBlock, size - at);
    normalize(section + at, n, g_scratch);
    h = combine(h, hashBlock(g_scratch, n));
    if (copy != nullptr) {
      std::memcpy(copy->data() + at, g_scratch, n);
    }
  }
  return h;
}

void writeFile(const std::string& path, const void* data, size_t size) {
  if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
    std::fwrite(data, 1, size, f);
    std::fclose(f);
  }
}

}  // namespace

void initFingerprint(const std::string& path, bool append, const std::string& dump, bool full) {
  g_full = full;
  const auto* image = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
  const auto* nt =
      reinterpret_cast<const IMAGE_NT_HEADERS*>(image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
  g_imageBase = reinterpret_cast<uintptr_t>(image);
  g_imageEnd = g_imageBase + nt->OptionalHeader.SizeOfImage;
  g_globals = gameGlobals();
  if (path.empty() && dump.empty()) {
    return;
  }
  if (!gameMemoryAtFixedAddress()) {
    std::fprintf(stderr, "game memory isn't at its usual address: fingerprints may differ from other runs'\n");
  }
  const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
  for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
    if (std::strncmp(reinterpret_cast<const char*>(section->Name), ".rdata", 8) == 0) {
      g_rdata = g_imageBase + section->VirtualAddress;
      g_rdataEnd = g_rdata + section->Misc.VirtualSize;
    }
  }
  loadSymbols(nt);
  loadRdataPointers(nt);
  if (!path.empty()) {
    g_file = std::fopen(path.c_str(), append ? "a" : "w");
    if (g_file == nullptr) {
      std::fprintf(stderr, "can't write %s\n", path.c_str());
    }
  }
  // FRAME+FRAME...,PREFIX
  const size_t comma = dump.find(',');
  if (comma != std::string::npos) {
    g_dumpPrefix = dump.substr(comma + 1);
    for (const char* s = dump.c_str(); *s != ',';) {
      g_dumpFrames.push_back(std::atoi(s));
      while (*s != '+' && *s != ',') {
        ++s;
      }
      if (*s == '+') {
        ++s;
      }
    }
  }
}

void writeFingerprint(int frame) {
  const bool dump = std::find(g_dumpFrames.begin(), g_dumpFrames.end(), frame) != g_dumpFrames.end();
  if (g_file == nullptr && !dump) {
    return;
  }
  hashGameMemory();
  std::vector<unsigned char> data, bss;
  const uint64_t dataHash = hashGlobals(g_globals.data, g_globals.dataSize, dump ? &data : nullptr);
  const uint64_t bssHash = hashGlobals(g_globals.bss, g_globals.bssSize, dump ? &bss : nullptr);
  if (dump) {
    std::vector<unsigned char> memory(kGameMemory);
    for (size_t b = 0; b < kBlocks; ++b) {
      normalize(reinterpret_cast<const unsigned char*>(OSBaseAddress) + b * kBlock, kBlock, memory.data() + b * kBlock);
    }
    writeFile(g_dumpPrefix + std::to_string(frame) + ".bin", memory.data(), memory.size());
    writeFile(g_dumpPrefix + std::to_string(frame) + ".gdata.bin", data.data(), data.size());
    writeFile(g_dumpPrefix + std::to_string(frame) + ".gbss.bin", bss.data(), bss.size());
  }
  if (g_file == nullptr) {
    return;
  }
  uint64_t groups[kGameMemory / kGroup];
  uint64_t memoryHash = 0;
  for (size_t g = 0; g < kGameMemory / kGroup; ++g) {
    groups[g] = 0;
    for (size_t b = g * (kGroup / kBlock); b < (g + 1) * (kGroup / kBlock); ++b) {
      groups[g] = combine(groups[g], g_blockHash[b]);
    }
    memoryHash = combine(memoryHash, groups[g]);
  }
  const uint64_t globalsHash = combine(dataHash, bssHash);
  const uint64_t all = combine(memoryHash, globalsHash);
  std::fprintf(g_file, "%d %016llx %016llx %016llx", frame, static_cast<unsigned long long>(all),
               static_cast<unsigned long long>(memoryHash), static_cast<unsigned long long>(globalsHash));
  for (const uint64_t g : groups) {
    std::fprintf(g_file, " %04llx", static_cast<unsigned long long>(g & 0xFFFF));
  }
  std::fputc('\n', g_file);
  std::fflush(g_file);
}

}  // namespace pc
