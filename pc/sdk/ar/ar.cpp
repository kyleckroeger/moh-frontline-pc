// The ARAM calls Aurora lacks or cuts short. Aurora's ARAM is a host buffer, and
// its ARQPostRequest copies at once (lib/dolphin/AR.cpp).

#include <dolphin/ar.h>
#include <dolphin/arq.h>
#include <pc/game_types.h>
#include <pc/os.h>
#include <pc/reboot.h>

#include <algorithm>
#include <vector>

namespace {

// Requests whose completion interrupt hasn't run. Only game threads and
// interrupt handlers use it, and the scheduler runs one of those at a time.
std::vector<ARQRequest*>& pending() {
  static std::vector<ARQRequest*> requests;
  return requests;
}

bool take(ARQRequest* request) {
  auto& requests = pending();
  const auto it = std::find(requests.begin(), requests.end(), request);
  if (it == requests.end()) {
    return false;
  }
  requests.erase(it);
  return true;
}

void complete(void* arg) {
  auto* request = static_cast<ARQRequest*>(arg);
  if (take(request) && request->callback != nullptr) {
    request->callback(reinterpret_cast<uintptr_t>(request));
  }
}

}  // namespace

extern "C" {

// The first ARAM address past the 16 KB the SDK reserves, as in the SDK's
// ar.c and Aurora's ARAM_STACK_START. EA's sound driver puts its DMA buffer here.
u32 ARGetBaseAddress(void) { return 0x4000; }

// game_prelude.h gives game code this one. Aurora's doesn't fill in the request,
// whose owner EA's sound driver reads in its callback, and it calls back before
// returning; on the GameCube the callback is an interrupt. The request's 32-bit
// source and destination hold main memory addresses as pc::stableAddr32 numbers
// them, which are the same every run and in every build that plays the same: the
// low half of a host address isn't, and the request is in game state (EA's sound
// driver keeps its requests in a global). Nothing reads them back.
void pcARQPostRequest(ARQRequest* request, u32 owner, u32 type, u32 priority, uintptr_t source, uintptr_t dest,
                      u32 length, ARQCallback callback) {
  pcOSSandboxViolation("ARQPostRequest");
  request->next = nullptr;
  request->owner = owner;
  request->type = type;
  request->priority = priority;
  const bool toARAM = type == ARQ_TYPE_MRAM_TO_ARAM;
  request->source = toARAM ? pc::stableAddr32(reinterpret_cast<const void*>(source)) : static_cast<u32>(source);
  request->dest = toARAM ? static_cast<u32>(dest) : pc::stableAddr32(reinterpret_cast<const void*>(dest));
  request->length = length;
  request->callback = callback;
  ARQPostRequest(request, owner, type, priority, source, dest, length, nullptr);
  pending().push_back(request);
  pcOSPostInterrupt(complete, request);
}

// The data is already copied; this stops the callback.
void ARQRemoveRequest(ARQRequest* request) { take(request); }

// pc/reboot.h: no requests (their interrupts were dropped).
void pcARQReboot(void) { pending().clear(); }

}  // extern "C"
