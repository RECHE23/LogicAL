/*
   A stop flag, set by another thread, makes a running search return at its next poll; the search then resumes where
   it stopped. Here the flag is set before the call, so each search stops at its first poll.
 */

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <sciforge/test/framework.hpp>
#include <logical/core/stop.hpp>
#include <logical/csp/csp.hpp>
#include <logical/logic/datalog.hpp>
#include <logical/logic/sld.hpp>
#include <logical/sat/generators.hpp>
#include <logical/sat/solver.hpp>

namespace {

  namespace csp   = logical::csp;
  namespace logic = logical::logic;
  namespace sat   = logical::sat;

  csp::model queens(int n)
  {
    csp::model                m;
    std::vector<csp::var>     q;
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
} // namespace

TEST(stop_flag_reading)
{
  static_assert(!logical::stop_requested(nullptr));
  std::atomic<bool> flag {false};
  EXPECT(!logical::stop_requested(&flag));
  flag = true;
  EXPECT(logical::stop_requested(&flag));
}

TEST(stop_flag_sat)
{
  // PHP(9, 8) takes far more conflicts than one poll interval.
  sat::solver s;
  s.add_cnf(sat::pigeonhole(9, 8));
  std::atomic<bool> flag {true};
  EXPECT(s.solve({}, sat::unlimited, &flag) == sat::status::unknown);
  EXPECT(s.solve({}) == sat::status::unsatisfiable);
}

TEST(stop_flag_sat_polls_between_decisions)
{
  // A chain of binary clauses is satisfied by decisions alone, without a conflict to poll at.
  sat::solver_options options {};
  options.preprocess = false;
  sat::solver         s       {options};
  for (std::uint32_t v {0}; v + 1U < 2U * logical::stop_poll_interval; ++v) {
    s.add_clause({sat::literal::negative(v), sat::literal::negative(v + 1U)});
  }
  std::atomic<bool> flag {true};
  EXPECT(s.solve({}, sat::unlimited, &flag) == sat::status::unknown);
  EXPECT_EQ(s.stats().conflicts, 0U);
  EXPECT(s.solve({}) == sat::status::satisfiable);
}

TEST(stop_flag_csp)
{
  const csp::model  m    {queens(10)};
  csp::searcher     s    {m};
  std::atomic<bool> flag {true};
  EXPECT(s.run(csp::unlimited, &flag) == csp::status::unknown);
  EXPECT(s.run() == csp::status::satisfiable);
}

TEST(stop_flag_sld)
{
  const logic::program p    {"nat(0). nat(s(X)) :- nat(X)."};
  logic::sld_engine    e    {p, "nat(s(s(X)))"};
  std::atomic<bool>    flag {true};
  EXPECT(!e.next(logic::sld_options {}.max_inferences, &flag).has_value());
  EXPECT(e.status() == logic::sld_status::paused);
  EXPECT(e.next().has_value());
}

TEST(stop_flag_datalog)
{
  std::string text;
  for (int k {0}; k < 20; ++k) {
    text += "e(" + std::to_string(k) + ", " + std::to_string(k + 1) + ").\n";
  }
  text += "p(X, Y) :- e(X, Y). p(X, Y) :- p(X, Z), e(Z, Y).";
  logic::datalog    d    {text};
  std::atomic<bool> flag {true};
  EXPECT(!d.evaluate(1000, &flag));
  EXPECT(!d.evaluated());
  EXPECT(d.evaluate(1000));
}
