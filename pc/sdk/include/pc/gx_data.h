#ifndef PC_GX_DATA_H
#define PC_GX_DATA_H

/* Loaded graphics data on PC.
 *
 * Texture objects: file records (CTexture, the mesh and compartment materials) reserve the
 * GameCube's 32-byte GXTexObj and 12-byte GXTlutObj. Aurora's are larger and it caches GPU
 * textures by object, so they must also stay where they are. They live in a table here, one
 * entry per owner, and the record keeps a pointer to its entry in the reserved bytes.
 *
 * Mesh display lists: the game writes eight CP register loads (array addresses and strides, 48
 * bytes) at the start of each list's commands. Aurora takes arrays only through GXSetArray, with
 * their sizes, so those 48 bytes hold the sizes instead, worked out from the list's indices at
 * load, and gxCallMeshList sets the arrays before the rest of the commands. */

#include <dolphin/gx.h>
#include <pc/game_types.h>

#ifdef __cplusplus

namespace pc {

struct GxTexture {
  GXTexObj tex;
  GXTlutObj tlut;
};

/* The entry of the object at `owner`, zeroed: GPU textures of an earlier object at the same
 * address are given back. Call it when the object's texture is set up, not per draw. */
GxTexture* gxNewTexture(const void* owner);

/* Big-endian floats (or words) of a loaded record to the host's order, in place, once at load:
 * for vectors that game code then uses as plain CVector3 and CMatrix. */
inline void wordsToHost(void* words, int count) {
  unsigned char* p = static_cast<unsigned char*>(words);
  for (int i = 0; i < count; ++i, p += 4) {
    const unsigned int v = readBE<unsigned int>(p);
    __builtin_memcpy(p, &v, 4);
  }
}

/* Objects built at load from records that are too small to hold them (a skinned mesh's part
 * bins). gxNewObjects returns a handle (never 0) to `bytes` of zeroed memory for `owner`; a
 * file loaded again at the same address gets the same memory back if it is large enough. The
 * handle fits the record's 32-bit pointer field; gxObjects turns it into the address. */
unsigned int gxNewObjects(const void* owner, __SIZE_TYPE__ bytes);
void* gxObjects(unsigned int handle);

struct GxMeshArrays {
  const void* position; /* 3 floats */
  const void* normal;   /* 3 signed bytes */
  const void* color;    /* RGBA8 */
  const void* texcoord; /* 2 floats */
};

/* The bytes in front of a list's GXBegin command. */
enum { GX_MESH_HEADER = 48 };

/* Finishes a mesh display list at load. `commands` is the list: the header, NOP, the primitive
 * opcode, the big-endian vertex count, then four indices (position, normal, colour, texcoord) a
 * vertex, 8 or 16 bits each. Returns the list's size with the header, without padding. */
unsigned int gxBuildMeshList(void* commands, unsigned char opcode, unsigned int vertices, bool index16);

/* Draws it. The vertex descriptor must match the index size. */
void gxCallMeshList(const void* commands, unsigned int size, const GxMeshArrays& arrays);

}  // namespace pc

#endif
#endif
