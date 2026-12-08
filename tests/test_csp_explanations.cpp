// Lazy explanations: each propagator kind records a reason at a positive decision level, then a later Boolean
// decision (still inside its domain) contradicts that reason, so 1-UIP analysis explains it.
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <utility>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/csp/csp.hpp>

namespace {

  namespace csp = logical::csp;
  using csp::var;
  using csp::detail::atom;
  using csp::detail::atom_op;
  using csp::detail::engine;
  using values = std::vector<std::int64_t>;

  atom at(var          v,
          atom_op      op,
          std::int64_t val)
  {
    return atom {.var = v.id, .op = op, .val = val};
  }

  // Propagation must succeed. A decision outside the current domain fails inside `decide` and is not a propagator
  // conflict.
  void must_propagate(engine& e)
  {
    EXPECT(e.propagate());
  }

  // Every decision is applied before propagation, so each is still inside its domain. The queued propagators then
  // fail and analysis learns a non-root nogood.
  void must_explain(engine&                     e,
                    std::initializer_list<atom> decisions,
                    int                         line)
  {
    e.set_level(1);
    for (const atom a : decisions) {
      e.decide(a);
    }
    if (e.propagate()) {
      (void)std::fprintf(stderr, "no conflict at line %d\n", line);
      EXPECT(false);
      return;
    }
    const auto ca {e.analyze_conflict()};
    EXPECT(!ca.unsat);
  }

  engine rooted(const csp::model& m)
  {
    engine e {m};
    must_propagate(e);
    e.finish_root(true);
    return e;
  }

  // Band-3 table that accepts every value in `all_vals` when `d == 0`, and only `when_d1` when `d == 1`. Because
  // tables sit in the last propagation band (and preserve insertion order within band 3), an earlier propagator runs
  // and records its trail event before this table fails, so 1-UIP conflict analysis must explain that event.
  void require_when_d1(csp::model&   m,
                       var           d,
                       var           v,
                       const values& all_vals,
                       const values& when_d1)
  {
    std::vector<values> tuples;
    tuples.reserve(all_vals.size() + when_d1.size());
    for (const std::int64_t x : all_vals) {
      tuples.push_back({0, x});
    }
    for (const std::int64_t x : when_d1) {
      tuples.push_back({1, x});
    }
    m.table({d, v}, tuples);
  }

  void must_explain_single(const csp::model& m,
                           var               d,
                           int               line)
  {
    engine e {rooted(m)};
    must_explain(e, {at(d, atom_op::eq, 1)}, line);
  }
} // namespace

