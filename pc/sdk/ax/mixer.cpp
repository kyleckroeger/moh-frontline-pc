#include "mixer.hpp"

#include <algorithm>

namespace pc::ax {
namespace {

constexpr u16 kFormatAdpcm = 0;
constexpr u16 kFormatPcm16 = 10;

constexpr u16 kMixAuxA = 1;
constexpr u16 kMixAuxB = 2;
constexpr u16 kMixSurround = 4;
constexpr u16 kMixRamp = 8;

constexpr u16 kTypeStream = 1;

s32 clamp16(s32 x) { return std::clamp(x, -32768, 32767); }

// Plays one voice from ARAM. The addresses count nibbles (ADPCM), 16-bit words
// or bytes.
class Reader {
 public:
  Reader(AXPB& pb, const u8* aram, u32 size)
      : pb_(pb),
        aram_(aram),
        size_(aram != nullptr ? size : 0),
        current_(join(pb.addr.currentAddressHi, pb.addr.currentAddressLo)),
        end_(join(pb.addr.endAddressHi, pb.addr.endAddressLo)),
        yn1_(static_cast<s16>(pb.adpcm.yn1)),
        yn2_(static_cast<s16>(pb.adpcm.yn2)) {}

  ~Reader() {
    pb_.addr.currentAddressHi = static_cast<u16>(current_ >> 16);
    pb_.addr.currentAddressLo = static_cast<u16>(current_);
    pb_.adpcm.yn1 = static_cast<u16>(yn1_);
    pb_.adpcm.yn2 = static_cast<u16>(yn2_);
  }

  Reader(const Reader&) = delete;
  Reader& operator=(const Reader&) = delete;

  // Stops the voice after its last sample, unless it loops.
  s32 next() {
    const s32 sample = decode();
    u32 following = current_ + 1;
    if (pb_.addr.format == kFormatAdpcm && (following & 15) == 0) {
      if (following <= end_) {
        pb_.adpcm.pred_scale = byte(following >> 1);
      }
      following += 2;
    }
    if (following <= end_) {
      current_ = following;
    } else if (pb_.addr.loopFlag != 0) {
      current_ = join(pb_.addr.loopAddressHi, pb_.addr.loopAddressLo);
      pb_.adpcm.pred_scale = pb_.adpcmLoop.loop_pred_scale;
      if (pb_.type != kTypeStream) {
        yn1_ = static_cast<s16>(pb_.adpcmLoop.loop_yn1);
        yn2_ = static_cast<s16>(pb_.adpcmLoop.loop_yn2);
      }
    } else {
      current_ = end_;
      pb_.state = 0;
    }
    return sample;
  }

 private:
  static u32 join(u16 hi, u16 lo) { return static_cast<u32>(hi) << 16 | lo; }

  u8 byte(u32 address) const { return address < size_ ? aram_[address] : 0; }

  // DSP ADPCM: frames of 8 bytes, a header (predictor and scale) and 14
  // nibbles, each a correction to what two coefficients predict.
  s32 decode() {
    if (pb_.addr.format != kFormatAdpcm) {
      return pb_.addr.format == kFormatPcm16
                 ? static_cast<s16>(byte(current_ * 2) << 8 | byte(current_ * 2 + 1))
                 : static_cast<s8>(byte(current_)) * 256;
    }
    const u8 pair = byte(current_ >> 1);
    const s32 nibble = ((((current_ & 1) != 0 ? pair : pair >> 4) & 15) ^ 8) - 8;
    const u16* a = pb_.adpcm.a[pb_.adpcm.pred_scale >> 4 & 7];
    const s64 predicted = static_cast<s64>(static_cast<s16>(a[0])) * yn1_ + static_cast<s64>(static_cast<s16>(a[1])) * yn2_;
    const s64 scaled = static_cast<s64>(nibble * (1 << (pb_.adpcm.pred_scale & 15))) * 2048;
    const s32 sample = static_cast<s32>(std::clamp<s64>((scaled + 1024 + predicted) >> 11, -32768, 32767));
    yn2_ = yn1_;
    yn1_ = sample;
    return sample;
  }

