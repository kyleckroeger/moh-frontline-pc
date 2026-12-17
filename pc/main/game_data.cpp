// Things the game links against that neither its source files nor the SDK
// provide on PC.

#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

// --- A constant no decomp source file defines (the decomp's
// research/data/init/unassigned.cpp) ------------------------------------------

extern const float DEFAULT_FOV;
const float DEFAULT_FOV = 35.0f;

// --- Debug output -------------------------------------------------------------

// Empty in the released game, whose files each see an empty inline or call this
// one. MOH_DEBUG=1 in the environment prints the messages.
void DebugMsg(const char* format, ...) {
  static const bool enabled = std::getenv("MOH_DEBUG") != nullptr;
  if (!enabled) {
    return;
  }
  va_list args;
  va_start(args, format);
  std::vfprintf(stderr, format, args);
  va_end(args);
}

// The decomp keeps some strings of functions the original's linker removed by
// passing them to these. Nothing calls the functions that do.
void UserInterfaceBlockItem(const void*) {}
void ShellMenuBlockItem(const void*) {}
void RcmpMainBlockItem(const void*) {}

// The decomp defines this template in the files where the original emitted it,
// and only declares it in others. Those need a copy that surely exists.
template <class T>
T MathFunClamp(T value, T low, T high) {
  return value < low ? low : value > high ? high : value;
}
template int MathFunClamp<int>(int, int, int);
template float MathFunClamp<float>(float, float, float);

// --- The C library's character tables -----------------------------------------

// The game's inlined isspace and tolower read CodeWarrior's tables directly.
namespace {

using Table = std::array<unsigned char, 256>;

constexpr Table makeTypes() {
  Table t{};
  for (int c = 0; c < 256; ++c) {
    const bool isUpper = c >= 'A' && c <= 'Z';
    const bool isLower = c >= 'a' && c <= 'z';
    const bool isDigit = c >= '0' && c <= '9';
    const bool isHex = isDigit || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
    const bool isMotion = c >= '\t' && c <= '\r';
    const bool isControl = (c < 0x20 && !isMotion) || c == 0x7f;
    const bool isPunctuation = c > ' ' && c < 0x7f && !isUpper && !isLower && !isDigit;
    t[c] = static_cast<unsigned char>((isControl ? 0x01 : 0) | (isMotion ? 0x02 : 0) | (c == ' ' ? 0x04 : 0) |
                                      (isPunctuation ? 0x08 : 0) | (isDigit ? 0x10 : 0) | (isHex ? 0x20 : 0) |
                                      (isLower ? 0x40 : 0) | (isUpper ? 0x80 : 0));
  }
  return t;
}

constexpr Table makeLower() {
  Table t{};
  for (int c = 0; c < 256; ++c) {
    t[c] = static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
  }
  return t;
}

}  // namespace

// The game declares both as arrays of unsigned char.
extern "C" {
extern const Table __ctype_map;
extern const Table __lower_map;
const Table __ctype_map = makeTypes();
const Table __lower_map = makeLower();
}
