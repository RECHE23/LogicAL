// logical::csp's modelling layer: variables, linear expressions and the comparisons that make constraints, the
// records each posting function stores, the merging of like terms, and every validation error.
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/csp/model.hpp>

namespace {

  namespace csp = logical::csp;
  using csp::var;

  using values = std::vector<std::int64_t>;
  using ids    = std::vector<std::uint32_t>;

  constexpr bool expression_algebra()
  {
    csp::model              m;
    const var               x {m.int_var(0, 5)};
    const var               y {m.int_var(0, 5)};
    const csp::linear_expr  e {(2 * x) - (y * 3) + 4 - -x};
    return e.terms.size() == 3 && e.terms[0].coef == 2 && e.terms[1].coef == -3 && e.terms[2].coef == 1
           && e.constant == 4;
  }

  static_assert(expression_algebra());
} // namespace

TEST(csp_model_variables)
{
  csp::model m;
  const var  x {m.int_var(-2, 2)};
  const var  b {m.bool_var()};
  const var  s {m.int_var(values {7, 1, 4})};
  EXPECT_EQ(m.var_count(), 3);
  EXPECT_EQ(x.id, 0);
  EXPECT_EQ(m.domain(x), (values {-2, -1, 0, 1, 2}));
  EXPECT_EQ(m.domain(b), (values {0, 1}));
  EXPECT_EQ(m.domain(s), (values {1, 4, 7}));
  EXPECT_THROWS((void)m.domain(var {3}), std::out_of_range);
  EXPECT_THROWS((void)m.int_var(1, 0), std::invalid_argument);
  EXPECT(!m.has_objective());
  EXPECT(m.constraints().empty());
}

TEST(csp_model_comparisons)
{
  csp::model m;
  const var  x {m.int_var(0, 9)};
  const var  y {m.int_var(0, 9)};
  m.add(x + y <= 3);
  m.add(x >= y);
  m.add(x < 2);
  m.add(x > y + 1);
  m.add(2 * x == y);
  m.add(x != 4);
  m.add(x + x - x - x + 0 * y <= 5); // like terms merge to nothing
  const auto& c {m.constraints()};
  EXPECT_EQ(c.size(), 7);
  EXPECT(c[0].kind == csp::constraint_kind::linear && c[0].rel == csp::relation::less_equal);
  EXPECT_EQ(c[0].vars, (ids {0, 1}));
  EXPECT_EQ(c[0].data, (values {1, 1}));
  EXPECT_EQ(c[0].rhs, 3);
  EXPECT_EQ(c[1].data, (values {-1, 1})); // y - x <= 0
  EXPECT_EQ(c[1].rhs, 0);
  EXPECT_EQ(c[2].rhs, 1);                 // x + 1 - 2 <= 0
  EXPECT_EQ(c[3].data, (values {-1, 1})); // y + 1 - x + 1 <= 0
  EXPECT_EQ(c[3].rhs, -2);
  EXPECT(c[4].rel == csp::relation::equal);
  EXPECT_EQ(c[4].data, (values {2, -1}));
  EXPECT(c[5].rel == csp::relation::not_equal);
  EXPECT_EQ(c[5].rhs, 4);
  EXPECT(c[6].vars.empty());
  EXPECT_EQ(c[6].rhs, 5);
}

TEST(csp_model_constraint_records)
{
  csp::model m;
  const var  x {m.int_var(0, 3)};
  const var  y {m.int_var(0, 3)};
  const var  b {m.bool_var()};
  const var  c {m.bool_var()};
  m.reify(b, x <= y);
  m.imply(c, x == 2);
  m.all_different({x, y});
  m.all_different({x, y}, {0, 1}, csp::consistency::value);
  m.element(x, {5, 6, 7, 8}, y);
  m.element_var(x, {x, y, b, c}, y, 1);
  m.table({x, y}, {{0, 1}, {2, 3}});
  m.clause({b}, {c});
  m.minimum(x, {y, b});
  m.maximum(y, {x});
  m.abs(y, x);
  m.times(x, y, b);
  const auto& r {m.constraints()};
  EXPECT_EQ(r.size(), 12);
  EXPECT(r[0].kind == csp::constraint_kind::reified_linear && r[0].mode == csp::reification::equivalence);
  EXPECT_EQ(r[0].b, b.id);
  EXPECT(r[1].mode == csp::reification::implication);
  EXPECT(r[2].kind == csp::constraint_kind::all_different && r[2].level == csp::consistency::domain);
  EXPECT_EQ(r[2].data, (values {0, 0}));
  EXPECT(r[3].level == csp::consistency::value);
  EXPECT_EQ(r[3].data, (values {0, 1}));
  EXPECT(r[4].kind == csp::constraint_kind::element);
  EXPECT_EQ(r[4].vars, (ids {0, 1}));
  EXPECT(r[5].kind == csp::constraint_kind::var_element);
  EXPECT_EQ(r[5].rhs, 1);
  EXPECT_EQ(r[5].vars, (ids {0, 1, 0, 1, 2, 3}));
  EXPECT_EQ(r[6].data, (values {0, 1, 2, 3}));
  EXPECT(r[7].kind == csp::constraint_kind::clause);
  EXPECT_EQ(r[7].data, (values {1, 0}));
  EXPECT_EQ(r[8].vars, (ids {0, 1, 2}));
  EXPECT(r[9].kind == csp::constraint_kind::maximum);
  EXPECT(r[10].kind == csp::constraint_kind::abs);
  EXPECT_EQ(r[11].vars, (ids {0, 1, 2}));
}

