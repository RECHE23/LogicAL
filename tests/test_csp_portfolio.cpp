// logical::csp's parallel portfolio, and the outside bound it shares between searches (`searcher::improve_on`).
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/core/random.hpp>
#include <logical/csp/csp.hpp>

#include "csp_random_models.hpp"

namespace {

  namespace csp = logical::csp;
  using csp::var;

  // A 0-1 knapsack of 16 items from a fixed seed, its value maximised (or its weight left over minimised): enough
  // search that restarts, dives and exchanges of the bound happen before the proof.
  struct knapsack_model
  {
    csp::model       m;
    std::vector<var> x;
    std::vector<int> weight;
    std::vector<int> value;
  };

  knapsack_model knapsack(bool maximise)
  {
    knapsack_model      k;
    logical::splitmix64 random {11};
    csp::linear_expr    weight;
    csp::linear_expr    value;
    for (int i {0}; i < 16; ++i) {
      k.x.push_back(k.m.bool_var());
      k.weight.push_back(static_cast<int>(20 + random.below(60)));
      k.value.push_back(static_cast<int>(10 + random.below(90)));
      weight = weight + k.weight.back() * k.x.back();
      value  = value + k.value.back() * k.x.back();
    }
    k.m.add(weight <= 300);
    if (maximise) {
      k.m.maximize(value);
    }
    else {
      k.m.minimize(300 - weight); // the capacity left over
    }
    return k;
  }

  csp::solve_options restarting()
  {
    csp::solve_options o;
    o.variables     = csp::variable_selection::dom_wdeg;
    o.restarts      = true;
    o.restart_scale = 4;
    o.lns           = true;
    o.lns_fails     = 6;
    return o;
  }
} // namespace

TEST(csp_searcher_improve_on)
{
  for (const bool maximise : {true, false}) {
    knapsack_model    k         {knapsack(maximise)};
    const csp::result plain     {csp::solve(k.m, restarting())};
    EXPECT(plain.status == csp::status::optimal);
    const std::int64_t best     {plain.objective};
    const std::int64_t beyond   {maximise ? best + 1 : best - 1};
    const std::int64_t short_of {maximise ? best - 1 : best + 1};

    // A bound past the optimum: no solution beats it.
    csp::searcher past {k.m, restarting()};
    past.improve_on(beyond);
    EXPECT(past.run() == csp::status::unsatisfiable);

    // The optimum itself: the search proves that nothing beats it, without a solution of its own.
    csp::searcher at {k.m, restarting()};
    at.improve_on(best);
    at.improve_on(short_of); // looser than the bound it has: ignored
    EXPECT(at.run() == csp::status::unsatisfiable);
    EXPECT(at.best().values.empty());

    // Short of the optimum: the search still finds it, and proves it.
    csp::searcher near {k.m, restarting()};
    near.improve_on(short_of);
    EXPECT(near.run() == csp::status::optimal);
    EXPECT_EQ(near.best().objective, best);
    near.improve_on(beyond); // the search is over: ignored
    EXPECT(near.best().status == csp::status::optimal);

    // A bound given mid-search, beyond the search's own best but short of the optimum.
    csp::searcher mid {k.m, restarting()};
    (void)mid.run(3);
    mid.improve_on(short_of);
    EXPECT(mid.run() == csp::status::optimal);
    EXPECT_EQ(mid.best().objective, best);
  }

  // With the solution that reached the bound: the search takes it as its best (dives, values tried first), with
  // activity-based search and LNS or with neither.
  for (const bool maximise : {true, false}) {
    knapsack_model     k     {knapsack(maximise)};
    const csp::result  plain {csp::solve(k.m, restarting())};
    csp::solve_options plain_options;
    plain_options.restarts = true;
    for (const csp::solve_options& o : {restarting(), plain_options}) {
      csp::searcher with {k.m, o};
      with.improve_on(plain.objective, plain.values);
      EXPECT(with.run() == csp::status::unsatisfiable);
    }
    csp::searcher wrong {k.m, restarting()};
    EXPECT_THROWS(wrong.improve_on(plain.objective, {1, 2}), std::invalid_argument);
  }

  // A search with a solution of its own, then a better bound from elsewhere: exhausted, it reports that nothing
  // beats the bound, not its own solution as optimal.
  {
    knapsack_model    k     {knapsack(true)};
    const csp::result plain {csp::solve(k.m, restarting())};
    csp::searcher     own   {k.m, restarting()};
    while (own.best().status != csp::status::satisfiable) {
      (void)own.run(1);
    }
    EXPECT(own.best().objective < plain.objective);
    own.improve_on(plain.objective);
    EXPECT(own.run() == csp::status::unsatisfiable);
    EXPECT(!own.best().values.empty());
  }

  // Values for a model whose propagation merges variables (x == y): only a class's representative takes its value.
  {
    csp::model m;
    const var  a {m.int_var(0, 9)};
    const var  b {m.int_var(0, 9)};
    const var  c {m.int_var(0, 9)};
    m.add(a == b);
    m.add(a + c >= 7);
    m.minimize(a + 2 * c);
    const csp::result plain {csp::solve(m, restarting())};
    EXPECT(plain.status == csp::status::optimal);
    csp::searcher merged    {m, restarting()};
    merged.improve_on(plain.objective, plain.values);
    EXPECT(merged.run() == csp::status::unsatisfiable);
  }

  // Without an objective, a bound means nothing.
  csp::model    m;
  const var     x {m.int_var(0, 3)};
  csp::searcher s {m};
  s.improve_on(-5);
  EXPECT(s.run() == csp::status::satisfiable);
  EXPECT(s.best().value(x) >= 0);
}