TEST(csp_explanations_linear_domain)
{
  // Binary domain filter, divisible support lost at level 1 (explain_linear_eq_dom, n == 2, rem % aj == 0).
  {
    csp::model m;
    const var  x {m.int_var(0, 4)};
    const var  y {m.int_var(0, 8)};
    const var  b {m.bool_var()};
    m.add(2 * x - y == 0, csp::consistency::domain);
    m.imply(b, x == 3);
    EXPECT(csp::solve(m).status == csp::status::satisfiable);
    engine e {rooted(m)};
    must_explain(e, {at(y, atom_op::ne, 6), at(b, atom_op::eq, 1)}, __LINE__);
  }
  // The same removal on the other variable (aux 3).
  {
    csp::model m;
    const var  x {m.int_var(0, 4)};
    const var  y {m.int_var(0, 8)};
    const var  b {m.bool_var()};
    m.add(2 * x - y == 0, csp::consistency::domain);
    m.imply(b, y == 4);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::ne, 2), at(b, atom_op::eq, 1)}, __LINE__);
  }
  // Both domains stay above the 1024-value cap at the root, so odd values of y survive until a decision shrinks
  // them and the non-divisible branch of the explanation runs.
  {
    csp::model m;
    const var  x {m.int_var(0, 2000)};
    const var  y {m.int_var(0, 4000)};
    const var  b {m.bool_var()};
    m.add(2 * x - y == 0, csp::consistency::domain);
    m.imply(b, y == 1);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::le, 400), at(y, atom_op::le, 800), at(b, atom_op::eq, 1)}, __LINE__);
  }
  // Ternary filter: a narrowed third variable sends partners below its minimum and above its maximum.
  {
    csp::model m;
    const var  x {m.int_var(values {0, 1, 4})};
    const var  y {m.int_var(values {0, 1, 4})};
    const var  z {m.int_var(values {0, 2, 8})};
    m.add(x + y - z == 0, csp::consistency::domain);
    engine e     {rooted(m)};
    // Drop the only support of z = 2 (x = y = 1). The bound box still contains that support; the holes do not.
    must_explain(e, {at(x, atom_op::ne, 1), at(y, atom_op::ne, 1), at(z, atom_op::eq, 2)}, __LINE__);
  }
  // Bounds reasoning (aux < 2, both aux == 0 and aux == 1) on a domain-consistent equality, explained from conflicts.
  {
    csp::model m;
    const var  x {m.int_var(0, 6)};
    const var  y {m.int_var(0, 6)};
    const var  b {m.bool_var()};
    m.add(2 * x + y == 6, csp::consistency::domain);
    m.imply(b, y >= 5);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::ge, 2), at(b, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  x {m.int_var(0, 6)};
    const var  y {m.int_var(0, 6)};
    m.add(2 * x + y == 6, csp::consistency::domain);
    m.imply(d, x <= 1);
    require_when_d1(m, d, y, {0, 1, 2, 3, 4, 5, 6}, {0, 1, 2, 3});
    must_explain_single(m, d, __LINE__);
  }
  // Ternary domain filter: non-zero position (i == 1), smaller partner swapped to j, non-divisible remainder, interior
  // hole on xm, upper-bound miss (vm > him) with no lower-bound miss.
  {
    csp::model m;
    const var  d  {m.bool_var()};
    const var  x0 {m.int_var(values {1, 2, 3, 4, 5})};
    const var  x1 {m.int_var(values {0, 1, 2, 6})};
    const var  x2 {m.int_var(values {5, 8, 16})};
    m.add(2 * x0 + x1 - x2 == 0, csp::consistency::domain);
    m.imply(d, x0 != 3);
    require_when_d1(m, d, x1, {0, 1, 2, 6}, {2});
    must_explain_single(m, d, __LINE__);
  }
}

