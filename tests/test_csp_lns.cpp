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
