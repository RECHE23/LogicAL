// logical::csp's propagators, one at a time, through the domains root propagation leaves (csp::propagate): linear
// constraints, their reifications, clauses, all_different in both strengths, element, table, minimum, maximum, abs
// and times, each on a filtering case, a failing case and a case left open.
#include <cstdint>
#include <optional>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/csp/csp.hpp>

namespace {

  namespace csp = logical::csp;
  using csp::var;

  using values  = std::vector<std::int64_t>;
  using domains = std::vector<values>;

  // The root domains of `m`, or a single empty domain when propagation fails.
  domains root(const csp::model& m)
  {
    const auto d {csp::propagate(m)};
    return d ? *d : domains {values {}};
  }

  const domains failed {values {}};
} // namespace

TEST(csp_propagate_linear)
{
  {
    csp::model m;
    const var  x {m.int_var(0, 9)};
    const var  y {m.int_var(0, 9)};
    m.add(2 * x + 3 * y <= 10);
    m.add(x - y >= 1);
    // x >= y + 1: x >= 1; then 2x + 3y <= 10: x <= 5, y <= 2.
    EXPECT_EQ(root(m), (domains {{1, 2, 3, 4, 5}, {0, 1, 2}}));
  }
  {
    csp::model m;
    const var  x {m.int_var(0, 9)};
    const var  y {m.int_var(0, 9)};
    m.add(x + y == 15);
    EXPECT_EQ(root(m), (domains {{6, 7, 8, 9}, {6, 7, 8, 9}}));
  }
  {
    csp::model m;
    const var  x {m.int_var(5, 9)};
    m.add(x <= 4);
    EXPECT_EQ(root(m), failed);
    csp::model below;
    const var  z {below.int_var(5, 9)};
    below.add(z == 3);
    EXPECT_EQ(root(below), failed);
    csp::model above;
    const var  u {above.int_var(0, 2)};
    above.add(u == 5);
    EXPECT_EQ(root(above), failed);
  }
  {
    csp::model m;
    const var  x {m.int_var(0, 9)};
    m.add(x - x <= -1); // no term left: 0 <= -1
    EXPECT_EQ(root(m), failed);
  }
}

TEST(csp_propagate_not_equal)
{
  {
    csp::model m;
    const var  x {m.int_var(0, 4)};
    const var  y {m.int_var(2, 2)};
    m.add(2 * x + y != 8); // x != 3
    m.add(2 * x + y != 7); // 2x != 5: nothing
    EXPECT_EQ(root(m), (domains {{0, 1, 2, 4}, {2}}));
  }
  {
    csp::model m;
    const var  x {m.int_var(3, 3)};
    m.add(x != 3);
    EXPECT_EQ(root(m), failed);
    csp::model ok;
    const var  z {ok.int_var(3, 3)};
    ok.add(z != 4);
    EXPECT_EQ(root(ok), (domains {{3}}));
  }
  {
    csp::model m;
    const var  x {m.int_var(0, 2)};
    const var  y {m.int_var(0, 2)};
    m.add(x + y != 0); // two free variables: nothing yet
    EXPECT_EQ(root(m), (domains {{0, 1, 2}, {0, 1, 2}}));
  }
}