  AXPB& pb_;
  const u8* aram_;
  u32 size_;
  u32 current_;
  u32 end_;
  s32 yn1_;
  s32 yn2_;
};

// Volumes are 1.15 fixed point. The driver sets each ramp's slope 100 times a
// second and means it to last two frames; if it is late, the ramp stops at the
// end of the range instead of wrapping round.
void ramp(u16& volume, u16 delta) {
  volume = static_cast<u16>(std::clamp(volume + static_cast<s16>(delta), 0, 0xFFFF));
}

}  // namespace

// The GameCube's DSP microcode (axDspSlave, the decomp's DSPCode.c) shows the
// arithmetic: command 0 fills each bus from the studio's start and step, command
// 7 (or 0x11 in Dolby Surround mode) then overwrites left and right with the
// surround that command 14 kept from the frame before, at full level, and clears
// surround. So on the console the depop fade survives only on the effect buses.
void Mixer::beginFrame(u32 mode) {
  for (int b = 0; b < kBuses; ++b) {
    // __AXDepopFade: at most 20 a sample, and less than 160 left is dropped.
    s32 level = 0;
    s32 step = 0;
    if (depop_[b] / static_cast<s32>(kFrameSamples) != 0) {
      level = depop_[b];
      step = std::clamp(depop_[b] / static_cast<s32>(kFrameSamples), -20, 20);
      depop_[b] -= step * static_cast<s32>(kFrameSamples);
    } else {
      depop_[b] = 0;
    }
    for (s32& sample : buses_[b]) {
      sample = level;
      level -= step;
    }
  }
  for (u32 i = 0; i < kFrameSamples; ++i) {
    const s32 surround = surround_[i];
    buses_[kLeft][i] = mode == 0 ? surround : -surround;
    buses_[kRight][i] = surround;
    buses_[kSurround][i] = 0;
  }
}

void Mixer::cutOff(const AXVPB& voice) {
  for (int b = 0; b < kBuses; ++b) {
    depop_[b] += last_[voice.index][b];
    last_[voice.index][b] = 0;
  }
}

void Mixer::addVoice(AXVPB& voice, const u8* aram, u32 aramSize) {
  AXPB& pb = voice.pb;
  struct Send {
    Bus bus;
    u16* volume;
    u16 delta;
  };
  std::array<Send, kBuses> sends;
  int count = 0;
  const auto send = [&](Bus bus, u16& volume, u16 delta) { sends[count++] = {bus, &volume, delta}; };
  const bool surround = (pb.mixerCtrl & kMixSurround) != 0;
  send(kLeft, pb.mix.vL, pb.mix.vDeltaL);
  send(kRight, pb.mix.vR, pb.mix.vDeltaR);
  if (surround) {
    send(kSurround, pb.mix.vS, pb.mix.vDeltaS);
  }
  if ((pb.mixerCtrl & kMixAuxA) != 0) {
    send(kAuxALeft, pb.mix.vAuxAL, pb.mix.vDeltaAuxAL);
    send(kAuxARight, pb.mix.vAuxAR, pb.mix.vDeltaAuxAR);
    if (surround) {
      send(kAuxASurround, pb.mix.vAuxAS, pb.mix.vDeltaAuxAS);
    }
  }
  if ((pb.mixerCtrl & kMixAuxB) != 0) {
    send(kAuxBLeft, pb.mix.vAuxBL, pb.mix.vDeltaAuxBL);
    send(kAuxBRight, pb.mix.vAuxBR, pb.mix.vDeltaAuxBR);
    if (surround) {
      send(kAuxBSurround, pb.mix.vAuxBS, pb.mix.vDeltaAuxBS);
    }
  }

  const u32 ratio = pb.srcSelect == 2 ? 0x10000 : static_cast<u32>(pb.src.ratioHi) << 16 | pb.src.ratioLo;
  u32 position = pb.src.currentAddressFrac;
  s32 previous = static_cast<s16>(pb.src.last_samples[2]);
  s32 latest = static_cast<s16>(pb.src.last_samples[3]);
  auto& last = last_[voice.index];
  last.fill(0);
  {
    Reader reader(pb, aram, aramSize);
    for (u32 i = 0; i < kFrameSamples && pb.state == 1; ++i) {
      position += ratio;
      for (; position >= 0x10000 && pb.state == 1; position -= 0x10000) {
        previous = latest;
        latest = reader.next();
      }
      position &= 0xFFFF;
      const s32 sample =
          pb.srcSelect == 2 ? latest : previous + static_cast<s32>((static_cast<s64>(latest - previous) * position) >> 16);
      const s32 scaled = clamp16(static_cast<s32>(static_cast<s64>(sample) * pb.ve.currentVolume >> 15));
      ramp(pb.ve.currentVolume, static_cast<u16>(pb.ve.currentDelta));
      for (int s = 0; s < count; ++s) {
        const s32 out = static_cast<s32>(static_cast<s64>(scaled) * *sends[s].volume >> 15);
        buses_[sends[s].bus][i] += out;
        last[sends[s].bus] = out;
        if ((pb.mixerCtrl & kMixRamp) != 0) {
          ramp(*sends[s].volume, sends[s].delta);
        }
      }
    }
  }
  pb.src.currentAddressFrac = static_cast<u16>(position);
  pb.src.last_samples[2] = static_cast<u16>(previous);
  pb.src.last_samples[3] = static_cast<u16>(latest);
  // A voice that plays to its end gets no depop fade on the console; its last
  // level stays for AXSetVoiceState(0) or AXFreeVoice to fade, as the DSP's
  // dpop fields do (AXVPB.c, AXAlloc.c).
}

}  // namespace pc::ax
