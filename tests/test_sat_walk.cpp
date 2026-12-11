// Stable-mode walk rephasing tests: ProbSAT-style walks run only at root without assumptions, update saved phases,
// stay optional, keep DRAT proofs valid, and remain deterministic under budget slices.
#include <cstdint>
#include <atomic>
#include <chrono>
#include <span>
#include <thread>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/sat/sat.hpp>

namespace {

  namespace sat = logical::sat;

  using sat::literal;

  constexpr literal pos(std::uint32_t v)
  {
    return literal::positive(v);
  }

  sat::cnf planted_sat_formula(std::uint32_t vars,
                               std::uint32_t clauses,
                               std::uint64_t seed)
  {
    std::uint64_t state {seed};
    const auto    next  {[&state] {
                           state ^= state << 7U;
                           state ^= state >> 9U;
                           return state;
                         }};
    std::vector<std::uint8_t> model(vars, 0);
    for (std::uint32_t v {0}; v < vars; ++v) {
      model[v] = static_cast<std::uint8_t>(next() & 1U);
    }
    sat::cnf formula {vars};
    for (std::uint32_t c {0}; c < clauses; ++c) {
      sat::clause clause;
      clause.reserve(3);
      std::uint32_t a {static_cast<std::uint32_t>(next() % vars)};
      std::uint32_t b {static_cast<std::uint32_t>(next() % vars)};
      while (b == a) {
        b = static_cast<std::uint32_t>(next() % vars);
      }
      std::uint32_t d {static_cast<std::uint32_t>(next() % vars)};
      while (d == a || d == b) {
        d = static_cast<std::uint32_t>(next() % vars);
      }
      clause.push_back(literal::make(a, (next() & 1U) != 0U));
      clause.push_back(literal::make(b, (next() & 1U) != 0U));
      clause.push_back(literal::make(d, (next() & 1U) != 0U));
      bool satisfied {false};
      for (const literal l : clause) {
        satisfied = satisfied || (model[l.var()] != static_cast<std::uint8_t>(l.sign()));
      }
      if (!satisfied) {
        const std::uint32_t idx {static_cast<std::uint32_t>(next() % clause.size())};
        const std::uint32_t v   {clause[idx].var()};
        clause[idx]             = literal::make(v, model[v] == 0U);
      }
      formula.add_clause(clause);
    }
    return formula;
  }

  sat::status solve_in_slices(sat::solver&                  solver,
                              std::span<const sat::literal> assumptions,
                              std::uint64_t                 budget,
                              std::uint32_t                 rounds)
  {
    sat::status answer {sat::status::unknown};
    for (std::uint32_t i {0}; i < rounds && answer == sat::status::unknown; ++i) {
      answer = solver.solve(assumptions, budget);
    }
    return answer;
  }
} // namespace

TEST(walk_rephase_can_guide_a_satisfiable_query)
{
  sat::solver_options options;
  options.preprocess    = false;
  options.inprocess     = false;
  options.modes         = true;
  options.tiers         = true;
  options.mode_interval = 8;
  sat::cnf          formula {planted_sat_formula(400, 1700, 0xC0FFEEULL)};
  sat::solver       solver  {formula, options};
  const sat::status answer  {solve_in_slices(solver, std::span<const literal> {}, 5000, 24)};
  EXPECT(answer == sat::status::satisfiable);
  EXPECT(solver.stats().walks > 0U);
  EXPECT(solver.stats().walk_flips > 0U);
  EXPECT(solver.stats().walk_warmup_props > 0U);
  EXPECT(sat::satisfies(formula, solver.model()));
}

TEST(walk_rephase_keeps_unsat_proofs_valid)
{
  sat::solver_options options;
  options.record_proof  = true;
  options.preprocess    = false;
  options.inprocess     = false;
  options.modes         = true;
  options.tiers         = true;
  options.mode_interval = 8;
  sat::cnf            formula {sat::pigeonhole(10, 9)};
  const std::uint32_t r       {formula.num_vars()};
  formula.add_clause({pos(r)});
  formula.add_clause({pos(r), pos(0)});
  formula.add_clause({~pos(r), pos(1), pos(2)});
  sat::solver       solver  {formula, options};
  const sat::status answer  {solve_in_slices(solver, std::span<const literal> {}, 2500, 20)};
  EXPECT(answer == sat::status::unsatisfiable);
  EXPECT(sat::check_rup_proof(formula, solver.proof()));
}

