// The C++ in matrix_ps.cpp that replaces the game's paired-single assembly, against plain sums in
// double precision. Compiled with the game's flags and headers.

#include "game/CMatrix.h"
#include "game/CVector3.h"
#include "game/CVector4.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

unsigned int g_seed = 1;
float number() {
  g_seed = g_seed * 1664525u + 1013904223u;
  return (static_cast<int>(g_seed) >> 8) / 65536.0f;  // -128 .. 128
}

void fill(CMatrix& m) {
  for (int i = 0; i < 16; ++i)
    reinterpret_cast<float*>(&m)[i] = number();
}
float at(const CMatrix& m, int row, int column) { return reinterpret_cast<const float*>(&m)[row * 4 + column]; }

void near(const char* what, float value, double expected, double magnitude) {
  if (std::fabs(value - expected) <= magnitude * 4e-7)
    return;
  std::fprintf(stderr, "%s: %.9g, expected %.9g\n", what, value, expected);
  std::exit(1);
}

// v * m, over `rows` rows of m, for one column.
void row(const char* what, float value, const float* v, const CMatrix& m, int rows, int column) {
  double sum = 0, magnitude = 0;
  for (int k = 0; k < rows; ++k) {
    const double term = static_cast<double>(v[k]) * at(m, k, column);
    sum += term;
    magnitude += std::fabs(term);
  }
  near(what, value, sum, magnitude);
}

}  // namespace

int main() {
  for (int round = 0; round < 1000; ++round) {
    CMatrix a, b, out;
    fill(a);
    fill(b);
    out.Multiply(a, b);
    for (int i = 0; i < 16; ++i)
      row("Multiply", at(out, i / 4, i % 4), reinterpret_cast<float*>(&a) + i / 4 * 4, b, 4, i % 4);
    CMatrix left = a, right = b;  // the result may be either operand
    left.Multiply(left, b);
    right.Multiply(a, right);
    for (int i = 0; i < 16; ++i) {
      near("Multiply in place", at(left, i / 4, i % 4), at(out, i / 4, i % 4), 0);
      near("Multiply in place", at(right, i / 4, i % 4), at(out, i / 4, i % 4), 0);
    }

    CVector3 p(number(), number(), number());
    const float v[4] = {p.d.v[0], p.d.v[1], p.d.v[2], 1.0f};
    CVector3 point, vector;
    a.TransformPoint(point, p);
    a.TransformVector(vector, p);
    const CVector3 local = a.TransformToLocal(p);
    for (int i = 0; i < 3; ++i) {
      row("TransformPoint", point.d.v[i], v, a, 4, i);
      row("TransformVector", vector.d.v[i], v, a, 3, i);
      double sum = 0, magnitude = 0;
      for (int k = 0; k < 3; ++k) {
        const double term = (static_cast<double>(v[k]) - at(a, 3, k)) * at(a, i, k);
        sum += term;
        magnitude += (std::fabs(v[k]) + std::fabs(at(a, 3, k))) * std::fabs(at(a, i, k));
      }
      near("TransformToLocal", local.d.v[i], sum, magnitude);
    }
    if (local.d.v[3] != 1.0f)
      return 1;

    a.Ident();
    for (int i = 0; i < 16; ++i)
      near("Ident", at(a, i / 4, i % 4), i % 5 == 0, 0);
  }
  return 0;
}
