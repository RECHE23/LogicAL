// logical::csp with aliased variables (one variable in several positions of a constraint), models without variables
// and constant objectives, and expressions whose coefficients would overflow: each propagator must notice a
// removal that empties a domain, and must not claim to be at its own fixed point when one position's filtering can
// undo another's.
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/csp/csp.hpp>

namespace {

  namespace csp = logical::csp;
  using csp::var;

  using values = std::vector<std::int64_t>;
} // namespace

TEST(csp_aliasing_element_index_is_result)
{
  csp::model m;
  const var  x {m.int_var(0, 1)};
  m.element(x, {1, 2}, x); // x = [1, 2][x]: x = 0 gives 1, x = 1 gives 2
  EXPECT(csp::solve(m).status == csp::status::unsatisfiable);
  EXPECT(!csp::propagate(m).has_value());
  csp::model ok;
  const var  y        {ok.int_var(0, 2)};
  ok.element(y, {2, 1, 0}, y); // y = 1 is a fixed point
  const csp::result r {csp::solve(ok)};
  EXPECT(r.status == csp::status::satisfiable);
  EXPECT_EQ(r.value(y), 1);
}

TEST(csp_aliasing_table_repeated_column)
{
  csp::model m;
  const var  x {m.int_var(0, 1)};
  m.table({x, x}, {{0, 1}});
  EXPECT(csp::solve(m).status == csp::status::unsatisfiable);
  EXPECT(!csp::propagate(m).has_value());
  csp::model ok;
  const var  y               {ok.int_var(0, 2)};
  ok.table({y, y}, {{0, 1}, {2, 2}, {1, 0}});
  const csp::enumeration all {csp::solve_all(ok)};
  EXPECT_EQ(all.solutions.size(), 1);
  EXPECT_EQ(all.solutions.front().front(), 2);
}

TEST(csp_aliasing_table_column_fixes_a_repeated_variable)
{
  // Column 0 leaves x = 0 alone; the tuples left, (0, 1, 0) and (0, 0, 1), each support x = 0 in one later column but
  // none agrees with itself on x: the later columns must filter the tuples on x's new domain, not only note its size
  // (2026.12.6 answered satisfiable).
  csp::model m;
  const var  x {m.int_var(0, 1)};
  m.table({x, x, x}, {{0, 1, 0}, {0, 0, 1}});
  EXPECT(csp::solve(m).status == csp::status::unsatisfiable);
  EXPECT(!csp::propagate(m).has_value());
  // The same through an equality: x, y and z one variable.
  csp::model e;
  const var  a {e.int_var(0, 1)};
  const var  b {e.int_var(0, 1)};
  const var  c {e.int_var(0, 1)};
  e.add(a == b);
  e.add(b == c);
  e.table({a, b, c}, {{0, 1, 0}, {0, 0, 1}});
  EXPECT(csp::solve(e).status == csp::status::unsatisfiable);
  EXPECT(csp::solve_all(e).solutions.empty());
  // A consistent tuple among them stays the one solution.
  csp::model ok;
  const var  y               {ok.int_var(0, 1)};
  ok.table({y, y, y}, {{0, 1, 0}, {0, 0, 1}, {0, 0, 0}});
  const csp::enumeration all {csp::solve_all(ok)};
  EXPECT_EQ(all.solutions.size(), 1);
  EXPECT_EQ(all.solutions.front().front(), 0);
}

TEST(csp_aliasing_all_different)
{
  csp::model m;
  const var  x {m.int_var(0, 3)};
  m.all_different({x, x}); // x != x
  EXPECT(csp::solve(m).status == csp::status::unsatisfiable);
  csp::model shifted;
  const var  y {shifted.int_var(0, 3)};
  const var  z {shifted.int_var(0, 3)};
  shifted.all_different({y, y, z}, {0, 1, 0});            // y, y + 1, z distinct
  EXPECT_EQ(csp::solve_all(shifted).solutions.size(), 9); // z avoids y and y + 1
  // x, x + 1, y = 1 distinct: Régin removes x = 1 through the first position and x = 0 through the second.
  csp::model wiped;
  const var  u   {wiped.int_var(0, 1)};
  const var  one {wiped.int_var(1, 1)};
  wiped.all_different({u, u, one}, {0, 1, 0});
  EXPECT(!csp::propagate(wiped).has_value());
  EXPECT(csp::solve(wiped).status == csp::status::unsatisfiable);
}

