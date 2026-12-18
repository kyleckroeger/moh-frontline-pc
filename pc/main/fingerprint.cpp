#include "fingerprint.hpp"

#include "game_memory.hpp"

#include <dolphin/os.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace pc {

namespace {

constexpr size_t kBlock = 4u * 1024 * 1024;
std::FILE* g_file = nullptr;
std::vector<int> g_dumpFrames;
std::string g_dumpPrefix;

// Host-side code keeps full 64-bit pointers in game memory too (SDK and Aurora objects, C++ vtables, the heap's
// links), and where things land differs from run to run. So memory is compared in a normalized copy:
//  - 8 bytes at any 4-byte boundary that point into game memory or the program count as that offset;
//  - 8 bytes at an 8-byte boundary that could be another host pointer (above 4 GB, below the top of user space,
//    8-byte aligned) count as the order in which that value first appears.
// Two runs that differ only in where Windows put things then compare equal. Data can pass for a pointer too, and
// whether it does depends on where game memory and the program are; game memory is at the same address every run
// (game_memory.cpp), so data that passes for a pointer into it does so every run.
uintptr_t g_imageBase = 0;
uintptr_t g_imageEnd = 0;
std::unordered_map<uint64_t, uint64_t> g_seen;
std::vector<unsigned char> g_copy;

void normalize(const unsigned char* memory) {
  g_copy.resize(kGameMemory);
  g_seen.clear();
  const uint64_t base = OSBaseAddress;
  size_t i = 0;
  while (i < kGameMemory) {
    if (i + 8 <= kGameMemory) {
      uint64_t v;
      std::memcpy(&v, memory + i, 8);
      uint64_t out = v;
      bool pointer = true;
      if (v - base < kGameMemory) {
        out = (v - base) ^ 0xA5A5000000000000ull;
      } else if (v - g_imageBase < g_imageEnd - g_imageBase) {
        out = (v - g_imageBase) ^ 0x5A5A000000000000ull;
      } else if ((i & 7) == 0 && v > 0xFFFFFFFFull && v < 0x800000000000ull && (v & 7) == 0) {
        out = g_seen.try_emplace(v, g_seen.size()).first->second ^ 0xC3C3000000000000ull;
      } else {
        pointer = false;
      }
      if (pointer) {
        std::memcpy(g_copy.data() + i, &out, 8);
        i += 8;
        continue;
      }
    }
    std::memcpy(g_copy.data() + i, memory + i, 4);
    i += 4;
  }
}

uint64_t hashBlock(const unsigned char* p, size_t size) {
  uint64_t h = 0x9E3779B97F4A7C15ull ^ size;
  for (size_t i = 0; i < size; i += 8) {
    uint64_t v;
    std::memcpy(&v, p + i, 8);
    h = (h ^ v) * 0xFF51AFD7ED558CCDull;
    h ^= h >> 32;
  }
  return h;
}

}  // namespace

void initFingerprint(const std::string& path, bool append, const std::string& dump) {
  const auto* image = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
  const auto* nt =
      reinterpret_cast<const IMAGE_NT_HEADERS*>(image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
  g_imageBase = reinterpret_cast<uintptr_t>(image);
  g_imageEnd = g_imageBase + nt->OptionalHeader.SizeOfImage;
  if ((!path.empty() || !dump.empty()) && !gameMemoryAtFixedAddress()) {
    std::fprintf(stderr, "game memory isn't at its usual address: fingerprints may differ from other runs'\n");
  }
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
  normalize(reinterpret_cast<const unsigned char*>(OSBaseAddress));
  if (dump) {
    const std::string path = g_dumpPrefix + std::to_string(frame) + ".bin";
    if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
      std::fwrite(g_copy.data(), 1, g_copy.size(), f);
      std::fclose(f);
    }
  }
  if (g_file == nullptr) {
    return;
  }
  uint64_t blocks[kGameMemory / kBlock];
  uint64_t all = 0;
  for (size_t b = 0; b < kGameMemory / kBlock; ++b) {
    blocks[b] = hashBlock(g_copy.data() + b * kBlock, kBlock);
    all = (all ^ blocks[b]) * 0x9E3779B97F4A7C15ull;
  }
  std::fprintf(g_file, "%d %016llx", frame, static_cast<unsigned long long>(all));
  for (const uint64_t b : blocks) {
    std::fprintf(g_file, " %04llx", static_cast<unsigned long long>(b & 0xFFFF));
  }
  std::fputc('\n', g_file);
  std::fflush(g_file);
}

}  // namespace pc