TEST(csp_propagate_reified)
{
  // b ↔ x <= 3 with x already above: b = 0.
  {
    csp::model m;
    const var  x {m.int_var(5, 9)};
    const var  b {m.bool_var()};
    m.reify(b, x <= 3);
    EXPECT_EQ(root(m), (domains {{5, 6, 7, 8, 9}, {0}}));
  }
  // b ↔ x <= 9, entailed: b = 1; with implication, nothing.
  {
    csp::model m;
    const var  x {m.int_var(5, 9)};
    const var  b {m.bool_var()};
    const var  c {m.bool_var()};
    m.reify(b, x <= 9);
    m.imply(c, x <= 9);
    m.imply(c, x <= 7); // open
    EXPECT_EQ(root(m), (domains {{5, 6, 7, 8, 9}, {1}, {0, 1}}));
  }
  // b fixed: the constraint, its negation (le, eq, ne), or nothing (implication).
  {
    csp::model m;
    const var  x    {m.int_var(0, 9)};
    const var  y    {m.int_var(0, 9)};
    const var  z    {m.int_var(0, 9)};
    const var  w    {m.int_var(0, 9)};
    const var  one  {m.int_var(1, 1)};
    const var  zero {m.int_var(0, 0)};
    m.reify(one, x <= 4);
    m.reify(zero, y <= 4);  // y >= 5
    m.reify(zero, z == 3);  // z != 3
    m.reify(zero, w != 3);  // w == 3
    m.imply(zero, x == 0);  // nothing
    EXPECT_EQ(root(m), (domains {{0, 1, 2, 3, 4}, {5, 6, 7, 8, 9}, {0, 1, 2, 4, 5, 6, 7, 8, 9}, {3}, {1}, {0}}));
  }
  // Equality truth: all fixed (holds, fails), rhs outside the bounds, one free variable (not divisible, not in the
  // domain, possible), several free.
  {
    csp::model       m;
    const var        f {m.int_var(2, 2)};
    const var        x {m.int_var(values {0, 1, 3})};
    const var        y {m.int_var(0, 4)};
    std::vector<var> bs;
    for (int i {0}; i < 9; ++i) {
      bs.push_back(m.bool_var());
    }
    m.reify(bs[0], f == 2);          // holds
    m.reify(bs[1], f == 1);          // fails
    m.reify(bs[2], x + y == 20);     // outside
    m.reify(bs[3], 2 * x + f == 5);  // 2x = 3: not divisible
    m.reify(bs[4], x + f == 4);      // x = 2: not in the domain
    m.reify(bs[5], x + f == 3);      // x = 1: open
    m.reify(bs[6], x + y == 3);      // two free: open
    m.reify(bs[7], f != 2);          // fails
    m.reify(bs[8], f != 1);          // holds
    const var c1 {m.bool_var()};
    const var c2 {m.bool_var()};
    const var c3 {m.bool_var()};
    m.reify(c1, x + y == -1);        // below the bounds
    m.reify(c2, x + y != 3);         // open
    m.reify(c3, -1 * x - y <= -5);   // negative coefficients: x + y >= 5, open
    const var c4    {m.bool_var()};
    m.reify(c4, 2 * x + f != 5);     // 2x != 3: not divisible, holds (an equality would be refuted by the gcd)
    const domains d {root(m)};
    EXPECT_EQ(d[c4.id], (values {1}));
    EXPECT_EQ(d[3], (values {1}));
    EXPECT_EQ(d[4], (values {0}));
    EXPECT_EQ(d[5], (values {0}));
    EXPECT_EQ(d[6], (values {0}));
    EXPECT_EQ(d[7], (values {0}));
    EXPECT_EQ(d[8], (values {0, 1}));
    EXPECT_EQ(d[9], (values {0, 1}));
    EXPECT_EQ(d[10], (values {0}));
    EXPECT_EQ(d[11], (values {1}));
    EXPECT_EQ(d[12], (values {0}));
    EXPECT_EQ(d[13], (values {0, 1}));
    EXPECT_EQ(d[14], (values {0, 1}));
  }
  {
    // b = 0 with an entailed constraint: its negation fails.
    csp::model m;
    const var  x    {m.int_var(5, 9)};
    const var  zero {m.int_var(0, 0)};
    m.reify(zero, x <= 9);
    EXPECT_EQ(root(m), failed);
  }
  // b's own fixing wakes the constraint: b = 1 forced by a clause, then x <= 2.
  {
    csp::model m;
    const var  x {m.int_var(0, 9)};
    const var  b {m.bool_var()};
    m.reify(b, x <= 2);
    m.clause({b}, {});
    EXPECT_EQ(root(m), (domains {{0, 1, 2}, {1}}));
  }
  {
    csp::model m;
    const var  x   {m.int_var(5, 9)};
    const var  one {m.int_var(1, 1)};
    m.reify(one, x <= 2);
    EXPECT_EQ(root(m), failed);
  }
}

TEST(csp_propagate_clause)
{
  {
    csp::model m;
    const var  a {m.bool_var()};
    const var  b {m.bool_var()};
    const var  c {m.bool_var()};
    m.clause({a}, {});      // unit: a = 1
    m.clause({}, {a, b});   // then b = 0
    m.clause({b, c}, {});   // then c = 1
    m.clause({c}, {a});     // satisfied
    EXPECT_EQ(root(m), (domains {{1}, {0}, {1}}));
  }
  {
    csp::model m;
    const var  a {m.bool_var()};
    const var  b {m.bool_var()};
    m.clause({a, b}, {});
    EXPECT_EQ(root(m), (domains {{0, 1}, {0, 1}}));
    m.clause({}, {});
    EXPECT_EQ(root(m), failed);
  }
  {
    csp::model m;
    const var  a {m.int_var(0, 0)};
    m.clause({a}, {});
    EXPECT_EQ(root(m), failed);
  }
}

