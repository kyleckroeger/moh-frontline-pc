// Tests for MSL's maths as the port builds it (pc/sdk/msl/math.cpp).

#include <pc/msl_math.h>

#include <cmath>
#include <cstdint>
#include <cstring>

#include "test.hpp"

namespace {

enum MslFn { SIN, COS, TAN, ATAN, ATAN2, ACOS, ASIN, POW, FMOD, FLOOR };
const char* const kNames[] = {"sin", "cos", "tan", "atan", "atan2", "acos", "asin", "pow", "fmod", "floor"};

struct Value {
  MslFn fn;
  std::uint64_t x, y, result;
};

// The original's results, from its own machine code (tools/msl_math_vectors.py).
const Value kValues[] = {
#include "msl_math_vectors.inc"
};

double fromBits(std::uint64_t b) {
  double d;
  std::memcpy(&d, &b, 8);
  return d;
}

std::uint64_t bits(double d) {
  std::uint64_t b;
  std::memcpy(&b, &d, 8);
  return b;
}

double run(MslFn fn, double x, double y) {
  switch (fn) {
  case SIN: return pcMslSin(x);
  case COS: return pcMslCos(x);
  case TAN: return pcMslTan(x);
  case ATAN: return pcMslAtan(x);
  case ATAN2: return pcMslAtan2(x, y);
  case ACOS: return pcMslAcos(x);
  case ASIN: return pcMslAsin(x);
  case POW: return pcMslPow(x, y);
  case FMOD: return pcMslFmod(x, y);
  case FLOOR: return pcMslFloor(x);
  }
  return 0.0;
}

}  // namespace

// Every bit of every result, but a NaN's: x86 and the Gekko make different default NaNs (inf - inf is
// 0xFFF8... here, 0x7FF8... there), and nothing in the game looks inside one.
TEST(msl, matches_the_original_machine_code) {
  int mismatches = 0;
  for (const Value& v : kValues) {
    const double got = run(v.fn, fromBits(v.x), fromBits(v.y));
    const bool same = bits(got) == v.result || (std::isnan(got) && std::isnan(fromBits(v.result)));
    if (!same && ++mismatches <= 10) {
      std::fprintf(stderr, "%s(%016llx, %016llx): %016llx, the original %016llx\n", kNames[v.fn],
                   (unsigned long long)v.x, (unsigned long long)v.y, (unsigned long long)bits(got),
                   (unsigned long long)v.result);
    }
  }
  CHECK(mismatches == 0);
}

// Values fdlibm is known for.
TEST(msl, known_fdlibm_values) {
  // sin, cos and tan of 1e22 need the full argument reduction (k_rem_pio2); these are the exact results rounded.
  CHECK(bits(pcMslSin(1e22)) == 0xbfeb453ab76bf397ull);  // -0.8522008497671888
  CHECK(bits(pcMslCos(1e22)) == 0x3fe0be2cef01c8f4ull);  //  0.5232147853951389
  CHECK(bits(pcMslTan(1e22)) == 0xbffa0f79c1b6b257ull);  // -1.628778225606899
  CHECK(pcMslSin(0.0) == 0.0 && std::signbit(pcMslSin(-0.0)));
  CHECK(pcMslCos(0.0) == 1.0);
  CHECK(pcMslAtan2(0.0, -1.0) == 3.1415926535897931160);  // pi + tiny rounds to pi
  CHECK(pcMslAcos(-1.0) == 3.1415926535897931160);
  CHECK(pcMslAtan(INFINITY) == 1.5707963267948965580);
  CHECK(pcMslPow(2.0, 10.0) == 1024.0);
  CHECK(pcMslPow(-2.0, 3.0) == -8.0);
  CHECK(pcMslPow(0.0, 0.0) == 1.0);
  CHECK(pcMslFmod(10.5, 3.0) == 1.5 && pcMslFmod(-10.5, 3.0) == -1.5);
  CHECK(pcMslFloor(-2.5) == -3.0 && pcMslFloor(2.5) == 2.0 && std::signbit(pcMslFloor(-0.0)));
}

// MSL's NaN is the float 0x7FFFFFFF widened, not the host's default NaN.
TEST(msl, nan_is_msls) {
  CHECK(bits(pcMslAcos(2.0)) == 0x7fffffffe0000000ull);
  CHECK(bits(pcMslAsin(-1.5)) == 0x7fffffffe0000000ull);
  CHECK(bits(pcMslPow(-2.0, 0.5)) == 0x7fffffffe0000000ull);
  CHECK(bits(pcMslSqrt(-1.0)) == 0x7fffffffe0000000ull);
}

// MSL's inline sqrt: Newton steps from frsqrte, so not always the correctly rounded root.
TEST(msl, sqrt_is_newtons) {
  CHECK(pcMslSqrt(4.0) == 2.0);
  CHECK(pcMslSqrt(0.0) == 0.0 && !std::signbit(pcMslSqrt(-0.0)));  // -0 gives +0
  CHECK(pcMslSqrt(0.25) == 0.5);
  // From pcFrsqrte's estimate, sqrt(2) comes out one below the correctly rounded root, as the original's code does
  // from the same estimate (pow(2, 0.5) in msl_math_vectors.inc). The Gekko's own estimate may end elsewhere.
  CHECK(bits(pcMslSqrt(2.0)) == 0x3ff6a09e667f3bccull);
  CHECK(bits(std::sqrt(2.0)) == 0x3ff6a09e667f3bcdull);
}
