// AX, the DSP voice mixer, and AIInit.
//
// On the GameCube the DSP mixes 5 ms of audio at a time. At each AI DMA
// interrupt AX hands it the voice parameter blocks, takes back where each voice
// got to, and calls the aux A callback with the effect buses. Frontline's sound
// library runs on that callback: it takes the effect send, puts in what its own
// CPU mixer made, and wakes the sound driver's thread, which mixes the next 160
// samples and runs the 100 Hz server that feeds streams and frees finished
// voices (snddrv.c).
//
// Here a host thread keeps time, by the sound device if there is one, and posts
// each frame as an interrupt, as vi.cpp does for retraces. The interrupt mixes
// the voices (mixer.cpp), writes the result out and calls the callback. The
// effect buses go round three buffers as on the console (AXAux.c): the callback
// gets each send a frame after it is mixed, and what it leaves comes back a frame
// after that. The DSP works one frame ahead of the sound being played on the
// console; here a frame is played as soon as it is mixed. Voice allocation and
// the setters follow the SDK's CPU-side code (AXAlloc.c, AXVPB.c).

#include <dolphin/ai.h>
#include <dolphin/ar.h>
#include <dolphin/ax.h>
#include <dolphin/os.h>
#include <pc/ax.h>
#include <pc/os.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

#include "mixer.hpp"

