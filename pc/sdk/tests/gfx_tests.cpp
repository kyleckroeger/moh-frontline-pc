// Tests for loaded graphics data (pc/gx_data.h), with recording stand-ins for Aurora's GX.

#include <pc/gx_data.h>

#include <cstring>
#include <vector>

#include "test.hpp"

namespace {
struct Array {
  GXAttr attr;
  const void* data;
  u32 size;
  u8 stride;
  bool le;
};
std::vector<Array> g_arrays;
const void* g_list;
u32 g_listSize;
int g_destroyed;
}  // namespace

extern "C" {
void GXDestroyTexObj(GXTexObj*) { ++g_destroyed; }
void GXDestroyTlutObj(GXTlutObj*) {}
void GXSetArray(GXAttr attr, const void* data, u32 size, u8 stride, bool le) {
  g_arrays.push_back({attr, data, size, stride, le});
}
void GXCallDisplayList(const void* list, u32 size) {
  g_list = list;
  g_listSize = size;
}
}

TEST(gfx, mesh_list_sizes_come_from_its_indices) {
  alignas(32) u8 list[128] = {};
  // Three vertices, 16-bit indices: position, normal, colour, texcoord.
  const u8 indices[] = {0, 1, 0, 2, 0, 3, 1, 0, 1, 4, 0, 0, 0, 1, 0, 9, 0, 0, 0, 7, 0, 2, 0, 5};
  std::memcpy(list + 52, indices, sizeof indices);
  const unsigned size = pc::gxBuildMeshList(list, 0x98, 3, true);
  CHECK(size == 48 + 4 + 24);
  CHECK(list[48] == 0 && list[49] == 0x98 && list[50] == 0 && list[51] == 3);
  CHECK(std::memcmp(list + 52, indices, sizeof indices) == 0);

  int position, normal, color, texcoord;
  pc::gxCallMeshList(list, size, {&position, &normal, &color, &texcoord});
  CHECK(g_list == list + 48 && g_listSize == 28);
  CHECK(g_arrays.size() == 4);
  const Array expected[4] = {{GX_VA_POS, &position, 261 * 12, 12, false},
                             {GX_VA_NRM, &normal, 8 * 3, 3, false},
                             {GX_VA_CLR0, &color, 4 * 4, 4, false},
                             {GX_VA_TEX0, &texcoord, 257 * 8, 8, false}};
  for (int i = 0; i < 4; ++i) {
    CHECK(g_arrays[i].attr == expected[i].attr && g_arrays[i].data == expected[i].data);
    CHECK(g_arrays[i].size == expected[i].size && g_arrays[i].stride == expected[i].stride);
    CHECK(!g_arrays[i].le);
  }
}

TEST(gfx, mesh_list_with_8_bit_indices) {
  alignas(32) u8 list[64] = {};
  const u8 indices[] = {200, 1, 2, 3, 4, 5, 6, 255};
  std::memcpy(list + 52, indices, sizeof indices);
  CHECK(pc::gxBuildMeshList(list, 0x90, 2, false) == 60);
  pc::gxCallMeshList(list, 60, {});
  CHECK(g_arrays[0].size == 201 * 12 && g_arrays[1].size == 6 * 3);
  CHECK(g_arrays[2].size == 7 * 4 && g_arrays[3].size == 256 * 8);
}

TEST(gfx, objects_stay_where_they_are) {
  int owner, other;
  pc::GxTexture* texture = pc::gxNewTexture(&owner);
  texture->tex.dummy[0] = 1;
  CHECK(pc::gxNewTexture(&other) != texture);
  CHECK(g_destroyed == 0);
  CHECK(pc::gxNewTexture(&owner) == texture && g_destroyed == 1 && texture->tex.dummy[0] == 0);

  const unsigned handle = pc::gxNewObjects(&owner, 64);
  CHECK(handle != 0);
  char* memory = static_cast<char*>(pc::gxObjects(handle));
  memory[5] = 1;
  CHECK(pc::gxNewObjects(&other, 64) != handle);
  CHECK(pc::gxNewObjects(&owner, 32) == handle && pc::gxObjects(handle) == memory && memory[5] == 0);

  u8 words[8] = {0x3f, 0x80, 0, 0, 0xc0, 0, 0, 0};
  pc::wordsToHost(words, 2);
  float values[2];
  std::memcpy(values, words, 8);
  CHECK(values[0] == 1.0f && values[1] == -2.0f);
}
