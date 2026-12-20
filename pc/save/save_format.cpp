// A saved game in the GameCube's byte order.
//
// The game saves the shell (CShellMenu) as it is in memory, from its start to m_crc, with a CRC of those bytes.
// On the GameCube that is big-endian, and its bit fields are allocated from the top bit down (CodeWarrior); here
// words are little-endian and bit fields start at the bottom bit. Written as they are, the port's saves were its own:
// the original, in Dolphin, rejected them (the CRC) and the port could not read Dolphin's. So the save is turned
// into the original's order on its way to the card and back on its way in, field by field from the layout in
// CShellMenu.h; the CRC is the game's own, over the bytes as written (ShellMenu.cpp's PC patch). The memory card
// file around it (the GCI file Aurora writes, Dolphin's format and naming) was already the same.
//
// Built like game code, for the layout, but outside the game's sections (PC_NOT_GAME_STATE): nothing here is
// game state, and the buffer is the port's, so saving changes no game memory.

#include "game/CShellMenu.h"

#include <pc/save_format.h>

#include <stddef.h>
#include <string.h>

namespace {

// The save data: every byte up to the CRC.
constexpr unsigned int kSaveSize = offsetof(CShellMenu, m_crc);
static_assert(kSaveSize == 0x18dc, "the save data's size is the original's");
static_assert(sizeof(ShellStatsView) == 0xf4 && sizeof(FinishedLevelView) == 0xbc && sizeof(MPPlayerData) == 0x1c &&
                  sizeof(MPSettingsView) == 0xbc && sizeof(MPPlayerStatsView) == 0x100,
              "the views' sizes are the original's");

unsigned char g_buffer[kSaveSize + 4];

unsigned int loadLE(const unsigned char* p, int bytes) {
  unsigned int v = 0;
  for (int i = bytes - 1; i >= 0; --i) {
    v = v << 8 | p[i];
  }
  return v;
}
unsigned int loadBE(const unsigned char* p, int bytes) {
  unsigned int v = 0;
  for (int i = 0; i < bytes; ++i) {
    v = v << 8 | p[i];
  }
  return v;
}
void storeLE(unsigned char* p, int bytes, unsigned int v) {
  for (int i = 0; i < bytes; ++i) {
    p[i] = static_cast<unsigned char>(v >> (8 * i));
  }
}
void storeBE(unsigned char* p, int bytes, unsigned int v) {
  for (int i = bytes - 1; i >= 0; --i) {
    p[i] = static_cast<unsigned char>(v);
    v >>= 8;
  }
}

struct Converter {
  unsigned char* data;
  bool toGameCube;

  // count 32-bit words (ints, unsigned ints, floats) from offset.
  void words(size_t offset, int count) {
    for (int i = 0; i < count; ++i) {
      unsigned char* p = data + offset + 4 * i;
      const unsigned int v = toGameCube ? loadLE(p, 4) : loadBE(p, 4);
      (toGameCube ? storeBE : storeLE)(p, 4, v);
    }
  }

  // One bit-field container of `bytes` bytes, its fields' widths in declaration order: the first is at the bottom
  // here and at the top on the GameCube.
  void bits(size_t offset, int bytes, const int* widths, int count) {
    unsigned char* p = data + offset;
    const int size = 8 * bytes;
    const unsigned int from = toGameCube ? loadLE(p, bytes) : loadBE(p, bytes);
    unsigned int to = 0;
    int low = 0;  // here
    for (int i = 0; i < count; ++i) {
      const int width = widths[i];
      const unsigned int mask = width == 32 ? ~0u : (1u << width) - 1;
      const int high = size - low - width;  // on the GameCube
      const unsigned int field = (from >> (toGameCube ? low : high)) & mask;
      to |= field << (toGameCube ? high : low);
      low += width;
    }
    (toGameCube ? storeBE : storeLE)(p, bytes, to);
  }
  template <int N>
  void bits(size_t offset, int bytes, const int (&widths)[N]) {
    bits(offset, bytes, widths, N);
  }

  void stats(size_t offset) { words(offset, offsetof(ShellStatsView, m_weapon) / 4); }

  void run() {
    // Bytes not named below (chars, bools, the audio and controller options, the buttons' names, padding) are the
    // same in both orders.
    words(offsetof(CShellMenu, m_currentMission), 2);
    {
      const size_t s = offsetof(CShellMenu, m_secrets);
      static const int two[] = {2, 2, 2, 2};
      static const int last[] = {2, 2, 4};
      bits(s, 1, two);
      bits(s + 1, 1, two);
      bits(s + 2, 1, last);
    }
    {
      const size_t m = offsetof(CShellMenu, m_medals);
      static const int first[] = {1, 1, 1, 1, 1, 1, 2};
      static const int second[] = {1, 1, 1, 5};
      bits(m, 1, first);
      bits(m + 1, 1, second);
    }
    {
      static const int stars[16] = {2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2};
      const size_t s = offsetof(CShellMenu, m_stars);
      bits(s, 4, stars, 16);
      bits(s + 4, 4, stars, 8);
      static const int unlocked[24] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
      bits(offsetof(CShellMenu, m_unlocked), 4, unlocked);
    }
    stats(offsetof(CShellMenu, m_totalStats));
    stats(offsetof(CShellMenu, m_levelStats));
    {
      static const int flags[] = {1, 1, 1, 1, 1, 1, 2};  // m_subtitles to m_flag218_03
      bits(offsetof(CShellMenu, m_options) + sizeof(ControllerOptionsView), 1, flags);
    }
    words(offsetof(CShellMenu, m_language), 1);
    for (int i = 0; i < 6 * 4; ++i) {
      words(offsetof(CShellMenu, m_finished) + i * sizeof(FinishedLevelView), offsetof(FinishedLevelView, successful) / 4);
    }
    words(offsetof(CShellMenu, m_lastShotsFired), 1);
    const size_t mp = offsetof(CShellMenu, m_mp);
    words(mp, offsetof(MPSettingsView, players) / 4);
    for (int i = 0; i < 4; ++i) {
      words(mp + offsetof(MPSettingsView, players) + i * sizeof(MPPlayerData), offsetof(MPPlayerData, name) / 4);
    }
    words(mp + offsetof(MPSettingsView, activePlayers), 4);
    for (int i = 0; i < 4; ++i) {
      words(offsetof(CShellMenu, m_mpStats) + i * sizeof(MPPlayerStatsView), offsetof(MPPlayerStatsView, winner) / 4);
    }
    words(offsetof(CShellMenu, m_activeWindows), 4);
  }
};

static_assert(offsetof(CShellMenu, m_options) + sizeof(ControllerOptionsView) == 0x218, "the flags' byte");
static_assert(offsetof(CShellMenu, m_activeWindows) + 16 == kSaveSize, "the active windows end the save data");

}  // namespace

unsigned char* pcSaveToGameCube(const void* shell, unsigned int size) {
  if (size > sizeof g_buffer) {
    size = sizeof g_buffer;
  }
  memcpy(g_buffer, shell, size);
  if (size >= kSaveSize) {
    Converter{g_buffer, true}.run();
  }
  return g_buffer;
}

void pcSaveFromGameCube(unsigned char* data, unsigned int size) {
  if (size >= kSaveSize) {
    Converter{data, false}.run();
  }
}

unsigned int pcSaveLoadBE32(const unsigned char* p) { return loadBE(p, 4); }

void pcSaveStoreBE32(unsigned char* p, unsigned int value) { storeBE(p, 4, value); }
