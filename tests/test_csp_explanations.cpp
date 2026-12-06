// Lazy explanations: each propagator kind records a reason at a positive decision level, then a later Boolean
// decision (still inside its domain) contradicts that reason, so 1-UIP analysis explains it.
#include <cstdint>
#include <cstdio>
#include <initializer_list>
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
  // Bounds reasoning (aux < 2) on a domain-consistent equality, explained from a later conflict.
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
  // abs: both signs of a value lost from the absolute value.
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
}
