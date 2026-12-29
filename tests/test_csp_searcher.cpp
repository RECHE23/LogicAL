// logical::csp's resumable search: a solve or an enumeration run in slices of nodes reaches the same answer, the same
// solutions and the same statistics as in one call, carries its incumbent across slices, and reports when it is
// finished; plus clauses on two watched literals checked against brute force, and Régin's two value numberings.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/core/random.hpp>
#include <logical/csp/csp.hpp>

namespace {

  namespace csp = logical::csp;
  using csp::var;

  // Golomb ruler of 5 marks, minimised: an optimisation with several improving solutions.
  csp::model golomb5()
  {
    csp::model       m;
    std::vector<var> mark {m.int_var(0, 0)};
    for (int i {1}; i < 5; ++i) {
      mark.push_back(m.int_var(1, 20));
    }
    std::vector<var> diffs;
    for (std::size_t i {0}; i < mark.size(); ++i) {
      for (std::size_t j {i + 1}; j < mark.size(); ++j) {
        diffs.push_back(m.int_var(1, 20));
        m.add(diffs.back() == mark[j] - mark[i]);
      }
      if (i + 1 < mark.size()) {
        m.add(mark[i] < mark[i + 1]);
      }
    }
    m.all_different(diffs);
    m.minimize(mark.back());
    return m;
  }

  csp::model queens(int n)
  {
    csp::model                m;
    std::vector<var>          q;
    std::vector<std::int64_t> up;
    std::vector<std::int64_t> down;
    for (int i {0}; i < n; ++i) {
      q.push_back(m.int_var(0, n - 1));
      up.push_back(i);
      down.push_back(-i);
    }
    m.all_different(q);
    m.all_different(q, up);
    m.all_different(q, down);
    return m;
  }

  // A random CNF over `n` Booleans, `count` clauses of 1 to 4 literals, variables repeated now and then.
  struct cnf
  {
    std::vector<std::vector<std::int64_t>> clauses; // DIMACS-like: +(x+1) or -(x+1)
  };

  cnf random_cnf(std::uint64_t seed,
                 int           n,
                 int           count)
  {
    logical::splitmix64 random {seed};
    cnf                 f;
    for (int c {0}; c < count; ++c) {
      std::vector<std::int64_t> clause;
      const auto                k {1 + random.below(4)};
      for (std::uint64_t i {0}; i < k; ++i) {
        const auto x {static_cast<std::int64_t>(random.below(static_cast<std::uint64_t>(n))) + 1};
        clause.push_back((random.next() & 1U) != 0 ? x : -x);
      }
      f.clauses.push_back(clause);
    }
    return f;
  }

  std::size_t brute_count(const cnf& f,
                          int        n)
  {
    std::size_t count {0};
    for (std::uint32_t bits {0}; bits < (1U << static_cast < unsigned > (n)); ++bits) {
      bool ok {true};
      for (const auto& clause : f.clauses) {
        bool any {false};
        for (const std::int64_t l : clause) {
          const bool value {((bits >> static_cast<unsigned>((l > 0 ? l : -l) - 1)) & 1U) != 0};
          any = any || (value == (l > 0));
        }
        ok = ok && any;
      }
      count += ok ? 1 : 0;
    }
    return count;
  }
} // namespace

TEST(csp_searcher_slices_match_one_call)
{
  const csp::model  m     {golomb5()};
  const csp::result whole {csp::solve(m)};
  EXPECT(whole.status == csp::status::optimal);
  EXPECT_EQ(whole.objective, 11);
  csp::searcher s              {m};
  bool          incumbent_seen {false};
  std::size_t   slices         {0};
  while (!s.finished()) {
    const csp::status st {s.run(1)};
    ++slices;
    if (!s.finished() && st == csp::status::satisfiable) {
      incumbent_seen = true; // a solution kept across slices, not yet proven optimal
      EXPECT(s.best().objective >= 11);
    }
  }
  EXPECT(incumbent_seen);
  EXPECT(slices > 1);
  EXPECT(s.best().status == csp::status::optimal);
  EXPECT_EQ(s.best().objective, 11);
  EXPECT(s.best().values == whole.values);
  EXPECT_EQ(s.stats().nodes, whole.stats.nodes);
  EXPECT_EQ(s.best().stats.nodes, whole.stats.nodes);
  EXPECT(s.run(5) == csp::status::optimal); // finished: the answer stays
  EXPECT_EQ(csp::detail::objective_value(m, whole.values), 11);
  EXPECT_THROWS((void)s.next_solution(), std::invalid_argument);
}