TEST(csp_propagate_all_different_value)
{
  {
    csp::model m;
    const var  x {m.int_var(1, 1)};
    const var  y {m.int_var(0, 3)};
    const var  z {m.int_var(0, 3)};
    m.all_different({x, y, z}, {0, 1, 0}, csp::consistency::value);
    // x + 0 = 1: y + 1 != 1 (y != 0), z != 1.
    EXPECT_EQ(root(m), (domains {{1}, {1, 2, 3}, {0, 2, 3}}));
  }
  {
    csp::model m;
    const var  x {m.int_var(2, 2)};
    const var  y {m.int_var(2, 2)};
    m.all_different({x, y}, csp::consistency::value);
    EXPECT_EQ(root(m), failed);
  }
}

TEST(csp_propagate_all_different_domain)
{
  {
    // x, y in {1, 2}: z loses 1 and 2 (Hall set); w keeps its values (reachable from a free value).
    csp::model m;
    const var  x {m.int_var(1, 2)};
    const var  y {m.int_var(1, 2)};
    const var  z {m.int_var(1, 4)};
    const var  w {m.int_var(1, 5)};
    m.all_different({x, y, z, w});
    EXPECT_EQ(root(m), (domains {{1, 2}, {1, 2}, {3, 4}, {3, 4, 5}}));
  }
  {
    // A perfect matching, no free value: the even cycle x-y keeps both values, z keeps only its mate.
    csp::model m;
    const var  x {m.int_var(1, 2)};
    const var  y {m.int_var(1, 2)};
    const var  z {m.int_var(1, 3)};
    m.all_different({x, y, z});
    EXPECT_EQ(root(m), (domains {{1, 2}, {1, 2}, {3}}));
  }
  {
    csp::model m;
    const var  x {m.int_var(0, 1)};
    const var  y {m.int_var(0, 1)};
    const var  z {m.int_var(0, 1)};
    m.all_different({x, y, z});
    EXPECT_EQ(root(m), failed);
  }
  {
    // Offsets: x + 0, y + 1 distinct with x = 2 fixed: y != 1.
    csp::model m;
    const var  x {m.int_var(2, 2)};
    const var  y {m.int_var(0, 2)};
    m.all_different({x, y}, {0, 1});
    EXPECT_EQ(root(m), (domains {{2}, {0, 2}}));
  }
}

TEST(csp_propagate_all_different_domain_over_wide_domains)
{
  // Over a wide domain, domain consistency gives way to bounds (no value graph of millions of values): the Hall
  // interval {0, 1} of y and z pushes x above 1, and the search finds distinct values.
  constexpr std::int64_t w {csp::max_domain_width * 2};
  csp::model             m;
  const var              x {m.int_var(0, w)};
  const var              y {m.int_var(0, 1)};
  const var              z {m.int_var(0, 1)};
  m.all_different({x, y, z}, csp::consistency::domain);
  m.add(x <= 3);
  EXPECT_EQ(root(m), (domains {{2, 3}, {0, 1}, {0, 1}}));
  const csp::result r {csp::solve(m)};
  EXPECT(r.status == csp::status::satisfiable);
  EXPECT(r.values[x.id] != r.values[y.id] && r.values[y.id] != r.values[z.id]);
}

TEST(csp_propagate_values_apart_by_more_than_32_bits)
{
  // Values 2^32 apart in the union of narrow domains, or in a column of a table: the arrays that number them span more
  // than a 32-bit std::size_t holds, which must not wrap into a dense one.
  constexpr std::int64_t past {std::int64_t {1} << 32U};
  {
    csp::model m;
    const var  x {m.int_var(0, 1)};
    const var  y {m.int_var(past, past + 1)};
    const var  z {m.int_var(0, 1)};
    const var  w {m.int_var(0, 2)};
    m.all_different({x, y, z, w}, csp::consistency::domain);
    EXPECT_EQ(root(m), (domains {{0, 1}, {past, past + 1}, {0, 1}, {2}}));
  }
  {
    csp::model m;
    const var  x {m.int_var(0, 2 * past)};
    const var  y {m.int_var(0, 3)};
    m.table({x, y}, {{0, 1}, {past, 2}, {past + 1, 3}, {2 * past, 0}});
    m.add(y >= 2);
    EXPECT_EQ(root(m), (domains {{past, past + 1}, {2, 3}}));
  }
}

