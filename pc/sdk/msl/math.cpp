/* The GameCube C library's (MSL's) double-precision maths, which the game calls for sin, cos, tan, atan, atan2,
 * acos, asin, pow, fmod, floor and sqrt (pc/msl_math.h). The host's library gives the right answer to within an
 * ulp or so but not always the same bits; the game's movement and collision amplify the last bit.
 *
 * The functions are Sun's fdlibm 5.3 as MSL builds it, ported from the decomp's sources
 * (src/tww/PowerPC_EABI_Support/MSL/MSL_C/MSL_Common_Embedded/Math/Double_precision, which match the original's
 * code byte for byte), with the original's rounding:
 *  - MWCC built them with -fp_contract on, so a*b+c rounds once (fmadd, fmsub, fnmadd, fnmsub). This file is
 *    compiled with FMA3 and -ffp-contract=on; where clang's fusing alone would differ from MWCC's, the code
 *    calls fma() itself. tests/msl_math_tests.cpp checks every function against values the original's own
 *    machine code gives (tools/msl_math_vectors.py runs it from the decomp's reference executable).
 *  - sqrt is MSL's inline version from math.h, four Newton steps from the Gekko's frsqrte estimate, as acos, asin
 *    and pow use it; frsqrte is pcFrsqrte (pc/msl_math.h).
 *  - NaN results that fdlibm makes with NAN are MSL's __float_nan, the float 0x7FFFFFFF widened to a double.
 *  - pow sets errno to EDOM (33 in MSL) for a negative number to a non-integer power; the game never reads errno,
 *    so the port leaves it alone.
 *
 * ====================================================
 * Copyright (C) 1993 by Sun Microsystems, Inc. All rights reserved.
 *
 * Developed at SunSoft, a Sun Microsystems, Inc. business.
 * Permission to use, copy, modify, and distribute this
 * software is freely granted, provided that this notice
 * is preserved.
 * ====================================================
 */
#include <pc/msl_math.h>

#include <cmath>
#include <cstdint>
#include <cstring>

