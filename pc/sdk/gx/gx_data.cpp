// Texture objects and display lists of loaded graphics data (pc/gx_data.h).

#include <pc/gx_data.h>
#include <pc/reboot.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace pc {
namespace {

struct ArraySizes {
  u32 position, normal, color, texcoord;
};
static_assert(sizeof(ArraySizes) <= GX_MESH_HEADER);

template <int Bytes>
void maxIndices(const u8* p, unsigned int vertices, u32 (&max)[4]) {
  for (unsigned int i = 0; i < vertices; ++i) {
    for (u32& m : max) {
      const u32 index = Bytes == 1 ? p[0] : static_cast<u32>(p[0] << 8 | p[1]);
      m = std::max(m, index);
      p += Bytes;
    }
  }
}

}  // namespace

namespace {
// By owner. Their elements never move: the game's objects point at them. Never destroyed (the game's threads may
// still use them at exit); pcGXReboot empties them.
auto* g_textures = new std::unordered_map<const void*, GxTexture>;
auto* g_handles = new std::unordered_map<const void*, unsigned int>;
}  // namespace

GxTexture* gxNewTexture(const void* owner) {
  auto& textures = *g_textures;
  auto [it, added] = textures.try_emplace(owner);
  if (!added) {
    GXDestroyTexObj(&it->second.tex);
    GXDestroyTlutObj(&it->second.tlut);
  }
  it->second = {};
  return &it->second;
}

namespace {
struct Objects {
  void* memory;
  size_t bytes;
};
std::vector<Objects> g_objects(1);  // handle 0 is null
std::vector<void*> g_replaced;      // objects' memory replaced by bigger: freed by pcGXReboot
}  // namespace

unsigned int gxNewObjects(const void* owner, size_t bytes) {
  auto& handles = *g_handles;
  auto [it, added] = handles.try_emplace(owner, static_cast<unsigned int>(g_objects.size()));
  if (added) {
    g_objects.push_back({});
  }
  Objects& objects = g_objects[it->second];
  if (objects.bytes < bytes || objects.memory == nullptr) {
    // The old memory stays until the program starts again: render lists may still link to objects in it.
    if (objects.memory != nullptr) {
      g_replaced.push_back(objects.memory);
    }
    objects.memory = std::malloc(std::max<size_t>(bytes, 1));
    objects.bytes = bytes;
  }
  std::memset(objects.memory, 0, bytes);
  return it->second;
}

void* gxObjects(unsigned int handle) { return g_objects[handle].memory; }

}  // namespace pc

// pc/reboot.h: the handles start from 1 again, as in a new process (the game keeps them in its memory). What the
// program before had is freed: its memory is about to be put back as it was at start-up, so nothing in it points at
// these any more, and Aurora has drained the GX FIFO (aurora_reboot_gx), so nothing still to be drawn reads them.
// The texture objects aren't destroyed: aurora_reboot_gx dropped Aurora's textures for them and starts their ids
// again, so destroying them now would drop the new program's.
extern "C" void pcGXReboot(void) {
  pc::g_textures->clear();
  pc::g_handles->clear();
  for (const pc::Objects& objects : pc::g_objects) {
    std::free(objects.memory);
  }
  pc::g_objects.assign(1, {});
  for (void* memory : pc::g_replaced) {
    std::free(memory);
  }
  pc::g_replaced.clear();
}

namespace pc {

unsigned int gxBuildMeshList(void* commands, unsigned char opcode, unsigned int vertices, bool index16) {
  u8* p = static_cast<u8*>(commands);
  p[GX_MESH_HEADER] = 0;
  p[GX_MESH_HEADER + 1] = opcode;
  p[GX_MESH_HEADER + 2] = static_cast<u8>(vertices >> 8);
  p[GX_MESH_HEADER + 3] = static_cast<u8>(vertices);
  vertices &= 0xffff;
  const u8* indices = p + GX_MESH_HEADER + 4;
  u32 max[4] = {};
  if (index16) {
    maxIndices<2>(indices, vertices, max);
  } else {
    maxIndices<1>(indices, vertices, max);
  }
  const ArraySizes sizes = {(max[0] + 1) * 12, (max[1] + 1) * 3, (max[2] + 1) * 4, (max[3] + 1) * 8};
  std::memcpy(p, &sizes, sizeof sizes);
  return GX_MESH_HEADER + 4 + vertices * (index16 ? 8 : 4);
}

void gxCallMeshList(const void* commands, unsigned int size, const GxMeshArrays& arrays) {
  ArraySizes sizes;
  std::memcpy(&sizes, commands, sizeof sizes);
  GXSetArray(GX_VA_POS, arrays.position, sizes.position, 12, false);
  GXSetArray(GX_VA_NRM, arrays.normal, sizes.normal, 3, false);
  GXSetArray(GX_VA_CLR0, arrays.color, sizes.color, 4, false);
  GXSetArray(GX_VA_TEX0, arrays.texcoord, sizes.texcoord, 8, false);
  GXCallDisplayList(static_cast<const u8*>(commands) + GX_MESH_HEADER, size - GX_MESH_HEADER);
}

}  // namespace pc