TEST(csp_propagate_all_different_bounds)
{
  {
    // x, y in [1, 2] form the Hall interval [1, 2]: z and w leave it; w's upper bound stays.
    csp::model m;
    const var  x {m.int_var(1, 2)};
    const var  y {m.int_var(1, 2)};
    const var  z {m.int_var(1, 4)};
    const var  w {m.int_var(0, 5)};
    m.all_different({x, y, z, w}, csp::consistency::bounds);
    // w: its lower bound 0 is outside [1, 2], so it keeps 0; holes are not this level's business.
    EXPECT_EQ(root(m), (domains {{1, 2}, {1, 2}, {3, 4}, {0, 1, 2, 3, 4, 5}}));
  }
  {
    // Upper bounds inside a Hall interval move down; offsets shift the intervals.
    csp::model m;
    const var  x {m.int_var(4, 5)};
    const var  y {m.int_var(3, 4)};
    const var  z {m.int_var(0, 5)};
    m.all_different({x, y, z}, {0, 1, 0}, csp::consistency::bounds); // x in [4, 5], y + 1 in [4, 5]: z <= 3
    EXPECT_EQ(root(m), (domains {{4, 5}, {3, 4}, {0, 1, 2, 3}}));
  }
  {
    csp::model m;
    const var  x {m.int_var(0, 1)};
    const var  y {m.int_var(0, 1)};
    const var  z {m.int_var(0, 1)};
    m.all_different({x, y, z}, csp::consistency::bounds);
    EXPECT_EQ(root(m), failed);
  }
  {
    // Two Hall intervals, [1, 2] and [4, 5], squeeze w in {2, 4} from both sides: the second move empties it, whichever
    // interval comes first.
    for (const bool low_first : {true, false}) {
      csp::model       m;
      std::vector<var> xs;
      const var        w {m.int_var(values {2, 4})};
      for (int k {0}; k < 2; ++k) {
        const bool low {(k == 0) == low_first};
        xs.push_back(m.int_var(low ? 1 : 4, low ? 2 : 5));
        xs.push_back(m.int_var(low ? 1 : 4, low ? 2 : 5));
      }
      xs.push_back(w);
      m.all_different(xs, csp::consistency::bounds);
      EXPECT_EQ(root(m), failed);
    }
    csp::model up;
    const var  a {up.int_var(1, 2)};
    const var  b {up.int_var(1, 2)};
    const var  c {up.int_var(2, 2)};
    up.all_different({a, b, c}, csp::consistency::bounds);
    EXPECT_EQ(root(up), failed);
  }
}

TEST(csp_propagate_element)
{
  {
    // A wide result keeps the array's values at once; a wide result holding none of them fails at the root.
    constexpr std::int64_t big {csp::max_domain_width * 2};
    csp::model             m;
    const var              i   {m.int_var(0, 3)};
    const var              r   {m.int_var(0, big)};
    m.element(i, {7, 5, big, 5}, r); // 5 twice: kept once
    EXPECT_EQ(root(m), (domains {{0, 1, 2, 3}, {5, 7, big}}));
    csp::model none;
    const var  j {none.int_var(0, 1)};
    const var  s {none.int_var(big, 3 * big)};
    none.element(j, {1, 2}, s);
    EXPECT_EQ(root(none), failed);
  }
  {
    csp::model m;
    const var  i {m.int_var(-3, 9)};
    const var  y {m.int_var(0, 6)};
    m.element(i, {7, 4, 6, 4, 9}, y);
    // i in [0, 4]; 7 and 9 are not in y: i in {1, 2, 3}; y in {4, 6}.
    EXPECT_EQ(root(m), (domains {{1, 2, 3}, {4, 6}}));
  }
  {
    csp::model m;
    const var  i {m.int_var(-3, -1)};
    const var  y {m.int_var(0, 6)};
    m.element(i, {1}, y);
    EXPECT_EQ(root(m), failed);
  }
  {
    csp::model m;
    const var  i {m.int_var(5, 9)};
    const var  y {m.int_var(0, 6)};
    m.element(i, {1}, y);
    EXPECT_EQ(root(m), failed);
  }
  {
    csp::model m;
    const var  i {m.int_var(0, 1)};
    const var  y {m.int_var(0, 6)};
    m.element(i, {8, 9}, y);
    EXPECT_EQ(root(m), failed);
  }
}

