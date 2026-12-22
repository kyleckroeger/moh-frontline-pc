#include "game_keys.hpp"

#include "keycaps.hpp"
#include "page_prompts.hpp"

#include <SDL3/SDL_timer.h>
#include <dolphin/dvd.h>

#include <cstdio>

namespace pc {

bool readVivDirectory(const uint8_t* data, size_t size, std::vector<VivEntry>* out) {
  out->clear();
  if (size < 6 || data[0] != 0xc0 || data[1] != 0xfb) {
    return false;
  }
  const int count = data[4] << 8 | data[5];
  size_t at = 6;
  for (int i = 0; i < count; ++i) {
    if (at + 6 > size) {
      return false;
    }
    VivEntry entry;
    entry.offset = static_cast<uint32_t>(data[at] << 16 | data[at + 1] << 8 | data[at + 2]);
    entry.size = static_cast<uint32_t>(data[at + 3] << 16 | data[at + 4] << 8 | data[at + 5]);
    at += 6;
    while (at < size && data[at] != 0) {
      const char c = static_cast<char>(data[at++]);
      entry.name += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    if (at >= size) {
      return false;
    }
    ++at;
    out->push_back(std::move(entry));
  }
  return true;
}

namespace {

constexpr const char* kShellViv = "data/shell/shell.viv";  // IStudioFuncs.cpp's szShellBigFileName
constexpr int kDirectoryBytes = 64 * 1024;                 // the archive's list of files lies within this

bool readAt(DVDFileInfo* file, std::vector<uint8_t>* out, uint32_t offset, uint32_t size) {
  // The disc reads whole 32-byte blocks from 4-byte aligned offsets, as the GameCube's did.
  const uint32_t start = offset & ~3u;
  const uint32_t length = (offset - start + size + 31) & ~31u;
  std::vector<uint8_t> buffer(length);
  const s32 read = DVDReadPrio(file, buffer.data(), static_cast<s32>(length), static_cast<s32>(start), 2);
  if (read < static_cast<s32>(offset - start + size)) {
    return false;
  }
  out->assign(buffer.begin() + (offset - start), buffer.begin() + (offset - start + size));
  return true;
}

const char* load(keycaps::GameKeyArt* art) {
  DVDFileInfo file{};
  if (!DVDOpen(kShellViv, &file)) {
    return "data/shell/shell.viv isn't on the disc";
  }
  const char* problem = nullptr;
  std::vector<uint8_t> head;
  std::vector<VivEntry> entries;
  const uint32_t headSize = std::min<uint32_t>(file.length, kDirectoryBytes);
  if (!readAt(&file, &head, 0, headSize) || !readVivDirectory(head.data(), head.size(), &entries)) {
    problem = "shell.viv's list of files couldn't be read";
  }
  std::vector<uint8_t> files[2];
  const char* const kNames[2] = {"save_master.gsh", "i_hl.gsh"};
  for (int i = 0; i < 2 && problem == nullptr; ++i) {
    const VivEntry* found = nullptr;
    for (const VivEntry& entry : entries) {
      if (entry.name == kNames[i]) {
        found = &entry;
      }
    }
    if (found == nullptr || !readAt(&file, &files[i], found->offset, found->size)) {
      problem = i == 0 ? "save_master.gsh couldn't be read" : "i_hl.gsh couldn't be read";
    }
  }
  DVDClose(&file);
  if (problem != nullptr) {
    return problem;
  }
  keycaps::Image keyboard, lit;
  if (!pages::decodeShape(files[0].data(), files[0].size(), &keyboard)) {
    return "save_master.gsh isn't a picture the port reads";
  }
  if (!pages::decodeShape(files[1].data(), files[1].size(), &lit)) {
    lit = {};
  }
  if (!pages::gameKeyArt(keyboard, lit, art)) {
    return "the key couldn't be cut from save_master.gsh";
  }
  return nullptr;
}

}  // namespace

bool readShellFile(const char* name, std::vector<uint8_t>* out) {
  DVDFileInfo file{};
  if (!DVDOpen(kShellViv, &file)) {
    return false;
  }
  std::vector<uint8_t> head;
  std::vector<VivEntry> entries;
  const uint32_t headSize = std::min<uint32_t>(file.length, kDirectoryBytes);
  bool ok = readAt(&file, &head, 0, headSize) && readVivDirectory(head.data(), head.size(), &entries);
  const VivEntry* found = nullptr;
  for (const VivEntry& entry : entries) {
    if (entry.name == name) {
      found = &entry;
    }
  }
  ok = ok && found != nullptr && readAt(&file, out, found->offset, found->size);
  DVDClose(&file);
  return ok;
}

bool loadGameKeys() {
  const uint64_t start = SDL_GetTicksNS();
  keycaps::GameKeyArt art;
  if (const char* problem = load(&art)) {
    std::fprintf(stderr, "prompts: the game's keys aren't used (%s); the port's keycaps show instead\n", problem);
    return false;
  }
  keycaps::setGameKeyArt(art);
  keycaps::setStyle(keycaps::Style::GameKey);
  std::fprintf(stderr, "prompts: the game's keys, cut from the disc in %.1f ms\n",
               static_cast<double>(SDL_GetTicksNS() - start) / 1e6);
  return true;
}

}  // namespace pc