TEST(csp_portfolio_proves_the_optimum)
{
  for (const bool maximise : {true, false}) {
    knapsack_model    k     {knapsack(maximise)};
    const csp::result plain {csp::solve(k.m, restarting())};
    for (const std::size_t threads : {std::size_t {1}, std::size_t {4}}) {
      csp::portfolio_options options;
      options.threads     = threads;
      options.base        = restarting();
      options.slice_nodes = 8;
      csp::portfolio            p {k.m, options};
      EXPECT_EQ(p.size(), threads);
      std::mutex                seen_lock;
      std::vector<std::int64_t> seen;
      const csp::result         r {p.solve(nullptr, [&](const csp::result& s) {
                                             const std::scoped_lock lock {seen_lock};
                                             EXPECT(s.status == csp::status::satisfiable);
                                             seen.push_back(s.objective);
                                           })};
      EXPECT(r.status == csp::status::optimal);
      EXPECT_EQ(r.objective, plain.objective);
      std::int64_t weight {0};
      std::int64_t value  {0};
      for (std::size_t i {0}; i < k.x.size(); ++i) {
        weight += k.weight[i] * r.value(k.x[i]);
        value  += k.value[i] * r.value(k.x[i]);
      }
      EXPECT(weight <= 300);
      EXPECT_EQ(maximise ? value : 300 - weight, r.objective);
      EXPECT(!seen.empty());
      EXPECT_EQ(seen.back(), r.objective);
      for (std::size_t i {1}; i < seen.size(); ++i) { // each one better than the last
        EXPECT(maximise ? seen[i] > seen[i - 1] : seen[i] < seen[i - 1]);
      }
      EXPECT(r.stats.nodes > 0U);
      EXPECT(r.stats.solutions >= seen.size());
    }
  }
}

TEST(csp_portfolio_satisfaction_and_unsatisfiable)
{
  csp::model                queens;
  std::vector<var>          q;
  std::vector<std::int64_t> up;
  std::vector<std::int64_t> down;
  for (int i {0}; i < 12; ++i) {
    q.push_back(queens.int_var(0, 11));
    up.push_back(i);
    down.push_back(-i);
  }
  queens.all_different(q);
  queens.all_different(q, up);
  queens.all_different(q, down);
  csp::portfolio_options options;
  options.threads     = 3;
  options.base        = restarting();
  options.slice_nodes = 1;                                        // the first solution takes several slices
  const csp::result r {csp::portfolio {queens, options}.solve()}; // no callback
  EXPECT(r.status == csp::status::satisfiable);
  for (std::size_t i {0}; i < q.size(); ++i) {
    for (std::size_t j {i + 1}; j < q.size(); ++j) {
      const auto gap {static_cast<std::int64_t>(j - i)};
      EXPECT(r.value(q[i]) != r.value(q[j]));
      EXPECT(r.value(q[i]) - r.value(q[j]) != gap);
      EXPECT(r.value(q[j]) - r.value(q[i]) != gap);
    }
  }

  csp::model none;
  const var  x {none.int_var(0, 5)};
  const var  y {none.int_var(0, 5)};
  none.add(x + y >= 11);
  none.add(x != y);
  none.minimize(x);
  options.members = {restarting(), csp::solve_options {}};
  csp::portfolio listed {none, options};
  EXPECT_EQ(listed.size(), 2U);
  EXPECT(listed.solve().status == csp::status::unsatisfiable);
}