TEST(csp_propagate_linear_gcd)
{
  // An equality the gcd of its coefficients does not divide: no integer solution, found at once even over wide
  // domains (bounds alone would shrink them a few values at a time).
  constexpr std::int64_t w {csp::max_domain_width * 2};
  {
    csp::model m;
    const var  x {m.int_var(-w, w)};
    const var  y {m.int_var(-w, w)};
    m.add(3 * x - 3 * y == 4);
    EXPECT_EQ(root(m), failed);
  }
  {
    csp::model m;
    const var  b {m.bool_var()};
    const var  x {m.int_var(0, 9)};
    const var  y {m.int_var(0, 9)};
    m.reify(b, 2 * x + 4 * y == 7);
    EXPECT_EQ(root(m), (domains {{0}, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}}));
    csp::model divisible;
    const var  u {divisible.int_var(0, 9)};
    const var  v {divisible.int_var(0, 9)};
    divisible.add(2 * u + 4 * v == 6);
    EXPECT_EQ(root(divisible), (domains {{1, 3}, {0, 1}})); // u + 2v = 3: u odd
  }
}

TEST(csp_propagate_table)
{
  {
    csp::model m;
    const var  x {m.int_var(0, 3)};
    const var  y {m.int_var(0, 3)};
    m.table({x, y}, {{0, 1}, {1, 2}, {2, 3}, {9, 0}, {1, -5}}); // the last two are outside the domains
    m.add(y >= 2);
    EXPECT_EQ(root(m), (domains {{1, 2}, {2, 3}}));
  }
  {
    csp::model m;
    const var  x {m.int_var(0, 3)};
    m.table({x}, {});
    EXPECT_EQ(root(m), failed);
  }
  {
    // More than 64 tuples: several words of live tuples; the last value alone survives.
    csp::model                             m;
    const var                              x {m.int_var(0, 99)};
    const var                              y {m.int_var(0, 199)};
    std::vector<std::vector<std::int64_t>> tuples;
    for (std::int64_t v {0}; v < 100; ++v) {
      tuples.push_back({v, 2 * v});
    }
    m.table({x, y}, tuples);
    csp::model low {m};
    m.add(y >= 197);
    EXPECT_EQ(root(m), (domains {{99}, {198}}));
    // Only the first word's tuples survive.
    low.add(y <= 4);
    EXPECT_EQ(root(low), (domains {{0, 1, 2}, {0, 2, 4}}));
  }
  {
    csp::model m;
    const var  x {m.int_var(0, 3)};
    const var  y {m.int_var(0, 3)};
    m.table({x, y}, {{0, 1}, {1, 2}});
    m.add(x + y == 6);
    EXPECT_EQ(root(m), failed);
  }
  {
    // A wide domain keeps its column's values at once (not tens of millions of removals).
    constexpr std::int64_t big {csp::max_domain_width * 2};
    csp::model             m;
    const var              x   {m.int_var(0, big)};
    const var              y   {m.int_var(0, 3)};
    m.table({x, y}, {{5, 0}, {7, 1}, {big, 2}, {-1, 3}});
    EXPECT_EQ(root(m), (domains {{5, 7, big}, {0, 1, 2}}));
    // The same wide variable in two columns whose values differ: no value is left at the root.
    csp::model alias;
    const var  z {alias.int_var(0, big)};
    alias.table({z, z}, {{5, 7}});
    EXPECT_EQ(root(alias), failed);
  }
}

