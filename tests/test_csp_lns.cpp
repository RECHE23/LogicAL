// logical::csp's large neighbourhood search: dives that fix part of the best solution, alongside the complete
// search, which still proves optimality.
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/csp/csp.hpp>

namespace {

  namespace csp = logical::csp;
  using csp::var;

  // A 0-1 knapsack of 26 items, weights and values drawn from a fixed seed, to maximise: hard enough that restarts
  // and dives come before the proof.
  struct item
  {
    var          x;
    std::int64_t weight;
    std::int64_t value;
  };

  // The objective is a variable `v` equal to the value: once a solution bounds it, its value there is out of its
  // domain, which a dive meets when it picks `v` to fix. With `floor`, `v >= floor` too.
  csp::model knapsack(std::vector<item>& items,
                      std::int64_t       floor = 0)
  {
    csp::model          m;
    logical::splitmix64 random {7};
    csp::linear_expr    weight;
    csp::linear_expr    value;
    for (int i {0}; i < 26; ++i) {
      const item it {.x = m.bool_var(), .weight = static_cast<std::int64_t>(20 + random.below(60)),
                     .value = static_cast<std::int64_t>(10 + random.below(90))};
      items.push_back(it);
      weight = weight + it.weight * it.x;
      value  = value + it.value * it.x;
    }
    m.add(weight <= 400);
    const var v {m.int_var(0, 5000)};
    m.add(v == value);
    m.add(v >= floor);
    m.maximize(v);
    return m;
  }

  csp::solve_options with_restarts(bool lns)
  {
    csp::solve_options options;
    options.variables     = csp::variable_selection::dom_wdeg;
    options.restarts      = true;
    options.restart_scale = 4;
    options.lns           = lns;
    options.lns_fails     = 6;
    return options;
  }
} // namespace

TEST(csp_lns_finds_and_proves_the_optimum)
{
  std::vector<item>  items;
  const csp::model   m        {knapsack(items)};
  const csp::result  complete {csp::solve(m, with_restarts(false))};
  const csp::result  lns      {csp::solve(m, with_restarts(true))};
  EXPECT(complete.status == csp::status::optimal);
  EXPECT(lns.status == csp::status::optimal);
  EXPECT_EQ(lns.objective, complete.objective);
  EXPECT_EQ(complete.stats.dives, 0U);
  EXPECT(lns.stats.dives > 0U);
  std::int64_t weight {0};
  std::int64_t value  {0};
  for (const item& it : items) {
    weight += it.weight * lns.value(it.x);
    value  += it.value * lns.value(it.x);
  }
  EXPECT(weight <= 400);
  EXPECT_EQ(value, lns.objective);

  // With branching groups, a dive fixes only their variables: here half the items, the objective variable left free.
  csp::solve_options grouped {with_restarts(true)};
  csp::branch_group  half;
  for (std::size_t i {0}; i < items.size(); i += 2) {
    half.vars.push_back(items[i].x);
  }
  grouped.branch_groups.push_back(half);
  const csp::result by_group {csp::solve(m, grouped)};
  EXPECT(by_group.status == csp::status::optimal);
  EXPECT_EQ(by_group.objective, complete.objective);
  EXPECT(by_group.stats.dives > 0U);

  // Near the optimum, the first solution takes failures: restarts come before any dive can.
  std::vector<item>  near;
  csp::solve_options options {with_restarts(true)};
  options.restart_scale = 1;
  const csp::result  hard    {csp::solve(knapsack(near, complete.objective - 5), options)};
  EXPECT(hard.status == csp::status::optimal);
  EXPECT_EQ(hard.objective, complete.objective);
}

TEST(csp_lns_shares_the_failures_by_the_dives_success)
{
  std::vector<item>  items;
  const csp::model   m        {knapsack(items)};
  const csp::result  complete {csp::solve(m, with_restarts(false))};
  const csp::result  lns      {csp::solve(m, with_restarts(true))};
  // Dives improve on the first solutions, so their share rises from 1/256 towards a quarter.
  EXPECT(16U * lns.stats.dive_fails > lns.stats.fails);
  EXPECT(4U * lns.stats.dive_fails < lns.stats.fails + (4U * with_restarts(true).lns_fails));
  EXPECT_EQ(complete.stats.dive_fails, 0U);

  // With the optimum as a floor, the first solution is optimal: no dive can improve on it, so dives keep their
  // starting share, 1/256 of the failures (plus the last dive, which may overrun it).
  std::vector<item>  floored;
  csp::solve_options options {with_restarts(true)};
  options.restart_scale = 1;
  const csp::result stale    {csp::solve(knapsack(floored, complete.objective), options)};
  EXPECT(stale.status == csp::status::optimal);
  EXPECT(stale.stats.dives > 0U);
  EXPECT(255U * stale.stats.dive_fails <= stale.stats.fails - stale.stats.dive_fails + (255U * options.lns_fails));
}

TEST(csp_lns_needs_restarts_and_learning)
{
  std::vector<item>  items;
  const csp::model   m       {knapsack(items)};
  csp::solve_options options {with_restarts(true)};
  options.restarts = false; // no restart, no dive: the plain branch and bound
  const csp::result plain    {csp::solve(m, options)};
  EXPECT(plain.status == csp::status::optimal);
  EXPECT_EQ(plain.stats.dives, 0U);

  csp::model small;
  const var  x               {small.int_var(0, 3)};
  const var  y               {small.int_var(0, 3)};
  small.add(x + y <= 4);
  const csp::enumeration all {csp::solve_all(small, with_restarts(true))}; // an enumeration learns nothing
  EXPECT(all.exhausted);
  EXPECT_EQ(all.solutions.size(), 13U);

  options.lns_fails = 0;
  EXPECT_THROWS((void)csp::solve(m, options), std::invalid_argument);
}

TEST(csp_lns_agrees_with_the_complete_search)
{
  // Random optimisation models that need search (linear <= and !=, all_different, times, abs, reified !=; some
  // domains with holes), solved without large neighbourhood search and with dives after every restart (one failure
  // per Luby unit), under three value orders. Both searches are complete, so they agree; most runs dive.
  std::uint64_t runs_with_dives {0};
  for (std::uint64_t seed {1}; seed <= 300; ++seed) {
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
    csp::solve_options plain;
    plain.variables = csp::variable_selection::dom_wdeg;
    const csp::result complete {csp::solve(m, plain)};
    for (const csp::value_selection order :
         {csp::value_selection::min, csp::value_selection::random, csp::value_selection::median}) {
      csp::solve_options options {plain};
      options.values        = order;
      options.restarts      = true;
      options.restart_scale = 1;
      options.lns           = true;
      options.lns_fails     = static_cast<std::uint64_t>(draw(1, 8));
      options.seed          = seed;
      const csp::result r {csp::solve(m, options)};
      EXPECT(r.status == complete.status);
      if (complete.status == csp::status::optimal) {
        EXPECT_EQ(r.objective, complete.objective);
      }
      if (r.stats.dives > 0U) {
        ++runs_with_dives;
      }
    }
  }
  EXPECT(runs_with_dives > 300U);
}