TEST(csp_searcher_each_solution)
{
  // With `each_solution`, a call returns after each better solution: one solution more per call until the proof,
  // the same solutions and the same search as without it. A satisfaction search stops at its first solution anyway.
  const csp::model  m     {golomb5()};
  const csp::result whole {csp::solve(m)};
  csp::searcher     s     {m};
  std::uint64_t     calls {0};
  while (!s.finished()) {
    const csp::status st {s.run(csp::unlimited, nullptr, true)};
    ++calls;
    if (!s.finished()) {
      EXPECT(st == csp::status::satisfiable);
      EXPECT_EQ(s.best().stats.solutions, calls);
    }
  }
  EXPECT_EQ(calls, whole.stats.solutions + 1U); // the last call proves the optimum
  EXPECT(s.best().status == csp::status::optimal);
  EXPECT(s.best().values == whole.values);
  EXPECT_EQ(s.stats().nodes, whole.stats.nodes);
  csp::model     sat;
  const var      x {sat.int_var(0, 3)};
  csp::searcher  t {sat};
  EXPECT(t.run(csp::unlimited, nullptr, true) == csp::status::satisfiable);
  EXPECT(t.finished());
  EXPECT_EQ(t.best().value(x), 0);
}

TEST(csp_searcher_slice_bounds_an_optimisation)
{
  // A better solution comes every few decisions: a call still makes at most the decisions of its slice.
  csp::model       m;
  std::vector<var> x;
  for (int i {0}; i < 5; ++i) {
    x.push_back(m.int_var(0, 9));
  }
  m.add(x[3] + x[4] <= 12);
  m.maximize((x[0] * 10000) + (x[1] * 1000) + (x[2] * 100) + (x[3] * 10) + x[4]);
  csp::searcher s {m};
  for (int call {0}; call < 50 && !s.finished(); ++call) {
    const std::uint64_t before {s.stats().nodes};
    (void)s.run(100);
    EXPECT(s.stats().nodes - before <= 100U);
  }
  EXPECT(s.best().stats.solutions > 1U);
}

TEST(csp_searcher_pauses_and_limits)
{
  // A satisfaction search paused before any solution, then finished.
  csp::searcher s {queens(12)};
  EXPECT(s.run(0) == csp::status::unknown);
  EXPECT(!s.finished());
  EXPECT(s.run(2) == csp::status::unknown);
  EXPECT(!s.finished());
  EXPECT(s.run(csp::unlimited - 1) == csp::status::satisfiable); // a slice end past the counter's range
  EXPECT(s.finished());
  // A global budget ends the search: finished, unknown.
  csp::solve_options options;
  options.max_nodes = 3;
  csp::searcher limited {queens(12), options};
  EXPECT(limited.run(1) == csp::status::unknown);
  EXPECT(!limited.finished());
  EXPECT(limited.run() == csp::status::unknown);
  EXPECT(limited.finished());
  // Restarts, in slices.
  options               = {};
  options.restarts      = true;
  options.restart_scale = 1;
  options.values        = csp::value_selection::random;
  csp::searcher restarting {queens(16), options};
  while (!restarting.finished()) {
    (void)restarting.run(3);
  }
  EXPECT(restarting.best().status == csp::status::satisfiable);
  EXPECT(restarting.stats().restarts > 0);
  // Stop flag pauses search cleanly.
  std::atomic<bool> stop_now {true};
  csp::searcher     stopped  {queens(12)};
  EXPECT(stopped.run(csp::unlimited, &stop_now) == csp::status::unknown);
  EXPECT(!stopped.finished());
}

