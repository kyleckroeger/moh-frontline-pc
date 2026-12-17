// AX, the DSP voice mixer, and AIInit: silent for now.
//
// On the GameCube the DSP mixes 5 ms of audio at a time. At each AI DMA
// interrupt AX hands it the voice parameter blocks, takes back where each voice
// got to, and calls the aux A callback with the effect buses. Frontline's sound
// library runs on that callback: it wakes the sound driver's thread, which
// mixes 160 samples on the CPU and runs the 100 Hz server that feeds streams
// and frees finished voices (snddrv.c). So the callback has to come even though
// nothing is played yet.
//
// Here a host thread keeps the 5 ms clock and posts each frame as an
// interrupt, as vi.cpp does for retraces. Each frame moves
// the playing voices' addresses on by the samples they would have used, loops
// them or stops them at their end, and calls the aux A callback. Voice
// allocation and the setters follow the SDK's CPU-side code (AXAlloc.c,
// AXVPB.c). No sample is read and no sound comes out: the buses are handed to
// the callback as silence, and what it returns is dropped.

#include <dolphin/ai.h>
#include <dolphin/ax.h>
#include <dolphin/os.h>
#include <pc/os.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

namespace {

constexpr u32 kFrameSamples = 160;  // 5 ms at 32 kHz
constexpr auto kFrame = std::chrono::milliseconds(5);

// Game-side state: only touched by game code and the frame handler, which
// never run at once.
AXVPB voices[AX_MAX_VOICES];
AXVPB* stackHead[AX_PRIORITY_STACKS];  // 0 holds the free voices
AXVPB* stackTail[AX_PRIORITY_STACKS];
void (*auxCallback)(void*, void*);
void* auxContext;
s32 auxBus[3][kFrameSamples];  // left, right, surround
bool running;

std::atomic<bool> framePending;
std::once_flag clockStarted;

class NoInterrupts {
 public:
  NoInterrupts() : enabled_(OSDisableInterrupts()) {}
  ~NoInterrupts() { OSRestoreInterrupts(enabled_); }
  NoInterrupts(const NoInterrupts&) = delete;
  NoInterrupts& operator=(const NoInterrupts&) = delete;

 private:
  BOOL enabled_;
};

AXVPB* link(void* p) { return static_cast<AXVPB*>(p); }  // the SDK declares next and prev as void*

void removeFromStack(AXVPB* p) {
  if (p->prev != nullptr) {
    link(p->prev)->next = p->next;
  } else {
    stackHead[p->priority] = link(p->next);
  }
  if (p->next != nullptr) {
    link(p->next)->prev = p->prev;
  } else {
    stackTail[p->priority] = link(p->prev);
  }
  p->prev = p->next = nullptr;
}

void pushStack(AXVPB* p, u32 priority) {
  p->prev = nullptr;
  p->next = stackHead[priority];
  if (p->next != nullptr) {
    link(p->next)->prev = p;
  } else {
    stackTail[priority] = p;
  }
  stackHead[priority] = p;
  p->priority = priority;
}

void setDefaults(AXVPB* p) {
  p->pb.state = 0;
  p->pb.itd.flag = 0;
  p->pb.src.currentAddressFrac = 0;
}

void resetVoices() {
  std::memset(voices, 0, sizeof(voices));
  std::memset(stackHead, 0, sizeof(stackHead));
  std::memset(stackTail, 0, sizeof(stackTail));
  for (u32 i = AX_MAX_VOICES; i-- > 0;) {
    voices[i].index = i;
    setDefaults(&voices[i]);
    pushStack(&voices[i], 0);
  }
}

// DSP ADPCM comes in frames of 16 nibbles, the first two a header, so an
// address is a nibble and 14 of every 16 hold samples. These count samples
// along such addresses.
u64 adpcmSamples(u32 address) {
  const u32 nibble = address & 15;
  return static_cast<u64>(address >> 4) * 14 + (nibble > 2 ? nibble - 2 : 0);
}

u32 adpcmAddress(u64 sample) { return static_cast<u32>(sample / 14 * 16 + sample % 14 + 2); }

void advance(AXVPB& v) {
  AXPBADDR& addr = v.pb.addr;
  const bool adpcm = addr.format == 0;
  const auto toSample = [&](u32 hi, u32 lo) -> u64 {
    const u32 address = hi << 16 | lo;
    return adpcm ? adpcmSamples(address) : address;
  };
  const u32 ratio = v.pb.srcSelect == 2 ? 0x10000 : static_cast<u32>(v.pb.src.ratioHi) << 16 | v.pb.src.ratioLo;
  const u64 moved = static_cast<u64>(ratio) * kFrameSamples + v.pb.src.currentAddressFrac;
  v.pb.src.currentAddressFrac = static_cast<u16>(moved);

  u64 position = toSample(addr.currentAddressHi, addr.currentAddressLo) + (moved >> 16);
  const u64 end = toSample(addr.endAddressHi, addr.endAddressLo);  // the last sample played
  if (position > end) {
    if (addr.loopFlag != 0) {
      const u64 loop = toSample(addr.loopAddressHi, addr.loopAddressLo);
      position = loop <= end ? loop + (position - end - 1) % (end - loop + 1) : loop;
    } else {
      position = end;
      v.pb.state = 0;
    }
  }
  const u32 address = adpcm ? adpcmAddress(position) : static_cast<u32>(position);
  addr.currentAddressHi = static_cast<u16>(address >> 16);
  addr.currentAddressLo = static_cast<u16>(address);
}

void frameHandler(void*) {
  if (running) {
    for (AXVPB& v : voices) {
      if (v.pb.state == 1) {
        advance(v);
      }
    }
    if (auxCallback != nullptr) {
      std::memset(auxBus, 0, sizeof(auxBus));
      s32* buses[3] = {auxBus[0], auxBus[1], auxBus[2]};
      auxCallback(buses, auxContext);
    }
  }
  framePending = false;
  framePending.notify_one();
}

void frameClock() {
  using Clock = std::chrono::steady_clock;
  auto due = Clock::now() + kFrame;
  auto wake = due;
  for (;;) {
    std::this_thread::sleep_until(wake);
    framePending = true;
    pcOSPostInterrupt(frameHandler, nullptr);
    framePending.wait(true);
    const auto now = Clock::now();
    due += kFrame;
    if (now - due > 20 * kFrame) {
      due = now + kFrame;  // the game stalled (loading, or paused in a debugger): don't race to catch up
    }
    // Late frames are made up, since streams are timed by them, but the thread
    // each one wakes needs time to run before the next.
    wake = std::max(due, now + std::chrono::milliseconds(1));
  }
}

}  // namespace

