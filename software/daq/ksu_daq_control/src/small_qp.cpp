#include "ksu_daq/control/small_qp.hpp"

#include <algorithm>
#include <cmath>

namespace ksu_daq::control::small_qp {

namespace {

constexpr int kMaxCons = 2 * (kMaxN + kMaxRows);
constexpr int kMaxKkt = 2 * kMaxN;  // n, and at most n independent active constraints

// One side of a bound or a row, as c x >= d with |c| = 1
struct Constraint {
  std::array<double, kMaxN> c{};
  double d = 0;
  bool equality = false;  // c x = d
};

double dot(const std::array<double, kMaxN>& a, const std::array<double, kMaxN>& b, int n) {
  double s = 0;
  for (int i = 0; i < n; ++i) {
    s += a[i] * b[i];
  }
  return s;
}

// Solves m z = rhs in place (z in rhs) by Gaussian elimination with partial pivoting; false if singular
bool linear_solve(std::array<std::array<double, kMaxKkt>, kMaxKkt>& m, std::array<double, kMaxKkt>& rhs, int k) {
  for (int col = 0; col < k; ++col) {
    int pivot = col;
    for (int r = col + 1; r < k; ++r) {
      if (std::abs(m[r][col]) > std::abs(m[pivot][col])) {
        pivot = r;
      }
    }
    if (!(std::abs(m[pivot][col]) > 1e-14)) {
      return false;
    }
    std::swap(m[col], m[pivot]);
    std::swap(rhs[col], rhs[pivot]);
    for (int r = col + 1; r < k; ++r) {
      const double f = m[r][col] / m[col][col];
      if (f == 0) {
        continue;
      }
      for (int c = col; c < k; ++c) {
        m[r][c] -= f * m[col][c];
      }
      rhs[r] -= f * rhs[col];
    }
  }
  for (int r = k - 1; r >= 0; --r) {
    double s = rhs[r];
    for (int c = r + 1; c < k; ++c) {
      s -= m[r][c] * rhs[c];
    }
    rhs[r] = s / m[r][r];
  }
  return true;
}

}  // namespace

Result solve(const Problem& p, const std::array<double, kMaxN>& x0, int max_iterations) {
  const int n = p.n;
  Result out;
  out.x = x0;

  // The objective scaled to a unit diagonal at most: the same optimum, better conditioned KKT systems
  double scale = 0;
  for (int i = 0; i < n; ++i) {
    scale = std::max(scale, std::abs(p.h[i][i]));
  }
  scale = scale > 0 ? 1 / scale : 1;

  // Every finite bound and row side as c x >= d, normalised; a bound or row whose two sides are
  // the same, as one equality c x = d (in the working set throughout: its two sides would be
  // dependent constraints, and the method would trip over them)
  std::array<Constraint, kMaxCons> cons{};
  int m = 0;
  const auto add = [&](const std::array<double, kMaxN>& a, double bound, double sign, bool equality) {
    const double norm = std::sqrt(dot(a, a, n));
    if (!(norm > 0) || !std::isfinite(bound)) {
      return;
    }
    Constraint& k = cons[size_t(m++)];
    for (int i = 0; i < n; ++i) {
      k.c[i] = sign * a[i] / norm;
    }
    k.d = sign * bound / norm;
    k.equality = equality;
  };
  const auto add_sides = [&](const std::array<double, kMaxN>& a, double lo, double hi) {
    if (lo == hi) {
      add(a, lo, 1, true);
    } else {
      add(a, lo, 1, false);
      add(a, hi, -1, false);
    }
  };
  for (int i = 0; i < n; ++i) {
    std::array<double, kMaxN> e{};
    e[i] = 1;
    add_sides(e, p.lb[i], p.ub[i]);
  }
  for (int r = 0; r < p.rows; ++r) {
    add_sides(p.a[r], p.lo[r], p.hi[r]);
  }

  std::array<double, kMaxN>& x = out.x;
  double x_scale = 1;
  for (int i = 0; i < n; ++i) {
    x_scale = std::max(x_scale, std::abs(x[i]));
  }
  std::array<int, kMaxN> working{};  // active constraints' indices
  int w = 0;
  std::array<bool, kMaxCons> active{};
  for (int k = 0; k < m; ++k) {
    const double slack = dot(cons[k].c, x, n) - cons[k].d;
    if (slack < -1e-9 * x_scale || (cons[k].equality && slack > 1e-9 * x_scale)) {
      out.feasible = false;
      return out;
    }
    if (cons[k].equality) {
      if (w == n) {
        out.feasible = false;  // more equalities than variables: nothing to choose
        return out;
      }
      working[w++] = k;
      active[size_t(k)] = true;
    }
  }
  for (out.iterations = 0; out.iterations < max_iterations; ++out.iterations) {
    // The step p to the optimum on the working set's constraints, and their multipliers:
    // [H -C'; C 0] [p; lambda] = [-(Hx + g); 0]
    const int k = n + w;
    std::array<std::array<double, kMaxKkt>, kMaxKkt> kkt{};
    std::array<double, kMaxKkt> rhs{};
    for (int i = 0; i < n; ++i) {
      double hx = 0;
      for (int j = 0; j < n; ++j) {
        kkt[i][j] = scale * p.h[i][j];
        hx += p.h[i][j] * x[j];
      }
      rhs[i] = -scale * (hx + p.g[i]);
    }
    for (int a = 0; a < w; ++a) {
      const Constraint& c = cons[size_t(working[a])];
      for (int i = 0; i < n; ++i) {
        kkt[i][n + a] = -c.c[i];
        kkt[n + a][i] = c.c[i];
      }
    }
    if (!linear_solve(kkt, rhs, k)) {
      return out;  // can't happen with independent constraints and H > 0: x is still feasible
    }

    double step_norm = 0, x_norm = 1;
    for (int i = 0; i < n; ++i) {
      step_norm = std::max(step_norm, std::abs(rhs[i]));
      x_norm = std::max(x_norm, std::abs(x[i]));
    }
    if (step_norm <= 1e-10 * x_norm) {
      // At the working set's optimum: done if no constraint pulls the wrong way, else let the
      // one pulling hardest go
      int worst = -1;
      double most = -1e-12;
      for (int a = 0; a < w; ++a) {
        if (!cons[size_t(working[a])].equality && rhs[size_t(n + a)] < most) {
          most = rhs[size_t(n + a)];
          worst = a;
        }
      }
      if (worst < 0) {
        out.optimal = true;
        return out;
      }
      active[size_t(working[worst])] = false;
      working[worst] = working[w - 1];
      --w;
      continue;
    }

    // As far along p as the constraints not in the working set allow
    double alpha = 1;
    int blocking = -1;
    for (int c = 0; c < m; ++c) {
      if (active[size_t(c)]) {
        continue;
      }
      double cp = 0;
      for (int i = 0; i < n; ++i) {
        cp += cons[size_t(c)].c[i] * rhs[i];
      }
      // Moving towards it, by more than rounding (a constraint parallel to the working set's
      // gives a c p of rounding size, and adding it would make the next system singular)
      if (cp < -1e-9 * step_norm) {
        const double room = std::max(0.0, dot(cons[size_t(c)].c, x, n) - cons[size_t(c)].d);
        const double t = room / -cp;
        if (t < alpha) {
          alpha = t;
          blocking = c;
        }
      }
    }
    for (int i = 0; i < n; ++i) {
      x[i] += alpha * rhs[i];
    }
    if (blocking >= 0 && w < n) {
      working[w++] = blocking;
      active[size_t(blocking)] = true;
    }
  }
  return out;
}

}  // namespace ksu_daq::control::small_qp