namespace {

using pc::ax::kFrameSamples;

constexpr auto kFrame = std::chrono::milliseconds(5);
// Game code takes interrupts only at its OS calls, so a frame can come late.
// This much is kept queued on the device to cover that (pcAXSetQueueTarget; the
// output may change it at any time).
std::atomic<int> queuedSamples{8 * kFrameSamples};

// Game-side state: only touched by game code and the frame handler, which
// never run at once.
AXVPB voices[AX_MAX_VOICES];
AXVPB* stackHead[AX_PRIORITY_STACKS];  // 0 holds the free voices
AXVPB* stackTail[AX_PRIORITY_STACKS];
void (*auxCallback)(void*, void*);
void* auxContext;
pc::ax::Mixer mixer;
u32 outputMode;  // 0 stereo, 1 Dolby Surround
bool running;

// The effect buses' buffers (AXAux.c): the DSP writes each frame's sends to one,
// takes the returns from the next, and the callback works on the third.
using AuxBuffer = std::array<pc::ax::Samples, 3>;  // left, right, surround
std::array<AuxBuffer, 3> auxA;
std::array<AuxBuffer, 3> auxB;
u32 auxWrite;
u32 auxRead;
u32 auxCpu;

const pcAXOutput* output;

// For pcAXTakeStats: when each voice was started, until a frame mixes it.
using Clock = std::chrono::steady_clock;
std::array<Clock::time_point, AX_MAX_VOICES> startedAt;
pcAXStats stats;
std::atomic<Clock::rep> postedAt;  // the frame clock's thread sets it

// One frame is under way at a time. The driver's thread mixes after each one, and
// the next mustn't come before it is done; if the driver reports that
// (pcAXMixDone), late frames follow at once, even within one safe point.
enum class Frame { Idle, Posted, Mixing };
std::mutex clockLock;  // guards the three below
std::condition_variable frameOver;
Frame frame;
bool driverReports;
Clock::time_point due;
OSTime lockstepDue;  // lockstep (pc/os.h): when the next frame is due, in game time
constexpr OSTime kFrameTicks = static_cast<OSTime>(OS_TIMER_CLOCK) / 200;  // 5 ms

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
  std::memset(p->pb.src.last_samples, 0, sizeof(p->pb.src.last_samples));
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

void resetAux() {
  auxA = {};
  auxB = {};
  auxWrite = 0;
  auxRead = 1;
  auxCpu = 2;
}

// The DSP's output command saturates the 32-bit left and right to 16 bits; the
// surround is folded in at the start of the next frame (Mixer::beginFrame).
void writeOut() {
  using namespace pc::ax;
  s16 samples[kFrameSamples * 2];
  for (u32 i = 0; i < kFrameSamples; ++i) {
    samples[i * 2] = static_cast<s16>(std::clamp(mixer.bus(kLeft)[i], -32768, 32767));
    samples[i * 2 + 1] = static_cast<s16>(std::clamp(mixer.bus(kRight)[i], -32768, 32767));
  }
  output->write(samples, kFrameSamples);
}

// One effect bus's turn in the DSP: its sends go out, and the returns from two
// frames ago are added to the main buses at full level.
void sendAndReturn(std::array<AuxBuffer, 3>& buffers, int from) {
  for (int b = 0; b < 3; ++b) {
    buffers[auxWrite][b] = mixer.bus(from + b);
    const pc::ax::Samples& back = buffers[auxRead][b];
    for (u32 i = 0; i < pc::ax::kFrameSamples; ++i) {
      mixer.bus(b)[i] += back[i];
    }
  }
}

void frameHandler(void*) {
  using namespace pc::ax;
  if (running) {
    const auto* aram = static_cast<const u8*>(ARGetStorageAddress());
    const u32 aramSize = aram != nullptr ? ARGetSize() : 0;
    mixer.beginFrame(outputMode);
    const auto now = Clock::now();
    if (const Clock::rep posted = postedAt.exchange(0); posted != 0) {
      const double ms = std::chrono::duration<double, std::milli>(now - Clock::time_point(Clock::duration(posted))).count();
      stats.postToRunMs += ms;
      stats.maxPostToRunMs = std::max(stats.maxPostToRunMs, ms);
      stats.waitsOver10Ms += ms > 10.0 ? 1 : 0;
    }
    for (AXVPB& v : voices) {
      if (v.pb.state == 1) {
        if (startedAt[v.index] != Clock::time_point{}) {
          const double ms = std::chrono::duration<double, std::milli>(now - startedAt[v.index]).count();
          startedAt[v.index] = {};
          ++stats.starts;
          stats.startToMixMs += ms;
          stats.maxStartToMixMs = std::max(stats.maxStartToMixMs, ms);
        }
        mixer.addVoice(v, aram, aramSize);
      }
    }
    ++stats.frames;
    // Without a callback the SDK drops both effect sends; this SDK tests the aux
    // A callback for aux B too. Aux B, which has no callback, comes back as sent.
    const bool effects = auxCallback != nullptr;
    if (effects) {
      sendAndReturn(auxA, kAuxALeft);
      sendAndReturn(auxB, kAuxBLeft);
    }
    if (output != nullptr) {
      writeOut();
    }
    mixer.endFrame();
    if (effects) {
      AuxBuffer& work = auxA[auxCpu];
      s32* buses[3] = {work[0].data(), work[1].data(), work[2].data()};
      auxCallback(buses, auxContext);
    }
    auxWrite = (auxWrite + 1) % 3;
    auxRead = (auxRead + 1) % 3;
    auxCpu = (auxCpu + 1) % 3;
  }
  const std::lock_guard lock(clockLock);
  if (running && driverReports) {
    frame = Frame::Mixing;
  } else {
    frame = Frame::Idle;
    frameOver.notify_one();
  }
}

// How long until the next frame is due; 0 if it is. With a sound device, it is
// due when the device has played the queue down; if it stops doing that, the
// game must not stop with it.
Clock::duration untilDue(Clock::time_point now) {
  const int queued = output != nullptr ? output->queued() : -1;
  if (queued < 0) {
    return std::max(due - now, Clock::duration::zero());
  }
  const int target = queuedSamples;
  if (queued < target || now - due > 10 * kFrame) {
    return Clock::duration::zero();
  }
  return std::chrono::duration_cast<Clock::duration>(kFrame) * (queued - target + 1) / kFrameSamples;
}

// Posts a frame. Late ones are made up, since streams are timed by them, unless
// the game stalled (loading, or paused in a debugger).
void postFrame(std::unique_lock<std::mutex>& lock, Clock::time_point now) {
  const bool device = output != nullptr && output->queued() >= 0;
  due = device || now - due > 20 * kFrame ? now + kFrame : due + kFrame;
  frame = Frame::Posted;
  postedAt = now.time_since_epoch().count();
  lock.unlock();  // the handler may run right here, if no game thread has the CPU
  pcOSPostInterrupt(frameHandler, nullptr);
  lock.lock();
}

void frameClock() {
  pcNameHostThread("AX frame clock");
  std::unique_lock lock(clockLock);
  for (;;) {
    frameOver.wait(lock, [] { return frame == Frame::Idle; });
    const auto now = Clock::now();
    const auto wait = untilDue(now);
    if (wait == Clock::duration::zero()) {
      postFrame(lock, now);
      frameOver.wait(lock, [] { return frame == Frame::Idle; });
      if (driverReports) {
        continue;
      }
    }
    // As long as it can, since waking up costs power. 1 ms at least: that also
    // gives a driver that doesn't report time to run.
    lock.unlock();
    std::this_thread::sleep_for(std::max<Clock::duration>(wait, std::chrono::milliseconds(1)));
    lock.lock();
  }
}

OSTime lockstepClockDue() {
  const std::lock_guard lock(clockLock);
  return frame == Frame::Idle ? lockstepDue : -1;
}

void lockstepClockFire() {
  {
    const std::lock_guard lock(clockLock);
    lockstepDue += kFrameTicks;
    frame = Frame::Posted;
  }
  pcOSPostInterrupt(frameHandler, nullptr);
}

// The driver is gone or another takes over: nobody will report the frame under way.
void forgetDriver() {
  const std::lock_guard lock(clockLock);
  driverReports = false;
  if (frame == Frame::Mixing) {
    frame = Frame::Idle;
    frameOver.notify_one();
  }
}

}  // namespace