TEST(csp_propagate_extrema)
{
  {
    csp::model m;
    const var  y {m.int_var(-5, 20)};
    const var  a {m.int_var(3, 8)};
    const var  b {m.int_var(5, 9)};
    m.minimum(y, {a, b});
    EXPECT_EQ(root(m), (domains {{3, 4, 5, 6, 7, 8}, {3, 4, 5, 6, 7, 8}, {5, 6, 7, 8, 9}}));
  }
  {
    // Only a can be the minimum (b starts above y's maximum): a <= max(y).
    csp::model m;
    const var  y {m.int_var(0, 4)};
    const var  a {m.int_var(0, 9)};
    const var  b {m.int_var(6, 9)};
    m.minimum(y, {a, b});
    EXPECT_EQ(root(m), (domains {{0, 1, 2, 3, 4}, {0, 1, 2, 3, 4}, {6, 7, 8, 9}}));
  }
  {
    csp::model m;
    const var  y {m.int_var(-5, 20)};
    const var  a {m.int_var(3, 8)};
    const var  b {m.int_var(5, 9)};
    m.maximum(y, {a, b});
    EXPECT_EQ(root(m), (domains {{5, 6, 7, 8, 9}, {3, 4, 5, 6, 7, 8}, {5, 6, 7, 8, 9}}));
  }
  {
    csp::model m;
    const var  y {m.int_var(10, 20)};
    const var  a {m.int_var(3, 8)};
    m.minimum(y, {a}); // y above every x
    EXPECT_EQ(root(m), failed);
  }
  {
    csp::model m;
    const var  y {m.int_var(0, 2)};
    const var  a {m.int_var(3, 8)};
    m.minimum(y, {a}); // y below every x
    EXPECT_EQ(root(m), failed);
  }
  {
    // Raising a to y's minimum jumps over a hole past y's maximum: no candidate is left.
    csp::model m;
    const var  y {m.int_var(1, 3)};
    const var  a {m.int_var(values {0, 5})};
    const var  b {m.int_var(values {0, 6})};
    m.minimum(y, {a, b});
    EXPECT_EQ(root(m), failed);
  }
}

TEST(csp_propagate_linear_domain_wide_third)
{
  // Domain consistency over three variables lists the largest domain's values; a wide one that stays large after
  // bounds is left to bounds, and one that bounds bring down is filtered as usual.
  constexpr std::int64_t step {std::int64_t {1} << 22};
  {
    csp::model m;
    const var  x {m.int_var(0, 3)};
    const var  y {m.int_var(0, 3)};
    const var  z {m.int_var(0, csp::max_domain_width * 2)};
    m.add(step * x + step * y - z == 0, csp::consistency::domain);
    const auto d {csp::propagate(m)};
    EXPECT(d.has_value());
    EXPECT_EQ((*d)[2].back(), 6 * step);
    EXPECT_EQ((*d)[2].size(), static_cast<std::size_t>(6 * step) + 1U); // bounds only
  }
  {
    csp::model m;
    const var  x {m.int_var(values {0, 2})};
    const var  y {m.int_var(values {0, 2})};
    const var  z {m.int_var(0, csp::max_domain_width * 2)};
    m.add(x + y - z == 0, csp::consistency::domain);
    EXPECT_EQ(root(m), (domains {{0, 2}, {0, 2}, {0, 2, 4}}));
  }
  {
    // Two domains of 2^32 values: the product of their sizes wraps to 0 in 64 bits, never taken for a small one.
    constexpr std::int64_t span {std::int64_t {1} << 32};
    csp::model             m;
    const var              x    {m.int_var(0, span - 1)};
    const var              y    {m.int_var(0, span - 1)};
    const var              z    {m.int_var(0, 4 * span)};
    m.add(x + y - z == 0, csp::consistency::domain);
    csp::solve_options options;
    options.max_nodes = 1000;
    EXPECT(csp::solve(m, options).status == csp::status::satisfiable);
  }
}

TEST(csp_propagate_abs)
{
  {
    csp::model m;
    const var  y {m.int_var(-3, 5)};
    const var  x {m.int_var(values {-4, -2, 1, 7})};
    m.abs(y, x);
    EXPECT_EQ(root(m), (domains {{1, 2, 4}, {-4, -2, 1}}));
  }
  {
    csp::model m;
    const var  y {m.int_var(-3, -1)};
    const var  x {m.int_var(0, 4)};
    m.abs(y, x);
    EXPECT_EQ(root(m), failed);
  }
  {
    csp::model m;
    const var  y {m.int_var(5, 6)};
    const var  x {m.int_var(0, 4)};
    m.abs(y, x);
    EXPECT_EQ(root(m), failed);
  }
  {
    // A wide result over a narrow operand: bounds bring it to the operand's reach, then the value scan finishes.
    csp::model m;
    const var  x {m.int_var(values {-3, 2})};
    const var  y {m.int_var(0, csp::max_domain_width * 2)};
    m.abs(y, x);
    EXPECT_EQ(root(m), (domains {{-3, 2}, {2, 3}}));
  }
  {
    // The operand's reach leaves the wide result above the scan limit: bounds only.
    csp::model m;
    const var  x {m.int_var(values {0, std::int64_t {1} << 20})};
    const var  y {m.int_var(0, csp::max_domain_width * 2)};
    m.abs(y, x);
    const auto d {csp::propagate(m)};
    EXPECT(d.has_value());
    EXPECT_EQ((*d)[1].back(), std::int64_t {1} << 20);
  }
}