TEST(csp_searcher_enumeration_in_slices)
{
  const csp::model       m                 {queens(7)};
  const csp::enumeration whole             {csp::solve_all(m)};
  EXPECT_EQ(whole.solutions.size(), 40);
  csp::searcher                          s {m, {}, csp::search_goal::enumerate};
  std::vector<std::vector<std::int64_t>> found;
  while (!s.finished()) {
    if (s.next_solution(1) == csp::status::satisfiable) {
      found.push_back(s.solution());
    }
  }
  EXPECT(found == whole.solutions);
  EXPECT(s.exhausted());
  EXPECT(s.next_solution() == csp::status::unsatisfiable);
  EXPECT_THROWS((void)s.run(), std::invalid_argument);
  // max_solutions, then a node budget.
  csp::solve_options options;
  options.max_solutions = 2;
  csp::searcher two {m, options, csp::search_goal::enumerate};
  EXPECT(two.next_solution() == csp::status::satisfiable);
  EXPECT(two.next_solution() == csp::status::satisfiable);
  EXPECT(two.next_solution() == csp::status::unknown);
  EXPECT(two.finished());
  EXPECT(!two.exhausted());
  EXPECT(two.next_solution() == csp::status::unknown);
  options               = {};
  options.max_nodes     = 2;
  csp::searcher budget {m, options, csp::search_goal::enumerate};
  while (budget.next_solution() == csp::status::satisfiable) {}
  EXPECT(budget.finished());
  EXPECT(!budget.exhausted());
}

TEST(csp_clauses_two_watched_literals)
{
  for (std::uint64_t seed {0}; seed < 40; ++seed) {
    const int        n {static_cast<int>(3 + (seed % 6))};
    const cnf        f {random_cnf(seed, n, static_cast<int>(2 + (seed % 14)))};
    csp::model       m;
    std::vector<var> b;
    for (int i {0}; i < n; ++i) {
      b.push_back(m.bool_var());
    }
    for (const auto& clause : f.clauses) {
      std::vector<var> pos;
      std::vector<var> neg;
      for (const std::int64_t l : clause) {
        (l > 0 ? pos : neg).push_back(b[static_cast<std::size_t>((l > 0 ? l : -l) - 1)]);
      }
      m.clause(pos, neg);
    }
    csp::solve_options options;
    options.variables = seed % 2 == 0 ? csp::variable_selection::input_order : csp::variable_selection::dom_wdeg;
    options.values    = seed % 3 == 0 ? csp::value_selection::max : csp::value_selection::min;
    EXPECT_EQ(csp::solve_all(m, options).solutions.size(), brute_count(f, n));
  }
  // Watches moving to a true literal, then to the last open one (unit), then a conflict.
  csp::model m;
  const var  a {m.bool_var()};
  const var  c {m.bool_var()};
  const var  d {m.bool_var()};
  const var  e {m.bool_var()};
  m.clause({a, c, d, e}, {});
  m.add(a == 0);
  m.add(c == 0);
  m.add(d == 0); // e = 1 by the clause
  EXPECT(csp::propagate(m) == (std::vector<std::vector<std::int64_t>> {{0}, {0}, {0}, {1}}));
  m.add(e == 0);
  EXPECT(!csp::propagate(m).has_value());
  csp::model t;
  const var  x {t.bool_var()};
  const var  y {t.bool_var()};
  t.clause({x, y}, {});
  t.add(x == 0);
  t.add(y == 1); // the watch on x moves nowhere: y is true
  EXPECT(csp::propagate(t).has_value());
}

TEST(csp_regin_value_numberings)
{
  // Offsets far apart: the values are too sparse for a table, and are sorted instead; the answers agree.
  csp::model       sparse;
  csp::model       dense;
  std::vector<var> xs;
  std::vector<var> ys;
  for (int i {0}; i < 5; ++i) {
    xs.push_back(sparse.int_var(0, 4));
    ys.push_back(dense.int_var(0, 4));
  }
  sparse.all_different(xs, {0, 1000, 2000, 3000, 4000});
  sparse.all_different({xs[0], xs[1], xs[2]}, {0, 0, 0});
  dense.all_different({ys[0], ys[1], ys[2]}, {0, 0, 0});
  EXPECT_EQ(csp::solve_all(sparse).solutions.size(), csp::solve_all(dense).solutions.size());
  EXPECT_EQ(csp::solve_all(dense).solutions.size(), 60 * 25);
  csp::model none; // all_different over no variable holds
  none.all_different({});
  EXPECT(csp::solve(none).status == csp::status::satisfiable);
}