namespace {

inline std::int32_t hi(double x) {
  std::uint64_t b;
  std::memcpy(&b, &x, 8);
  return (std::int32_t)(b >> 32);
}
inline std::uint32_t lo(double x) {
  std::uint64_t b;
  std::memcpy(&b, &x, 8);
  return (std::uint32_t)b;
}
inline double fromWords(std::uint32_t h, std::uint32_t l) {
  std::uint64_t b = ((std::uint64_t)h << 32) | l;
  double x;
  std::memcpy(&x, &b, 8);
  return x;
}
inline void setHi(double& x, std::int32_t h) { x = fromWords((std::uint32_t)h, lo(x)); }
inline void setLo(double& x, std::uint32_t l) { x = fromWords((std::uint32_t)hi(x), l); }
inline double fabsBits(double x) { return fromWords((std::uint32_t)hi(x) & 0x7fffffffu, lo(x)); }

// MSL's NAN: the float __float_nan (0x7FFFFFFF), widened.
inline double mslNan() { return fromWords(0x7fffffffu, 0xe0000000u); }

// MSL's math.h sqrt, inlined wherever fdlibm calls sqrt.
double mslSqrt(double x) {
  if (x > 0.0) {
    double guess = pcFrsqrte(x);
    for (int i = 0; i < 4; i++)
      guess = (0.5 * guess) * std::fma(-(guess * guess), x, 3.0);
    return x * guess;
  } else if (x == 0)
    return 0;
  else if (x != 0)
    return mslNan();
  return HUGE_VALF;
}

double copysign_(double x, double y) {
  setHi(x, (hi(x) & 0x7fffffff) | (hi(y) & (std::int32_t)0x80000000));
  return x;
}

double floor_(double x) {
  static const double huge = 1.0e300;
  std::int32_t i0, i1, j0;
  std::uint32_t i, j;
  i0 = hi(x);
  i1 = (std::int32_t)lo(x);
  j0 = ((i0 >> 20) & 0x7ff) - 0x3ff;
  if (j0 < 20) {
    if (j0 < 0) {
      if (huge + x > 0.0) {
        if (i0 >= 0) {
          i0 = i1 = 0;
        } else if (((i0 & 0x7fffffff) | i1) != 0) {
          i0 = (std::int32_t)0xbff00000;
          i1 = 0;
        }
      }
    } else {
      i = (0x000fffff) >> j0;
      if (((i0 & i) | i1) == 0)
        return x;
      if (huge + x > 0.0) {
        if (i0 < 0)
          i0 += (0x00100000) >> j0;
        i0 &= (~i);
        i1 = 0;
      }
    }
  } else if (j0 > 51) {
    if (j0 == 0x400)
      return x + x;
    else
      return x;
  } else {
    i = ((std::uint32_t)(0xffffffff)) >> (j0 - 20);
    if ((i1 & i) == 0)
      return x;
    if (huge + x > 0.0) {
      if (i0 < 0) {
        if (j0 == 20)
          i0 += 1;
        else {
          j = i1 + (1u << (52 - j0));
          if (j < (std::uint32_t)i1)
            i0 += 1;
          i1 = (std::int32_t)j;
        }
      }
      i1 &= (~i);
    }
  }
  return fromWords((std::uint32_t)i0, (std::uint32_t)i1);
}

double ldexp_(double x, int n) {
  static const double two54 = 1.80143985094819840000e+16, twom54 = 5.55111512312578270212e-17, big = 1.0e+300,
                      tiny = 1.0e-300;
  std::int32_t k, hx, lx;
  if (!std::isfinite(x) || x == 0.0)
    return x;
  hx = hi(x);
  lx = (std::int32_t)lo(x);
  k = (hx & 0x7ff00000) >> 20;
  if (k == 0) {
    if ((lx | (hx & 0x7fffffff)) == 0)
      return x;
    x *= two54;
    hx = hi(x);
    k = ((hx & 0x7ff00000) >> 20) - 54;
    if (n < -50000)
      return tiny * x;
  }
  if (k == 0x7ff)
    return x + x;
  k = k + n;
  if (k > 0x7fe)
    return big * copysign_(big, x);
  if (k > 0) {
    setHi(x, (hx & (std::int32_t)0x800fffff) | (k << 20));
    return x;
  }
  if (k <= -54) {
    if (n > 50000)
      return big * copysign_(big, x);
    else
      return tiny * copysign_(tiny, x);
  }
  k += 54;
  setHi(x, (hx & (std::int32_t)0x800fffff) | (k << 20));
  return x * twom54;
}

// k_sin.c
double kernelSin(double x, double y, int iy) {
  static const double half = 5.00000000000000000000e-01, S1 = -1.66666666666666324348e-01,
                      S2 = 8.33333333332248946124e-03, S3 = -1.98412698298579493134e-04,
                      S4 = 2.75573137070700676789e-06, S5 = -2.50507602534068634195e-08,
                      S6 = 1.58969099521155010221e-10;
  double z, r, v;
  std::int32_t ix;
  ix = hi(x) & 0x7fffffff;
  if (ix < 0x3e400000) {
    if ((int)x == 0)
      return x;
  }
  z = x * x;
  v = z * x;
  r = S2 + z * (S3 + z * (S4 + z * (S5 + z * S6)));
  if (iy == 0)
    return x + v * (S1 + z * r);
  else
    return x - ((z * (half * y - v * r) - y) - v * S1);
}

// k_cos.c
double kernelCos(double x, double y) {
  static const double one = 1.00000000000000000000e+00, C1 = 4.16666666666666019037e-02,
                      C2 = -1.38888888888741095749e-03, C3 = 2.48015872894767294178e-05,
                      C4 = -2.75573143513906633035e-07, C5 = 2.08757232129817482790e-09,
                      C6 = -1.13596475577881948265e-11;
  double a, hz, z, r, qx;
  std::int32_t ix;
  ix = hi(x) & 0x7fffffff;
  if (ix < 0x3e400000) {
    if (((int)x) == 0)
      return one;
  }
  z = x * x;
  r = z * (C1 + z * (C2 + z * (C3 + z * (C4 + z * (C5 + z * C6)))));
  if (ix < 0x3FD33333)
    return one - (0.5 * z - (z * r - x * y));
  else {
    if (ix > 0x3fe90000) {
      qx = 0.28125;
    } else {
      qx = fromWords((std::uint32_t)(ix - 0x00200000), 0);
    }
    hz = 0.5 * z - qx;
    a = one - qx;
    return a - (hz - (z * r - x * y));
  }
}

// k_tan.c
double kernelTan(double x, double y, int iy) {
  static const double one = 1.00000000000000000000e+00, pio4 = 7.85398163397448278999e-01,
                      pio4lo = 3.06161699786838301793e-17;
  static const double T[] = {
      3.33333333333334091986e-01, 1.33333333333201242699e-01, 5.39682539762260521377e-02,
      2.18694882948595424599e-02, 8.86323982359930005737e-03, 3.59207910759131235356e-03,
      1.45620945432529025516e-03, 5.88041240820264096874e-04, 2.46463134818469906812e-04,
      7.81794442939557092300e-05, 7.14072491382608190305e-05, -1.85586374855275456654e-05,
      2.59073051863633712884e-05,
  };
  double z, r, v, w, s;
  std::int32_t ix, hx;
  hx = hi(x);
  ix = hx & 0x7fffffff;
  if (ix < 0x3e300000) {
    if ((int)x == 0) {
      if (((ix | (std::int32_t)lo(x)) | (iy + 1)) == 0) {
        double ret = std::fabs(x);
        return one / ret;
      } else
        return (iy == 1) ? x : -one / x;
    }
  }
  if (ix >= 0x3FE59428) {
    if (hx < 0) {
      x = -x;
      y = -y;
    }
    z = pio4 - x;
    w = pio4lo - y;
    x = z + w;
    y = 0.0;
  }
  z = x * x;
  w = z * z;
  r = T[1] + w * (T[3] + w * (T[5] + w * (T[7] + w * (T[9] + w * T[11]))));
  v = z * (T[2] + w * (T[4] + w * (T[6] + w * (T[8] + w * (T[10] + w * T[12])))));
  s = z * x;
  r = y + z * (s * (r + v) + y);
  r += T[0] * s;
  w = x + r;
  if (ix >= 0x3FE59428) {
    v = (double)iy;
    return (double)(1 - ((hx >> 30) & 2)) * (v - 2.0 * (x - (w * w / (w + v) - r)));
  }
  if (iy == 1)
    return w;
  else {
    double a, t;
    z = w;
    setLo(z, 0);
    v = r - (z - x);
    t = a = -1.0 / w;
    setLo(t, 0);
    s = 1.0 + t * z;
    return t + a * (s + t * v);
  }
}

// k_rem_pio2.c
int kernelRemPio2(double* x, double* y, int e0, int nx, int prec, const std::int32_t* ipio2) {
  static const int init_jk[] = {2, 3, 4, 6};
  static const double PIo2[] = {
      1.57079625129699707031e+00, 7.54978941586159635335e-08, 5.39030252995776476554e-15,
      3.28200341580791294123e-22, 1.27065575308067607349e-29, 1.22933308981111328932e-36,
      2.73370053816464559624e-44, 2.16741683877804819444e-51,
  };
  static const double zero = 0.0, one = 1.0, two24 = 1.67772160000000000000e+07,
                      twon24 = 5.96046447753906250000e-08;
  int jz, jx, jv, jp, jk, carry, n, iq[20], i, j, k, m, q0, ih;
  double z, fw, f[20], fq[20], q[20];
  jk = init_jk[prec];
  jp = jk;
  jx = nx - 1;
  jv = (e0 - 3) / 24;
  if (jv < 0)
    jv = 0;
  q0 = e0 - 24 * (jv + 1);
  j = jv - jx;
  m = jx + jk;
  for (i = 0; i <= m; i++, j++)
    f[i] = (j < 0) ? zero : (double)ipio2[j];
  for (i = 0; i <= jk; i++) {
    for (j = 0, fw = 0.0; j <= jx; j++)
      fw += x[j] * f[jx + i - j];
    q[i] = fw;
  }
  jz = jk;
recompute:
  for (i = 0, j = jz, z = q[jz]; j > 0; i++, j--) {
    fw = (double)((int)(twon24 * z));
    iq[i] = (int)(z - two24 * fw);
    z = q[j - 1] + fw;
  }
  z = ldexp_(z, q0);
  z -= 8.0 * floor_(z * 0.125);
  n = (int)z;
  z -= (double)n;
  ih = 0;
  if (q0 > 0) {
    i = (iq[jz - 1] >> (24 - q0));
    n += i;
    iq[jz - 1] -= i << (24 - q0);
    ih = iq[jz - 1] >> (23 - q0);
  } else if (q0 == 0)
    ih = iq[jz - 1] >> 23;
  else if (z >= 0.5)
    ih = 2;
  if (ih > 0) {
    n += 1;
    carry = 0;
    for (i = 0; i < jz; i++) {
      j = iq[i];
      if (carry == 0) {
        if (j != 0) {
          carry = 1;
          iq[i] = 0x1000000 - j;
        }
      } else
        iq[i] = 0xffffff - j;
    }
    if (q0 > 0) {
      switch (q0) {
      case 1:
        iq[jz - 1] &= 0x7fffff;
        break;
      case 2:
        iq[jz - 1] &= 0x3fffff;
        break;
      }
    }
    if (ih == 2) {
      z = one - z;
      if (carry != 0)
        z -= ldexp_(one, q0);
    }
  }
  if (z == zero) {
    j = 0;
    for (i = jz - 1; i >= jk; i--)
      j |= iq[i];
    if (j == 0) {
      for (k = 1; iq[jk - k] == 0; k++)
        ;
      for (i = jz + 1; i <= jz + k; i++) {
        f[jx + i] = (double)ipio2[jv + i];
        for (j = 0, fw = 0.0; j <= jx; j++)
          fw += x[j] * f[jx + i - j];
        q[i] = fw;
      }
      jz += k;
      goto recompute;
    }
  }
  if (z == 0.0) {
    jz -= 1;
    q0 -= 24;
    while (iq[jz] == 0) {
      jz--;
      q0 -= 24;
    }
  } else {
    z = ldexp_(z, -q0);
    if (z >= two24) {
      fw = (double)((int)(twon24 * z));
      iq[jz] = (int)(z - two24 * fw);
      jz += 1;
      q0 += 24;
      iq[jz] = (int)fw;
    } else
      iq[jz] = (int)z;
  }
  fw = ldexp_(one, q0);
  for (i = jz; i >= 0; i--) {
    q[i] = fw * (double)iq[i];
    fw *= twon24;
  }
  for (i = jz; i >= 0; i--) {
    for (fw = 0.0, k = 0; k <= jp && k <= jz - i; k++)
      fw += PIo2[k] * q[i + k];
    fq[jz - i] = fw;
  }
  switch (prec) {
  case 0:
    fw = 0.0;
    for (i = jz; i >= 0; i--)
      fw += fq[i];
    y[0] = (ih == 0) ? fw : -fw;
    break;
  case 1:
  case 2:
    fw = 0.0;
    for (i = jz; i >= 0; i--)
      fw += fq[i];
    y[0] = (ih == 0) ? fw : -fw;
    fw = fq[0] - fw;
    for (i = 1; i <= jz; i++)
      fw += fq[i];
    y[1] = (ih == 0) ? fw : -fw;
    break;
  case 3:
    for (i = jz; i > 0; i--) {
      fw = fq[i - 1] + fq[i];
      fq[i] += fq[i - 1] - fw;
      fq[i - 1] = fw;
    }
    for (i = jz; i > 1; i--) {
      fw = fq[i - 1] + fq[i];
      fq[i] += fq[i - 1] - fw;
      fq[i - 1] = fw;
    }
    for (fw = 0.0, i = jz; i >= 2; i--)
      fw += fq[i];
    if (ih == 0) {
      y[0] = fq[0];
      y[1] = fq[1];
      y[2] = fw;
    } else {
      y[0] = -fq[0];
      y[1] = -fq[1];
      y[2] = -fw;
    }
  }
  return n & 7;
}

// e_rem_pio2.c
int remPio2(double x, double* y) {
  static const std::int32_t two_over_pi[] = {
      0xA2F983, 0x6E4E44, 0x1529FC, 0x2757D1, 0xF534DD, 0xC0DB62, 0x95993C, 0x439041, 0xFE5163, 0xABDEBB, 0xC561B7,
      0x246E3A, 0x424DD2, 0xE00649, 0x2EEA09, 0xD1921C, 0xFE1DEB, 0x1CB129, 0xA73EE8, 0x8235F5, 0x2EBB44, 0x84E99C,
      0x7026B4, 0x5F7E41, 0x3991D6, 0x398353, 0x39F49C, 0x845F8B, 0xBDF928, 0x3B1FF8, 0x97FFDE, 0x05980F, 0xEF2F11,
      0x8B5A0A, 0x6D1F6D, 0x367ECF, 0x27CB09, 0xB74F46, 0x3F669E, 0x5FEA2D, 0x7527BA, 0xC7EBE5, 0xF17B3D, 0x0739F7,
      0x8A5292, 0xEA6BFB, 0x5FB11F, 0x8D5D08, 0x560330, 0x46FC7B, 0x6BABF0, 0xCFBC20, 0x9AF436, 0x1DA9E3, 0x91615E,
      0xE61B08, 0x659985, 0x5F14A0, 0x68408D, 0xFFD880, 0x4D7327, 0x310606, 0x1556CA, 0x73A8C9, 0x60E27B, 0xC08C6B,
  };
  static const std::int32_t npio2_hw[] = {
      0x3FF921FB, 0x400921FB, 0x4012D97C, 0x401921FB, 0x401F6A7A, 0x4022D97C, 0x4025FDBB, 0x402921FB,
      0x402C463A, 0x402F6A7A, 0x4031475C, 0x4032D97C, 0x40346B9C, 0x4035FDBB, 0x40378FDB, 0x403921FB,
      0x403AB41B, 0x403C463A, 0x403DD85A, 0x403F6A7A, 0x40407E4C, 0x4041475C, 0x4042106C, 0x4042D97C,
      0x4043A28C, 0x40446B9C, 0x404534AC, 0x4045FDBB, 0x4046C6CB, 0x40478FDB, 0x404858EB, 0x404921FB,
  };
  static const double zero = 0.00000000000000000000e+00, half = 5.00000000000000000000e-01,
                      two24 = 1.67772160000000000000e+07, invpio2 = 6.36619772367581382433e-01,
                      pio2_1 = 1.57079632673412561417e+00, pio2_1t = 6.07710050650619224932e-11,
                      pio2_2 = 6.07710050630396597660e-11, pio2_2t = 2.02226624879595063154e-21,
                      pio2_3 = 2.02226624871116645580e-21, pio2_3t = 8.47842766036889956997e-32;
  double z, w, t, r, fn;
  double tx[3];
  int e0, i, j, nx, n, ix, hx;
  hx = hi(x);
  ix = hx & 0x7fffffff;
  if (ix <= 0x3fe921fb) {
    y[0] = x;
    y[1] = 0;
    return 0;
  }
  if (ix < 0x4002d97c) {
    if (hx > 0) {
      z = x - pio2_1;
      if (ix != 0x3ff921fb) {
        y[0] = z - pio2_1t;
        y[1] = (z - y[0]) - pio2_1t;
      } else {
        z -= pio2_2;
        y[0] = z - pio2_2t;
        y[1] = (z - y[0]) - pio2_2t;
      }
      return 1;
    } else {
      z = x + pio2_1;
      if (ix != 0x3ff921fb) {
        y[0] = z + pio2_1t;
        y[1] = (z - y[0]) + pio2_1t;
      } else {
        z += pio2_2;
        y[0] = z + pio2_2t;
        y[1] = (z - y[0]) + pio2_2t;
      }
      return -1;
    }
  }
  if (ix <= 0x413921fb) {
    t = std::fabs(x);
    n = (int)(t * invpio2 + half);
    fn = (double)n;
    r = t - fn * pio2_1;
    w = fn * pio2_1t;
    if (n < 32 && ix != npio2_hw[n - 1]) {
      y[0] = r - w;
    } else {
      j = ix >> 20;
      y[0] = r - w;
      i = j - (((hi(y[0])) >> 20) & 0x7ff);
      if (i > 16) {
        t = r;
        r = t - fn * pio2_2;
        w = fn * pio2_2t - ((t - r) - fn * pio2_2);
        y[0] = r - w;
        i = j - (((hi(y[0])) >> 20) & 0x7ff);
        if (i > 49) {
          t = r;
          w = fn * pio2_3;
          r = t - w;
          w = fn * pio2_3t - ((t - r) - w);
          y[0] = r - w;
        }
      }
    }
    y[1] = (r - y[0]) - w;
    if (hx < 0) {
      y[0] = -y[0];
      y[1] = -y[1];
      return -n;
    } else
      return n;
  }
  if (ix >= 0x7ff00000) {
    y[0] = y[1] = x - x;
    return 0;
  }
  e0 = (ix >> 20) - 1046;
  z = fromWords((std::uint32_t)(ix - (e0 << 20)), lo(x));
  for (i = 0; i < 2; i++) {
    tx[i] = (double)((int)(z));
    z = (z - tx[i]) * two24;
  }
  tx[2] = z;
  nx = 3;
  while (tx[nx - 1] == zero)
    nx--;
  n = kernelRemPio2(tx, y, e0, nx, 2, two_over_pi);
  if (hx < 0) {
    y[0] = -y[0];
    y[1] = -y[1];
    return -n;
  }
  return n;
}

// s_atan.c
double atan_(double x) {
  static const double atanhi[] = {
      4.63647609000806093515e-01,
      7.85398163397448278999e-01,
      9.82793723247329054082e-01,
      1.57079632679489655800e+00,
  };
  static const double atanlo[] = {
      2.26987774529616870924e-17,
      3.06161699786838301793e-17,
      1.39033110312309984516e-17,
      6.12323399573676603587e-17,
  };
  static const double aT[] = {
      3.33333333333329318027e-01,  -1.99999999998764832476e-01, 1.42857142725034663711e-01,
      -1.11111104054623557880e-01, 9.09088713343650656196e-02,  -7.69187620504482999495e-02,
      6.66107313738753120669e-02,  -5.83357013379057348645e-02, 4.97687799461593236017e-02,
      -3.65315727442169155270e-02, 1.62858201153657823623e-02,
  };
  static const double one = 1.0, huge = 1.0e300;
  double w, s1, s2, z;
  int ix, hx, id;
  hx = hi(x);
  ix = hx & 0x7fffffff;
  if (ix >= 0x44100000) {
    if (ix > 0x7ff00000 || (ix == 0x7ff00000 && (lo(x) != 0)))
      return x + x;
    if (hx > 0)
      return atanhi[3] + atanlo[3];
    else
      return -atanhi[3] - atanlo[3];
  }
  if (ix < 0x3fdc0000) {
    if (ix < 0x3e200000) {
      if (huge + x > one)
        return x;
    }
    id = -1;
  } else {
    x = fabsBits(x);
    if (ix < 0x3ff30000) {
      if (ix < 0x3fe60000) {
        id = 0;
        x = (2.0 * x - one) / (2.0 + x);
      } else {
        id = 1;
        x = (x - one) / (x + one);
      }
    } else {
      if (ix < 0x40038000) {
        id = 2;
        x = (x - 1.5) / (one + 1.5 * x);
      } else {
        id = 3;
        x = -1.0 / x;
      }
    }
  }
  z = x * x;
  w = z * z;
  s1 = z * (aT[0] + w * (aT[2] + w * (aT[4] + w * (aT[6] + w * (aT[8] + w * aT[10])))));
  s2 = w * (aT[1] + w * (aT[3] + w * (aT[5] + w * (aT[7] + w * aT[9]))));
  if (id < 0)
    return x - x * (s1 + s2);
  else {
    z = atanhi[id] - ((x * (s1 + s2) - atanlo[id]) - x);
    return (hx < 0) ? -z : z;
  }
}

// e_atan2.c
double atan2_(double y, double x) {
  static const double tiny = 1.0e-300, zero = 0.0, pi_o_4 = 7.8539816339744827900E-01,
                      pi_o_2 = 1.5707963267948965580E+00, pi = 3.1415926535897931160E+00,
                      pi_lo = 1.2246467991473531772E-16;
  double z;
  int k, m, hx, hy, ix, iy;
  std::uint32_t lx, ly;
  hx = hi(x);
  ix = hx & 0x7fffffff;
  lx = lo(x);
  hy = hi(y);
  iy = hy & 0x7fffffff;
  ly = lo(y);
  if (((std::uint32_t)ix | ((lx | -lx) >> 31)) > 0x7ff00000u || ((std::uint32_t)iy | ((ly | -ly) >> 31)) > 0x7ff00000u)
    return x + y;
  if ((((std::uint32_t)hx - 0x3ff00000u) | lx) == 0)
    return atan_(y);
  m = ((hy >> 31) & 1) | ((hx >> 30) & 2);
  if ((iy | ly) == 0) {
    switch (m) {
    case 0:
    case 1:
      return y;
    case 2:
      return pi + tiny;
    case 3:
      return -pi - tiny;
    }
  }
  if ((ix | lx) == 0)
    return (hy < 0) ? -pi_o_2 - tiny : pi_o_2 + tiny;
  if (ix == 0x7ff00000) {
    if (iy == 0x7ff00000) {
      switch (m) {
      case 0:
        return pi_o_4 + tiny;
      case 1:
        return -pi_o_4 - tiny;
      case 2:
        return 3.0 * pi_o_4 + tiny;
      case 3:
        return -3.0 * pi_o_4 - tiny;
      }
    } else {
      switch (m) {
      case 0:
        return zero;
      case 1:
        return -zero;
      case 2:
        return pi + tiny;
      case 3:
        return -pi - tiny;
      }
    }
  }
  if (iy == 0x7ff00000)
    return (hy < 0) ? -pi_o_2 - tiny : pi_o_2 + tiny;
  k = (iy - ix) >> 20;
  if (k > 60)
    z = pi_o_2 + 0.5 * pi_lo;
  else if (hx < 0 && k < -60)
    z = 0.0;
  else
    z = atan_(fabsBits(y / x));
  switch (m) {
  case 0:
    return z;
  case 1:
    setHi(z, hi(z) ^ (std::int32_t)0x80000000);
    return z;
  case 2:
    return pi - (z - pi_lo);
  default:
    return (z - pi_lo) - pi;
  }
}

// e_acos.c and e_asin.c's coefficients
const double pS0 = 1.66666666666666657415e-01, pS1 = -3.25565818622400915405e-01, pS2 = 2.01212532134862925881e-01,
             pS3 = -4.00555345006794114027e-02, pS4 = 7.91534994289814532176e-04, pS5 = 3.47933107596021167570e-05,
             qS1 = -2.40339491173441421878e+00, qS2 = 2.02094576023350569471e+00, qS3 = -6.88283971605453293030e-01,
             qS4 = 7.70381505559019352791e-02;

double acos_(double x) {
  static const double one = 1.00000000000000000000e+00, pi = 3.14159265358979311600e+00,
                      pio2_hi = 1.57079632679489655800e+00, pio2_lo = 6.12323399573676603587e-17;
  double z, p, q, r, w, s, c, df;
  int hx, ix;
  hx = hi(x);
  ix = hx & 0x7fffffff;
  if (ix >= 0x3ff00000) {
    if (((ix - 0x3ff00000) | (std::int32_t)lo(x)) == 0) {
      if (hx > 0)
        return 0.0;
      else
        return pi + 2.0 * pio2_lo;
    }
    return mslNan();
  }
  if (ix < 0x3fe00000) {
    if (ix <= 0x3c600000)
      return pio2_hi + pio2_lo;
    z = x * x;
    p = z * (pS0 + z * (pS1 + z * (pS2 + z * (pS3 + z * (pS4 + z * pS5)))));
    q = one + z * (qS1 + z * (qS2 + z * (qS3 + z * qS4)));
    r = p / q;
    return pio2_hi - (x - (pio2_lo - x * r));
  } else if (hx < 0) {
    z = (one + x) * 0.5;
    p = z * (pS0 + z * (pS1 + z * (pS2 + z * (pS3 + z * (pS4 + z * pS5)))));
    q = one + z * (qS1 + z * (qS2 + z * (qS3 + z * qS4)));
    s = mslSqrt(z);
    r = p / q;
    w = r * s - pio2_lo;
    return pi - 2.0 * (s + w);
  } else {
    z = (one - x) * 0.5;
    s = mslSqrt(z);
    df = s;
    setLo(df, 0);
    c = (z - df * df) / (s + df);
    p = z * (pS0 + z * (pS1 + z * (pS2 + z * (pS3 + z * (pS4 + z * pS5)))));
    q = one + z * (qS1 + z * (qS2 + z * (qS3 + z * qS4)));
    r = p / q;
    w = r * s + c;
    return 2.0 * (df + w);
  }
}

double asin_(double x) {
  static const double one = 1.00000000000000000000e+00, huge = 1.000e+300, pio2_hi = 1.57079632679489655800e+00,
                      pio2_lo = 6.12323399573676603587e-17, pio4_hi = 7.85398163397448278999e-01;
  double t = 0.0, w, p, q, c, r, s;
  int hx, ix;
  hx = hi(x);
  ix = hx & 0x7fffffff;
  if (ix >= 0x3ff00000) {
    if (((ix - 0x3ff00000) | (std::int32_t)lo(x)) == 0)
      return x * pio2_hi + x * pio2_lo;
    return mslNan();
  } else if (ix < 0x3fe00000) {
    if (ix < 0x3e400000) {
      if (huge + x > one)
        return x;
    } else
      t = x * x;
    p = t * (pS0 + t * (pS1 + t * (pS2 + t * (pS3 + t * (pS4 + t * pS5)))));
    q = one + t * (qS1 + t * (qS2 + t * (qS3 + t * qS4)));
    w = p / q;
    return x + x * w;
  }
  w = one - std::fabs(x);
  t = w * 0.5;
  p = t * (pS0 + t * (pS1 + t * (pS2 + t * (pS3 + t * (pS4 + t * pS5)))));
  q = one + t * (qS1 + t * (qS2 + t * (qS3 + t * qS4)));
  s = mslSqrt(t);
  if (ix >= 0x3FEF3333) {
    w = p / q;
    t = pio2_hi - (2.0 * (s + s * w) - pio2_lo);
  } else {
    w = s;
    setLo(w, 0);
    c = (t - w * w) / (s + w);
    r = p / q;
    p = 2.0 * s * r - (pio2_lo - 2.0 * c);
    q = pio4_hi - 2.0 * w;
    t = pio4_hi - (p - q);
  }
  if (hx > 0)
    return t;
  else
    return -t;
}

// e_fmod.c
double fmod_(double x, double y) {
  static const double one = 1.0, Zero[] = {0.0, -0.0};
  int n, hx, hy, hz, ix, iy, sx, i;
  std::uint32_t lx, ly, lz;
  hx = hi(x);
  lx = lo(x);
  hy = hi(y);
  ly = lo(y);
  sx = hx & (int)0x80000000;
  hx ^= sx;
  hy &= 0x7fffffff;
  if ((hy | (int)ly) == 0 || (hx >= 0x7ff00000) || (((std::uint32_t)hy | ((ly | -ly) >> 31)) > 0x7ff00000u))
    return (x * y) / (x * y);
  if (hx <= hy) {
    if ((hx < hy) || (lx < ly))
      return x;
    if (lx == ly)
      return Zero[(std::uint32_t)sx >> 31];
  }
  if (hx < 0x00100000) {
    if (hx == 0) {
      for (ix = -1043, i = (int)lx; i > 0; i <<= 1)
        ix -= 1;
    } else {
      for (ix = -1022, i = (hx << 11); i > 0; i <<= 1)
        ix -= 1;
    }
  } else
    ix = (hx >> 20) - 1023;
  if (hy < 0x00100000) {
    if (hy == 0) {
      for (iy = -1043, i = (int)ly; i > 0; i <<= 1)
        iy -= 1;
    } else {
      for (iy = -1022, i = (hy << 11); i > 0; i <<= 1)
        iy -= 1;
    }
  } else
    iy = (hy >> 20) - 1023;
  if (ix >= -1022)
    hx = 0x00100000 | (0x000fffff & hx);
  else {
    n = -1022 - ix;
    if (n <= 31) {
      hx = (hx << n) | (lx >> (32 - n));
      lx <<= n;
    } else {
      hx = (int)(lx << (n - 32));
      lx = 0;
    }
  }
  if (iy >= -1022)
    hy = 0x00100000 | (0x000fffff & hy);
  else {
    n = -1022 - iy;
    if (n <= 31) {
      hy = (hy << n) | (ly >> (32 - n));
      ly <<= n;
    } else {
      hy = (int)(ly << (n - 32));
      ly = 0;
    }
  }
  n = ix - iy;
  while (n--) {
    hz = hx - hy;
    lz = lx - ly;
    if (lx < ly)
      hz -= 1;
    if (hz < 0) {
      hx = hx + hx + (lx >> 31);
      lx = lx + lx;
    } else {
      if ((hz | (int)lz) == 0)
        return Zero[(std::uint32_t)sx >> 31];
      hx = hz + hz + (lz >> 31);
      lx = lz + lz;
    }
  }
  hz = hx - hy;
  lz = lx - ly;
  if (lx < ly)
    hz -= 1;
  if (hz >= 0) {
    hx = hz;
    lx = lz;
  }
  if ((hx | (int)lx) == 0)
    return Zero[(std::uint32_t)sx >> 31];
  while (hx < 0x00100000) {
    hx = hx + hx + (lx >> 31);
    lx = lx + lx;
    iy -= 1;
  }
  if (iy >= -1022) {
    hx = ((hx - 0x00100000) | ((iy + 1023) << 20));
    x = fromWords((std::uint32_t)(hx | sx), lx);
  } else {
    n = -1022 - iy;
    if (n <= 20) {
      lx = (lx >> n) | ((std::uint32_t)hx << (32 - n));
      hx >>= n;
    } else if (n <= 31) {
      lx = (hx << (32 - n)) | (lx >> n);
      hx = sx;
    } else {
      lx = hx >> (n - 32);
      hx = sx;
    }
    x = fromWords((std::uint32_t)(hx | sx), lx);
    x *= one;
  }
  return x;
}

// e_pow.c
double pow_(double x, double y) {
  static const double bp[] = {1.0, 1.5}, dp_h[] = {0.0, 5.84962487220764160156e-01},
                      dp_l[] = {0.0, 1.35003920212974897128e-08};
  static const double zero = 0.0, one = 1.0, two = 2.0, two53 = 9007199254740992.0, huge = 1.0e300, tiny = 1.0e-300,
                      L1 = 5.99999999999994648725e-01, L2 = 4.28571428578550184252e-01,
                      L3 = 3.33333329818377432918e-01, L4 = 2.72728123808534006489e-01,
                      L5 = 2.30660745775561754067e-01, L6 = 2.06975017800338417784e-01,
                      P1 = 1.66666666666666019037e-01, P2 = -2.77777777770155933842e-03,
                      P3 = 6.61375632143793436117e-05, P4 = -1.65339022054652515390e-06,
                      P5 = 4.13813679705723846039e-08, lg2 = 6.93147180559945286227e-01,
                      lg2_h = 6.93147182464599609375e-01, lg2_l = -1.90465429995776804525e-09,
                      ovt = 8.0085662595372944372e-0017, cp = 9.61796693925975554329e-01,
                      cp_h = 9.61796700954437255859e-01, cp_l = -7.02846165095275826516e-09,
                      ivln2 = 1.44269504088896338700e+00, ivln2_h = 1.44269502162933349609e+00,
                      ivln2_l = 1.92596299112661746887e-08;
  double z, ax, z_h, z_l, p_h, p_l;
  double y1, t1, t2, r, s, t, u, v, w;
  double qqq;
  int i, j, k, yisint, n;
  int hx, hy, ix, iy;
  std::uint32_t lx, ly;
  hx = hi(x);
  lx = lo(x);
  hy = hi(y);
  ly = lo(y);
  ix = hx & 0x7fffffff;
  iy = hy & 0x7fffffff;
  if ((iy | (int)ly) == 0)
    return one;
  if (ix > 0x7ff00000 || ((ix == 0x7ff00000) && (lx != 0)) || iy > 0x7ff00000 || ((iy == 0x7ff00000) && (ly != 0)))
    return x + y;
  yisint = 0;
  if (hx < 0) {
    if (iy >= 0x43400000)
      yisint = 2;
    else if (iy >= 0x3ff00000) {
      k = (iy >> 20) - 0x3ff;
      if (k > 20) {
        j = (int)(ly >> (52 - k));
        if (((std::uint32_t)j << (52 - k)) == ly)
          yisint = 2 - (j & 1);
      } else if (ly == 0) {
        j = iy >> (20 - k);
        if ((j << (20 - k)) == iy)
          yisint = 2 - (j & 1);
      }
    }
  }
  if (ly == 0) {
    if (iy == 0x7ff00000) {
      if (((ix - 0x3ff00000) | (int)lx) == 0)
        return y - y;
      else if (ix >= 0x3ff00000)
        return (hy >= 0) ? y : zero;
      else
        return (hy < 0) ? -y : zero;
    }
    if (iy == 0x3ff00000) {
      if (hy < 0)
        return one / x;
      else
        return x;
    }
    if (hy == 0x40000000)
      return x * x;
    if (hy == 0x3fe00000) {
      if (hx >= 0)
        return mslSqrt(x);
    }
  }
  ax = fabsBits(x);
  qqq = ax;
  if (lx == 0) {
    if (ix == 0x7ff00000 || ix == 0 || ix == 0x3ff00000) {
      z = qqq;
      if (hy < 0)
        z = one / z;
      if (hx < 0) {
        if (((ix - 0x3ff00000) | yisint) == 0) {
          z = (z - z) / (z - z);
        } else if (yisint == 1)
          z = -z;
      }
      return z;
    }
  }
  if (((((int)hx >> 31) + 1) | yisint) == 0)
    return mslNan();
  if (iy > 0x41e00000) {
    if (iy > 0x43f00000) {
      if (ix <= 0x3fefffff)
        return (hy < 0) ? huge * huge : tiny * tiny;
      if (ix >= 0x3ff00000)
        return (hy > 0) ? huge * huge : tiny * tiny;
    }
    if (ix < 0x3fefffff)
      return (hy < 0) ? huge * huge : tiny * tiny;
    if (ix > 0x3ff00000)
      return (hy > 0) ? huge * huge : tiny * tiny;
    t = x - 1;
    w = (t * t) * (0.5 - t * (0.3333333333333333333333 - t * 0.25));
    u = ivln2_h * t;
    v = t * ivln2_l - w * ivln2;
    t1 = u + v;
    setLo(t1, 0);
    t2 = v - (t1 - u);
  } else {
    double s2, s_h, s_l, t_h, t_l;
    n = 0;
    if (ix < 0x00100000) {
      ax *= two53;
      n -= 53;
      ix = hi(ax);
    }
    n += ((ix) >> 20) - 0x3ff;
    j = ix & 0x000fffff;
    ix = j | 0x3ff00000;
    if (j <= 0x3988E)
      k = 0;
    else if (j < 0xBB67A)
      k = 1;
    else {
      k = 0;
      n += 1;
      ix -= 0x00100000;
    }
    setHi(ax, ix);
    u = ax - bp[k];
    v = one / (ax + bp[k]);
    s = u * v;
    s_h = s;
    setLo(s_h, 0);
    t_h = fromWords((std::uint32_t)(((ix >> 1) | 0x20000000) + 0x00080000 + (k << 18)), 0);
    t_l = ax - (t_h - bp[k]);
    s_l = v * ((u - s_h * t_h) - s_h * t_l);
    s2 = s * s;
    r = s2 * s2 * (L1 + s2 * (L2 + s2 * (L3 + s2 * (L4 + s2 * (L5 + s2 * L6)))));
    r += s_l * (s_h + s);
    s2 = s_h * s_h;
    t_h = 3.0 + s2 + r;
    setLo(t_h, 0);
    t_l = r - ((t_h - 3.0) - s2);
    u = s_h * t_h;
    v = s_l * t_h + t_l * s;
    p_h = u + v;
    setLo(p_h, 0);
    p_l = v - (p_h - u);
    z_h = cp_h * p_h;
    z_l = cp_l * p_h + p_l * cp + dp_l[k];
    t = (double)n;
    t1 = (((z_h + z_l) + dp_h[k]) + t);
    setLo(t1, 0);
    t2 = z_l - (((t1 - t) - dp_h[k]) - z_h);
  }
  s = one;
  if (((((int)hx >> 31) + 1) | (yisint - 1)) == 0)
    s = -one;
  y1 = y;
  setLo(y1, 0);
  p_l = (y - y1) * t1 + y * t2;
  p_h = y1 * t1;
  z = p_l + p_h;
  j = hi(z);
  i = (int)lo(z);
  if (j >= 0x40900000) {
    if (((j - 0x40900000) | i) != 0)
      return s * huge * huge;
    else {
      if (p_l + ovt > z - p_h)
        return s * huge * huge;
    }
  } else if ((j & 0x7fffffff) >= 0x4090cc00) {
    if (((j - (int)0xc090cc00) | i) != 0)
      return s * tiny * tiny;
    else {
      if (p_l <= z - p_h)
        return s * tiny * tiny;
    }
  }
  i = j & 0x7fffffff;
  k = (i >> 20) - 0x3ff;
  n = 0;
  if (i > 0x3fe00000) {
    n = j + (0x00100000 >> (k + 1));
    k = ((n & 0x7fffffff) >> 20) - 0x3ff;
    t = fromWords((std::uint32_t)(n & ~(0x000fffff >> k)), 0);
    n = ((n & 0x000fffff) | 0x00100000) >> (20 - k);
    if (j < 0)
      n = -n;
    p_h -= t;
  }
  t = p_l + p_h;
  setLo(t, 0);
  u = t * lg2_h;
  v = (p_l - (t - p_h)) * lg2 + t * lg2_l;
  z = u + v;
  w = v - (z - u);
  t = z * z;
  // MWCC rounds this product before subtracting it (t1's address is taken above, for __LO, and MWCC doesn't fuse
  // into such a variable): a statement of its own keeps clang from fusing it.
  const double tp = t * (P1 + t * (P2 + t * (P3 + t * (P4 + t * P5))));
  t1 = z - tp;
  r = (z * t1) / (t1 - two) - (w + z * w);
  z = one - (r - z);
  j = hi(z);
  j += (n << 20);
  if ((j >> 20) <= 0)
    z = ldexp_(z, n);
  else
    setHi(z, hi(z) + (n << 20));
  return s * z;
}

} // namespace