extern "C" {

// Sets up the AI's sample rate and its DMA stack on the console.
void AIInit(u8*) {}

void AXInit(void) {
  {
    NoInterrupts off;
    resetVoices();
    auxCallback = nullptr;
    auxContext = nullptr;
    running = true;
  }
  std::call_once(clockStarted, [] { std::thread(frameClock).detach(); });
}

void AXQuit(void) {
  NoInterrupts off;
  running = false;
  auxCallback = nullptr;
  auxContext = nullptr;
  resetVoices();
}

// The output mode (stereo, surround or Dolby Pro Logic II).
void AXSetMode(u32) {}

void AXRegisterAuxACallback(void (*callback)(void*, void*), void* context) {
  NoInterrupts off;
  auxCallback = callback;
  auxContext = context;
}

// A free voice, or else the oldest voice of the lowest priority below this one:
// its owner's callback is told that it is lost.
AXVPB* AXAcquireVoice(u32 priority, void (*callback)(void*), u32 userContext) {
  if (priority == 0 || priority >= AX_PRIORITY_STACKS) {
    OSPanic(__FILE__, __LINE__, "AXAcquireVoice: priority %u", priority);
  }
  NoInterrupts off;
  AXVPB* p = stackHead[0];
  if (p != nullptr) {
    removeFromStack(p);
  } else {
    for (u32 i = 1; i < priority && p == nullptr; ++i) {
      p = stackTail[i];
    }
    if (p == nullptr) {
      return nullptr;
    }
    removeFromStack(p);
    if (p->callback != nullptr) {
      p->callback(p);
    }
  }
  pushStack(p, priority);
  p->callback = callback;
  p->userContext = userContext;
  setDefaults(p);
  return p;
}

void AXFreeVoice(AXVPB* p) {
  NoInterrupts off;
  if (p->priority == 0) {
    return;  // already free: the SDK's debug build asserts, its release build corrupts its lists
  }
  removeFromStack(p);
  setDefaults(p);
  pushStack(p, 0);
}

void AXSetVoiceSrcType(AXVPB* p, u32 type) {
  NoInterrupts off;
  switch (type) {
    case AX_SRC_TYPE_NONE:
      p->pb.srcSelect = 2;
      break;
    case AX_SRC_TYPE_LINEAR:
      p->pb.srcSelect = 1;
      break;
    default:
      p->pb.srcSelect = 0;
      p->pb.coefSelect = static_cast<u16>(type - AX_SRC_TYPE_4TAP_8K);
      break;
  }
}

void AXSetVoiceState(AXVPB* p, u16 state) {
  NoInterrupts off;
  p->pb.state = state;
}

void AXSetVoiceAddr(AXVPB* p, AXPBADDR* addr) {
  NoInterrupts off;
  p->pb.addr = *addr;
}

void AXSetVoiceAdpcm(AXVPB* p, AXPBADPCM* adpcm) {
  NoInterrupts off;
  p->pb.adpcm = *adpcm;
}

void AXSetVoiceAdpcmLoop(AXVPB* p, AXPBADPCMLOOP* loop) {
  NoInterrupts off;
  p->pb.adpcmLoop = *loop;
}

// Samples used for each one put out, at most 4.
void AXSetVoiceSrcRatio(AXVPB* p, float ratio) {
  NoInterrupts off;
  const u32 fixed = !(ratio > 0.0f) ? 0 : ratio >= 4.0f ? 0x40000 : static_cast<u32>(65536.0f * ratio);
  p->pb.src.ratioHi = static_cast<u16>(fixed >> 16);
  p->pb.src.ratioLo = static_cast<u16>(fixed);
}

}  // extern "C"
