#pragma once

// A small dense convex QP, for the torque allocation (torque_vectoring.hpp):
//
//   minimise 0.5 x'Hx + g'x  over x (n of them)
//   such that lb <= x <= ub and lo_r <= a_r x <= hi_r for each row r
//
// H must be positive definite (the optimum is then unique, whichever solver finds it: kmslap's
// qpOASES or this). A primal active-set method from a feasible start: every iterate is feasible,
// so stopping early (max_iterations) still gives a feasible point. No allocation, a fixed bound
// on the work: deterministic, for a real-time loop.

#include <array>
#include <limits>

namespace ksu_daq::control::small_qp {

constexpr int kMaxN = 6;
constexpr int kMaxRows = 6;
constexpr double kInf = std::numeric_limits<double>::infinity();

struct Problem {
  int n = 0;
  std::array<std::array<double, kMaxN>, kMaxN> h{};
  std::array<double, kMaxN> g{};
  std::array<double, kMaxN> lb{}, ub{};  // +-kInf: none
  int rows = 0;
  std::array<std::array<double, kMaxN>, kMaxRows> a{};
  std::array<double, kMaxRows> lo{}, hi{};  // +-kInf: none
};

struct Result {
  std::array<double, kMaxN> x{};
  int iterations = 0;
  // Converged (the KKT conditions hold). False: x is the last feasible iterate, or the start if it
  // wasn't feasible (see feasible)
  bool optimal = false;
  bool feasible = true;  // the start was feasible
};

// x0: a feasible start (within 1e-9 of every bound)
Result solve(const Problem& p, const std::array<double, kMaxN>& x0, int max_iterations = 50);

}  // namespace ksu_daq::control::small_qp