TEST(csp_model_count_and_objective)
{
  csp::model m;
  const var  x {m.int_var(0, 3)};
  const var  y {m.int_var(0, 3)};
  const var  n {m.int_var(0, 2)};
  m.count({x, y}, 1, n);
  EXPECT_EQ(m.var_count(), 5); // one Boolean per counted variable
  EXPECT_EQ(m.constraints().size(), 3);
  m.minimize(x + 2 * y + 1);
  EXPECT(m.has_objective());
  EXPECT(!m.maximizing());
  EXPECT_EQ(m.objective().terms.size(), 2);
  EXPECT_EQ(m.objective().constant, 1);
  m.maximize(y - y + x);
  EXPECT(m.maximizing());
  EXPECT_EQ(m.objective().terms.size(), 1);
}

TEST(csp_model_errors)
{
  csp::model m;
  const var  x     {m.int_var(0, 3)};
  const var  b     {m.bool_var()};
  const var  ghost {7};
  EXPECT_THROWS(m.add(ghost <= 1), std::out_of_range);
  EXPECT_THROWS(m.add(x * (csp::linear_limit + 1) <= 0), std::out_of_range);
  EXPECT_THROWS(m.add(x * csp::linear_limit + x * csp::linear_limit <= 0), std::out_of_range);
  EXPECT_THROWS(m.add(x <= csp::linear_limit + 1), std::out_of_range);
  {
    // Each coefficient fits, the sum of the terms' magnitudes does not.
    csp::model big;
    const var  u            {big.int_var(std::vector<std::int64_t> {csp::value_limit})};
    const var  v            {big.int_var(std::vector<std::int64_t> {-csp::value_limit})};
    EXPECT_THROWS(big.add((csp::linear_limit / 2) * u <= 0), std::out_of_range);
    const std::int64_t fits {std::int64_t {1} << 31}; // 2^31 · 2^30 = linear_limit: one term fits, two do not
    big.add(fits * u <= 0);
    EXPECT_THROWS(big.add(fits * u + fits * v <= 0), std::out_of_range);
    const var zero {big.int_var(0, 0)};
    big.add(csp::linear_limit * zero <= 0); // a variable fixed at zero contributes nothing
  }
  EXPECT_THROWS(m.reify(x, x <= 1), std::invalid_argument);
  EXPECT_THROWS(m.imply(ghost, x <= 1), std::out_of_range);
  EXPECT_THROWS(m.all_different({x, b}, {0}), std::invalid_argument);
  EXPECT_THROWS(m.all_different({x, b}, {0, csp::value_limit + 1}), std::out_of_range);
  EXPECT_THROWS(m.all_different({x, b}, {-csp::value_limit - 1, 0}), std::out_of_range);
  EXPECT_THROWS(m.all_different({x, ghost}), std::out_of_range);
  EXPECT_THROWS(m.element(x, {}, b), std::invalid_argument);
  EXPECT_THROWS(m.element(x, {1}, b, -csp::value_limit - 1), std::out_of_range);
  EXPECT_THROWS(m.element(x, {1}, b, csp::value_limit + 1), std::out_of_range);
  EXPECT_THROWS(m.element_var(x, {}, b), std::invalid_argument);
  EXPECT_THROWS(m.element_var(x, {b}, b, -csp::value_limit - 1), std::out_of_range);
  EXPECT_THROWS(m.element_var(x, {b}, b, csp::value_limit + 1), std::out_of_range);
  EXPECT_THROWS(m.element_var(x, {ghost}, b), std::out_of_range);
  EXPECT_THROWS(m.table({}, {}), std::invalid_argument);
  EXPECT_THROWS(m.table({x, b}, {{1, 0}, {1}}), std::invalid_argument);
  EXPECT_THROWS(m.clause({x}, {}), std::invalid_argument);
  EXPECT_THROWS(m.clause({}, {ghost}), std::out_of_range);
  {
    csp::model neg;
    const var  below {neg.int_var(-1, 0)};
    EXPECT_THROWS(neg.clause({below}, {}), std::invalid_argument);
  }
  EXPECT_THROWS(m.minimum(x, {}), std::invalid_argument);
  EXPECT_THROWS(m.maximum(ghost, {x}), std::out_of_range);
  EXPECT_THROWS(m.count({x}, csp::value_limit + 1, b), std::out_of_range);
  EXPECT_THROWS(m.count({x}, -csp::value_limit - 1, b), std::out_of_range);
  EXPECT_THROWS(m.count({x}, 1, ghost), std::out_of_range);
  EXPECT_THROWS(m.minimize(ghost + 1), std::out_of_range);
  EXPECT(m.constraints().empty());
}
