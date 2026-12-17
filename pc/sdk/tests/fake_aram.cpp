#include "fake_aram.hpp"

#include <dolphin/ar.h>

u8 fakeAram[kFakeAramSize];

extern "C" {
void* ARGetStorageAddress() { return fakeAram; }
u32 ARGetSize(void) { return kFakeAramSize; }
}
