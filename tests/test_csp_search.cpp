// logical::csp's search: every variable and value heuristic, Luby restarts, the node and failure budgets, branch and
// bound (minimise, maximise, proven or not), the enumeration of all solutions with and without a limit, the
// statistics, and the errors of the entry points.
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/csp/csp.hpp>

namespace {

  namespace csp = logical::csp;
  using csp::var;

  using values = std::vector<std::int64_t>;

  struct queens_model
  {
    csp::model       m;
    std::vector<var> q;
  };

  queens_model queens(int              n,
                      csp::consistency level)
  {
    queens_model              out;
    std::vector<std::int64_t> up;
    std::vector<std::int64_t> down;
    for (int i {0}; i < n; ++i) {
      out.q.push_back(out.m.int_var(0, n - 1));
      up.push_back(i);
      down.push_back(-i);
    }
    out.m.all_different(out.q, level);
    out.m.all_different(out.q, up, level);
    out.m.all_different(out.q, down, level);
    return out;
  }

  bool is_queens_solution(const std::vector<std::int64_t>& v)
  {
    for (std::size_t i {0}; i < v.size(); ++i) {
      for (std::size_t j {i + 1}; j < v.size(); ++j) {
        const auto gap {static_cast<std::int64_t>(j - i)};
        if (v[i] == v[j] || v[i] - v[j] == gap || v[j] - v[i] == gap) {
          return false;
        }
      }
    }
    return true;
  }

  constexpr bool luby_prefix()
  {
    const std::uint64_t expected[] {1, 1, 2, 1, 1, 2, 4, 1, 1, 2, 1, 1, 2, 4, 8, 1};
    for (std::uint64_t i {0}; i < 16; ++i) {
      if (csp::detail::luby(i) != expected[i]) {
        return false;
      }
    }
    return true;
  }

  static_assert(luby_prefix());
} // namespace

TEST(csp_search_heuristics)
{
  for (const auto vars : {csp::variable_selection::input_order, csp::variable_selection::first_fail,
                          csp::variable_selection::dom_wdeg}) {
    for (const auto vals : {csp::value_selection::min, csp::value_selection::max, csp::value_selection::split,
                            csp::value_selection::random}) {
      for (const bool restarts : {false, true}) {
        csp::solve_options options;
        options.variables     = vars;
        options.values        = vals;
        options.restarts      = restarts;
        options.restart_scale = 1;
        options.seed          = 7;
        const auto        qm {queens(10, csp::consistency::value)};
        const csp::result r  {csp::solve(qm.m, options)};
        EXPECT(r.status == csp::status::satisfiable);
        EXPECT(is_queens_solution(r.values));
        EXPECT(r.stats.nodes > 0);
        EXPECT(r.stats.propagations > 0);
        EXPECT_EQ(r.stats.solutions, 1);
        const auto all {csp::solve_all(queens(6, csp::consistency::domain).m, options)};
        EXPECT_EQ(all.solutions.size(), 4);
        EXPECT(all.exhausted);
      }
    }
  }
}

TEST(csp_search_restarts_count)
{
  csp::solve_options options;
  options.restarts      = true;
  options.restart_scale = 1;
  options.variables     = csp::variable_selection::dom_wdeg;
  options.values        = csp::value_selection::random;
  const csp::result r {csp::solve(queens(14, csp::consistency::value).m, options)};
  EXPECT(r.status == csp::status::satisfiable);
  EXPECT(r.stats.restarts > 0);
  EXPECT(r.stats.max_depth > 0);
  // An unsatisfiable model refuted across restarts: the root eventually fails.
  const csp::result u {csp::solve(queens(3, csp::consistency::value).m, options)};
  EXPECT(u.status == csp::status::unsatisfiable);
}

TEST(csp_search_unconstrained_variable)
{
  // dom/wdeg on a variable no constraint watches (weighted degree taken as 1).
  csp::model m;
  const var  free_var {m.int_var(0, 3)};
  const var  x        {m.int_var(0, 3)};
  const var  y        {m.int_var(0, 3)};
  m.add(x + y == 5);
  csp::solve_options options;
  options.variables = csp::variable_selection::dom_wdeg;
  const auto all {csp::solve_all(m, options)};
  EXPECT_EQ(all.solutions.size(), 8); // (2, 3) and (3, 2), times four values of the free variable
  EXPECT(all.solutions.front()[free_var.id] >= 0);
}

TEST(csp_search_budgets)
{
  csp::solve_options options;
  options.max_nodes = 0;
  const auto        qm {queens(8, csp::consistency::value)};
  const csp::result r  {csp::solve(qm.m, options)};
  EXPECT(r.status == csp::status::unknown);
  EXPECT(r.values.empty());
  EXPECT_THROWS((void)r.value(qm.q[0]), std::out_of_range);
  options.max_nodes = csp::unlimited;
  options.max_fails = 1;
  options.variables = csp::variable_selection::input_order;
  const csp::result f {csp::solve(queens(12, csp::consistency::value).m, options)};
  EXPECT(f.status == csp::status::unknown);
  EXPECT_EQ(f.stats.fails, 1);
  csp::solve_options bad;
  bad.restart_scale = 0;
  EXPECT_THROWS((void)csp::solve(qm.m, bad), std::invalid_argument);
}

