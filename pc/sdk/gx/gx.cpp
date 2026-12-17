// The write-gather pipe and the display-copy hook (pc/gx.h).

#include <dolphin/mtx.h>
#include <pc/gx.h>

#include <atomic>
#include <cstring>

namespace {
std::atomic<PCGXCopyHook> g_copyHook;
u8* g_redirect = nullptr;  // only game code touches it, one thread at a time
}  // namespace

extern "C" {

PCGXCopyHook pcGXSetCopyHook(PCGXCopyHook hook) { return g_copyHook.exchange(hook); }

void pcGXCopyDisp(void* dest, GXBool clear) {
  if (PCGXCopyHook hook = g_copyHook.load()) {
    hook();
  }
  GXCopyDisp(dest, clear);
}

// Aurora has only the C version of this one.
#undef PSMTXIdentity
void PSMTXIdentity(Mtx m) { C_MTXIdentity(m); }

void GXRedirectWriteGatherPipe(void* ptr) { g_redirect = static_cast<u8*>(ptr); }

void GXRestoreWriteGatherPipe(void) { g_redirect = nullptr; }

void pcGXPipeWrite(u32 value, u32 size) {
  if (g_redirect != nullptr) {
    for (u32 i = 0; i < size; ++i) {
      *g_redirect++ = static_cast<u8>(value >> (8 * (size - 1 - i)));
    }
    return;
  }
  switch (size) {
  case 1:
    GXCmd1u8(static_cast<u8>(value));
    break;
  case 2:
    GXCmd1u16(static_cast<u16>(value));
    break;
  default:
    GXCmd1u32(value);
    break;
  }
}

}  // extern "C"
