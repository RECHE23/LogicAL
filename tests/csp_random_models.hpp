// Random optimisation models for the CSP tests that compare two complete searches (large neighbourhood search,
// the portfolio): linear <= and !=, all_different, times, abs and reified != over 8 to 14 variables, some domains
// with holes, an objective over every variable. Hard enough to need search, small enough to solve at once.
#ifndef LOGICAL_TESTS_CSP_RANDOM_MODELS_HPP
#define LOGICAL_TESTS_CSP_RANDOM_MODELS_HPP

#include <cstdint>
#include <vector>

#include <logical/core/random.hpp>
#include <logical/csp/csp.hpp>

namespace logical_tests {

  // The model drawn from `seed`.
  inline logical::csp::model random_optimisation_model(std::uint64_t seed)
  {
    namespace csp = logical::csp;
    using csp::var;
    logical::splitmix64 random {seed * 7919U};
    const auto          draw {[&](int lo, int hi) {
                                return lo + static_cast<int>(random.below(static_cast<std::uint64_t>(hi - lo) + 1U));
                              }};
    csp::model       m;
    std::vector<var> xs;
    const int        n {draw(8, 14)};
    for (int i {0}; i < n; ++i) {
      if (draw(0, 4) == 0) {
        std::vector<std::int64_t> values;
        for (int v {draw(-3, 0)}; v <= 9; v += draw(1, 3)) {
          values.push_back(v);
        }
        xs.push_back(m.int_var(values));
      }
      else {
        xs.push_back(m.int_var(draw(-3, 0), draw(3, 9)));
      }
    }
    const auto pick        {[&] { return xs[static_cast<std::size_t>(draw(0, n - 1))]; }};
    const int  constraints {draw(3, 9)};
    for (int c {0}; c < constraints; ++c) {
      const int kind {draw(0, 5)};
      if (kind <= 1) {
        csp::linear_expr e;
        const int        terms {draw(2, 5)};
        for (int k {0}; k < terms; ++k) {
          e = e + draw(-4, 4) * pick();
        }
        if (kind == 0) {
          m.add(e <= draw(-5, 15));
        }
        else {
          m.add(e != draw(-5, 15));
        }
      }
      else if (kind == 2) {
        const var a {pick()};
        const var b {pick()};
        const var d {pick()};
        if (a.id != b.id && b.id != d.id && a.id != d.id) {
          m.all_different({a, b, d});
        }
      }
      else if (kind == 3) {
        const var z {pick()};
        const var x {pick()};
        const var y {pick()};
        if (z.id != x.id && z.id != y.id) {
          m.times(z, x, y);
        }
      }
      else if (kind == 4) {
        const var b {m.bool_var()};
        m.reify(b, pick() != draw(0, 5));
        xs.push_back(b);
      }
      else {
        const var y {pick()};
        const var x {pick()};
        if (x.id != y.id) {
          m.abs(y, x);
        }
      }
    }
    csp::linear_expr objective;
    for (const var x : xs) {
      objective = objective + draw(-5, 5) * x;
    }
    if (draw(0, 1) == 0) {
      m.maximize(objective);
    }
    else {
      m.minimize(objective);
    }
    return m;
  }
} // namespace logical_tests

#endif // LOGICAL_TESTS_CSP_RANDOM_MODELS_HPP