TEST(csp_explanations_reified)
{
  // The linear relation becomes false, so the Boolean is set by the reified propagator (aux 4) and later contradicted.
  {
    csp::model m;
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 5)};
    const var  y {m.int_var(0, 5)};
    const var  c {m.bool_var()};
    m.reify(b, x + y <= 2);
    m.imply(c, b == 1);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::ge, 2), at(y, atom_op::ge, 2), at(c, atom_op::eq, 1)}, __LINE__);
  }
  // The relation holds, so an equivalence Boolean is set to 1.
  {
    csp::model m;
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 3)};
    const var  c {m.bool_var()};
    m.reify(b, x == 0);
    m.imply(c, b == 0);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::eq, 0), at(c, atom_op::eq, 1)}, __LINE__);
  }
  // Negated equality (b = 0) prunes through not_equal, including a fixed partner and a one-variable inequality.
  {
    csp::model m;
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 4)};
    const var  y {m.int_var(0, 4)};
    const var  c {m.bool_var()};
    m.reify(b, x + y == 5);
    m.imply(c, y == 3);
    engine e {rooted(m)};
    must_explain(e, {at(b, atom_op::eq, 0), at(x, atom_op::eq, 2), at(c, atom_op::eq, 1)}, __LINE__);
  }
  // Unit difference that becomes disjoint, explained in both argument orders and through the overlapping-hole case.
  {
    csp::model m;
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 5)};
    const var  y {m.int_var(0, 5)};
    const var  c {m.bool_var()};
    m.reify(b, x == y);
    m.imply(c, b == 1);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::le, 1), at(y, atom_op::ge, 4), at(c, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  b {m.bool_var()};
    const var  x {m.int_var(values {0, 1, 2})};
    const var  y {m.int_var(values {0, 2, 3})};
    const var  c {m.bool_var()};
    m.reify(b, x == y);
    m.imply(c, b == 1);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::eq, 1), at(y, atom_op::eq, 3), at(c, atom_op::eq, 1)}, __LINE__);
  }
  // A Boolean derived by a reified propagator sits below the conflict level, so clause minimization rejects it.
  {
    csp::model m;
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 5)};
    const var  c {m.bool_var()};
    const var  d {m.bool_var()};
    m.reify(b, x <= 1);
    m.clause({c, d, b}, {});
    engine e {rooted(m)};
    e.set_level(1);
    e.decide(at(x, atom_op::ge, 3));
    must_propagate(e);
    e.set_level(2);
    e.decide(at(c, atom_op::eq, 0));
    e.decide(at(d, atom_op::eq, 0));
    if (!e.propagate()) {
      const auto ca {e.analyze_conflict()};
      EXPECT(!ca.unsat);
    }
    else {
      EXPECT(false);
    }
  }
  // dom/wdeg enumeration bumps the reified Boolean itself when that propagator fails.
  {
    csp::model m;
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 2)};
    m.reify(b, x <= 0);
    csp::solve_options opts;
    opts.variables = csp::variable_selection::dom_wdeg;
    const auto all {csp::solve_all(m, opts)};
    EXPECT_EQ(all.solutions.size(), 3U);
  }
  // explain_disjoint: overlapping ranges with holes on both x and y (`store_.contains(x, v)` both true and false).
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 3)};
    const var  y {m.int_var(0, 3)};
    m.imply(d, x != 1);
    m.imply(d, x != 3);
    m.imply(d, y != 0);
    m.imply(d, y != 2);
    m.reify(b, x == y);
    require_when_d1(m, d, b, {0, 1}, {1});
    must_explain_single(m, d, __LINE__);
  }
  // explain_reified_truth (`eq_holds == false`): arity 1, arity 2 with rhs != 0 (rhs < low and rhs > high), arity 2
  // with rhs == 0 and non-unit-diff (single unfixed variable, divisible and non-divisible), and arity 3.
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 3)};
    m.imply(d, x != 2);
    m.reify(b, x == 2);
    require_when_d1(m, d, b, {0, 1}, {1});
    must_explain_single(m, d, __LINE__);
  }
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 4)};
    const var  y {m.int_var(0, 4)};
    m.imply(d, x >= 3);
    m.imply(d, y <= 1);
    m.reify(b, x - y == 1);
    require_when_d1(m, d, b, {0, 1}, {1});
    must_explain_single(m, d, __LINE__);
  }
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 4)};
    const var  y {m.int_var(0, 4)};
    m.imply(d, x <= 1);
    m.imply(d, y >= 2);
    m.reify(b, x - y == 1);
    require_when_d1(m, d, b, {0, 1}, {1});
    must_explain_single(m, d, __LINE__);
  }
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 4)};
    const var  y {m.int_var(0, 2)};
    m.imply(d, x == 1);
    m.reify(b, x - 2 * y == 0);
    require_when_d1(m, d, b, {0, 1}, {1});
    must_explain_single(m, d, __LINE__);
  }
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 4)};
    const var  y {m.int_var(0, 2)};
    m.imply(d, x == 2);
    m.imply(d, y != 1);
    m.reify(b, x - 2 * y == 0);
    require_when_d1(m, d, b, {0, 1}, {1});
    must_explain_single(m, d, __LINE__);
  }
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 2)};
    const var  y {m.int_var(0, 2)};
    const var  z {m.int_var(0, 2)};
    m.imply(d, x == 0);
    m.imply(d, y == 0);
    m.reify(b, x + y - z == 3);
    require_when_d1(m, d, b, {0, 1}, {1});
    must_explain_single(m, d, __LINE__);
  }
  // Negated `not_equal` (b = 0 forces equality): both propagation explanation and direct conflict explanation.
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 5)};
    const var  y {m.int_var(0, 5)};
    m.imply(d, b == 0);
    m.imply(d, x >= 3);
    m.reify(b, x + y != 5);
    require_when_d1(m, d, y, {0, 1, 2, 3, 4, 5}, {3, 4, 5});
    must_explain_single(m, d, __LINE__);
  }
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 5)};
    const var  y {m.int_var(0, 5)};
    m.imply(d, b == 0);
    m.imply(d, x >= 4);
    m.imply(d, y >= 4);
    m.reify(b, x + y != 5);
    must_explain_single(m, d, __LINE__);
  }
  // Reified equality with arity 2, rhs == 0, and non-unit-diff coefficients (x + y == 0).
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  b {m.bool_var()};
    const var  x {m.int_var(-3, 3)};
    const var  y {m.int_var(-3, 3)};
    m.imply(d, b == 1);
    m.imply(d, x >= 2);
    m.reify(b, x + y == 0);
    require_when_d1(m, d, y, {-3, -2, -1, 0, 1, 2, 3}, {0, 1, 2, 3});
    must_explain_single(m, d, __LINE__);
  }
}