TEST(csp_aliasing_others)
{
  csp::model m;
  const var  x {m.int_var(-3, 3)};
  const var  y {m.int_var(-3, 3)};
  m.abs(x, x);                                      // x >= 0
  m.times(y, y, y);                                 // y = y², so y in {0, 1}
  m.minimum(x, {x, y});                             // x <= y
  EXPECT_EQ(csp::solve_all(m).solutions.size(), 3); // (0, 0), (0, 1), (1, 1)
}

TEST(csp_zero_variable_models)
{
  csp::model m;
  m.minimize(5);
  const csp::result r {csp::solve(m)};
  EXPECT(r.status == csp::status::optimal);
  EXPECT_EQ(r.objective, 5);
  EXPECT(r.values.empty());
  csp::model none;
  EXPECT(csp::solve(none).status == csp::status::satisfiable);
  EXPECT_EQ(csp::solve_all(none).solutions.size(), 1);
  csp::model refuted;
  refuted.add(csp::linear_expr {0} >= 1);
  refuted.maximize(3);
  EXPECT(csp::solve(refuted).status == csp::status::unsatisfiable);
  csp::model constant;
  const var  x        {constant.int_var(0, 2)};
  constant.maximize(x - x + 7);
  const csp::result c {csp::solve(constant)};
  EXPECT(c.status == csp::status::optimal);
  EXPECT_EQ(c.objective, 7);
}

TEST(csp_expression_overflow)
{
  csp::model         m;
  const var          x {m.int_var(0, 1)};
  const std::int64_t k {std::int64_t {1} << 32};
  EXPECT_THROWS((void)(k * (k * x)), std::out_of_range);
  EXPECT_THROWS((void)((k * x) * k), std::out_of_range);
  EXPECT_THROWS((void)(csp::linear_expr {k} *k), std::out_of_range);
  EXPECT_THROWS((void)(csp::linear_expr {INT64_MAX}), std::out_of_range);
  EXPECT_THROWS((void)(csp::linear_expr {INT64_MIN}), std::out_of_range);
  EXPECT_THROWS((void)(x * INT64_MIN), std::out_of_range);
  EXPECT_THROWS((void)(csp::linear_expr {csp::linear_limit} + csp::linear_limit), std::out_of_range);
  csp::linear_expr raw;
  raw.terms.push_back(csp::term {.coef = INT64_MIN, .x = x});
  EXPECT_THROWS((void)(-raw), std::out_of_range);
  EXPECT_THROWS((void)(raw * 1), std::out_of_range);
  EXPECT_THROWS((void)(raw + 1), std::out_of_range);
  csp::linear_expr big_constant;
  big_constant.constant = INT64_MAX;
  EXPECT_THROWS((void)(big_constant + x), std::out_of_range);
  EXPECT_THROWS((void)(-big_constant), std::out_of_range);
  EXPECT_THROWS((void)(big_constant * 1), std::out_of_range);
  // An expression whose fields were set directly reaches the model unchecked by the operators: the model checks it.
  csp::linear_expr direct;
  direct.terms.push_back(csp::term {.coef           = -2 * csp::linear_limit, .x = x});
  EXPECT_THROWS(m.add(csp::linear_constraint {.expr = direct, .rel = csp::relation::equal}), std::out_of_range);
  EXPECT_THROWS(m.add(x * -csp::linear_limit + x * -csp::linear_limit <= 0), std::out_of_range); // merged
  EXPECT_EQ(((-1 * x) * 3).terms.front().coef, -3);
  EXPECT_THROWS((void)((-1 * x) * csp::linear_limit * 2), std::out_of_range);
  // At the limit, everything still composes.
  const csp::linear_expr edge {csp::linear_limit * x - csp::linear_limit + 0 * x};
  EXPECT_EQ(edge.terms.front().coef, csp::linear_limit);
  EXPECT_EQ((-edge).constant, csp::linear_limit);
  EXPECT_EQ((x * 0).terms.front().coef, 0);
}
