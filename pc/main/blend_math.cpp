#include "blend_math.hpp"

#include <algorithm>
#include <cmath>

namespace pc::blend {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

double length(const Quat& q) { return std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z); }

void rotationMatrix(const Quat& in, double r[3][3]) {
  const double n = length(in);
  const Quat q = n > 0.0 ? Quat{in.w / n, in.x / n, in.y / n, in.z / n} : Quat{};
  const double xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
  const double xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
  const double wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
  r[0][0] = 1.0 - 2.0 * (yy + zz);
  r[0][1] = 2.0 * (xy - wz);
  r[0][2] = 2.0 * (xz + wy);
  r[1][0] = 2.0 * (xy + wz);
  r[1][1] = 1.0 - 2.0 * (xx + zz);
  r[1][2] = 2.0 * (yz - wx);
  r[2][0] = 2.0 * (xz - wy);
  r[2][1] = 2.0 * (yz + wx);
  r[2][2] = 1.0 - 2.0 * (xx + yy);
}

Quat quatFromRotation(const double r[3][3]) {
  Quat q;
  const double trace = r[0][0] + r[1][1] + r[2][2];
  if (trace > 0.0) {
    const double s = 2.0 * std::sqrt(trace + 1.0);
    q = {0.25 * s, (r[2][1] - r[1][2]) / s, (r[0][2] - r[2][0]) / s, (r[1][0] - r[0][1]) / s};
  } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
    const double s = 2.0 * std::sqrt(1.0 + r[0][0] - r[1][1] - r[2][2]);
    q = {(r[2][1] - r[1][2]) / s, 0.25 * s, (r[0][1] + r[1][0]) / s, (r[0][2] + r[2][0]) / s};
  } else if (r[1][1] > r[2][2]) {
    const double s = 2.0 * std::sqrt(1.0 + r[1][1] - r[0][0] - r[2][2]);
    q = {(r[0][2] - r[2][0]) / s, (r[0][1] + r[1][0]) / s, 0.25 * s, (r[1][2] + r[2][1]) / s};
  } else {
    const double s = 2.0 * std::sqrt(1.0 + r[2][2] - r[0][0] - r[1][1]);
    q = {(r[1][0] - r[0][1]) / s, (r[0][2] + r[2][0]) / s, (r[1][2] + r[2][1]) / s, 0.25 * s};
  }
  if (q.w < 0.0) {
    q = {-q.w, -q.x, -q.y, -q.z};
  }
  const double n = length(q);
  return {q.w / n, q.x / n, q.y / n, q.z / n};
}

bool decompose(const double m[3][4], Parts& out, double shearLimit) {
  double col[3][3];  // col[c] is column c
  for (int c = 0; c < 3; ++c) {
    for (int r = 0; r < 3; ++r) {
      if (!std::isfinite(m[r][c]) || !std::isfinite(m[r][3])) {
        return false;
      }
      col[c][r] = m[r][c];
    }
  }
  const double det = col[0][0] * (col[1][1] * col[2][2] - col[1][2] * col[2][1]) -
                     col[1][0] * (col[0][1] * col[2][2] - col[0][2] * col[2][1]) +
                     col[2][0] * (col[0][1] * col[1][2] - col[0][2] * col[1][1]);
  double unit[3][3];
  for (int c = 0; c < 3; ++c) {
    const double len = std::sqrt(col[c][0] * col[c][0] + col[c][1] * col[c][1] + col[c][2] * col[c][2]);
    if (!(len > 1e-9)) {
      return false;
    }
    // A mirror takes its sign on the first axis, so that R is a rotation.
    out.s[c] = c == 0 && det < 0.0 ? -len : len;
    for (int r = 0; r < 3; ++r) {
      unit[c][r] = col[c][r] / out.s[c];
    }
  }
  for (int a = 0; a < 3; ++a) {
    for (int b = a + 1; b < 3; ++b) {
      const double dot = unit[a][0] * unit[b][0] + unit[a][1] * unit[b][1] + unit[a][2] * unit[b][2];
      if (std::fabs(dot) > shearLimit) {
        return false;
      }
    }
  }
  double r[3][3];
  for (int row = 0; row < 3; ++row) {
    for (int c = 0; c < 3; ++c) {
      r[row][c] = unit[c][row];
    }
  }
  out.q = quatFromRotation(r);
  for (int row = 0; row < 3; ++row) {
    out.t[row] = m[row][3];
  }
  return true;
}

Quat slerp(const Quat& a, const Quat& to, double alpha) { return slerpAt(prepareSlerp(a, to), alpha); }

SlerpPlan prepareSlerp(const Quat& a, const Quat& to) {
  SlerpPlan plan;
  plan.a = a;
  plan.b = to;
  double dot = a.w * to.w + a.x * to.x + a.y * to.y + a.z * to.z;
  if (dot < 0.0) {
    plan.b = {-to.w, -to.x, -to.y, -to.z};
    dot = -dot;
  }
  plan.linear = dot > 0.9995;
  if (!plan.linear) {
    plan.theta = std::acos(std::clamp(dot, -1.0, 1.0));
    plan.sinTheta = std::sin(plan.theta);
  }
  return plan;
}

Quat slerpAt(const SlerpPlan& plan, double alpha) {
  double ka = 1.0 - alpha, kb = alpha;
  if (!plan.linear) {
    ka = std::sin((1.0 - alpha) * plan.theta) / plan.sinTheta;
    kb = std::sin(alpha * plan.theta) / plan.sinTheta;
  }
  const Quat& a = plan.a;
  const Quat& b = plan.b;
  Quat q{ka * a.w + kb * b.w, ka * a.x + kb * b.x, ka * a.y + kb * b.y, ka * a.z + kb * b.z};
  const double n = length(q);
  return {q.w / n, q.x / n, q.y / n, q.z / n};
}