TEST(csp_explanations_all_different_bounds)
{
  // Hall interval raises a lower bound, then a Boolean asks for the lost value.
  {
    csp::model m;
    const var  x {m.int_var(0, 3)};
    const var  y {m.int_var(0, 3)};
    const var  z {m.int_var(0, 3)};
    const var  b {m.bool_var()};
    m.all_different({x, y, z}, csp::consistency::bounds);
    m.imply(b, z == 0);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::le, 1), at(y, atom_op::le, 1), at(b, atom_op::eq, 1)}, __LINE__);
  }
  // Hall interval lowers an upper bound.
  {
    csp::model m;
    const var  x {m.int_var(0, 3)};
    const var  y {m.int_var(0, 3)};
    const var  z {m.int_var(0, 3)};
    const var  b {m.bool_var()};
    m.all_different({x, y, z}, csp::consistency::bounds);
    m.imply(b, z == 1);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::ge, 1), at(x, atom_op::le, 2), at(y, atom_op::ge, 1), at(y, atom_op::le, 2),
                     at(b, atom_op::eq, 1)}, __LINE__);
  }
  // Direct Hall conflict with variables outside the Hall interval on both sides (`low_bounds_[j] < a` and
  // `high_bounds_[i] > b`).
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  w {m.int_var(0, 1)};
    const var  x {m.int_var(0, 3)};
    const var  y {m.int_var(0, 3)};
    const var  z {m.int_var(0, 3)};
    const var  u {m.int_var(2, 5)};
    m.imply(d, x >= 2);
    m.imply(d, y >= 2);
    m.imply(d, z >= 2);
    m.all_different({w, x, y, z, u}, csp::consistency::bounds);
    must_explain_single(m, d, __LINE__);
  }
  // Propagated lower-bound raise (`e_atom.op == ge`) explained lazily via a band-3 table conflict, with candidate
  // starts skipped (`a > lo`) and non-Hall intervals rejected (`inside < b - a + 1`) before the Hall interval [1, 2].
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  u {m.int_var(3, 5)};
    const var  v {m.int_var(0, 6)};
    const var  w {m.int_var(1, 6)};
    const var  x {m.int_var(1, 5)};
    const var  y {m.int_var(1, 5)};
    const var  z {m.int_var(1, 5)};
    m.imply(d, x <= 2);
    m.imply(d, y <= 2);
    m.all_different({u, v, w, x, y, z}, csp::consistency::bounds);
    require_when_d1(m, d, z, {1, 2, 3, 4, 5}, {1, 2});
    must_explain_single(m, d, __LINE__);
  }
  // Propagated upper-bound lower (`e_atom.op == le`) explained lazily via a band-3 table conflict, with candidate
  // ends skipped (`b < hi`) and non-Hall intervals rejected before the Hall interval [2, 3].
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  u {m.int_var(0, 1)};
    const var  v {m.int_var(0, 6)};
    const var  w {m.int_var(2, 6)};
    const var  x {m.int_var(0, 4)};
    const var  y {m.int_var(0, 4)};
    const var  z {m.int_var(0, 3)};
    m.imply(d, x >= 2);
    m.imply(d, x <= 3);
    m.imply(d, y >= 2);
    m.imply(d, y <= 3);
    m.all_different({u, v, w, x, y, z}, csp::consistency::bounds);
    require_when_d1(m, d, z, {0, 1, 2, 3}, {2, 3});
    must_explain_single(m, d, __LINE__);
  }
}