extern "C" {

double pcFrsqrte(double x) { return 1.0 / std::sqrt(x); }

double pcMslSin(double x) {
  double y[2], z = 0.0;
  int n, ix;
  ix = hi(x) & 0x7fffffff;
  if (ix <= 0x3fe921fb)
    return kernelSin(x, z, 0);
  else if (ix >= 0x7ff00000)
    return x - x;
  n = remPio2(x, y);
  switch (n & 3) {
  case 0:
    return kernelSin(y[0], y[1], 1);
  case 1:
    return kernelCos(y[0], y[1]);
  case 2:
    return -kernelSin(y[0], y[1], 1);
  default:
    return -kernelCos(y[0], y[1]);
  }
}

double pcMslCos(double x) {
  double y[2], z = 0.0;
  int n, ix;
  ix = hi(x) & 0x7fffffff;
  if (ix <= 0x3fe921fb)
    return kernelCos(x, z);
  else if (ix >= 0x7ff00000)
    return x - x;
  n = remPio2(x, y);
  switch (n & 3) {
  case 0:
    return kernelCos(y[0], y[1]);
  case 1:
    return -kernelSin(y[0], y[1], 1);
  case 2:
    return -kernelCos(y[0], y[1]);
  default:
    return kernelSin(y[0], y[1], 1);
  }
}

double pcMslTan(double x) {
  double y[2], z = 0.0;
  int n, ix;
  ix = hi(x) & 0x7fffffff;
  if (ix <= 0x3fe921fb)
    return kernelTan(x, z, 1);
  else if (ix >= 0x7ff00000)
    return x - x;
  n = remPio2(x, y);
  return kernelTan(y[0], y[1], 1 - ((n & 1) << 1));
}

double pcMslAtan(double x) { return atan_(x); }
double pcMslAtan2(double y, double x) { return atan2_(y, x); }
double pcMslAcos(double x) { return acos_(x); }
double pcMslAsin(double x) { return asin_(x); }
double pcMslPow(double x, double y) { return pow_(x, y); }
double pcMslFmod(double x, double y) { return fmod_(x, y); }
double pcMslFloor(double x) { return floor_(x); }
double pcMslSqrt(double x) { return mslSqrt(x); }

} // extern "C"