TEST(walk_rephase_is_skipped_under_assumptions)
{
  sat::solver_options options;
  options.preprocess    = false;
  options.inprocess     = false;
  options.modes         = true;
  options.tiers         = true;
  options.mode_interval = 8;
  const sat::cnf             formula     {sat::pigeonhole(11, 10)};
  const std::uint32_t        a           {formula.num_vars()};
  sat::solver                solver      {formula, options};
  const std::vector<literal> assumptions {pos(a)};
  (void)solve_in_slices(solver, assumptions, 3000, 16);
  EXPECT(solver.stats().rephases >= 2U);
  EXPECT_EQ(solver.stats().walks, 0U);
  EXPECT_EQ(solver.stats().walk_flips, 0U);
}

TEST(walk_rephase_can_be_disabled)
{
  sat::solver_options options;
  options.walk          = false;
  options.preprocess    = false;
  options.inprocess     = false;
  options.modes         = true;
  options.tiers         = true;
  options.mode_interval = 8;
  sat::solver solver {sat::pigeonhole(11, 10), options};
  (void)solve_in_slices(solver, std::span<const literal> {}, 3000, 16);
  EXPECT(solver.stats().rephases >= 2U);
  EXPECT_EQ(solver.stats().walks, 0U);
  EXPECT_EQ(solver.stats().walk_flips, 0U);
}

TEST(walk_rephase_respects_its_flip_budget)
{
  sat::solver_options options;
  options.preprocess    = false;
  options.inprocess     = false;
  options.modes         = true;
  options.tiers         = true;
  options.mode_interval = 8;
  sat::solver solver {sat::pigeonhole(10, 9), options};
  (void)solve_in_slices(solver, std::span<const literal> {}, 2000, 12);
  EXPECT(solver.stats().walks > 0U);
  EXPECT(solver.stats().walk_flips >= solver.stats().walks);
}

TEST(search_ticks_count_watch_and_clause_visits)
{
  sat::solver_options options;
  options.preprocess = false;
  options.inprocess  = false;
  sat::solver       solver {planted_sat_formula(100, 430, 0x51A7ULL), options};
  (void)solve_in_slices(solver, std::span<const literal> {}, 5000, 12);
  EXPECT(solver.stats().search_ticks >= solver.stats().propagations * 2U);
}

TEST(walk_rephase_handles_tight_tick_budgets)
{
  sat::solver_options options;
  options.preprocess    = true;
  options.inprocess     = true;
  options.modes         = true;
  options.tiers         = true;
  options.mode_interval = 8;
  sat::cnf formula {sat::pigeonhole(14, 13)};
  formula.add_clause({pos(0)});
  formula.add_clause({pos(1)});
  formula.add_clause({~pos(0), pos(2), pos(3)});
  formula.add_clause({~pos(1), pos(4), pos(5)});
  sat::solver solver {formula, options};
  (void)solve_in_slices(solver, std::span<const literal> {}, 300, 240);
  (void)solve_in_slices(solver, std::span<const literal> {}, 1, 300);
  EXPECT(solver.stats().rephases > 0U);
}

TEST(walk_rephase_polls_stop_flags_inside_walk)
{
  sat::solver_options options;
  options.preprocess    = false;
  options.inprocess     = false;
  options.modes         = true;
  options.tiers         = true;
  options.mode_interval = 8;
  sat::solver       solver {sat::pigeonhole(15, 14), options};
  (void)solve_in_slices(solver, std::span<const literal> {}, 600, 240);
  EXPECT(solver.stats().walks > 0U);
  std::atomic<bool> stop    {false};
  std::thread       stopper {[&stop] {
                               std::this_thread::sleep_for(std::chrono::milliseconds(400));
                               stop.store(true, std::memory_order_relaxed);
                             }};
  const sat::status answer {solver.solve(std::span<const literal> {}, sat::unlimited, &stop)};
  stopper.join();
  EXPECT(answer == sat::status::unknown);
}

TEST(walk_rephase_cycle_reaches_the_flipped_phase)
{
  sat::cnf            formula {sat::pigeonhole(12, 11)};
  const std::uint32_t extra   {formula.num_vars()};
  formula.add_clause({pos(extra), pos(extra + 1U)});
  sat::solver_options options;
  options.preprocess    = true;
  options.probe         = false;
  options.subsume       = false;
  options.modes         = true;
  options.mode_interval = 21500;
  sat::solver solver {formula, options};
  for (std::uint32_t v {0}; v < extra; ++v) {
    solver.freeze(v);
  }
  EXPECT(solver.solve({}, 500000) != sat::status::satisfiable);
  EXPECT(solver.stats().rephases >= 9U);
}