TEST(csp_portfolio_stops_and_budgets)
{
  knapsack_model         k {knapsack(true)};
  csp::portfolio_options options;
  options.threads = 1;
  options.base    = restarting();

  // Stopped before it starts: no answer.
  const std::atomic<bool> raised  {true};
  const csp::result       stopped {csp::portfolio {k.m, options}.solve(&raised)};
  EXPECT(stopped.status == csp::status::unknown);
  EXPECT(stopped.values.empty());

  // Out of failures with a solution, then without one.
  options.base.max_fails = 40;
  const csp::result some {csp::portfolio {k.m, options}.solve()};
  EXPECT(some.status == csp::status::satisfiable);
  EXPECT(!some.values.empty());
  options.base.max_fails = 0;
  options.threads        = 2;
  const csp::result nothing {csp::portfolio {k.m, options}.solve()};
  EXPECT(nothing.status == csp::status::unknown);
}

TEST(csp_portfolio_members_and_errors)
{
  csp::solve_options base {restarting()};
  base.seed          = 5;
  base.restart_scale = 100;
  const csp::solve_options m0 {csp::portfolio::member_options(base, 0)};
  const csp::solve_options m1 {csp::portfolio::member_options(base, 1)};
  const csp::solve_options m2 {csp::portfolio::member_options(base, 2)};
  const csp::solve_options m3 {csp::portfolio::member_options(base, 3)};
  const csp::solve_options m4 {csp::portfolio::member_options(base, 4)};
  EXPECT_EQ(m0.seed, 5U);
  EXPECT_EQ(m0.restart_scale, 100U);
  EXPECT_EQ(m1.seed, 6U);
  EXPECT_EQ(m1.restart_scale, 1000U);
  EXPECT(m2.values == csp::value_selection::random);
  EXPECT_EQ(m2.restart_scale, 100U);
  EXPECT_EQ(m3.restart_scale, 10U);
  EXPECT_EQ(m4.seed, 9U);
  EXPECT_EQ(m4.restart_scale, 100U);
  EXPECT(m4.values == base.values);
  base.restart_scale = csp::unlimited;
  EXPECT_EQ(csp::portfolio::member_options(base, 1).restart_scale, csp::unlimited);
  base.restart_scale = 5;
  EXPECT_EQ(csp::portfolio::member_options(base, 3).restart_scale, 1U);

  csp::model             m;
  (void)m.int_var(0, 1);
  csp::portfolio_options options;
  EXPECT((csp::portfolio {m, options}.size() >= 1U)); // the hardware's count, clamped
  options.slice_nodes = 0;
  EXPECT_THROWS(((void)csp::portfolio(m, options)), std::invalid_argument);
  options.slice_nodes        = 1;
  options.base.restart_scale = 0;
  EXPECT_THROWS(((void)csp::portfolio(m, options)), std::invalid_argument);
  options.base.restart_scale = 1;
  options.base.lns_fails     = 0;
  EXPECT_THROWS(((void)csp::portfolio(m, options)), std::invalid_argument);
}

TEST(csp_portfolio_member_behind_the_best)
{
  // A member whose solutions do not beat the portfolio's best (known before it starts): it publishes none of them,
  // bounds itself by that best after its first slice, and its exhausted search proves the best optimal.
  for (const bool maximise : {true, false}) {
    knapsack_model                  k     {knapsack(maximise)};
    const csp::result               plain {csp::solve(k.m, restarting())};
    csp::detail::portfolio_state    state;
    state.best        = plain;
    state.best.status = csp::status::satisfiable;
    state.stats.resize(1);
    std::size_t calls {0};
    EXPECT(csp::detail::run_portfolio_member(k.m, restarting(), 1000, nullptr, state, 0,
                                             [&](const csp::result&) { ++calls; }));
    EXPECT_EQ(calls, 0U);
    EXPECT(state.answer == csp::status::optimal);
    EXPECT_EQ(state.best.objective, plain.objective);
    EXPECT(state.best.values == plain.values);
    EXPECT(state.stats[0].solutions > 0U);
  }
}

TEST(csp_portfolio_agrees_with_the_complete_search)
{
  // The random models of the large neighbourhood search's test, solved by one complete search and by a portfolio of
  // three (exchanging the best objective every 4 decisions): the same status and optimum.
  for (std::uint64_t seed {1}; seed <= 120; ++seed) {
    const csp::model   m {logical_tests::random_optimisation_model(seed)};
    csp::solve_options plain;
    plain.variables = csp::variable_selection::dom_wdeg;
    const csp::result      complete {csp::solve(m, plain)};
    csp::portfolio_options options;
    options.threads            = 3;
    options.slice_nodes        = 4;
    options.base               = plain;
    options.base.restarts      = true;
    options.base.restart_scale = 2;
    options.base.lns           = true;
    options.base.lns_fails     = 4;
    options.base.seed          = seed;
    const csp::result r {csp::portfolio {m, options}.solve()};
    EXPECT(r.status == complete.status);
    if (complete.status == csp::status::optimal) {
      EXPECT_EQ(r.objective, complete.objective);
    }
  }
}