double angleDegrees(const Quat& a, const Quat& b) {
  const double dot = std::fabs(a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z) / (length(a) * length(b));
  return 2.0 * std::acos(std::clamp(dot, 0.0, 1.0)) * (180.0 / kPi);
}

double halfAngleCos(const Quat& a, const Quat& b) {
  return std::fabs(a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z);
}

Quat multiply(const Quat& a, const Quat& b) {
  return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
          a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}

void moveParts(const double d[3][4], const Quat& turn, Parts& p) {
  const double t[3] = {p.t[0], p.t[1], p.t[2]};
  for (int r = 0; r < 3; ++r) {
    p.t[r] = d[r][0] * t[0] + d[r][1] * t[1] + d[r][2] * t[2] + d[r][3];
  }
  p.q = multiply(turn, p.q);
}

Parts blendParts(const Parts& a, const Parts& b, double alpha) {
  Parts p;
  for (int i = 0; i < 3; ++i) {
    p.t[i] = a.t[i] + (b.t[i] - a.t[i]) * alpha;
    p.s[i] = a.s[i] + (b.s[i] - a.s[i]) * alpha;
  }
  p.q = slerp(a.q, b.q, alpha);
  return p;
}

void compose(const Parts& p, double out[3][4]) {
  double r[3][3];
  rotationMatrix(p.q, r);
  for (int row = 0; row < 3; ++row) {
    for (int c = 0; c < 3; ++c) {
      out[row][c] = r[row][c] * p.s[c];
    }
    out[row][3] = p.t[row];
  }
}

void normalBasis(const double m[3][4], const double n[3][3], double out[3][3]) {
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      out[r][c] = m[0][r] * n[0][c] + m[1][r] * n[1][c] + m[2][r] * n[2][c];
    }
  }
}

void blendedNormal(const Parts& p, const double basis[3][3], double out[3][3]) {
  double r[3][3];
  rotationMatrix(p.q, r);
  for (int row = 0; row < 3; ++row) {
    for (int c = 0; c < 3; ++c) {
      double v = 0.0;
      for (int k = 0; k < 3; ++k) {
        v += r[row][k] / p.s[k] * basis[k][c];
      }
      out[row][c] = v;
    }
  }
}

void composeWithNormal(const Parts& p, const double basis[3][3], float pos[3][4], float nrm[3][4]) {
  double r[3][3];
  rotationMatrix(p.q, r);
  for (int row = 0; row < 3; ++row) {
    for (int c = 0; c < 3; ++c) {
      pos[row][c] = static_cast<float>(r[row][c] * p.s[c]);
      double v = 0.0;
      for (int k = 0; k < 3; ++k) {
        v += r[row][k] / p.s[k] * basis[k][c];
      }
      nrm[row][c] = static_cast<float>(v);
    }
    pos[row][3] = static_cast<float>(p.t[row]);
  }
}

bool inverseTranspose(const double a[3][3], double out[3][3]) {
  const double c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1];
  const double c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2];
  const double c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
  const double det = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;
  if (!(std::fabs(det) > 1e-300)) {
    return false;
  }
  // The inverse transpose is the cofactor matrix over the determinant.
  out[0][0] = c00 / det;
  out[0][1] = c01 / det;
  out[0][2] = c02 / det;
  out[1][0] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det;
  out[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det;
  out[1][2] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det;
  out[2][0] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det;
  out[2][1] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det;
  out[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det;
  return true;
}

Step stepBetween(const Parts& a, const Parts& b) {
  Step step;
  const double d[3] = {b.t[0] - a.t[0], b.t[1] - a.t[1], b.t[2] - a.t[2]};
  step.move = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  step.turnDegrees = angleDegrees(a.q, b.q);
  step.flip = (a.s[0] < 0.0) != (b.s[0] < 0.0);
  return step;
}

bool withinLimits(const Step& step, const Limits& limits) {
  return !step.flip && step.move <= limits.move && step.turnDegrees <= limits.turnDegrees;
}

double alphaAt(double sinceFrameNs, double updateNs) {
  if (!(updateNs > 0.0) || !(sinceFrameNs > 0.0)) {
    return 0.0;
  }
  return std::min(sinceFrameNs / updateNs, 1.0);
}

void multiply(const double a[3][4], const double b[3][4], double out[3][4]) {
  double r[3][4];
  for (int row = 0; row < 3; ++row) {
    for (int c = 0; c < 4; ++c) {
      r[row][c] = a[row][0] * b[0][c] + a[row][1] * b[1][c] + a[row][2] * b[2][c] + (c == 3 ? a[row][3] : 0.0);
    }
  }
  for (int row = 0; row < 3; ++row) {
    for (int c = 0; c < 4; ++c) {
      out[row][c] = r[row][c];
    }
  }
}

void eyeChange(const double now[3][4], const double before[3][4], double out[3][4]) {
  // V_{N-1}^-1 = [R^T | -R^T t] for a rigid V = [R | t]. The game's views are rigid up to float rounding.
  double inv[3][4];
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      inv[r][c] = before[c][r];
    }
    inv[r][3] = -(before[0][r] * before[0][3] + before[1][r] * before[1][3] + before[2][r] * before[2][3]);
  }
  multiply(now, inv, out);
}

}  // namespace pc::blend
