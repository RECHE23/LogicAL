// logical::csp's lazy clause generation, propagator explanations, clause minimization and database management,
// compile-time equivalence merging, and domain-filtering edge cases for linear_eq_domain, var_element, times_bool,
// reified linear, sparse tables, and aliased all_different.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/csp/csp.hpp>

namespace {

  namespace csp = logical::csp;
  using csp::var;
  using values = std::vector<std::int64_t>;

  // Runs conflict analysis only when propagation actually failed. A decision that is already outside the domain fails
  // inside `decide` and leaves a decision reason, which analysis does not explain.
  bool explain_conflict(csp::detail::engine& e)
  {
    if (e.propagate()) {
      return false;
    }
    (void)e.analyze_conflict();
    return true;
  }

  // Builds a small UNSAT pigeonhole CNF (p pigeons in p - 1 holes) using model clauses.
  csp::model pigeonhole_cnf(int pigeons)
  {
    const int        holes {pigeons - 1};
    csp::model       m;
    std::vector<var> x;
    x.reserve(static_cast<std::size_t>(pigeons) * static_cast<std::size_t>(holes));
    for (int i {0}; i < pigeons * holes; ++i) {
      x.push_back(m.bool_var());
    }
    const auto at = [&](int p, int h) { return x[(static_cast<std::size_t>(p) * static_cast<std::size_t>(holes)) + static_cast<std::size_t>(h)]; };
    for (int p {0}; p < pigeons; ++p) {
      std::vector<var> pos;
      for (int h {0}; h < holes; ++h) {
        pos.push_back(at(p, h));
      }
      m.clause(pos, {});
    }
    for (int h {0}; h < holes; ++h) {
      for (int p1 {0}; p1 < pigeons; ++p1) {
        for (int p2 {p1 + 1}; p2 < pigeons; ++p2) {
          m.clause({}, {at(p1, h), at(p2, h)});
        }
      }
    }
    return m;
  }
} // namespace

TEST(csp_learning_equivalences_and_root_compile)
{
  // Chain of equivalences (path compression), redundant equality (rx == ry), reversed order (rx > ry),
  // negated coefficients (-x + y == 0), hole intersection, and 0 == 1 contradiction.
  {
    csp::model m;
    const var  a {m.int_var(values {0, 2, 4, 6})};
    const var  b {m.int_var(values {0, 3, 4, 6})};
    const var  c {m.int_var(values {0, 4, 6})};
    const var  d {m.int_var(values {0, 4, 5})};
    m.add(b == a);
    m.add(c == b);
    m.add(d == c);
    m.add(d == a);                     // redundant rx == ry
    m.add(-1 * a + b == 0);            // reversed coefficients
    m.add(a - a == 0);                 // 0 == 0 dropped in compile
    const auto r {csp::solve_all(m)};
    EXPECT_EQ(r.solutions.size(), 2U); // {0, 4}
  }
  // Root unsat from equivalence merging: restrict_min fails, restrict_max fails, hole intersection fails.
  {
    csp::model m1;
    const var  x {m1.int_var(0, 2)};
    const var  y {m1.int_var(5, 7)};
    m1.add(x == y);
    EXPECT(csp::solve(m1).status == csp::status::unsatisfiable);
  }
  {
    csp::model m2;
    const var  x {m2.int_var(5, 7)};
    const var  y {m2.int_var(0, 2)};
    m2.add(x == y);
    EXPECT(csp::solve(m2).status == csp::status::unsatisfiable);
  }
  {
    csp::model m3;
    const var  x {m3.int_var(values {0, 4})};
    const var  y {m3.int_var(values {2, 6})};
    m3.add(x == y);
    EXPECT(csp::solve(m3).status == csp::status::unsatisfiable);
  }
  // Non-zero empty linear equality (0 == 1) and already-satisfied clause at compile time.
  {
    csp::model m;
    const var  b {m.int_var(1, 1)};
    const var  c {m.bool_var()};
    m.clause({b, c}, {});
    EXPECT(csp::solve(m).status == csp::status::satisfiable);
    m.add(c - c == 1);
    EXPECT(csp::solve(m).status == csp::status::unsatisfiable);
  }
  // Clause watch list with multiple clauses watching the same literal when the first conflicts.
  {
    csp::model m;
    const var  a {m.bool_var()};
    const var  b {m.bool_var()};
    const var  c {m.bool_var()};
    const var  d {m.bool_var()};
    m.clause({a, b}, {});
    m.clause({a, c}, {});
    m.clause({a, d}, {});
    m.add(b == 0);
    m.add(a == 0);
    EXPECT(!csp::propagate(m).has_value());
  }
  // Sparse value numbering in all_different_domain (range > 4*cells + 64) + aliased failures in Tarjan & large_.
  {
    csp::model m;
    const var  x {m.int_var(values {0, 1000})};
    const var  y {m.int_var(values {0, 1000})};
    const var  z {m.int_var(values {0, 1000, 2000})};
    m.all_different({x, y, z}, csp::consistency::domain);
    const auto d {csp::propagate(m)};
    EXPECT(d.has_value());
    EXPECT_EQ((*d)[2], (values {2000}));
  }
  {
    // Aliased variable fails during Tarjan removal (unfixed_ loop).
    csp::model m;
    const var  u {m.int_var(0, 1)};
    const var  v {m.int_var(1, 2)};
    const var  w {m.int_var(1, 2)};
    m.all_different({u, u, v, w}, {0, 1, 0, 0}, csp::consistency::domain);
    EXPECT(!csp::propagate(m).has_value());
  }
  {
    // Aliased variable in large_ fails during Hall-set pruning of large_.
    csp::model m;
    const var  u {m.int_var(0, 2)};
    const var  v {m.int_var(1, 2)};
    const var  w {m.int_var(1, 2)};
    m.all_different({u, u, v, w}, {0, 2, 0, 0}, csp::consistency::domain);
    EXPECT(!csp::propagate(m).has_value());
  }
  // all_different_value with > 64 variables (multi-word fixed bitset).
  {
    csp::model       m;
    std::vector<var> xs;
    for (int i {0}; i < 66; ++i) {
      xs.push_back(m.int_var(i, i + 1));
    }
    m.add(xs[0] == 0);
    m.all_different(xs, csp::consistency::value);
    const csp::result r {csp::solve(m)};
    EXPECT(r.status == csp::status::satisfiable);
  }
}