TEST(csp_explanations_element_table_extrema)
{
  // element: fixed index assigns the result; a lost array value removes an index; a lost index removes a result.
  {
    csp::model m;
    const var  i {m.int_var(0, 2)};
    const var  r {m.int_var(0, 9)};
    const var  b {m.bool_var()};
    m.element(i, values {5, 6, 7}, r);
    m.imply(b, r == 5);
    engine e {rooted(m)};
    must_explain(e, {at(i, atom_op::eq, 1), at(b, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  i {m.int_var(0, 2)};
    const var  r {m.int_var(0, 9)};
    const var  b {m.bool_var()};
    m.element(i, values {5, 6, 7}, r);
    m.imply(b, i == 0);
    engine e {rooted(m)};
    must_explain(e, {at(r, atom_op::ne, 5), at(b, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  i {m.int_var(0, 2)};
    const var  r {m.int_var(0, 9)};
    const var  b {m.bool_var()};
    m.element(i, values {5, 6, 7}, r);
    m.imply(b, r == 5);
    engine e {rooted(m)};
    must_explain(e, {at(i, atom_op::ne, 0), at(b, atom_op::eq, 1)}, __LINE__);
  }
  // var_element: index hole, result bounds, result hole, and both disjoint orders (one with an interior hole).
  {
    csp::model m;
    const var  i {m.int_var(0, 2)};
    const var  a {m.int_var(values {0, 2})};
    const var  c {m.int_var(values {0, 2})};
    const var  d {m.int_var(0, 2)};
    const var  y {m.int_var(0, 2)};
    const var  b {m.bool_var()};
    m.element_var(i, {a, c, d}, y);
    m.imply(b, y == 1);
    engine e {rooted(m)};
    must_explain(e, {at(i, atom_op::ne, 2), at(b, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  i {m.int_var(0, 1)};
    const var  a {m.int_var(0, 5)};
    const var  c {m.int_var(0, 5)};
    const var  y {m.int_var(0, 5)};
    const var  b {m.bool_var()};
    m.element_var(i, {a, c}, y);
    m.imply(b, y == 5);
    engine e {rooted(m)};
    must_explain(e, {at(a, atom_op::le, 2), at(c, atom_op::le, 2), at(b, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  i {m.int_var(0, 1)};
    const var  a {m.int_var(0, 5)};
    const var  c {m.int_var(0, 5)};
    const var  y {m.int_var(0, 5)};
    const var  b {m.bool_var()};
    m.element_var(i, {a, c}, y);
    m.imply(b, y == 0);
    engine e {rooted(m)};
    must_explain(e, {at(a, atom_op::ge, 3), at(c, atom_op::ge, 3), at(b, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  i {m.int_var(0, 1)};
    const var  a {m.int_var(0, 1)};
    const var  c {m.int_var(5, 7)};
    const var  y {m.int_var(0, 7)};
    const var  b {m.bool_var()};
    m.element_var(i, {a, c}, y);
    m.imply(b, i == 0);
    engine e {rooted(m)};
    must_explain(e, {at(y, atom_op::ge, 5), at(b, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  i {m.int_var(0, 1)};
    const var  a {m.int_var(0, 1)};
    const var  c {m.int_var(5, 7)};
    const var  y {m.int_var(0, 7)};
    const var  b {m.bool_var()};
    m.element_var(i, {a, c}, y);
    m.imply(b, i == 1);
    engine e {rooted(m)};
    must_explain(e, {at(y, atom_op::le, 1), at(b, atom_op::eq, 1)}, __LINE__);
  }
  // y has more than 64 values and the selected element is disjoint: sync_equal fails in its second sweep.
  {
    csp::model m;
    const var  i {m.int_var(0, 1)};
    const var  a {m.int_var(0, 80)};
    const var  c {m.int_var(100, 100)};
    const var  y {m.int_var(0, 100)};
    m.element_var(i, {a, c}, y);
    engine e     {rooted(m)};
    must_explain(e, {at(y, atom_op::le, 80), at(i, atom_op::eq, 1)}, __LINE__);
  }
  // Table: a decision kills every tuple of one value; the removal is explained (not a direct table failure).
  {
    csp::model                                   m;
    const var                                    x      {m.int_var(0, 2)};
    const var                                    y      {m.int_var(0, 2)};
    const var                                    u      {m.int_var(0, 1)};
    const var                                    b      {m.bool_var()};
    const std::vector<std::vector<std::int64_t>> tuples {{0, 0, 0}, {1, 1, 0}, {2, 0, 1}, {2, 1, 1}};
    m.table({x, y, u}, tuples);
    m.imply(b, x == 1);
    engine e {rooted(m)};
    must_explain(e, {at(y, atom_op::eq, 0), at(b, atom_op::eq, 1)}, __LINE__);
  }
  // minimum and maximum: the sole surviving argument is tightened, for both orientations.
  for (const bool is_max : {false, true}) {
    csp::model m;
    const var  y {m.int_var(0, 6)};
    const var  a {m.int_var(0, 6)};
    const var  c {m.int_var(0, 6)};
    const var  b {m.bool_var()};
    if (is_max) {
      m.maximum(y, {a, c});
      m.imply(b, a == 0);
    }
    else {
      m.minimum(y, {a, c});
      m.imply(b, a == 6);
    }
    engine e {rooted(m)};
    if (is_max) {
      must_explain(e, {at(c, atom_op::le, 1), at(y, atom_op::ge, 4), at(b, atom_op::eq, 1)}, __LINE__);
    }
    else {
      must_explain(e, {at(c, atom_op::ge, 4), at(y, atom_op::le, 2), at(b, atom_op::eq, 1)}, __LINE__);
    }
  }
  // abs: both signs of a value lost from the absolute value, plus a Boolean operand so `canon_atom` sees `ne(-1)`.
  {
    csp::model m;
    const var  x {m.int_var(-3, 3)};
    const var  y {m.int_var(0, 3)};
    const var  b {m.bool_var()};
    m.abs(y, x);
    m.imply(b, x == -2);
    engine e {rooted(m)};
    must_explain(e, {at(y, atom_op::ne, 2), at(b, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  x {m.int_var(-3, 3)};
    const var  y {m.int_var(0, 3)};
    const var  b {m.bool_var()};
    m.abs(y, x);
    m.imply(b, x == 2);
    engine e {rooted(m)};
    must_explain(e, {at(y, atom_op::ne, 2), at(b, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  b {m.bool_var()};
    const var  y {m.bool_var()};
    m.imply(d, b == 0);
    m.abs(y, b);
    require_when_d1(m, d, y, {0, 1}, {1});
    must_explain_single(m, d, __LINE__);
  }
  // abs on wide domains: each bounds rule (aux 3 to 9) records a reason that a Boolean then contradicts.
  {
    constexpr std::int64_t w {csp::max_domain_width * 2};
    struct abs_case
    {
      std::vector<std::pair<bool, atom_op>> on_x;   // decisions: (on x?, op) with the values below
      std::vector<std::int64_t>             vals;
      bool                                  then_x; // the Boolean's bound is on x (else on y)
      bool                                  ge;     // it is a lower bound (else an upper one)
      std::int64_t                          bound;
    };
    const std::vector<abs_case> cases {
      {{{true, atom_op::ge}, {true, atom_op::le}}, {-5, 5}, false, true, 6},  // aux 3: y <= 5
      {{{true, atom_op::ge}}, {7}, false, false, 6},                          // aux 4: y >= 7
      {{{true, atom_op::le}}, {-7}, false, false, 6},                         // aux 5: y >= 7
      {{{false, atom_op::le}}, {5}, true, true, 6},                           // aux 6: x <= 5
      {{{false, atom_op::le}}, {5}, true, false, -6},                         // aux 7: x >= -5
      {{{false, atom_op::ge}, {true, atom_op::ge}}, {5, -4}, true, false, 4}, // aux 8: x >= 5
      {{{false, atom_op::ge}, {true, atom_op::le}}, {5, 4}, true, true, -4},  // aux 9: x <= -5
    };
    for (const abs_case& c : cases) {
      csp::model m;
      const var  x     {m.int_var(-w, w)};
      const var  y     {m.int_var(0, w)};
      const var  b     {m.bool_var()};
      m.abs(y, x);
      const var target {c.then_x ? x : y};
      if (c.ge) {
        m.imply(b, target >= c.bound);
      }
      else {
        m.imply(b, target <= c.bound);
      }
      engine            e {rooted(m)};
      std::vector<atom> decisions;
      for (std::size_t k {0}; k < c.on_x.size(); ++k) {
        decisions.push_back(at(c.on_x[k].first ? x : y, c.on_x[k].second, c.vals[k]));
      }
      e.set_level(1);
      for (const atom a : decisions) {
        e.decide(a);
      }
      e.decide(at(b, atom_op::eq, 1));
      EXPECT(!e.propagate());
      EXPECT(!e.analyze_conflict().unsat);
    }
  }
  // element aux == 3 (unsupported value removed from result, explained lazily before band-3 conflict).
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  i {m.int_var(0, 2)};
    const var  r {m.int_var(5, 7)};
    m.imply(d, i != 0);
    m.element(i, values {5, 6, 7}, r);
    require_when_d1(m, d, r, {5, 6, 7}, {5});
    must_explain_single(m, d, __LINE__);
  }
  // var_element: aux == 1 propagating into the selected element (`e_atom.var != y`), and aux == 3/4/5 with an interior
  // hole on the index variable.
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  i {m.int_var(0, 1)};
    const var  a {m.int_var(0, 5)};
    const var  c {m.int_var(0, 5)};
    const var  y {m.int_var(0, 5)};
    m.imply(d, i == 0);
    m.imply(d, y <= 2);
    m.element_var(i, {a, c}, y);
    require_when_d1(m, d, a, {0, 1, 2, 3, 4, 5}, {5});
    must_explain_single(m, d, __LINE__);
  }
  {
    csp::model m;
    const var  d  {m.bool_var()};
    const var  i  {m.int_var(0, 2)};
    const var  a  {m.int_var(0, 5)};
    const var  c  {m.int_var(0, 5)};
    const var  e2 {m.int_var(0, 5)};
    const var  y  {m.int_var(0, 5)};
    m.imply(d, i != 1);
    m.imply(d, a >= 3);
    m.imply(d, e2 >= 3);
    m.element_var(i, {a, c, e2}, y);
    require_when_d1(m, d, y, {0, 1, 2, 3, 4, 5}, {0, 1});
    must_explain_single(m, d, __LINE__);
  }
  {
    csp::model m;
    const var  d  {m.bool_var()};
    const var  i  {m.int_var(0, 2)};
    const var  a  {m.int_var(0, 5)};
    const var  c  {m.int_var(0, 5)};
    const var  e2 {m.int_var(0, 5)};
    const var  y  {m.int_var(0, 5)};
    m.imply(d, i != 1);
    m.imply(d, a <= 2);
    m.imply(d, e2 <= 2);
    m.element_var(i, {a, c, e2}, y);
    require_when_d1(m, d, y, {0, 1, 2, 3, 4, 5}, {5});
    must_explain_single(m, d, __LINE__);
  }
  {
    csp::model m;
    const var  d  {m.bool_var()};
    const var  i  {m.int_var(0, 2)};
    const var  a  {m.int_var(values {0, 2})};
    const var  c  {m.int_var(values {0, 2})};
    const var  e2 {m.int_var(0, 2)};
    const var  y  {m.int_var(0, 2)};
    m.imply(d, i != 2);
    m.element_var(i, {a, c, e2}, y);
    require_when_d1(m, d, y, {0, 1, 2}, {1});
    must_explain_single(m, d, __LINE__);
  }
  // Table propagation explanation (`is_conflict == false`): column 0 kills nothing (`!kills_any`), column 1 is
  // `skip_col`, column 2 has a missing dense slot (`dense_rows[1] == no_prop`) and an interior hole (`v == 2`).
  {
    csp::model          m;
    const var           d      {m.bool_var()};
    const var           u      {m.int_var(0, 1)};
    const var           x      {m.int_var(0, 2)};
    const var           y      {m.int_var(values {0, 2, 3, 4})};
    std::vector<values> tuples {{0, 0, 0}, {1, 0, 0}, {0, 1, 2}, {1, 1, 2}, {0, 2, 3}, {1, 2, 3}, {0, 2, 4}, {1, 2, 4}};
    m.imply(d, y != 2);
    m.table({u, x, y}, tuples);
    require_when_d1(m, d, x, {0, 1, 2}, {1});
    must_explain_single(m, d, __LINE__);
  }
  // minimum aux == 1 witnessed by the second argument so the witness loop continues past i == 1.
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  y {m.int_var(0, 5)};
    const var  a {m.int_var(0, 5)};
    const var  c {m.int_var(0, 5)};
    m.imply(d, c <= 1);
    m.minimum(y, {a, c});
    require_when_d1(m, d, y, {0, 1, 2, 3, 4, 5}, {4, 5});
    must_explain_single(m, d, __LINE__);
  }
}

TEST(csp_explanations_times_and_split)
{
  // z = x * b. A positive x raises z's minimum; a negative x lowers z's maximum; disjoint domains fix b to 0.
  {
    csp::model m;
    const var  z {m.int_var(-10, 10)};
    const var  x {m.int_var(-10, 10)};
    const var  b {m.bool_var()};
    const var  c {m.bool_var()};
    m.times(z, x, b);
    m.imply(c, z == -1);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::ge, 3), at(c, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  z {m.int_var(-10, 10)};
    const var  x {m.int_var(-10, 10)};
    const var  b {m.bool_var()};
    const var  c {m.bool_var()};
    m.times(z, x, b);
    m.imply(c, z == 1);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::le, -3), at(c, atom_op::eq, 1)}, __LINE__);
  }
  {
    csp::model m;
    const var  z {m.int_var(-10, 10)};
    const var  x {m.int_var(-10, 10)};
    const var  b {m.bool_var()};
    const var  c {m.bool_var()};
    m.times(z, x, b);
    m.imply(c, b == 1);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::ge, 5), at(z, atom_op::le, -1), at(c, atom_op::eq, 1)}, __LINE__);
  }
  // A split decision (le, not eq) resolved while an equality atom is still in the conflict.
  {
    csp::model m;
    const var  x {m.int_var(0, 5)};
    const var  b {m.bool_var()};
    m.reify(b, x <= 1);
    m.imply(b, x >= 3);
    EXPECT(csp::solve(m).status == csp::status::satisfiable);
    engine e {rooted(m)};
    must_explain(e, {at(x, atom_op::le, 1)}, __LINE__);
  }
  // times_bool sub == 1 propagating into the integer factor (`e_atom.var != z`), and sub == 3 (disjoint z and x fixing
  // b = 0, explained lazily before the band-3 table conflict).
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  z {m.int_var(0, 5)};
    const var  x {m.int_var(0, 5)};
    const var  b {m.bool_var()};
    m.imply(d, b == 1);
    m.imply(d, z <= 2);
    m.times(z, x, b);
    require_when_d1(m, d, x, {0, 1, 2, 3, 4, 5}, {4, 5});
    must_explain_single(m, d, __LINE__);
  }
  {
    csp::model m;
    const var  d {m.bool_var()};
    const var  z {m.int_var(-5, 5)};
    const var  x {m.int_var(-5, 5)};
    const var  b {m.bool_var()};
    m.imply(d, x >= 2);
    m.imply(d, z <= 0);
    m.times(z, x, b);
    require_when_d1(m, d, b, {0, 1}, {1});
    must_explain_single(m, d, __LINE__);
  }
}