TEST(csp_search_statuses)
{
  {
    // Solved by propagation alone: a solution with no decision.
    csp::model m;
    const var  x        {m.int_var(0, 3)};
    m.add(x >= 3);
    const csp::result r {csp::solve(m)};
    EXPECT(r.status == csp::status::satisfiable);
    EXPECT_EQ(r.value(x), 3);
    EXPECT_EQ(r.stats.nodes, 0);
    EXPECT_THROWS((void)r.value(var {1}), std::out_of_range);
    const auto all {csp::solve_all(m)};
    EXPECT_EQ(all.solutions.size(), 1);
    EXPECT(all.exhausted);
    EXPECT(all.status == csp::status::satisfiable);
  }
  {
    csp::model m;
    const var  x {m.int_var(0, 3)};
    m.add(x >= 4);
    EXPECT(csp::solve(m).status == csp::status::unsatisfiable);
    const auto all {csp::solve_all(m)};
    EXPECT(all.status == csp::status::unsatisfiable);
    EXPECT(all.exhausted);
    EXPECT(!csp::propagate(m).has_value());
  }
  {
    // Unsatisfiable after search: pigeonhole by value elimination.
    csp::model             m;
    std::vector<var>       xs;
    for (int i {0}; i < 5; ++i) {
      xs.push_back(m.int_var(0, 3));
    }
    m.all_different(xs, csp::consistency::value);
    const csp::result r {csp::solve(m)};
    EXPECT(r.status == csp::status::unsatisfiable);
    EXPECT(r.stats.fails > 0);
  }
}

TEST(csp_search_enumeration_limits)
{
  const auto         qm {queens(8, csp::consistency::domain)};
  csp::solve_options options;
  EXPECT_EQ(csp::solve_all(qm.m, options).solutions.size(), 92);
  options.max_solutions = 5;
  const auto five {csp::solve_all(qm.m, options)};
  EXPECT_EQ(five.solutions.size(), 5);
  EXPECT(!five.exhausted);
  EXPECT_EQ(five.stats.solutions, 5);
  for (const auto& s : five.solutions) {
    EXPECT(is_queens_solution(s));
  }
  options.max_solutions = 0;
  EXPECT(csp::solve_all(qm.m, options).status == csp::status::unknown);
  options.max_solutions = csp::unlimited;
  options.max_nodes     = 3;
  const auto cut {csp::solve_all(qm.m, options)};
  EXPECT(!cut.exhausted);
  EXPECT(cut.status == csp::status::unknown);
}

TEST(csp_search_optimisation)
{
  {
    // A knapsack: weights 3 4 5 9, values 4 5 6 10, capacity 13: the best value is 15 (items 1 and 3, or 0, 1, 2).
    csp::model                      m;
    const std::vector<std::int64_t> w {3, 4, 5, 9};
    const std::vector<std::int64_t> v {4, 5, 6, 10};
    csp::linear_expr                weight;
    csp::linear_expr                value;
    for (std::size_t i {0}; i < w.size(); ++i) {
      const var t {m.bool_var()};
      weight = weight + w[i] * csp::linear_expr {t};
      value  = value + v[i] * csp::linear_expr {t};
    }
    m.add(weight <= 13);
    m.maximize(value + 1);
    const csp::result r {csp::solve(m)};
    EXPECT(r.status == csp::status::optimal);
    EXPECT_EQ(r.objective, 16);
    EXPECT(r.stats.solutions >= 1);
    // Enumeration ignores the objective.
    EXPECT_EQ(csp::solve_all(m).solutions.size(), 11); // the subsets of weight at most 13
  }
  {
    csp::model m;
    const var  x {m.int_var(-5, 5)};
    const var  y {m.int_var(-5, 5)};
    m.add(x + y >= 3);
    m.minimize(2 * x + y);
    csp::solve_options options;
    options.values = csp::value_selection::max; // a poor first solution, improved
    const csp::result r {csp::solve(m, options)};
    EXPECT(r.status == csp::status::optimal);
    EXPECT_EQ(r.objective, 1);                  // y <= 5 forces x >= -2; x = -2, y = 5
    // Some budget finds a solution without proving it optimal.
    bool unproven {false};
    for (std::uint64_t budget {1}; budget < r.stats.nodes && !unproven; ++budget) {
      options.max_nodes = budget;
      const csp::result early {csp::solve(m, options)};
      unproven = early.status == csp::status::satisfiable && early.objective > 1;
    }
    EXPECT(unproven);
  }
  {
    csp::model m;
    const var  x {m.int_var(0, 3)};
    m.add(x >= 4);
    m.minimize(x);
    EXPECT(csp::solve(m).status == csp::status::unsatisfiable);
  }
  {
    // Restarts with branch and bound.
    csp::model       m;
    std::vector<var> xs;
    csp::linear_expr sum;
    for (int i {0}; i < 6; ++i) {
      xs.push_back(m.int_var(0, 9));
      sum = sum + (i + 1) * csp::linear_expr {xs.back()};
    }
    m.all_different(xs);
    m.minimize(sum);
    csp::solve_options options;
    options.restarts      = true;
    options.restart_scale = 1;
    options.values        = csp::value_selection::random;
    const csp::result r {csp::solve(m, options)};
    EXPECT(r.status == csp::status::optimal);
    EXPECT_EQ(r.objective, (1 * 5) + (2 * 4) + (3 * 3) + (4 * 2) + (5 * 1) + (6 * 0));
  }
}