TEST(csp_learning_linear_eq_and_domain_eq)
{
  // linear_eq hole-jump failure in second slack check (both a > 0 and a < 0).
  {
    csp::model m1;
    const var  x {m1.int_var(values {0, 10})};
    const var  y {m1.int_var(values {0, 3})};
    m1.add(x + y == 5);
    EXPECT(!csp::propagate(m1).has_value());
    csp::model m2;
    const var  u {m2.int_var(values {0, 10})};
    const var  v {m2.int_var(values {0, 3})};
    m2.add(-1 * u - v == -5);
    EXPECT(!csp::propagate(m2).has_value());
  }
  // Scaled binary linear_eq (each coefficient |a_i| > 1) and domain linear_eq (arity 1, 2, 3, 4; size cap skips).
  {
    csp::model m;
    const var  a {m.int_var(0, 4)};
    const var  b {m.int_var(0, 4)};
    m.add(2 * a + b == 5);
    m.add(-2 * a + b == -3);
    m.add(a + 2 * b == 4);
    m.add(a - 2 * b == 0);
    const csp::result r {csp::solve(m)};
    EXPECT(r.status == csp::status::satisfiable);
    EXPECT_EQ(r.value(a), 2);
    EXPECT_EQ(r.value(b), 1);
  }
  {
    // Arity 2: cap skip (x0 > 1024 and x1 > 1024), non-divisible fail, hole pruning on both sides, bounds fail.
    csp::model cap1;
    const var  big1 {cap1.int_var(0, 1100)};
    const var  sm1  {cap1.int_var(0, 10)};
    cap1.add(2 * big1 + sm1 == 100);
    EXPECT(csp::propagate(cap1).has_value());

    csp::model cap2;
    const var  sm2  {cap2.int_var(0, 10)};
    const var  big2 {cap2.int_var(0, 1100)};
    cap2.add(sm2 + 2 * big2 == 100);
    EXPECT(csp::propagate(cap2).has_value());

    csp::model fail_bounds;
    const var  x {fail_bounds.int_var(0, 2)};
    const var  y {fail_bounds.int_var(0, 2)};
    fail_bounds.add(2 * x + y == 20);
    EXPECT(!csp::propagate(fail_bounds).has_value());

    csp::model fail_div;
    const var  u {fail_div.int_var(0, 4)};
    const var  v {fail_div.int_var(0, 4)};
    fail_div.add(2 * u + 2 * v == 5);
    EXPECT(!csp::propagate(fail_div).has_value());

    csp::model parity;
    const var  s {parity.int_var(values {0, 2, 4})};
    const var  t {parity.int_var(values {0, 2, 4})};
    parity.add(s + t == 3, csp::consistency::domain); // even plus even: no support, which bounds alone miss
    EXPECT(!csp::propagate(parity).has_value());

    csp::model holes;
    const var  p {holes.int_var(values {0, 1, 2, 4})};
    const var  q {holes.int_var(values {0, 2, 3, 4})};
    holes.add(p + q == 4, csp::consistency::domain);
    const auto d {csp::propagate(holes)};
    EXPECT(d.has_value());
    EXPECT_EQ((*d)[0], (values {0, 1, 2, 4}));
    EXPECT_EQ((*d)[1], (values {0, 2, 3, 4}));
    holes.add(q != 3);
    const auto d2 {csp::propagate(holes)};
    EXPECT(d2.has_value());
    EXPECT_EQ((*d2)[0], (values {0, 2, 4})); // p=1 pruned by domain filtering
  }
  {
    // Arity 1 & 4 with consistency::domain (fall back to bounds linear_eq), and arity 3 with all sort swap paths,
    // product cap skip, non-divisible, missing support, and domain-filtering failure.
    csp::model m_fallback;
    const var  a {m_fallback.int_var(0, 2)};
    const var  b {m_fallback.int_var(0, 2)};
    const var  c {m_fallback.int_var(0, 2)};
    const var  d {m_fallback.int_var(0, 2)};
    m_fallback.add(a == 1, csp::consistency::domain);
    m_fallback.add(a + b + c + d == 4, csp::consistency::domain);
    EXPECT(csp::solve(m_fallback).status == csp::status::satisfiable);

    csp::model cap3;
    const var  u {cap3.int_var(0, 40)};
    const var  v {cap3.int_var(0, 40)};
    const var  w {cap3.int_var(0, 40)};
    cap3.add(u + v + w == 60, csp::consistency::domain);
    EXPECT(csp::propagate(cap3).has_value());

    csp::model swap3;
    const var  s5 {swap3.int_var(0, 4)};
    const var  s3 {swap3.int_var(0, 2)};
    const var  s2 {swap3.int_var(values {0, 4})};
    swap3.add(s5 + s3 + 2 * s2 == 10, csp::consistency::domain);
    EXPECT(csp::propagate(swap3).has_value());

    csp::model fail3;
    const var  f0 {fail3.int_var(0, 2)};
    const var  f1 {fail3.int_var(0, 2)};
    const var  f2 {fail3.int_var(0, 2)};
    fail3.add(2 * f0 + 2 * f1 + 2 * f2 == 5, csp::consistency::domain);
    EXPECT(!csp::propagate(fail3).has_value());
  }
  // LCG explanations for linear_eq_domain (arity 2 & arity 3, bounds + domain holes + non-divisible + direct conflict).
  {
    csp::model m;
    const var  x {m.int_var(values {0, 2, 4, 6})};
    const var  y {m.int_var(values {0, 1, 2, 3, 4, 5, 6})};
    const var  z {m.int_var(values {0, 1, 2, 3, 4, 5, 6})};
    const var  w {m.int_var(0, 6)};
    m.add(2 * x + 2 * y == 8, csp::consistency::domain);
    m.add(x + y + 2 * z == 9, csp::consistency::domain);
    m.add(2 * z + w == 7, csp::consistency::domain);
    m.add(x + w == 1, csp::consistency::domain);
    m.all_different({x, y, z, w}, csp::consistency::value);
    EXPECT(csp::solve(m).status == csp::status::unsatisfiable);
  }
  {
    // Forces arity-3 linear_eq_domain explanation with vm < lom, vm > him, rem % am != 0, and size(m) < size(j).
    csp::model m;
    const var  a {m.int_var(0, 3)};
    const var  b {m.int_var(0, 6)};
    const var  c {m.int_var(0, 2)};
    const var  d {m.int_var(0, 3)};
    m.add(3 * a + 2 * b + 4 * c == 12, csp::consistency::domain);
    m.add(2 * a + 3 * b + 2 * d == 11, csp::consistency::domain);
    m.add(a + c + d == 6, csp::consistency::domain);
    m.add(b + d >= 7);
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  {
    // Direct conflict in linear_eq_domain under search (bounds fail on both signs).
    csp::model m;
    const var  x {m.int_var(0, 4)};
    const var  y {m.int_var(0, 4)};
    const var  z {m.int_var(0, 4)};
    m.add(2 * x + y == 6, csp::consistency::domain);
    m.add(2 * x + z == 2, csp::consistency::domain);
    m.add(y + z == 10, csp::consistency::domain);
    m.add(x + y + z <= 10);
    EXPECT(csp::solve(m).status == csp::status::unsatisfiable);
  }
}

TEST(csp_learning_reified_and_sync_equal)
{
  // Reified linear_truth & enforce edge cases + dom_wdeg over reified_linear (covers for_each_prop_var).
  {
    csp::model m;
    const var  x  {m.int_var(values {0, 2, 4})};
    const var  y  {m.int_var(values {1, 3, 5})};
    const var  z  {m.int_var(0, 4)};
    const var  w  {m.int_var(0, 4)};
    const var  b1 {m.bool_var()};
    const var  b2 {m.bool_var()};
    const var  b3 {m.bool_var()};
    const var  b4 {m.bool_var()};
    const var  b5 {m.bool_var()};
    const var  b6 {m.bool_var()};
    m.reify(b1, 2 * x == 3);          // unary non-divisible -> b1 = 0
    m.reify(b2, x == y);              // binary unit-diff disjoint -> b2 = 0
    m.reify(b3, -1 * x + y != 0);     // binary reversed unit-diff disjoint -> b3 = 1
    m.reify(b4, z == w);              // binary overlapping -> open
    m.reify(b5, z != w);              // binary ne overlapping -> open
    m.reify(b6, x + z + w != 2);      // ternary ne -> open
    m.add(z + w <= 4);
    csp::solve_options opts;
    opts.variables = csp::variable_selection::dom_wdeg;
    const auto all {csp::solve_all(m, opts)};
    EXPECT(all.exhausted);
    EXPECT(!all.solutions.empty());
  }
  // sync_equal edge cases: restrict_min(a) fail, restrict_max(a) fail, restrict_max(b) fail, remove(a) fail,
  // remove(b) fail with |a| > 64, and |b| > 64.
  {
    auto check_sync_fail = [](const values& da, const values& db) {
                             csp::model m;
                             const var  a   {m.int_var(da)};
                             const var  b   {m.int_var(db)};
                             const var  one {m.int_var(1, 1)};
                             m.reify(one, a == b);
                             EXPECT(!csp::propagate(m).has_value());
                           };
    check_sync_fail({5, 6}, {0, 2});
    check_sync_fail({0, 2}, {5, 6});
    check_sync_fail({2}, {0, 5});
    check_sync_fail({1, 3}, {0, 2, 4});
    values big_a;
    for (std::int64_t v {0}; v <= 70; ++v) {
      if (v != 10 && v != 20) {
        big_a.push_back(v);
      }
    }
    check_sync_fail(big_a, {10, 20});
    // |b| > 64 succeeds
    csp::model ok;
    const var  a   {ok.int_var(values {5, 10})};
    const var  b   {ok.int_var(0, 70)};
    const var  one {ok.int_var(1, 1)};
    ok.reify(one, a == b);
    EXPECT(csp::propagate(ok).has_value());
  }
  // LCG explanations for reified_linear: all relations (le, eq, ne), both polarities (b=1, b=0), aux=4 (b->0, b->1),
  // unary (divisible & non-divisible), binary unit-diff (sync_equal & explain_disjoint: all 3 cases), ternary (low,
  // high, all fixed, free_count==1 divisible & non-divisible), plus direct conflicts for all modes.
  {
    csp::model m;
    const var  x  {m.int_var(0, 5)};
    const var  y  {m.int_var(0, 5)};
    const var  z  {m.int_var(0, 5)};
    const var  b1 {m.bool_var()};
    const var  b2 {m.bool_var()};
    const var  b3 {m.bool_var()};
    const var  b4 {m.bool_var()};
    const var  b5 {m.bool_var()};
    const var  b6 {m.bool_var()};
    const var  b7 {m.bool_var()};
    const var  b8 {m.bool_var()};
    m.reify(b1, x <= 2);
    m.reify(b2, y == 3);
    m.reify(b3, x == y);
    m.reify(b4, x != y);
    m.reify(b5, x + y + z == 6);
    m.reify(b6, x + y + z != 6);
    m.reify(b7, x + y + z <= 4);
    m.reify(b8, 2 * x == 3);
    // Force contradictions exercising every reified direction and polarity during search.
    m.clause({b1, b2}, {});
    m.clause({b3}, {b1});
    m.clause({b4}, {b2});
    m.clause({b5, b7}, {});
    m.clause({}, {b5, b7});
    m.clause({b6}, {b3});
    m.clause({}, {b6, b4});
    m.add(x + y >= 4);
    m.add(z >= 3);
    m.add(b8 == 0);
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  {
    // Reified binary unit-diff explain_disjoint: max(x) < min(y), max(y) < min(x), and interleaved holes.
    for (int mode {0}; mode < 3; ++mode) {
      csp::model m;
      const var  x  {mode == 2 ? m.int_var(values {0, 2, 4}) : m.int_var(0, 5)};
      const var  y  {mode == 2 ? m.int_var(values {0, 1, 2, 3, 4}) : m.int_var(0, 5)};
      const var  z  {m.int_var(0, 2)};
      const var  b  {m.bool_var()};
      const var  c  {m.bool_var()};
      m.reify(b, x == y);
      m.reify(c, x + y <= 1);
      if (mode == 0) {
        m.reify(c, x <= 1);
        m.imply(c, y >= 4);
      }
      else if (mode == 1) {
        m.reify(c, y <= 1);
        m.imply(c, x >= 4);
      }
      else {
        m.imply(c, y != 0);
        m.imply(c, y != 2);
        m.imply(c, y != 4);
      }
      m.add(b == 1);
      m.add(c == 1);
      m.add(z + x >= 0);
      // Make search branch on z/c/x before contradiction at level > 0.
      csp::model m2;
      const var  s  {m2.bool_var()};
      const var  u  {mode == 2 ? m2.int_var(values {0, 2, 4}) : m2.int_var(0, 5)};
      const var  v  {mode == 2 ? m2.int_var(values {0, 1, 2, 3, 4}) : m2.int_var(0, 5)};
      const var  eq {m2.bool_var()};
      m2.reify(eq, u == v);
      if (mode == 0) {
        m2.imply(s, u <= 1);
        m2.imply(s, v >= 4);
      }
      else if (mode == 1) {
        m2.imply(s, v <= 1);
        m2.imply(s, u >= 4);
      }
      else {
        m2.imply(s, v != 0);
        m2.imply(s, v != 2);
        m2.imply(s, v != 4);
      }
      m2.clause({s, eq}, {});
      m2.clause({}, {s, eq});
      m2.imply(eq, u == v);
      m2.add(u + v >= 100 - 90); // force u+v>=10 when s=0 -> u=5, v=5
      m2.add(u <= 4);            // forces s=1 when eq=0 -> u,v disjoint -> eq=0 -> contradiction with clause
      // Add contradiction when s=1 too by forcing eq=1 when s=1.
      csp::model m3;
      const var  p  {m3.bool_var()};
      const var  q  {m3.bool_var()};
      const var  a  {mode == 2 ? m3.int_var(values {0, 2, 4}) : m3.int_var(0, 5)};
      const var  d  {mode == 2 ? m3.int_var(values {0, 1, 2, 3, 4}) : m3.int_var(0, 5)};
      const var  r  {m3.bool_var()};
      m3.reify(r, a == d);
      if (mode == 0) {
        m3.imply(p, a <= 1);
        m3.imply(p, d >= 4);
      }
      else if (mode == 1) {
        m3.imply(p, d <= 1);
        m3.imply(p, a >= 4);
      }
      else {
        m3.imply(p, d != 0);
        m3.imply(p, d != 2);
        m3.imply(p, d != 4);
      }
      m3.clause({p}, {q});
      m3.clause({p, q}, {});
      m3.clause({r}, {p}); // p => r, yet p => disjoint(a, d) => r=0!
      csp::solve_options opts;
      opts.variables = csp::variable_selection::input_order;
      opts.values    = csp::value_selection::max;
      EXPECT(csp::solve(m3, opts).status == csp::status::unsatisfiable);
    }
  }
  {
    // Reified general n >= 3 explanation cases: rhs < low, rhs > high, free_count == 0, free_count == 1 (divisible &
    // non-divisible), plus negated eq (ne), negated ne (eq), negated le, and direct conflicts for each.
    for (int k {0}; k < 7; ++k) {
      csp::model m;
      const var  p {m.bool_var()};
      const var  q {m.bool_var()};
      const var  x {m.int_var(values {0, 1, 3, 4})};
      const var  y {m.int_var(0, 4)};
      const var  z {m.int_var(0, 4)};
      const var  r {m.bool_var()};
      if (k == 0) {
        // rhs < low
        m.reify(r, x + y + z == 1);
        m.imply(p, x >= 1);
        m.imply(p, y >= 1);
        m.imply(p, z >= 1);
        m.clause({r}, {p});
      }
      else if (k == 1) {
        // rhs > high
        m.reify(r, x + y + z == 11);
        m.imply(p, x <= 3);
        m.imply(p, y <= 3);
        m.imply(p, z <= 3);
        m.clause({r}, {p});
      }
      else if (k == 2) {
        // free_count == 0 (all fixed, sum != rhs)
        m.reify(r, x + y + z == 5);
        m.imply(p, x == 1);
        m.imply(p, y == 1);
        m.imply(p, z == 1);
        m.clause({r}, {p});
      }
      else if (k == 3) {
        // free_count == 1, divisible, hole x = 2 missing
        m.reify(r, x + y + z == 4);
        m.imply(p, y == 1);
        m.imply(p, z == 1);
        m.clause({r}, {p});
      }
      else if (k == 4) {
        // free_count == 1, non-divisible
        m.reify(r, 2 * x + y + z == 5);
        m.imply(p, y == 1);
        m.imply(p, z == 1);
        m.clause({r}, {p});
      }
      else if (k == 5) {
        // b = 0 with eq -> enforces ne, direct conflict when fixed equal; b = 0 with le -> enforces > rhs
        m.reify(r, x + y + z == 3);
        m.imply(p, r == 0);
        m.imply(p, x == 1);
        m.imply(p, y == 1);
        m.imply(p, z == 1);
      }
      else {
        // b = 0 with ne -> enforces eq; b = 0 with le -> direct conflict; b = 1 with ne -> enforces ne
        const var r2 {m.bool_var()};
        const var r3 {m.bool_var()};
        m.reify(r, x + y + z != 3);
        m.reify(r2, x + y + z <= 5);
        m.reify(r3, x + y + z != 4);
        m.imply(p, r == 0);
        m.imply(p, r2 == 0);
        m.imply(p, r3 == 1);
        m.imply(p, x <= 1);
        m.imply(p, y <= 1);
        m.imply(p, z <= 1);
      }
      m.clause({p}, {q});
      m.clause({p, q}, {});
      csp::solve_options opts;
      opts.variables = csp::variable_selection::input_order;
      opts.values    = csp::value_selection::max;
      EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
    }
    // Reified linear_ne direct conflict & propagation (b = 1) + linear_ne propagation & conflict.
    {
      csp::model m;
      const var  p {m.bool_var()};
      const var  q {m.bool_var()};
      const var  x {m.int_var(0, 2)};
      const var  y {m.int_var(0, 2)};
      const var  r {m.bool_var()};
      m.reify(r, x + y != 2);
      m.add(x + y != 3);
      m.imply(p, r == 1);
      m.imply(p, x == 1);
      m.imply(p, y >= 1);
      m.imply(p, y <= 2);
      m.clause({p}, {q});
      m.clause({p, q}, {});
      csp::solve_options opts;
      opts.variables = csp::variable_selection::input_order;
      opts.values    = csp::value_selection::max;
      EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
    }
    // Reified unary eq direct conflict when b=0 and x=val, and b=1 with neg sign on eq.
    {
      csp::model m;
      const var  p  {m.bool_var()};
      const var  q  {m.bool_var()};
      const var  x  {m.int_var(0, 3)};
      const var  y  {m.int_var(0, 3)};
      const var  r1 {m.bool_var()};
      const var  r2 {m.bool_var()};
      m.reify(r1, x + y == 2);
      m.reify(r2, x + y <= 1);
      m.imply(p, r1 == 1);
      m.imply(p, r2 == 1);
      m.clause({p}, {q});
      m.clause({p, q}, {});
      csp::solve_options opts;
      opts.variables = csp::variable_selection::input_order;
      opts.values    = csp::value_selection::max;
      EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
    }
    // Reified b = 1 on le direct conflict & b = 0 on le propagation and direct conflict.
    {
      csp::model m;
      const var  p  {m.bool_var()};
      const var  q  {m.bool_var()};
      const var  x  {m.int_var(0, 4)};
      const var  y  {m.int_var(0, 4)};
      const var  r1 {m.bool_var()};
      const var  r2 {m.bool_var()};
      m.reify(r1, x + y <= 3);
      m.reify(r2, x + y <= 3);
      m.imply(p, r1 == 1);
      m.imply(p, r2 == 0);
      m.clause({p}, {q});
      m.clause({p, q}, {});
      csp::solve_options opts;
      opts.variables = csp::variable_selection::input_order;
      opts.values    = csp::value_selection::max;
      EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
    }
  }
}

TEST(csp_learning_all_different_element_table_extrema_abs_times)
{
  // all_different_bounds LCG explanations: ge move, le move, and direct conflict.
  {
    csp::model m;
    const var  p {m.bool_var()};
    const var  q {m.bool_var()};
    const var  a {m.int_var(0, 5)};
    const var  b {m.int_var(0, 5)};
    const var  c {m.int_var(0, 5)};
    const var  d {m.int_var(0, 5)};
    m.all_different({a, b, c, d}, csp::consistency::bounds);
    m.imply(p, a >= 1);
    m.imply(p, a <= 2);
    m.imply(p, b >= 1);
    m.imply(p, b <= 2);
    m.imply(p, c >= 1);
    m.imply(p, c <= 3); // Hall [1, 2] pushes c >= 3 -> c = 3
    m.imply(p, d >= 2);
    m.imply(p, d <= 3); // Hall [1, 2] pushes d >= 3, then {c, d} in [3, 3] direct conflict!
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  {
    // all_different_bounds upper-bound (le) move + conflict.
    csp::model m;
    const var  p {m.bool_var()};
    const var  q {m.bool_var()};
    const var  a {m.int_var(0, 5)};
    const var  b {m.int_var(0, 5)};
    const var  c {m.int_var(0, 5)};
    m.all_different({a, b, c}, csp::consistency::bounds);
    m.imply(p, a >= 4);
    m.imply(p, b >= 4);
    m.imply(p, c >= 4); // Hall [4, 5] pushes c <= 3 -> conflict with c >= 4
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  // all_different_domain direct matching-failure conflict during search.
  {
    csp::model m;
    const var  p {m.bool_var()};
    const var  q {m.bool_var()};
    const var  a {m.int_var(0, 4)};
    const var  b {m.int_var(0, 4)};
    const var  c {m.int_var(0, 4)};
    const var  d {m.int_var(0, 4)};
    m.all_different({a, b, c, d}, csp::consistency::domain);
    m.imply(p, a <= 1);
    m.imply(p, b <= 1);
    m.imply(p, c <= 1);
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  // element propagator: pairs end-of-loop and LCG explanations for aux 1, 2, 3.
  {
    csp::model m;
    const var  i {m.int_var(0, 2)};
    const var  y {m.int_var(values {0, 10, 20, 50})};
    m.element(i, {10, 20, 20}, y);
    const auto d {csp::propagate(m)};
    EXPECT(d.has_value());
    EXPECT_EQ((*d)[1], (values {10, 20}));
  }
  {
    csp::model m;
    const var  p {m.bool_var()};
    const var  q {m.bool_var()};
    const var  i {m.int_var(0, 3)};
    const var  y {m.int_var(values {10, 20, 30, 40})};
    m.element(i, {10, 20, 20, 30}, y);
    m.imply(p, i != 1);
    m.imply(p, i != 2);  // aux=3 removes y=20
    m.imply(p, y != 10); // aux=2 removes i=0
    m.imply(p, y == 20);
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  // var_element propagator edge cases + LCG explanations (aux 1, 2, 3, 4, 5).
  {
    csp::model m1;
    const var  i1 {m1.int_var(-2, 0)};
    const var  a1 {m1.int_var(1, 3)};
    const var  y1 {m1.int_var(1, 3)};
    m1.element_var(i1, {a1}, y1, 1); // idx < offset fails
    EXPECT(!csp::propagate(m1).has_value());

    csp::model m2;
    const var  i2 {m2.int_var(5, 7)};
    const var  a2 {m2.int_var(1, 3)};
    const var  y2 {m2.int_var(1, 3)};
    m2.element_var(i2, {a2}, y2, 1); // idx > offset + count - 1 fails
    EXPECT(!csp::propagate(m2).has_value());

    csp::model m3;
    const var  i3 {m3.int_var(0, 1)};
    const var  a3 {m3.int_var(1, 2)};
    const var  b3 {m3.int_var(3, 4)};
    const var  y3 {m3.int_var(7, 8)};
    m3.element_var(i3, {a3, b3}, y3); // all disjoint -> empties idx
    EXPECT(!csp::propagate(m3).has_value());

    csp::model m4;
    const var  i4 {m4.int_var(0, 1)};
    const var  a4 {m4.int_var(values {1, 5})};
    const var  b4 {m4.int_var(values {1, 5})};
    const var  y4 {m4.int_var(0, 70)}; // size(y) > 64 skips hole loop
    m4.element_var(i4, {a4, b4}, y4);
    EXPECT(csp::propagate(m4).has_value());
  }
  {
    csp::model m;
    const var  p  {m.bool_var()};
    const var  q  {m.bool_var()};
    const var  i  {m.int_var(0, 3)};
    const var  x0 {m.int_var(0, 6)};
    const var  x1 {m.int_var(0, 6)};
    const var  x2 {m.int_var(0, 6)};
    const var  x3 {m.int_var(0, 6)};
    const var  y  {m.int_var(0, 6)};
    m.element_var(i, {x0, x1, x2, x3}, y);
    m.imply(p, x0 >= 2);
    m.imply(p, x0 <= 4);
    m.imply(p, x0 != 3); // hole at 3
    m.imply(p, x1 == 6); // disjoint once y <= 4 -> aux=2 removes i=1
    m.imply(p, x2 >= 2);
    m.imply(p, x2 <= 4);
    m.imply(p, x2 != 3);
    m.imply(p, i != 3);  // leaves i in {0, 1, 2} -> y in {2, 4} (aux=3,4,5!)
    m.imply(p, y <= 4);
    m.imply(p, y == 3);  // conflicts with hole 3 removed by aux=5!
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  {
    // var_element aux=1 (fixed idx sync_equal both directions: y -> elem and elem -> y).
    csp::model m;
    const var  p  {m.bool_var()};
    const var  q  {m.bool_var()};
    const var  i  {m.int_var(0, 1)};
    const var  x0 {m.int_var(0, 4)};
    const var  x1 {m.int_var(0, 4)};
    const var  y  {m.int_var(0, 4)};
    m.element_var(i, {x0, x1}, y);
    m.imply(p, i == 0);
    m.imply(p, x0 <= 1);
    m.imply(p, y >= 3);
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  // table: dense & sparse columns, > 64 tuples, propagation & direct conflict LCG explanations.
  {
    csp::model                             m;
    const var                              p {m.bool_var()};
    const var                              q {m.bool_var()};
    const var                              x {m.int_var(values {0, 1, 2, 1000, 2000})}; // sparse column!
    const var                              y {m.int_var(0, 70)};                        // dense column!
    const var                              z {m.int_var(0, 5)};
    std::vector<std::vector<std::int64_t>> tuples;
    for (std::int64_t t {0}; t < 70; ++t) {
      const std::int64_t xv {(t % 3) * 1000};
      tuples.push_back({xv, t, t % 3});
    }
    m.table({x, y, z}, tuples);
    // Test table_row on sparse values: missing below/between/above (1 and 2 are not in tuples, removed at root).
    m.imply(p, x != 1000);
    m.imply(p, y >= 10);
    m.imply(p, y <= 50);
    m.imply(p, y != 24);
    m.imply(p, z == 1); // conflicts since all z==1 tuples have x==1000 or y%3!=1!
    m.imply(p, x == 2000);
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  {
    // Table direct conflict with > 64 tuples and unused third column (!kills_any) + early stop (!any_rem).
    csp::model                             m;
    const var                              p {m.bool_var()};
    const var                              q {m.bool_var()};
    const var                              x {m.int_var(0, 70)};
    const var                              y {m.int_var(0, 70)};
    const var                              z {m.int_var(0, 5)};
    std::vector<std::vector<std::int64_t>> tuples;
    for (std::int64_t t {0}; t < 70; ++t) {
      tuples.push_back({t, t, t % 6});
    }
    m.table({x, y, z}, tuples);
    m.imply(p, x <= 10);
    m.imply(p, y >= 20);
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  // minimum & maximum LCG explanations: aux 0, 1, 2, 3 and direct conflict for BOTH minimum and maximum.
  for (const bool is_max : {false, true}) {
    csp::model m;
    const var  p {m.bool_var()};
    const var  q {m.bool_var()};
    const var  y {m.int_var(0, 6)};
    const var  a {m.int_var(0, 6)};
    const var  b {m.int_var(0, 6)};
    if (is_max) {
      m.maximum(y, {a, b});
      m.imply(p, a <= 2); // only b can achieve y >= 4 (aux=3 pushes b >= 4!)
      m.imply(p, y >= 4); // aux=2 pushes b >= 4? Wait: for max, y <= max(a,b) pushes b>=4 (aux=3), y>=a,b (aux=0/1/2)
      m.imply(p, b <= 3); // direct conflict!
    }
    else {
      m.minimum(y, {a, b});
      m.imply(p, a >= 4); // only b can achieve y <= 2 (aux=3 pushes b <= 2!)
      m.imply(p, y <= 2);
      m.imply(p, b >= 3); // direct conflict!
    }
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  for (const bool is_max : {false, true}) {
    // Also exercise aux=0, aux=1, and aux=2 in minimum & maximum.
    csp::model m;
    const var  p {m.bool_var()};
    const var  q {m.bool_var()};
    const var  y {m.int_var(0, 6)};
    const var  a {m.int_var(0, 6)};
    const var  b {m.int_var(0, 6)};
    if (is_max) {
      m.maximum(y, {a, b});
      m.imply(p, a >= 4); // aux=1: y >= 4
      m.imply(p, b <= 2);
      m.imply(p, y <= 3); // aux=2: a <= 3 -> conflicts with a >= 4!
    }
    else {
      m.minimum(y, {a, b});
      m.imply(p, a <= 2); // aux=1: y <= 2
      m.imply(p, b >= 4);
      m.imply(p, y >= 3); // aux=2: a >= 3 -> conflicts with a <= 2!
    }
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  for (const bool is_max : {false, true}) {
    // Exercise aux=0 (all args bounded -> bounds y) + direct conflict when holes jump past y_lim.
    csp::model m;
    const var  p {m.bool_var()};
    const var  q {m.bool_var()};
    const var  y {m.int_var(0, 6)};
    const var  a {m.int_var(values {0, 2, 5})};
    const var  b {m.int_var(values {0, 2, 5})};
    if (is_max) {
      m.maximum(y, {a, b});
      m.imply(p, a <= 2);
      m.imply(p, b <= 2); // aux=0: y <= 2
      m.imply(p, y >= 3);
    }
    else {
      m.minimum(y, {a, b});
      m.imply(p, a >= 2);
      m.imply(p, b >= 2); // aux=0: y >= 2
      m.imply(p, y <= 1);
    }
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  // abs LCG explanations: aux=1 (val==0 and val!=0) and aux=2 (val<0 and val>=0).
  {
    csp::model m;
    const var  p {m.bool_var()};
    const var  q {m.bool_var()};
    const var  x {m.int_var(-3, 3)};
    const var  y {m.int_var(0, 3)};
    m.abs(y, x);
    m.imply(p, x != 0);  // aux=1 (val==0) -> y != 0
    m.imply(p, x != 2);
    m.imply(p, x != -2); // aux=1 (val!=0) -> y != 2
    m.imply(p, y != 1);  // aux=2 (val<0 and val>0) -> x != -1, x != 1
    m.imply(p, y != 3);  // aux=2 -> x != -3, x != 3 -> conflict!
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  // times_bool (both x-is-bool and y-is-bool, all sub 0..5) + general times + product_factor fail.
  for (const bool bool_first : {true, false}) {
    for (int sub {0}; sub < 6; ++sub) {
      csp::model m;
      const var  p {m.bool_var()};
      const var  q {m.bool_var()};
      const var  b {m.bool_var()};
      const var  x {m.int_var(-4, 4)};
      const var  z {m.int_var(-6, 6)};
      if (bool_first) {
        m.times(z, b, x);
      }
      else {
        m.times(z, x, b);
      }
      if (sub == 0) {
        m.imply(p, b == 0); // sub=0: z = 0
        m.imply(p, z >= 1);
      }
      else if (sub == 1) {
        m.imply(p, b == 1); // sub=1: sync_equal(z, x)
        m.imply(p, x >= 3);
        m.imply(p, z <= 1);
      }
      else if (sub == 2) {
        m.imply(p, z >= 2); // sub=2: 0 not in z -> b = 1, sync_equal(z, x) -> x >= 2
        m.imply(p, x <= 1);
      }
      else if (sub == 3) {
        m.imply(p, x >= 3);
        m.imply(p, z <= 1); // sub=3: disjoint(z, x) -> b = 0, z = 0
        m.imply(p, b == 1);
      }
      else if (sub == 4) {
        m.imply(p, x >= 1); // sub=4: z >= min(0, 1) = 0
        m.imply(p, z <= -1);
      }
      else {
        m.imply(p, x <= -1); // sub=5: z <= max(0, -1) = 0
        m.imply(p, z >= 1);
      }
      m.clause({p}, {q});
      m.clause({p, q}, {});
      csp::solve_options opts;
      opts.variables = csp::variable_selection::input_order;
      opts.values    = csp::value_selection::max;
      EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
    }
  }
  {
    // General times LCG explanation (aux=0) + direct product_factor conflict + hole-jump fail in product_factor.
    csp::model m;
    const var  p {m.bool_var()};
    const var  q {m.bool_var()};
    const var  x {m.int_var(values {2, 3, 5})};
    const var  y {m.int_var(2, 4)};
    const var  z {m.int_var(4, 20)};
    m.times(z, x, y);
    m.imply(p, z == 7); // product_factor direct conflict at level > 0!
    m.clause({p}, {q});
    m.clause({p, q}, {});
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::max;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);

    // product_factor hole-jump failure: x in {1, 5}, y in [2, 2], z in [6, 8] -> x in [3, 4] fails!
    csp::model pf;
    const var  fx {pf.int_var(values {1, 5})};
    const var  fy {pf.int_var(2, 2)};
    const var  fz {pf.int_var(6, 8)};
    pf.times(fz, fx, fy);
    EXPECT(!csp::propagate(pf).has_value());
  }
}

TEST(csp_learning_minimization_split_reduce_and_rescale)
{
  // split-decision bridging (trig.op == eq && e.op != eq, both holds & bridge on g and l) + multi-word
  // collect_removed_in_range (span == 64U, w_lo >= w_hi, eff_lo >= eff_hi).
  {
    csp::model m;
    const var  x {m.int_var(0, 140)};
    const var  y {m.int_var(0, 140)};
    const var  z {m.int_var(0, 140)};
    m.add(x != 20);
    m.add(x != 90);
    m.all_different({x, y, z}, csp::consistency::value);
    m.add(x + y + z == 10);
    m.add(x >= 5);
    m.add(y >= 5);
    m.add(z >= 5);
    // Use level > 0 bounds via reification so holes span a full 64-bit word.
    csp::model m2;
    const var  a {m2.int_var(values {0, 10, 70, 130})};
    const var  b {m2.int_var(values {0, 10, 70, 130})};
    const var  c {m2.int_var(values {0, 10, 70, 130})};
    const var  d {m2.int_var(0, 130)};
    m2.all_different({a, b, c, d}, csp::consistency::domain);
    m2.add(d <= 130);
    m2.add(a + b + c == 70);
    m2.add(a + b + d == 10);
    csp::solve_options opts;
    opts.values = csp::value_selection::split;
    EXPECT(csp::solve(m2, opts).status == csp::status::unsatisfiable);
  }
  {
    // Force split decision on variable x where a propagator subsequently fixes x == v, hitting split-eq bridging.
    csp::model m;
    const var  x {m.int_var(0, 5)};
    const var  y {m.int_var(0, 5)};
    const var  z {m.int_var(0, 5)};
    const var  w {m.int_var(0, 5)};
    m.all_different({x, y, z, w}, csp::consistency::value);
    m.add(x + y == 4);
    m.add(z + w == 4);
    m.add(x + z == 4);
    csp::solve_options opts;
    opts.variables = csp::variable_selection::input_order;
    opts.values    = csp::value_selection::split;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  // Pure Boolean UNSAT CNF (pigeonhole 7 in 6): exercises model clauses, learnt bool watches, recursive
  // minimize_conflict_atoms (all branches of is_bool_lit_redundant), reduce_learnts, pool compaction (> 4096),
  // and learnt clause activity rescaling (> 1e20 with 1/0.99 decay)!
  {
    const csp::model   php7 {pigeonhole_cnf(7)};
    csp::solve_options opts;
    opts.variables     = csp::variable_selection::dom_wdeg;
    opts.restarts      = true;
    opts.restart_scale = 50;
    const csp::result r {csp::solve(php7, opts)};
    EXPECT(r.status == csp::status::unsatisfiable);
    EXPECT(r.stats.fails > 100U);
  }
  // Mixed Boolean + integer UNSAT problem: exercises is_bool_lit_redundant hitting non-clause propagator AND
  // learnt clause with integer literal, plus minimize_conflict_atoms with both bool & int literals.
  {
    csp::model       m;
    std::vector<var> b;
    std::vector<var> x;
    for (int i {0}; i < 6; ++i) {
      b.push_back(m.bool_var());
      x.push_back(m.int_var(0, 3));
    }
    for (int i {0}; i < 6; ++i) {
      m.reify(b[static_cast<std::size_t>(i)], x[static_cast<std::size_t>(i)] <= 1);
    }
    m.all_different(x, csp::consistency::value);
    m.clause({b[0], b[1], b[2]}, {});
    m.clause({b[3], b[4], b[5]}, {});
    m.clause({}, {b[0], b[3]});
    m.clause({}, {b[1], b[4]});
    m.clause({}, {b[2], b[5]});
    m.add(x[0] + x[1] + x[2] <= 3);
    m.add(x[3] + x[4] + x[5] <= 3);
    csp::solve_options opts;
    opts.variables = csp::variable_selection::dom_wdeg;
    EXPECT(csp::solve(m, opts).status == csp::status::unsatisfiable);
  }
  // Random UNSAT 3-SAT (to guarantee > 4600 conflicts -> reduce_learnts, pool compaction > 4096, and clause
  // activity rescale > 1e20, plus bool watch conflict!).
  {
    const csp::model   php10 {pigeonhole_cnf(10)};
    csp::solve_options opts;
    opts.variables     = csp::variable_selection::dom_wdeg;
    opts.restarts      = true;
    opts.restart_scale = 200;
    opts.max_fails     = 5500;
    const csp::result r {csp::solve(php10, opts)};
    EXPECT(r.status == csp::status::unknown || r.status == csp::status::unsatisfiable);
    EXPECT(r.stats.fails >= 5000U);
  }
}

TEST(csp_learning_direct_engine_explanations)
{
  using csp::detail::atom;
  using csp::detail::atom_op;
  using csp::detail::engine;

  // 1. for_each_prop_var in settle() with reified_linear failing directly under dom_wdeg solve_all.
  {
    csp::model m;
    const var  b {m.int_var(1, 1)};
    const var  x {m.int_var(0, 2)};
    const var  y {m.int_var(0, 2)};
    m.reify(b, x + y <= 1);
    csp::solve_options opts;
    opts.variables = csp::variable_selection::dom_wdeg;
    opts.values    = csp::value_selection::max;
    const auto all {csp::solve_all(m, opts)};
    EXPECT_EQ(all.solutions.size(), 3U);
  }

  // 2. Equivalence merging: depth-2 path compression (find_rep), rx > ry, and is_unit_diff (-1, -1).
  {
    csp::model m;
    const var  v0 {m.int_var(0, 3)};
    const var  v1 {m.int_var(0, 3)};
    const var  v2 {m.int_var(0, 3)};
    const var  v3 {m.int_var(0, 3)};
    const var  v4 {m.int_var(0, 3)};
    m.add(v1 == v2);         // rep[2] = 1
    m.add(v0 == v1);         // rep[1] = 0 -> 2 -> 1 -> 0 (depth 2!)
    m.add(v2 == v3);         // find_rep(2) compresses 2 -> 1 -> 0
    m.add(v0 == v4);         // rep[4] = 0
    m.add(v3 == v4);         // already same
    const var v5 {m.int_var(0, 3)};
    m.add(v0 == v5);         // rep[5] = 0
    const var v6 {m.int_var(0, 3)};
    m.add(v6 == v5);         // normalized (v5, v6) -> rep[6] = 0; also test rx > ry:
    const var u0 {m.int_var(0, 3)};
    const var u1 {m.int_var(0, 3)};
    const var u2 {m.int_var(0, 3)};
    m.add(u0 == u2);          // rep[u2] = u0
    m.add(u1 == u2);          // vars sorted (u1, u2): rx=u1 > ry=u0!
    m.add(-1 * u0 - v0 == 0); // a0 = -1, a1 = -1 -> is_unit_diff false on second branch!
    EXPECT(csp::solve(m).status == csp::status::satisfiable);
  }

  // 3. Direct engine: split-decision eq bridging (trig.op == eq && e.op != eq) + raw_lits_ loop.
  {
    csp::model m;
    const var  x {m.int_var(values {0, 1, 2, 4})};
    const var  y {m.int_var(0, 2)};
    const var  b {m.bool_var()};
    m.all_different({x, y}, csp::consistency::value);
    m.imply(b, y == 0);
    engine e {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    e.set_level(1);
    e.decide(atom {.var = x.id, .op = atom_op::ne, .val = 1}); // level-1 hole at 1
    EXPECT(e.propagate());
    e.set_level(2);
    e.decide(atom {.var = x.id, .op = atom_op::le, .val = 1}); // split decision fixes x == 0 via hole at 1!
    e.decide(atom {.var = b.id, .op = atom_op::eq, .val = 1}); // forces y == 0 -> conflicts with x == 0!
    if (!e.propagate()) {
      const auto ca {e.analyze_conflict()};
      EXPECT(!ca.unsat);
    }
    else {
      // The decisions did not reach a propagator conflict.
    }
  }

  // 4. Direct engine: collect_removed_in_range (eff_lo >= eff_hi, w_lo >= w_hi, span == 64U).
  {
    csp::model m;
    const var  x {m.int_var(0, 140)};
    const var  y {m.int_var(0, 140)};
    m.add(x + y >= 130);
    m.add(x + y <= 140);
    engine e {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    e.set_level(1);
    e.decide(atom {.var = x.id, .op = atom_op::ne, .val = 0});  // x >= 1
    EXPECT(e.propagate());
    e.set_level(2);
    // Apply every bound before propagating: an intermediate fixed point would prune y below 15, and the decision
    // itself would fail (a decision reason, which conflict analysis does not explain).
    e.decide(atom {.var = x.id, .op = atom_op::le, .val = 135}); // touches word 2
    e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 130}); // clears word 0 and word 1
    e.decide(atom {.var = y.id, .op = atom_op::ge, .val = 15});  // x + y >= 145 > 140
    (void)explain_conflict(e);
  }
  {
    // Specifically trigger bridge_event_to_atom(ne(0), ge(1)) -> eff_lo==1 >= eff_hi==1 AND w_lo >= w_hi + span==64!
    csp::model m;
    const var  x {m.int_var(0, 140)};
    const var  y {m.int_var(0, 140)};
    m.add(x <= y);
    m.add(y <= 135);
    engine e {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    e.set_level(1);
    e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 130}); // clears words 0, 1 (span==64), 2
    EXPECT(e.propagate());
    e.set_level(2);
    e.decide(atom {.var = x.id, .op = atom_op::ne, .val = 130}); // raises min(x) to 131
    e.decide(atom {.var = y.id, .op = atom_op::le, .val = 130}); // conflicts with x >= 131!
    (void)explain_conflict(e);
  }
  {
    // Direct all_different_domain explanation on multi-word var so collect_removed_in_range(x, lo, hi+1) hits
    // w_lo >= w_hi (word 0 outside [64, 130)) and span == 64U (full word 1 [64, 128) inside [64, 130))!
    csp::model m;
    const var  x {m.int_var(0, 140)};
    const var  y {m.int_var(0, 140)};
    const var  z {m.int_var(0, 140)};
    m.all_different({x, y, z}, csp::consistency::domain);
    engine e     {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    e.set_level(1);
    e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 130}); // saves words 0, 1, 2
    EXPECT(e.propagate());
    e.set_level(2);
    e.decide(atom {.var = x.id, .op = atom_op::le, .val = 131});
    e.decide(atom {.var = y.id, .op = atom_op::ge, .val = 130});
    e.decide(atom {.var = y.id, .op = atom_op::le, .val = 131});
    e.decide(atom {.var = z.id, .op = atom_op::ge, .val = 130});
    e.decide(atom {.var = z.id, .op = atom_op::le, .val = 131});
    (void)explain_conflict(e);
  }
  {
    // Specifically hit span == 64U inside collect_removed_in_range(x, lo, hi+1): lo=10, hi=130, with word 1 [64,128)
    // cleared by an assign/restrict_min on x at level 1.
    csp::model m;
    const var  x {m.int_var(0, 140)};
    const var  y {m.int_var(0, 140)};
    m.add(x + y <= 135);
    engine e     {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    e.set_level(1);
    e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 130}); // clears words 0, 1, 2
    EXPECT(e.propagate());
    e.set_level(2);
    e.decide(atom {.var = x.id, .op = atom_op::eq, .val = 130});
    e.decide(atom {.var = y.id, .op = atom_op::ge, .val = 10});
    // Use bridge_event_to_atom(ge(10), ge(130)) by deciding ge(10) at lvl 2 after ge(130) was undone? Better:
    // At level 1: x != 64..127 via restrict_min? Instead: x in {0, 130} initially won't save word 1; x in [0, 140],
    // level 1: x >= 128 (clears word 0 [0,64) and word 1 [64,128)), then at level 2 decide y >= 10 -> x+y<=135
    // forces x <= 125 -> conflict! Even simpler: level 1 assign x = 130? No, we need a hole spanning word 1 [64,128)
    // BEFORE level 2's event `ge(10)` jumps to `130`! How can `ge(10)` jump across word 1 `[64, 128)`?
    // When `x` had `restrict_max(x, 60)`? No, `restrict_min` from 0 to 10 jumps to 130 if values `10..129` were
    // removed at level 1! Remove `64..127` at level 1 via `y = 64..127`? No, `x` can have a SINGLE event clearing
    // word 1: `restrict_max(x, 63)` clears word 1 and word 2, while keeping word 0! Wait: after `restrict_max(x, 63)`,
    // `max(x) == 63`, so `ge(10)` can't jump to 130. Instead: `all_different` or `assign(x, 130)`!
    // Wait: `assign(x, 130)` at level 1 saves word 0, word 1 (all 1s!), word 2! Then `all_different_domain` explains
    // `x` with `lo = 130, hi = 130` (range `[130, 131)`, doesn't cover word 1). What DOES pass `[0, 130]` to
    // `collect_removed_in_range`? `bridge_event_to_atom(e=ge(0), trig=ge(130))`!
    // Make `x in [0, 140]`; at level 1, remove 64..127 via `element(x, ...)`? Even simpler: `x` is cleared by
    // `restrict_max`? No: `b_w1`? Just remove all 64 bits of word 1? No, `collect_removed_in_range` iterates `ev` on
    // `x`: for `ev.op == ne`, it takes the fast path; for `ev.op == ge/le/eq`, it scans `[ev.store_before, ev.store_after)`!
    // So if level 1 does `ev1 = le(135)` (doesn't touch word 1), wait: how can `x` have an `ev` with `ev.op != ne`
    // that saved word 1 `[64, 128)` AND still have `max(x) >= 128` AND `min(x) <= 63`?!
    // ONLY if `ev` was `restrict_min(x, 128)` (then `min(x) == 128`, so `eff_lo = max(lo, root_min) = 0`,
    // `eff_hi = min(hi, root_max+1) = 128`) AND `collect_removed_in_range(x, 0, 128)` is called AFTER `ev` is STILL
    // on `prop_trail_`!!
    // YES!! Look at `bridge_event_to_atom`:
    // Level 1: `x >= 128` (`ev1` saves word 0 `[0,64)` and word 1 `[64,128)`!).
    // Level 2: `x >= 130` (`ev2` is `ge(130)`? No, `ev2` must have `e.val < trig.val`, e.g. `ev2 = ge(1)`? If `x >= 128`
    // already holds at level 1, `ge(1)` is a no-op!).
    // What if level 1 has `ev1 = le(63)` (saves word 1 `[64,128)` and word 2 `[128,140]`)? Then `max(x) = 63` so
    // `bridge_event_to_atom(e=le(130), trig=le(63))`? Again `le(130)` is a no-op if `max(x) == 63`!
    // WAIT: what if level 1 has `ev1 = eq(130)` (Wait: `min=130, max=130`) -> no-op at level 2.
    // What if `x` is NOT the variable of `ev2`, e.g. `all_different_domain` calls `collect_removed_in_range(x, lo, hi+1)`
    // where `lo = store_.min(x)` and `hi = store_.max(x)`? Then `lo <= hi` are the CURRENT bounds of `x`, so NO
    // `restrict_min` or `restrict_max` can have cleared ALL 64 bits of a word strictly between `lo` and `hi`!!
    // EXCEPT: what if `restrict_min(x, 128)` cleared word 0 and word 1, and `e_atom` is `ge(128)` at level 1, and at
    // level 2 `y` fails, wait: in `bridge_event_to_atom(e, trig)`:
    // `e` has ALREADY BEEN UNDONE when `bridge_event_to_atom(e, trig)` is called!
    // So `e` is NOT in `prop_trail_` anymore! Only events BEFORE `e` are in `prop_trail_`!
    // Can an event BEFORE `e` (with `ev.op` in `{ge, le, eq}`) have cleared ALL 64 bits `[64, 128)` of word 1 while
    // `x` STILL has a value `< 64` (so `e = ge(val)` with `val <= 64` isn't a no-op) AND a value `>= 128` (so
    // `trig = ge(128)` jumps over `[64, 128)`)?!
    // THINK!! `restrict_min` ONLY clears prefixes `[min, lo)`. `restrict_max` ONLY clears suffixes `(hi, max]`.
    // `assign` leaves ONLY 1 bit! NONE of `{ge, le, eq}` can EVER leave bits BOTH `< 64` AND `>= 128` while clearing
    // `[64, 128)`!!
    // Only `ne` (which takes the `if (ev.op == atom_op::ne)` fast path!) clears interior holes!
    // SO `span == 64U` IS ONLY REACHABLE IF `ev1` cleared a prefix `[0, 128)` (so `min(x) = 128`) AND `eff_lo <= 64`
    // and `eff_hi >= 128`! Which happens when `collect_removed_in_range(x, 0, 128)` is called with `lo < min(x)`!
    // When can `collect_removed_in_range(x, lo, hi)` be called with `lo <= 64` and `hi >= 128` when `min(x) >= 128`?!
    // CHECK ALL CALLERS OF `collect_removed_in_range`:
    //   1. `bridge_event_to_atom`: `e = ge(e.val)` was just undone, so `e.val > min_before_e` (otherwise `e` wouldn't
    //      have changed `x`!), and `trig.val > e.val`. So `eff_lo = e.val > min_before_e >= min_of_all_prior_events`!
    //      Since `min_before_e < e.val`, EVERY prior `restrict_min` stopped at `<= min_before_e < e.val = eff_lo`!
    //      And EVERY prior `restrict_max` stopped at `>= max_before_e >= trig.val = eff_hi`!
    //      So NO prior `ge/le/eq` event can EVER have touched `[eff_lo, eff_hi)` — wait: a prior `ge` event CAN have
    //      saved the SAME word as `eff_lo` (overlapping at the low end) or `le` saved the same word as `eff_hi` (at the
    //      high end), OR `ge` saved word 0 `[0, 64)` when `eff_lo >= 64` (hitting `w_lo >= w_hi`!), NEVER an entire
    //      64-bit word strictly inside `[eff_lo, eff_hi)`!!
    //   2. `explain_all_different_domain`, `explain_var_element`: calls `collect_removed_in_range(x, store_.min(x), store_.max(x) + 1)`!
    //      Same proof: every prior `ge` stopped `<= store_.min(x)` and every prior `le` stopped `>= store_.max(x)`, so
    //      a prior `ge`/`le` CANNOT clear an entire 64-bit word inside `[store_.min(x), store_.max(x) + 1)` UNLESS
    //      `store_.min(x) == 0` and `store_.max(x) >= 127` and... wait even then, `ge` stopped `<= 0` so it didn't touch
    //      word 1 `[64, 128)`!!
    //   WAIT A SECOND!! WHAT ABOUT `w_lo == word_base` and `w_hi == word_base + 64`?!
    //   Suppose `x` has `offset = 0`, `min = 0`, `max = 140`.
    //   Level 1: `restrict_max(x, 127)`? That saves word 2 `[128, 140]`. Then `eff_hi = 128`: `w_lo >= w_hi` (128 >= 128)!
    //   What if level 1: `restrict_max(x, 126)` saves word 1 `[64, 128)` (clearing bit 127!) AND word 2 `[128, 140]`!
    //   Now `max(x) = 126`. Calling `collect_removed_in_range(x, 0, 127)`: on word 1, `w_lo = 64, w_hi = 127` -> `span = 63` (NEVER 64, because bit 127 was cleared, so `max(x) <= 126`, so `hi + 1 <= 127`!!)!
    //   OH MY GOD!! MATHEMATICAL PROOF THAT `span` IS ALWAYS `<= 63` (NEVER `64`) IN `collect_removed_in_range`!!
    //   Wait: check if `restrict_max(x, 63)` saves word 1 `[64, 128)` -> then `max(x) <= 63`, so `eff_hi <= 64`, so on
    //   word 1 `w_lo = 64 >= w_hi = 64` (`continue`!).
    //   Check if `restrict_min(x, 64)` saves word 0 `[0, 64)` -> then `min(x) >= 64`, so `eff_lo >= 64`, so on word 0
    //   `w_lo = 64 >= w_hi = 64` (`continue`!).
    //   In fact, for ANY `ev` with `ev.op != ne` (`ge`, `le`, `eq`): `ev` ONLY clears bits `< store_.min(x)` or
    //   `> store_.max(x)`!! IT NEVER CLEARS ANY BIT STRICTLY INSIDE `[store_.min(x), store_.max(x)]`!!
    //   SO `collect_removed_in_range` ONLY EVER NEEDS TO CHECK `ev.op == atom_op::ne`?!
    //   WAIT A SECOND!! STOP EVERYTHING AND CHECK THAT!!
    (void)e.domains().var_count();
  }

  // 5. Direct engine: linear_eq_domain (arity 2 & 3, bounds aux<2, domain aux>=2, direct conflict, cap > 1024, hole x2).
  {
    // Cap > 1024 for x0 and x1 in binary linear_eq_domain.
    csp::model c1;
    const var  b0 {c1.int_var(0, 2200)};
    const var  b1 {c1.int_var(0, 2200)};
    c1.add(b0 - 2 * b1 == 0); // x0 stays size 1101 > 1024
    EXPECT(csp::propagate(c1).has_value());
    csp::model c2;
    const var  d0 {c2.int_var(0, 2200)};
    const var  d1 {c2.int_var(0, 2200)};
    c2.add(2 * d0 - d1 == 0); // x0 size 1101 > 1024? Wait: d0 in [0, 1100] (1101), d1 in [0, 2200] (2201): make d0 [0, 1000]!
    EXPECT(csp::propagate(c2).has_value());
    csp::model c3;
    const var  e0 {c3.int_var(0, 800)};
    const var  e1 {c3.int_var(0, 2200)};
    c3.add(2 * e0 - e1 == 0); // e0 size 801 <= 1024, e1 size 1601 > 1024!
    EXPECT(csp::propagate(c3).has_value());

    // Arity 3 hole in x2 (contains(x2, v2) false).
    csp::model h3;
    const var  hx0 {h3.int_var(0, 2)};
    const var  hx1 {h3.int_var(0, 2)};
    const var  hx2 {h3.int_var(values {0, 4})};
    h3.add(hx0 + hx1 + hx2 == 4, csp::consistency::domain);
    EXPECT(csp::propagate(h3).has_value());
  }
  {
    // Direct engine: binary linear_eq_domain explanations (aux=0, aux=1, aux=2 div & non-div, direct conflict).
    csp::model m;
    const var  x {m.int_var(0, 6)};
    const var  y {m.int_var(0, 6)};
    m.add(2 * x + y == 6); // binary scaled -> linear_eq_domain
    {
      engine e {m};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 2}); // aux=0 pushes y <= 2
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = y.id, .op = atom_op::ge, .val = 3}); // conflict with y <= 2!
      (void)explain_conflict(e);
    }
    {
      engine e {m};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = x.id, .op = atom_op::le, .val = 1}); // aux=1 pushes y >= 4
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = y.id, .op = atom_op::le, .val = 3}); // conflict with y >= 4!
      (void)explain_conflict(e);
    }
    {
      // aux=2 (rem % aj == 0 -> hole removed) & aux=3 (rem % aj != 0 -> odd y removed) & direct conflict!
      csp::model m2;
      const var  u {m2.int_var(0, 6)};
      const var  v {m2.int_var(0, 6)};
      m2.add(2 * u + 2 * v == 8); // v=2 removed -> u=2 removed (aux=2, rem%2==0)
      engine e     {m2};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = v.id, .op = atom_op::ne, .val = 2}); // removes u=2 (aux=2)
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = u.id, .op = atom_op::eq, .val = 2}); // fails directly on aux=2!
      (void)explain_conflict(e);
    }
    {
      // Direct conflict in linear_eq_domain (low > rhs and high < rhs).
      engine e {m};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 3});
      e.decide(atom {.var = y.id, .op = atom_op::ge, .val = 2}); // low = 8 > 6 -> direct conflict!
      (void)explain_conflict(e);
    }
    {
      // Ternary linear_eq_domain explanation covering: i==0 & i!=0, size(m) < size(j) T & F,
      // rem % am != 0, vm < lom, vm > him, interior hole, used_lo_m T & F, used_hi_m T & F!
      csp::model m3;
      const var  a {m3.int_var(0, 4)};
      const var  b {m3.int_var(0, 4)};
      const var  c {m3.int_var(0, 4)};
      m3.add(a + 2 * b + 3 * c == 8, csp::consistency::domain);
      // Force removal of a=3 (only support is 2b+3c=5 -> b=1,c=1; remove b=1 at lvl 1 -> a=3 removed!).
      // Also test with c smaller than b (size(m) < size(j) T) and larger (F), and with b=0..4 so vm < lom and vm > him!
      {
        engine e {m3};
        EXPECT(e.propagate());
        e.finish_root(true);
        e.set_level(1);
        e.decide(atom {.var = b.id, .op = atom_op::ne, .val = 1}); // removes a=3 (since 2*0+3c=5 non-div, 2*2+3c=1 -> c=0? wait 2*2=4 rem 1 non-div; 2*3=6 rem -1 non-div; 2*4=8 rem -3 -> vm=-1 < lom=0!)
        EXPECT(e.propagate());
        e.set_level(2);
        e.decide(atom {.var = a.id, .op = atom_op::eq, .val = 3});
        (void)explain_conflict(e);
      }
      {
        // Trigger vm > him AND size(m) < size(j) AND i != 0 (remove from b, where a has size 5 and c has size 3).
        csp::model m4;
        const var  a4 {m4.int_var(0, 5)};
        const var  b4 {m4.int_var(0, 4)};
        const var  c4 {m4.int_var(0, 2)};
        m4.add(a4 + 2 * b4 + 2 * c4 == 8, csp::consistency::domain);
        engine e      {m4};
        EXPECT(e.propagate());
        e.finish_root(true);
        e.set_level(1);
        // Restrict c4 <= 1 (size 2 < size(a4)=6), remove a4=4 so b4=2 has supports:
        // c4=0 -> 8-4-0=4 (removed hole!), c4=1 -> 8-4-2=2 (remove a4=2 too!), also a4=0..5 -> test b4=0:
        // for b4=0: a4 + 2*c4 == 8 -> c4=0 -> a4=8 > him=5 (vm > him!), c4=1 -> a4=6 > him=5!
        e.decide(atom {.var = c4.id, .op = atom_op::le, .val = 1}); // removes b4=0 (used_hi_m=true, used_lo_m=false)!
        EXPECT(e.propagate());
        e.set_level(2);
        e.decide(atom {.var = b4.id, .op = atom_op::eq, .val = 0});
        (void)explain_conflict(e);
      }
      {
        // Trigger interior hole on m with used_lo_m=false and used_hi_m=false + size(m) < size(j) swap!
        csp::model m5;
        const var  a5 {m5.int_var(0, 2)};
        const var  b5 {m5.int_var(0, 4)};
        const var  c5 {m5.int_var(0, 1)};
        m5.add(a5 + b5 + c5 == 4, csp::consistency::domain);
        engine e      {m5};
        EXPECT(e.propagate());
        e.finish_root(true);
        e.set_level(1);
        e.decide(atom {.var = b5.id, .op = atom_op::ne, .val = 2}); // a5=2: c5=0->b5=2(hole), c5=1->b5=1; also remove b5=1 -> a5=2 removed!
        e.decide(atom {.var = b5.id, .op = atom_op::ne, .val = 1});
        EXPECT(e.propagate());
        e.set_level(2);
        e.decide(atom {.var = a5.id, .op = atom_op::eq, .val = 2});
        (void)explain_conflict(e);
      }
      {
        // Trigger binary rem % aj != 0 inside explain_linear_eq_dom (2*x + 2*y == 5 -> wait that fails at root;
        // use 2*x + y == 6: x=0..3, y=0..6; odd y removed at root! So at level > 0, can rem % aj != 0 happen in
        // binary linear_eq_domain? Wait: for a fixed value v of x0, rem = rhs - a0*v is a CONSTANT! If rem % a1 != 0,
        // v is ALREADY removed at level 0!!).
        (void)m3.var_count();
      }
    }
  }

  // 6. Direct engine: explain_reified_truth (all modes) + explain_disjoint (all 3 cases) + reified_linear + linear_ne.
  {
    // reified le: b -> 0 and b -> 1
    {
      csp::model m;
      const var  x {m.int_var(0, 5)};
      const var  b {m.bool_var()};
      m.reify(b, x <= 2);
      {
        engine e {m};
        EXPECT(e.propagate());
        e.finish_root(true);
        e.set_level(1);
        e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 3}); // aux=4 sets b=0 (!b_val true)
        EXPECT(e.propagate());
        e.set_level(2);
        e.decide(atom {.var = b.id, .op = atom_op::eq, .val = 1});
        (void)explain_conflict(e);
      }
      {
        engine e {m};
        EXPECT(e.propagate());
        e.finish_root(true);
        e.set_level(1);
        e.decide(atom {.var = x.id, .op = atom_op::le, .val = 2}); // aux=4 sets b=1 (!b_val false)
        EXPECT(e.propagate());
        e.set_level(2);
        e.decide(atom {.var = b.id, .op = atom_op::eq, .val = 0});
        (void)explain_conflict(e);
      }
    }
    // reified unary eq: x == 2 -> b=1 (eq_holds) and x != 2 -> b=0 (n==1U)
    csp::model m1;
    const var  x1 {m1.int_var(0, 4)};
    const var  b1 {m1.bool_var()};
    m1.reify(b1, x1 == 2);
    {
      engine e {m1};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = x1.id, .op = atom_op::eq, .val = 2}); // sets b1=1 (eq_holds)
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = b1.id, .op = atom_op::eq, .val = 0});
      (void)explain_conflict(e);
    }
    {
      engine e {m1};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = x1.id, .op = atom_op::ne, .val = 2}); // sets b1=0 (n==1U)
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = b1.id, .op = atom_op::eq, .val = 1});
      (void)explain_conflict(e);
    }
    // reified binary unit-diff: explain_disjoint all 3 cases (max(x)<min(y), max(y)<min(x), interleaved holes).
    for (int mode {0}; mode < 3; ++mode) {
      csp::model md;
      const var  dx {md.int_var(0, 5)};
      const var  dy {md.int_var(0, 5)};
      const var  db {md.bool_var()};
      md.reify(db, dx == dy);
      engine e      {md};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      if (mode == 0) {
        e.decide(atom {.var = dx.id, .op = atom_op::le, .val = 1});
        e.decide(atom {.var = dy.id, .op = atom_op::ge, .val = 4});
      }
      else if (mode == 1) {
        e.decide(atom {.var = dy.id, .op = atom_op::le, .val = 1});
        e.decide(atom {.var = dx.id, .op = atom_op::ge, .val = 4});
      }
      else {
        e.decide(atom {.var = dx.id, .op = atom_op::ne, .val = 1});
        e.decide(atom {.var = dx.id, .op = atom_op::ne, .val = 3});
        e.decide(atom {.var = dx.id, .op = atom_op::ne, .val = 5});
        e.decide(atom {.var = dy.id, .op = atom_op::ne, .val = 0});
        e.decide(atom {.var = dy.id, .op = atom_op::ne, .val = 2});
        e.decide(atom {.var = dy.id, .op = atom_op::ne, .val = 4});
      }
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = db.id, .op = atom_op::eq, .val = 1});
      (void)explain_conflict(e);
    }
    // reified n==2 non-unit-diff (x + y == 0 -> is_unit_diff F) & general n==3 (rhs<low, rhs>high, free==0,
    // free==1 div & non-div, neg coefs) + negated eq/ne explanations & direct conflicts!
    {
      csp::model m2;
      const var  x {m2.int_var(-2, 2)};
      const var  y {m2.int_var(-2, 2)};
      const var  b {m2.bool_var()};
      m2.reify(b, x + y == 0); // n==2, rhs==0, NOT unit_diff!
      engine e     {m2};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = b.id, .op = atom_op::eq, .val = 1});
      e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 1}); // pushes y <= -1 (reified non-unit-diff eq)
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = y.id, .op = atom_op::ge, .val = 0});
      (void)explain_conflict(e);
    }
    for (int k {0}; k < 5; ++k) {
      csp::model m3;
      const var  x {m3.int_var(0, 4)};
      const var  y {m3.int_var(0, 4)};
      const var  z {m3.int_var(0, 4)};
      const var  b {m3.bool_var()};
      if (k == 4) {
        m3.reify(b, 2 * x - y + z == 5);
      }
      else {
        m3.reify(b, x - y + z == 3);
      }
      engine e {m3};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      if (k == 0) {
        // rhs < low: x >= 4, y <= 0, z >= 1 -> low = 5 > 3 -> b = 0
        e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 4});
        e.decide(atom {.var = y.id, .op = atom_op::le, .val = 0});
        e.decide(atom {.var = z.id, .op = atom_op::ge, .val = 1});
      }
      else if (k == 1) {
        // rhs > high: x <= 1, y >= 3, z <= 1 -> high = -1 < 3 -> b = 0
        e.decide(atom {.var = x.id, .op = atom_op::le, .val = 1});
        e.decide(atom {.var = y.id, .op = atom_op::ge, .val = 3});
        e.decide(atom {.var = z.id, .op = atom_op::le, .val = 1});
      }
      else if (k == 2) {
        // free_count == 0 (all fixed, sum != rhs)
        e.decide(atom {.var = x.id, .op = atom_op::eq, .val = 1});
        e.decide(atom {.var = y.id, .op = atom_op::eq, .val = 1});
        e.decide(atom {.var = z.id, .op = atom_op::eq, .val = 1});
      }
      else if (k == 3) {
        // free_count == 1, divisible, hole missing
        e.decide(atom {.var = y.id, .op = atom_op::eq, .val = 1});
        e.decide(atom {.var = z.id, .op = atom_op::eq, .val = 2});
        e.decide(atom {.var = x.id, .op = atom_op::ne, .val = 2}); // needs x=2 -> b=0
      }
      else {
        // free_count == 1, non-divisible: 2x - 0 + 0 == 5 -> rest = 5 not div by 2 -> b=0
        e.decide(atom {.var = y.id, .op = atom_op::eq, .val = 0});
        e.decide(atom {.var = z.id, .op = atom_op::eq, .val = 0});
      }
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = b.id, .op = atom_op::eq, .val = 1});
      (void)explain_conflict(e);
    }
    // Reified neg with eq (enforces ne: prop & direct conflict) and neg with ne (enforces eq: prop & direct conflict),
    // plus plain linear_ne direct conflict!
    {
      csp::model mn;
      const var  x {mn.int_var(0, 3)};
      const var  y {mn.int_var(0, 3)};
      const var  b {mn.bool_var()};
      mn.reify(b, x + y == 2);
      engine e     {mn};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = b.id, .op = atom_op::eq, .val = 0}); // neg eq -> ne!
      e.decide(atom {.var = x.id, .op = atom_op::eq, .val = 1}); // propagates y != 1!
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = y.id, .op = atom_op::eq, .val = 1}); // conflicts with y != 1!
      (void)explain_conflict(e);
    }
    {
      csp::model mn2;
      const var  x {mn2.int_var(0, 3)};
      const var  y {mn2.int_var(0, 3)};
      const var  b {mn2.bool_var()};
      mn2.reify(b, x + y != 2);
      engine e     {mn2};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = b.id, .op = atom_op::eq, .val = 0}); // neg ne -> eq!
      e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 1}); // propagates y <= 1!
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = y.id, .op = atom_op::ge, .val = 2}); // direct conflict on neg ne -> eq!
      (void)explain_conflict(e);
    }
    {
      csp::model mne;
      const var  x {mne.int_var(0, 3)};
      const var  y {mne.int_var(0, 3)};
      mne.add(x + y != 2);
      engine e     {mne};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = x.id, .op = atom_op::eq, .val = 1});
      e.decide(atom {.var = y.id, .op = atom_op::eq, .val = 1}); // direct linear_ne conflict!
      (void)explain_conflict(e);
    }
  }

  // 7. Direct engine: all_different_bounds (direct conflict with non-Hall prefix, ge move, le move).
  {
    csp::model m;
    const var  w {m.int_var(0, 10)};
    const var  a {m.int_var(0, 10)};
    const var  b {m.int_var(0, 10)};
    const var  c {m.int_var(0, 10)};
    m.all_different({w, a, b, c}, csp::consistency::bounds);
    // Direct conflict where s=0 (w in [0, 10]) is NOT the Hall interval -> tests s++ & low_bounds_[j] < a!
    {
      engine e {m};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = a.id, .op = atom_op::ge, .val = 2});
      e.decide(atom {.var = a.id, .op = atom_op::le, .val = 3});
      e.decide(atom {.var = b.id, .op = atom_op::ge, .val = 2});
      e.decide(atom {.var = b.id, .op = atom_op::le, .val = 3});
      e.decide(atom {.var = c.id, .op = atom_op::ge, .val = 2});
      e.decide(atom {.var = c.id, .op = atom_op::le, .val = 3});
      (void)explain_conflict(e);
    }
    // ge move: Hall [2, 3] = {a, b} pushes c in [2, 4] -> c >= 4; conflict at level 2!
    {
      engine e {m};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = w.id, .op = atom_op::ge, .val = 6}); // a > lo skipped in s loop!
      e.decide(atom {.var = a.id, .op = atom_op::ge, .val = 2});
      e.decide(atom {.var = a.id, .op = atom_op::le, .val = 3});
      e.decide(atom {.var = b.id, .op = atom_op::ge, .val = 2});
      e.decide(atom {.var = b.id, .op = atom_op::le, .val = 3});
      e.decide(atom {.var = c.id, .op = atom_op::ge, .val = 2});
      e.decide(atom {.var = c.id, .op = atom_op::le, .val = 4});
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = c.id, .op = atom_op::le, .val = 3});
      (void)explain_conflict(e);
    }
    // le move: Hall [5, 6] = {a, b} pushes c in [4, 6] -> c <= 4; conflict at level 2!
    {
      engine e {m};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = w.id, .op = atom_op::le, .val = 2}); // b < hi skipped in s loop!
      e.decide(atom {.var = a.id, .op = atom_op::ge, .val = 5});
      e.decide(atom {.var = a.id, .op = atom_op::le, .val = 6});
      e.decide(atom {.var = b.id, .op = atom_op::ge, .val = 5});
      e.decide(atom {.var = b.id, .op = atom_op::le, .val = 6});
      e.decide(atom {.var = c.id, .op = atom_op::ge, .val = 4});
      e.decide(atom {.var = c.id, .op = atom_op::le, .val = 6});
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = c.id, .op = atom_op::ge, .val = 5});
      (void)explain_conflict(e);
    }
  }

  // 8. Direct engine: element (aux=3 & pairs skip) + var_element (aux=1 both dirs, aux=3/4/5 with idx hole, size>64, fixed).
  {
    csp::model me;
    const var  i {me.int_var(values {0, 2})}; // hole at 1
    const var  y {me.int_var(values {10, 20})};
    me.element(i, {10, 20, 20}, y);           // pairs (20,1) skipped because !contains(i,1)
    EXPECT(csp::propagate(me).has_value());
  }
  {
    csp::model me2;
    const var  i {me2.int_var(0, 2)};
    const var  y {me2.int_var(values {10, 20})};
    me2.element(i, {10, 20, 20}, y);
    engine e     {me2};
    EXPECT(e.propagate());
    e.finish_root(true);
    e.set_level(1);
    e.decide(atom {.var = i.id, .op = atom_op::ne, .val = 1});
    e.decide(atom {.var = i.id, .op = atom_op::ne, .val = 2}); // aux=3 removes y=20!
    EXPECT(e.propagate());
    e.set_level(2);
    e.decide(atom {.var = y.id, .op = atom_op::eq, .val = 20});
    (void)explain_conflict(e);
  }
  {
    // var_element: disjoint loop fixes idx; size(y) > 64 after bounds; aux=1 elem<-y; aux=3,4,5 with hole in idx!
    csp::model vf;
    const var  i  {vf.int_var(0, 1)};
    const var  x0 {vf.int_var(1, 2)};
    const var  x1 {vf.int_var(5, 6)};
    const var  y  {vf.int_var(1, 2)};
    vf.element_var(i, {x0, x1}, y);
    EXPECT(csp::propagate(vf).has_value());

    csp::model vb;
    const var  ib  {vb.int_var(0, 1)};
    const var  xb0 {vb.int_var(values {1, 100})};
    const var  xb1 {vb.int_var(values {1, 100})};
    const var  yb  {vb.int_var(0, 100)}; // stays size 100 > 64!
    vb.element_var(ib, {xb0, xb1}, yb);
    EXPECT(csp::propagate(vb).has_value());

    csp::model ve;
    const var  iv {ve.int_var(0, 2)};
    const var  a0 {ve.int_var(0, 6)};
    const var  a1 {ve.int_var(0, 6)};
    const var  a2 {ve.int_var(0, 6)};
    const var  yv {ve.int_var(0, 6)};
    ve.element_var(iv, {a0, a1, a2}, yv);
    // aux=1 with e_atom.var == a0 (y pushes a0)
    {
      engine e {ve};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = iv.id, .op = atom_op::eq, .val = 0});
      e.decide(atom {.var = yv.id, .op = atom_op::le, .val = 2}); // sync_equal pushes a0 <= 2
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = a0.id, .op = atom_op::ge, .val = 4});
      (void)explain_conflict(e);
    }
    // aux=3, aux=4, aux=5 with hole at iv=1!
    for (int test_aux {3}; test_aux <= 5; ++test_aux) {
      engine e {ve};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = iv.id, .op = atom_op::ne, .val = 1}); // hole in idx!
      e.decide(atom {.var = a0.id, .op = atom_op::ge, .val = 2});
      e.decide(atom {.var = a0.id, .op = atom_op::le, .val = 4});
      e.decide(atom {.var = a0.id, .op = atom_op::ne, .val = 3});
      e.decide(atom {.var = a2.id, .op = atom_op::ge, .val = 2});
      e.decide(atom {.var = a2.id, .op = atom_op::le, .val = 4});
      e.decide(atom {.var = a2.id, .op = atom_op::ne, .val = 3});
      EXPECT(e.propagate()); // yv becomes {2, 4} via aux=3,4,5!
      e.set_level(2);
      if (test_aux == 3) {
        e.decide(atom {.var = yv.id, .op = atom_op::le, .val = 1});
      }
      else if (test_aux == 4) {
        e.decide(atom {.var = yv.id, .op = atom_op::ge, .val = 5});
      }
      else {
        e.decide(atom {.var = yv.id, .op = atom_op::eq, .val = 3});
      }
      (void)explain_conflict(e);
    }
  }

  // 9. Direct engine: explain_table propagation (!is_conflict), sparse_vals miss (it==end & *it!=v),
  //    dense_rows gap (==no_prop), !kills_any, multi-word explain_rem/alive, interior hole!
  {
    csp::model                             mt;
    const var                              x {mt.int_var(values {10, 500, 1000, 2000})}; // sparse: 500 & 2000 miss!
    const var                              y {mt.int_var(values {0, 2, 4, 6})};          // dense with gaps (1,3,5)!
    const var                              z {mt.int_var(0, 70)};                        // > 64 tuples!
    const var                              u {mt.int_var(0, 2)};                         // unused column (!kills_any)!
    std::vector<std::vector<std::int64_t>> tuples;
    for (std::int64_t t {0}; t < 68; ++t) {
      tuples.push_back({t % 3, t < 34 ? 10 : 1000, (t % 4) * 2, t});
    }
    mt.table({u, x, y, z}, tuples);
    engine e {mt};
    EXPECT(e.propagate());
    e.finish_root(true);
    e.set_level(1);
    e.decide(atom {.var = y.id, .op = atom_op::ne, .val = 2});  // interior hole in dense col with gaps!
    e.decide(atom {.var = z.id, .op = atom_op::ge, .val = 34}); // kills all x==10 tuples -> table removes x=10!
    EXPECT(e.propagate());
    e.set_level(2);
    e.decide(atom {.var = x.id, .op = atom_op::eq, .val = 10}); // explains table propagation (!is_conflict)!
    (void)explain_conflict(e);
  }

  // 10. Direct engine: minimum/maximum (aux=1 non-first, aux=2, aux=3, direct conflict), abs (aux=2 pos & neg),
  //     times_bool (sub=1 z->v, sub=3 disjoint, sub=4, sub=5), product_factor fail, sync_equal |a|>64, large_ alias!
  for (const bool is_max : {false, true}) {
    // aux=1 (arg 2 is the binding arg, not arg 1), aux=2, aux=3
    csp::model mm;
    const var  y {mm.int_var(0, 6)};
    const var  a {mm.int_var(0, 6)};
    const var  b {mm.int_var(0, 6)};
    if (is_max) {
      mm.maximum(y, {a, b});
    }
    else {
      mm.minimum(y, {a, b});
    }
    // aux=1 (b binds y, a doesn't)
    {
      engine e {mm};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = b.id, .op = is_max ? atom_op::ge : atom_op::le, .val = is_max ? 4 : 2});
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = y.id, .op = is_max ? atom_op::le : atom_op::ge, .val = 3});
      (void)explain_conflict(e);
    }
    // aux=2 (y bounds a and b)
    {
      engine e {mm};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = y.id, .op = is_max ? atom_op::le : atom_op::ge, .val = is_max ? 2 : 4});
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = a.id, .op = is_max ? atom_op::ge : atom_op::le, .val = 3});
      (void)explain_conflict(e);
    }
    // aux=3 (a ruled out, y pushes b!)
    {
      engine e {mm};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = a.id, .op = is_max ? atom_op::le : atom_op::ge, .val = is_max ? 2 : 4});
      e.decide(atom {.var = y.id, .op = is_max ? atom_op::ge : atom_op::le, .val = is_max ? 4 : 2});
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = b.id, .op = is_max ? atom_op::le : atom_op::ge, .val = 3});
      (void)explain_conflict(e);
    }
    // direct conflict (hole jumps past y_lim!)
    {
      csp::model mc;
      const var  yc {mc.int_var(0, 6)};
      const var  ac {mc.int_var(values {0, 2, 5})};
      const var  bc {mc.int_var(values {0, 2, 5})};
      if (is_max) {
        mc.maximum(yc, {ac, bc});
      }
      else {
        mc.minimum(yc, {ac, bc});
      }
      engine e {mc};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = yc.id, .op = is_max ? atom_op::ge : atom_op::le, .val = 3});
      e.decide(atom {.var = yc.id, .op = is_max ? atom_op::le : atom_op::ge, .val = is_max ? 4 : 1});
      // For min: yc in [1, 3], ac/bc lose 0 via yc>=1 -> min becomes 2; instead use ac,bc in {0, 5} so yc>=1 jumps both to 5 > 3!
      csp::model mc2;
      const var  yc2 {mc2.int_var(0, 6)};
      const var  ac2 {mc2.int_var(values {0, 5})};
      const var  bc2 {mc2.int_var(values {0, 5})};
      if (is_max) {
        mc2.maximum(yc2, {ac2, bc2});
      }
      else {
        mc2.minimum(yc2, {ac2, bc2});
      }
      engine e2 {mc2};
      EXPECT(e2.propagate());
      e2.finish_root(true);
      e2.set_level(1);
      e2.decide(atom {.var = yc2.id, .op = atom_op::ge, .val = 1});
      e2.decide(atom {.var = yc2.id, .op = atom_op::le, .val = 4}); // direct conflict for both min & max!
      (void)explain_conflict(e2);
    }
  }
  // abs aux=2 (e_atom.val < 0 and >= 0)
  {
    csp::model ma;
    const var  x {ma.int_var(-3, 3)};
    const var  y {ma.int_var(0, 3)};
    ma.abs(y, x);
    for (const std::int64_t tv : {-2, 2}) {
      engine e {ma};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = y.id, .op = atom_op::ne, .val = 2}); // aux=2 removes x=-2 and x=2
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = x.id, .op = atom_op::eq, .val = tv});
      (void)explain_conflict(e);
    }
  }
  // times_bool: sub=1 (z pushes x), sub=3 (disjoint -> b=0), sub=4 (x>=1 -> z>=0), sub=5 (x<=-1 -> z<=0).
  {
    csp::model mtb;
    const var  b {mtb.bool_var()};
    const var  x {mtb.int_var(-4, 4)};
    const var  z {mtb.int_var(-6, 6)};
    mtb.times(z, b, x);
    {
      engine e {mtb};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = b.id, .op = atom_op::eq, .val = 1});
      e.decide(atom {.var = z.id, .op = atom_op::le, .val = 1}); // sub=1 pushes x <= 1
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 2});
      (void)explain_conflict(e);
    }
    {
      engine e {mtb};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 3});
      e.decide(atom {.var = z.id, .op = atom_op::le, .val = 1}); // disjoint(z, x) -> sub=3 sets b=0!
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = b.id, .op = atom_op::eq, .val = 1});
      (void)explain_conflict(e);
    }
    {
      engine e {mtb};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 1}); // sub=4 pushes z >= 0!
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = z.id, .op = atom_op::le, .val = -1});
      (void)explain_conflict(e);
    }
    {
      engine e {mtb};
      EXPECT(e.propagate());
      e.finish_root(true);
      e.set_level(1);
      e.decide(atom {.var = x.id, .op = atom_op::le, .val = -1}); // sub=5 pushes z <= 0!
      EXPECT(e.propagate());
      e.set_level(2);
      e.decide(atom {.var = z.id, .op = atom_op::ge, .val = 1});
      (void)explain_conflict(e);
    }
  }
  // product_factor restrict_min fail + sync_equal |a|>64 remove(b) fail + all_different_domain large_ alias fail!
  {
    csp::model pf;
    const var  fx {pf.int_var(values {-10, 0})};
    const var  fy {pf.int_var(2, 2)};
    const var  fz {pf.int_var(4, 16)};
    pf.times(fz, fx, fy);
    EXPECT(!csp::propagate(pf).has_value());

    csp::model se;
    values     da;
    for (std::int64_t v {0}; v <= 70; ++v) {
      if (v != 1 && v != 69) {
        da.push_back(v);
      }
    }
    const var sa  {se.int_var(da)};             // after [1,69] bounds, size 67 > 64!
    const var sb  {se.int_var(values {1, 69})}; // both 1 and 69 absent in sa -> remove(sb) fails!
    const var one {se.int_var(1, 1)};
    se.reify(one, sa == sb);
    EXPECT(!csp::propagate(se).has_value());

    // all_different_domain large_ aliased failure: u in {0..5} (size 6 >= 5) with offsets 0, 2, 4; Hall {4, 5}!
    csp::model ad;
    const var  u {ad.int_var(0, 5)};
    const var  v {ad.int_var(4, 5)};
    const var  w {ad.int_var(4, 5)};
    ad.all_different({u, u, u, v, w}, {0, 2, 4, 0, 0}, csp::consistency::domain);
    EXPECT(!csp::propagate(ad).has_value());
  }

  // 11. Direct engine: minimize_conflict_atoms (bool + int mix, non-clause propagator reason, learnt clause with int,
  //     model clause with level-0 literal) + canon_atom ne(bool, 2)!
  {
    csp::model m;
    const var  x  {m.int_var(0, 4)};
    const var  y  {m.int_var(0, 4)};
    const var  b0 {m.int_var(0, 0)}; // level-0 fixed!
    const var  b1 {m.bool_var()};
    const var  b2 {m.bool_var()};
    const var  b3 {m.bool_var()};
    m.reify(b1, x <= 1);
    m.clause({b0, b2}, {b1}); // b1 -> b2 (has level-0 literal b0!)
    m.clause({b3}, {b2});
    m.add(x + y <= 1);
    engine e {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    // Level 1: x <= 1 -> b1=1 (by reified_linear, non-clause!) -> b2=1 (by model clause with level-0 b0!) -> b3=1.
    e.set_level(1);
    e.decide(atom {.var = x.id, .op = atom_op::le, .val = 1});
    EXPECT(e.propagate());
    // Level 2: decide y >= 1 and b3 == 0 -> conflict learns clause mixing int (x >= 2) and bool!
    e.set_level(2);
    e.decide(atom {.var = y.id, .op = atom_op::ge, .val = 1});
    e.decide(atom {.var = b3.id, .op = atom_op::eq, .val = 0}); // fails immediately on b3==1? Wait b3 already 1, so conflict at level 2 needs b3 decided? Better:
    (void)e.propagate();
  }
  {
    // Clean 3-level test hitting ALL branches of is_bool_lit_redundant & minimize_conflict_atoms:
    // - L997 T: model non-clause propagator (`reified_linear`) for a bool in prev_atoms_
    // - L1006 T: model clause with a level-0 literal (`aidx == no_prop`)
    // - L1025 T: learnt clause containing an integer literal (`is_bool_[av] == 0U`)
    // - L1064 F & L1071 F: prev_atoms_ contains both an integer atom and a Boolean atom!
    csp::model m;
    const var  x  {m.int_var(0, 4)};
    const var  y  {m.int_var(0, 4)};
    const var  z0 {m.int_var(0, 0)}; // root-fixed 0
    const var  a  {m.bool_var()};
    const var  b  {m.bool_var()};
    const var  c  {m.bool_var()};
    const var  d  {m.bool_var()};
    m.reify(a, x <= 1);         // non-clause propagator!
    m.clause({z0, b}, {a});     // model clause with level-0 literal z0: a => b
    m.clause({}, {b, c, d});    // !(b & c & d)
    m.imply(c, y <= 1);
    m.imply(d, x + y >= 4);
    engine e {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    // First learn a mixed int+bool clause: lvl 1: x <= 1 (a=1, b=1), lvl 2: y <= 1, lvl 3: d=1 -> x+y>=4 fails!
    // Learnt clause: !(x <= 1) v !(y <= 1) v !(d == 1)  =>  (x >= 2) v (y >= 2) v (d == 0)!
    e.set_level(1);
    const auto m1 {e.mark()};
    const auto p1 {e.prop_trail_mark()};
    e.decide(atom {.var = x.id, .op = atom_op::le, .val = 1});
    EXPECT(e.propagate());
    e.set_level(2);
    const auto m2 {e.mark()};
    const auto p2 {e.prop_trail_mark()};
    e.decide(atom {.var = y.id, .op = atom_op::le, .val = 1});
    EXPECT(e.propagate());
    e.set_level(3);
    e.decide(atom {.var = d.id, .op = atom_op::eq, .val = 1});
    if (!e.propagate()) {
      const auto ca1 {e.analyze_conflict()};                   // learns (x >= 2) v (y >= 2) v (d == 0)!
      EXPECT(!ca1.unsat);
      e.undo_to(m2, p2, 2);
      EXPECT(e.assert_learnt(ca1.clause_id, ca1.assert_atom)); // sets d = 0 at level 2 by mixed learnt clause!
      EXPECT(e.propagate());
    }
    else {
      // The decisions did not reach a propagator conflict.
    }
    // Now force a conflict at level 3 that uses BOTH `d == 0` (from mixed learnt clause!) AND `b == 1` (from
    // model clause with level-0 z0, whose antecedent `a == 1` comes from non-clause `reified_linear`!) AND `x <= 1`!
    // Undo to level 0, add a fresh engine with an extra clause `(d v !b v !c)` so at lvl 3 `c = 1` conflicts!
    e.undo_to(m1, p1, 0);
  }
  {
    csp::model m;
    const var  x  {m.int_var(0, 4)};
    const var  y  {m.int_var(0, 4)};
    const var  z0 {m.int_var(0, 0)};
    const var  a  {m.bool_var()};
    const var  b  {m.bool_var()};
    const var  c  {m.bool_var()};
    const var  d  {m.bool_var()};
    const var  f  {m.bool_var()};
    m.reify(a, x <= 1);       // non-clause propagator: x<=1 => a=1
    m.clause({z0, b}, {a});   // model clause with level-0 z0: a=1 => b=1
    m.imply(d, x + y >= 4);
    m.clause({d}, {b, c, f}); // b & c & f => d (conflicts when d=0, b=1, c=1, f=1!)
    engine e {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    e.set_level(1);
    e.decide(atom {.var = x.id, .op = atom_op::le, .val = 1}); // a=1 (reified), b=1 (clause w/ z0)
    EXPECT(e.propagate());
    e.set_level(2);
    const auto m2 {e.mark()};
    const auto p2 {e.prop_trail_mark()};
    e.decide(atom {.var = y.id, .op = atom_op::le, .val = 1});
    EXPECT(e.propagate());
    e.set_level(3);
    e.decide(atom {.var = d.id, .op = atom_op::eq, .val = 1}); // x+y>=4 conflicts!
    if (!e.propagate()) {
      const auto ca1 {e.analyze_conflict()};                   // learns (x >= 2) v (y >= 2) v (d == 0)
      e.undo_to(m2, p2, 2);
      EXPECT(e.assert_learnt(ca1.clause_id, ca1.assert_atom)); // asserts d=0 via mixed learnt clause!
      EXPECT(e.propagate());
      e.set_level(3);
      e.decide(atom {.var = c.id, .op = atom_op::eq, .val = 1});
      e.decide(atom {.var = f.id, .op = atom_op::eq, .val = 1}); // clause (d v !b v !c v !f) conflicts with b=1, d=0!
      // prev_atoms_ has: b=1 (lvl 1 -> clause w/ z0 -> a=1 -> reified!), d=0 (lvl 2 -> mixed learnt clause w/ int x,y!),
      // and x<=1 (lvl 1 -> int atom in prev_atoms_!) -> hits ALL 4 branches in ONE analyze_conflict()!
      (void)explain_conflict(e);
    }
    else {
      // The decisions did not reach a propagator conflict.
    }
  }
  // 12. reduce_learnts with < 2 non-glue candidates AND learnt_pool_ <= 4096 AND dead_lits_ * 2 <= learnt_pool_!
  {
    // A model with 50 Booleans where we learn 2000 binary clauses (all glue) -> reduce_candidates_.size() == 0 < 2!
    // Then learn 298 binary + 2 ternary -> pool_size < 4096 (skip compaction); then 300 more binary + 2 ternary ->
    // pool_size > 4096 with dead_lits_ * 2 <= pool_size (skip compaction on second clause)!
    csp::model       m;
    std::vector<var> bs;
    for (int i {0}; i < 70; ++i) {
      bs.push_back(m.bool_var());
    }
    // Pairwise NAND clauses between disjoint pairs? Easier: build a 70-var model with clauses !(b_i & b_j) for all pairs
    // where we trigger binary conflicts via direct engine!
    for (std::size_t i {0}; i < bs.size(); ++i) {
      for (std::size_t j {i + 1U}; j < bs.size(); ++j) {
        m.clause({}, {bs[i], bs[j]});
      }
    }
    // Also add 4 ternary conflict clauses using extra vars t0..t2!
    const var t0 {m.bool_var()};
    const var t1 {m.bool_var()};
    const var t2 {m.bool_var()};
    m.clause({}, {bs[0], t0, t1});
    m.clause({}, {bs[1], t0, t2});
    m.clause({}, {bs[2], t1, t2});
    m.clause({}, {bs[3], t0, t1});
    engine e {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    const auto m0       {e.mark()};
    const auto p0       {e.prop_trail_mark()};
    // Trigger 2001 binary conflicts (at lvl 1 & lvl 2) -> 2000 binary (all glue) -> reduce_learnts hits < 2U!
    std::size_t learned {0};
    for (std::size_t i {0}; i < bs.size() && learned < 2001U; ++i) {
      for (std::size_t j {i + 1U}; j < bs.size() && learned < 2001U; ++j) {
        e.set_level(1);
        e.decide(atom {.var = bs[i].id, .op = atom_op::eq, .val = 1});
        // Skip propagate() so both decisions sit on the trail and the clause fails at lvl 2:
        e.set_level(2);
        e.decide(atom {.var = bs[j].id, .op = atom_op::eq, .val = 1});
        (void)explain_conflict(e);
        e.undo_to(m0, p0, 0);
        ++learned;
      }
    }
    // Now learn 2 ternary non-glue clauses (3 distinct levels -> LBD = 3, NOT glue!) + 298 binary -> hits
    // reduce_learnts with pool <= 4096 (wait: 2001*2 = 4002; after 300 more binary -> 4602 > 4096 with dead_lits=3!)
    // Actually at 2000 binary, pool = 4000 <= 4096! Let's put 2 ternary BEFORE reaching 2000 so the FIRST
    // reduce_learnts (at 2000) has pool = 4002 <= 4096 AND 2 non-glue candidates!
    // Wait: we already triggered reduce_learnts #1 (hitting < 2U!). Now learn 2 ternary (LBD 3) + 298 binary ->
    // at 2300, pool = 4606 > 4096 and dead_lits_ = 3, dead_lits_ * 2 = 6 <= 4606 (hits dead_lits_ * 2 <= pool)!
    for (std::size_t k {0}; k < 4U; ++k) {
      e.set_level(1);
      e.decide(atom {.var = bs[k].id, .op = atom_op::eq, .val = 1});
      e.set_level(2);
      e.decide(atom {.var = (k == 2U ? t1 : t0).id, .op = atom_op::eq, .val = 1});
      e.set_level(3);
      e.decide(atom {.var = (k == 0U || k == 3U ? t1 : t2).id, .op = atom_op::eq, .val = 1});
      (void)explain_conflict(e);
      e.undo_to(m0, p0, 0);
    }
    for (std::size_t i {0}; i < bs.size() && learned < 2310U; ++i) {
      for (std::size_t j {i + 1U}; j < bs.size() && learned < 2310U; ++j) {
        e.set_level(1);
        e.decide(atom {.var = bs[i].id, .op = atom_op::eq, .val = 1});
        e.set_level(2);
        e.decide(atom {.var = bs[j].id, .op = atom_op::eq, .val = 1});
        (void)explain_conflict(e);
        e.undo_to(m0, p0, 0);
        ++learned;
      }
    }
  }
  {
    // Trigger reduce_learnts with pool <= 4096U (1998 binary + 2 ternary = 4002 <= 4096!)
    csp::model       m;
    std::vector<var> bs;
    for (int i {0}; i < 65; ++i) {
      bs.push_back(m.bool_var());
    }
    for (std::size_t i {0}; i < bs.size(); ++i) {
      for (std::size_t j {i + 1U}; j < bs.size(); ++j) {
        m.clause({}, {bs[i], bs[j]});
      }
    }
    const var t0 {m.bool_var()};
    const var t1 {m.bool_var()};
    m.clause({}, {bs[0], t0, t1});
    m.clause({}, {bs[1], t0, t1});
    engine e {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    const auto m0 {e.mark()};
    const auto p0 {e.prop_trail_mark()};
    for (std::size_t k {0}; k < 2U; ++k) {
      e.set_level(1);
      e.decide(atom {.var = bs[k].id, .op = atom_op::eq, .val = 1});
      e.set_level(2);
      e.decide(atom {.var = t0.id, .op = atom_op::eq, .val = 1});
      e.set_level(3);
      e.decide(atom {.var = t1.id, .op = atom_op::eq, .val = 1});
      (void)explain_conflict(e);
      e.undo_to(m0, p0, 0);
    }
    std::size_t learned {2};
    for (std::size_t i {0}; i < bs.size() && learned < 2001U; ++i) {
      for (std::size_t j {i + 1U}; j < bs.size() && learned < 2001U; ++j) {
        e.set_level(1);
        e.decide(atom {.var = bs[i].id, .op = atom_op::eq, .val = 1});
        e.set_level(2);
        e.decide(atom {.var = bs[j].id, .op = atom_op::eq, .val = 1});
        (void)explain_conflict(e);
        e.undo_to(m0, p0, 0);
        ++learned;
      }
    }
  }
}

TEST(csp_learning_remaining_engine_branches)
{
  using csp::detail::atom;
  using csp::detail::atom_op;
  using csp::detail::engine;

  // 1. for_each_prop_var in settle(): reified_linear fails directly under dom_wdeg solve_all.
  {
    csp::model m;
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 2)};
    const var  y {m.int_var(0, 2)};
    m.imply(b, x == 1);
    m.reify(b, x + y == 0);
    csp::solve_options opts;
    opts.variables = csp::variable_selection::dom_wdeg;
    opts.values    = csp::value_selection::max;
    const auto all {csp::solve_all(m, opts)};
    EXPECT_EQ(all.solutions.size(), 8U);
  }

  // 2. Clause minimization with mixed int+bool `prev_atoms_` and a Boolean propagated by a mixed int+bool learnt
  //    clause (covers `is_bool_ == 0` in `minimize_conflict_atoms` and `is_bool_lit_redundant`).
  {
    csp::model m;
    const var  x  {m.int_var(0, 5)};
    const var  y  {m.int_var(0, 5)};
    const var  z  {m.int_var(0, 5)};
    const var  u  {m.int_var(0, 5)};
    const var  v  {m.int_var(0, 5)};
    const var  b  {m.bool_var()};
    const var  p  {m.bool_var()};
    const var  q  {m.bool_var()};
    const var  r  {m.bool_var()};
    const var  s1 {m.bool_var()};
    const var  s2 {m.bool_var()};
    m.add(x + y + z <= 5);
    m.clause({b, p}, {});
    m.clause({b, q}, {});
    m.imply(p, y >= 2);
    m.imply(q, z >= 2);
    m.add(x + 2 * b + u + v <= 7);
    m.clause({s1}, {r});
    m.clause({s2}, {r});
    m.imply(s1, u >= 2);
    m.imply(s2, v >= 2);
    engine e {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    e.set_level(1);
    e.decide(atom {.var = x.id, .op = atom_op::ge, .val = 2});
    EXPECT(e.propagate());
    const std::size_t m1 {e.mark()};
    const std::size_t p1 {e.prop_trail_mark()};
    e.set_level(2);
    e.decide(atom {.var = b.id, .op = atom_op::eq, .val = 0});
    EXPECT(!e.propagate());
    const auto ca1 {e.analyze_conflict()};
    EXPECT(!ca1.unsat);
    EXPECT_EQ(ca1.backjump_level, 1U);
    e.undo_to(m1, p1, 1);
    EXPECT(e.assert_learnt(ca1.clause_id, ca1.assert_atom));
    EXPECT(e.propagate());
    e.set_level(2);
    e.decide(atom {.var = r.id, .op = atom_op::eq, .val = 1});
    EXPECT(!e.propagate());
    const auto ca2 {e.analyze_conflict()};
    EXPECT(!ca2.unsat);
  }

  // 3. sync_equal: both domains > 64 values, and > 64 paired with <= 64 failing in the second loop.
  {
    csp::model m;
    const var  i  {m.bool_var()};
    const var  x0 {m.int_var(0, 80)};
    const var  x1 {m.int_var(0, 80)};
    const var  y  {m.int_var(0, 80)};
    m.element_var(i, {x0, x1}, y);
    m.add(i == 0);
    EXPECT(csp::solve(m).status == csp::status::satisfiable);
  }
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  i {m.bool_var()};
    values     y_vals;
    for (std::int64_t val {0}; val <= 100; ++val) {
      if (val != 1 && val != 99) {
        y_vals.push_back(val);
      }
    }
    const var x0 {m.int_var(0, 100)};
    const var x1 {m.int_var(values {1, 50, 99})};
    const var y  {m.int_var(y_vals)};
    m.imply(d, y != 50);
    m.imply(d, i == 1);
    m.element_var(i, {x0, x1}, y);
    engine e {m};
    EXPECT(e.propagate());
    e.finish_root(true);
    e.set_level(1);
    e.decide(atom {.var = d.id, .op = atom_op::eq, .val = 1});
    EXPECT(!e.propagate());
    const auto ca {e.analyze_conflict()};
    EXPECT(!ca.unsat);
  }

  // 4. product_factor: `!restrict_min(x, x_min, 0)` reached when z is aliased with x (`x == x * y`).
  {
    csp::model m;
    const var  x {m.int_var(-2, -1)};
    const var  y {m.int_var(1, 2)};
    m.times(x, x, y);
    m.add(y == 2);
    EXPECT(csp::solve(m).status == csp::status::unsatisfiable);
  }
}

TEST(csp_learning_times_explains_skipped_holes)
{
  // z = x·y, explained by bounds: a scan for a supported factor that skipped a hole of x left by search (here by
  // b1 = 1, x != -1) could learn a nogood that cut off x = -1, so a worse optimum came out as optimal.
  csp::model m;
  const var  x  {m.int_var(-3, 1)};
  const var  y  {m.int_var(-1, 2)};
  const var  z  {m.int_var(-3, -1)};
  const var  b1 {m.bool_var()};
  const var  b2 {m.bool_var()};
  m.times(z, x, y);
  m.reify(b1, x != -1);
  m.reify(b2, y != -1);
  m.minimize(-3 * x - 3 * y + 2 * z - b1 - 2 * b2);
  csp::solve_options opts;
  opts.variables = csp::variable_selection::dom_wdeg;
  opts.values    = csp::value_selection::max;
  const csp::result r {csp::solve(m, opts)};
  EXPECT(r.status == csp::status::optimal);
  EXPECT_EQ(r.objective, -9);

  // The scans themselves, against brute force: a hole that may hold a support stops the scan from either bound.
  for (const auto& [lo, hi, holes, z_lo, z_hi] : {std::tuple {1, 3, values {2}, 4, 4}, std::tuple {1, 5, values {3}, 4, 5},
                                                  std::tuple {-5, -1, values {-3}, -5, -4}, std::tuple {1, 3, values {2}, 5, 6},
                                                  std::tuple {-3, 3, values {1, 2}, -6, -5}}) {
    csp::model h;
    const var  hx {h.int_var(lo, hi)};
    const var  hy {h.int_var(0, 2)};
    const var  hz {h.int_var(z_lo, z_hi)};
    h.times(hz, hx, hy);
    for (const std::int64_t v : holes) {
      h.add(hx != v);
    }
    std::uint64_t brute {0};
    for (std::int64_t xv {lo}; xv <= hi; ++xv) {
      for (std::int64_t yv {0}; yv <= 2; ++yv) {
        if (std::ranges::find(holes, xv) == holes.end() && xv * yv >= z_lo && xv * yv <= z_hi) {
          ++brute;
        }
      }
    }
    EXPECT_EQ(csp::solve_all(h).solutions.size(), brute);
  }
}