TEST(csp_propagate_abs_wide)
{
  // Bounds reasoning when a domain is wide; the value scan follows once both domains are small.
  constexpr std::int64_t w {csp::max_domain_width * 2};
  const auto             abs_root = [](const values& xs, const values& ys) {
                                      csp::model m;
                                      const var  x {m.int_var(xs)};
                                      const var  y {m.int_var(ys)};
                                      m.abs(y, x);
                                      return root(m);
                                    };
  {
    csp::model m;
    const var  x {m.int_var(-w, w)};
    const var  y {m.int_var(2, 3)};
    m.abs(y, x);
    EXPECT_EQ(root(m), (domains {{-3, -2, 2, 3}, {2, 3}})); // -max y <= x <= max y, then the scan
  }
  EXPECT_EQ(abs_root({w, w + 1, 3 * w}, {0, w, w + 1, 5 * w}), (domains {{w, w + 1}, {w, w + 1}}));      // y >= min x
  EXPECT_EQ(abs_root({-3 * w, -w - 1, -w}, {0, w, w + 1, 5 * w}), (domains {{-w - 1, -w}, {w, w + 1}})); // y >= -max x
  EXPECT_EQ(abs_root({-5, w, 2 * w}, {w, 2 * w, 9 * w}), (domains {{w, 2 * w}, {w, 2 * w}}));            // x >= min y
  EXPECT_EQ(abs_root({-2 * w, -w, 5}, {w, 2 * w, 9 * w}), (domains {{-2 * w, -w}, {w, 2 * w}}));         // x <= -min y
  EXPECT_EQ(abs_root({-w, w}, {3 * w, 4 * w}), failed);                                                  // y above max |x|
  EXPECT_EQ(abs_root({w, 3 * w}, {0, 10}), failed);                                                      // x > 0 above max y
  EXPECT_EQ(abs_root({-3 * w, -w}, {0, 10}), failed);                                                    // x < 0 below -max y
  EXPECT_EQ(abs_root({-10, 3 * w}, {0, 5}), failed);                                                     // x's holes leave it below -max y
  EXPECT_EQ(abs_root({-3, 3, 3 * w}, {5, 10}), failed);                                                  // x inside (-min y, min y)
  {
    // Both domains wide and large: bounds only, through a search.
    csp::model m;
    const var  x {m.int_var(-w, w)};
    const var  y {m.int_var(0, 2 * w)};
    m.abs(y, x);
    m.add(x >= 5);
    const csp::result r {csp::solve(m)};
    EXPECT(r.status == csp::status::satisfiable);
    EXPECT_EQ(r.values[y.id], r.values[x.id]);
  }
}