extern "C" {

void pcAXSetOutput(const pcAXOutput* newOutput) { output = newOutput; }

void pcAXSetQueueTarget(int samples) { queuedSamples = std::max(samples, static_cast<int>(kFrameSamples)); }

void pcAXTakeStats(pcAXStats* out) {
  *out = stats;
  stats = {};
}

// Sets up the AI's sample rate and its DMA stack on the console.
void AIInit(u8*) {}

void AXInit(void) {
  {
    NoInterrupts off;
    resetVoices();
    mixer = {};
    resetAux();
    auxCallback = nullptr;
    auxContext = nullptr;
    running = true;
  }
  forgetDriver();
  std::call_once(clockStarted, [] {
    if (pcOSIsLockstep()) {
      lockstepDue = OSGetTime() + kFrameTicks;
      pcOSAddLockstepClock(lockstepClockDue, lockstepClockFire);
      return;
    }
    due = Clock::now() + kFrame;
    std::thread(frameClock).detach();
  });
}

void AXQuit(void) {
  NoInterrupts off;
  running = false;
  auxCallback = nullptr;
  auxContext = nullptr;
  resetVoices();
  forgetDriver();
}

void AXSetMode(u32 mode) { outputMode = mode; }

void AXRegisterAuxACallback(void (*callback)(void*, void*), void* context) {
  NoInterrupts off;
  auxCallback = callback;
  auxContext = context;
  forgetDriver();
}

void pcAXMixDone(void) {
  std::unique_lock lock(clockLock);
  driverReports = true;
  if (frame == Frame::Mixing && pcOSIsLockstep()) {
    if (lockstepDue <= OSGetTime()) {
      lockstepDue += kFrameTicks;
      frame = Frame::Posted;
      lock.unlock();
      pcOSPostInterrupt(frameHandler, nullptr);
    } else {
      frame = Frame::Idle;
    }
    return;
  }
  if (frame == Frame::Mixing) {
    const auto now = Clock::now();
    if (untilDue(now) == Clock::duration::zero()) {
      postFrame(lock, now);
    } else {
      frame = Frame::Idle;
      frameOver.notify_one();
    }
  }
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
    if (p->pb.state == 1) {
      mixer.cutOff(*p);
    }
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
  if (p->pb.state == 1) {
    mixer.cutOff(*p);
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
  if (state == 0) {
    mixer.cutOff(*p);
    startedAt[p->index] = {};
  } else if (p->pb.state != 1) {
    startedAt[p->index] = Clock::now();
  }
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