TEST(csp_propagate_times)
{
  {
    csp::model m;
    const var  z {m.int_var(-100, 100)};
    const var  x {m.int_var(-2, 3)};
    const var  y {m.int_var(4, 5)};
    m.times(z, x, y);
    EXPECT_EQ(root(m)[0].front(), -10);
    EXPECT_EQ(root(m)[0].back(), 15);
  }
  {
    // z in [4, 5], y in [0, 10]: x = 3 has no multiple in range, x = 4 and 5 do (y = 1); x = 0 cannot (z > 0).
    csp::model m;
    const var  z    {m.int_var(4, 5)};
    const var  x    {m.int_var(values {0, 3, 4, 5, 7})};
    const var  y    {m.int_var(0, 10)};
    m.times(z, x, y);
    const domains d {root(m)};
    EXPECT_EQ(d[1], (values {4, 5}));
    EXPECT_EQ(d[2], (values {1}));
  }
  {
    // Negative factors; z may be 0, so x = 0 is supported.
    csp::model m;
    const var  z    {m.int_var(-6, 0)};
    const var  x    {m.int_var(-3, 3)};
    const var  y    {m.int_var(2, 3)};
    m.times(z, x, y);
    const domains d {root(m)};
    EXPECT_EQ(d[0], (values {-6, -5, -4, -3, -2, -1, 0}));
    EXPECT_EQ(d[1], (values {-3, -2, -1, 0}));
  }
  {
    // z negative: x = 0 has no support.
    csp::model m;
    const var  z {m.int_var(-5, -1)};
    const var  x {m.int_var(0, 2)};
    const var  y {m.int_var(-3, 3)};
    m.times(z, x, y);
    EXPECT_EQ(root(m)[1], (values {1, 2}));
  }
  {
    // x keeps a value supported by y's bounds only (y = 3 is a hole); y then finds no support.
    csp::model m;
    const var  z {m.int_var(3, 3)};
    const var  x {m.int_var(1, 3)};
    const var  y {m.int_var(values {2, 4})};
    m.times(z, x, y);
    EXPECT_EQ(root(m), failed);
  }
  {
    csp::model m;
    const var  z {m.int_var(50, 60)};
    const var  x {m.int_var(0, 3)};
    const var  y {m.int_var(0, 3)};
    m.times(z, x, y);
    EXPECT_EQ(root(m), failed);
  }
  {
    csp::model m;
    const var  z {m.int_var(-60, -50)};
    const var  x {m.int_var(0, 3)};
    const var  y {m.int_var(0, 3)};
    m.times(z, x, y);
    EXPECT_EQ(root(m), failed);
  }
  {
    // z in [7, 7] within the product's bounds, but no factor of x divides 7 with y in range.
    csp::model m;
    const var  z {m.int_var(7, 7)};
    const var  x {m.int_var(2, 3)};
    const var  y {m.int_var(2, 4)};
    m.times(z, x, y);
    EXPECT_EQ(root(m), failed);
  }
  {
    // x negative: x·y in [-8, -6] with y in [2, 4]: x in {-4 … -2} narrowed to supported -3 … -2 by y >= 2.
    csp::model m;
    const var  z {m.int_var(-8, -6)};
    const var  x {m.int_var(-9, -1)};
    const var  y {m.int_var(2, 3)};
    m.times(z, x, y);
    EXPECT_EQ(root(m)[1], (values {-4, -3, -2}));
  }
  {
    // Large bounds trigger saturated endpoint products; propagation remains sound.
    csp::model m;
    const var  z          {m.int_var(0, csp::value_limit)};
    const var  x          {m.int_var(values {0, csp::value_limit})};
    const var  y          {m.int_var(values {-csp::value_limit, csp::value_limit})};
    m.times(z, x, y);
    csp::detail::engine e {m};
    EXPECT(e.propagate());
    EXPECT_EQ(e.domains().min(z.id), 0);
    EXPECT_EQ(e.domains().max(z.id), csp::value_limit);
    EXPECT_EQ(e.domains().values(x.id), (values {0, csp::value_limit}));
    EXPECT_EQ(e.domains().values(y.id), (values {-csp::value_limit, csp::value_limit}));
  }
  {
    csp::model m;
    const var  z          {m.int_var(-csp::value_limit, csp::value_limit)};
    const var  x          {m.int_var(values {-csp::value_limit})};
    const var  y          {m.int_var(values {csp::value_limit})};
    m.times(z, x, y);
    csp::detail::engine e {m};
    EXPECT(!e.propagate());
  }
  {
    csp::model m;
    const var  z          {m.int_var(-csp::value_limit, csp::value_limit)};
    const var  x          {m.int_var(values {-csp::value_limit})};
    const var  y          {m.int_var(values {-csp::value_limit})};
    m.times(z, x, y);
    csp::detail::engine e {m};
    EXPECT(!e.propagate());
  }
}

TEST(csp_propagate_queue)
{
  // A failure with other propagators still queued in several bands: the queue is emptied, and a second
  // propagation after undoing starts clean.
  csp::model m;
  const var  x {m.int_var(0, 3)};
  const var  y {m.int_var(0, 3)};
  const var  b {m.bool_var()};
  m.clause({b}, {});
  m.add(x + y <= 1);
  m.element(x, {0, 1, 2, 3}, y);
  m.all_different({x, y});
  m.table({x, y}, {{0, 0}});
  csp::detail::engine e {m};
  EXPECT(e.failed_prop() == csp::detail::no_prop);
  EXPECT_EQ(e.prop_count(), 5);
  const auto start {e.mark()};
  EXPECT(!e.propagate());
  EXPECT(e.failed_prop() != csp::detail::no_prop);
  e.undo(start);
  EXPECT_EQ(e.domains().size(x.id), 4);
  EXPECT(e.propagate()); // nothing queued
  EXPECT(!e.assign(x.id, 7));
  EXPECT(e.objective() == csp::detail::no_prop);
  EXPECT(!e.watches(x.id).empty());
  EXPECT(e.propagations() > 0);
}
