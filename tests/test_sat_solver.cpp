// logical::sat::solver: answers checked against brute force and models against the clauses, assumptions and their
// cores, incremental use, the conflict budget, DRAT proofs replayed by check_rup_proof, both restart policies, and the
// database maintenance (reductions, garbage collection, activity rescaling) driven by aggressive options.
#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/sat/sat.hpp>

namespace {

  namespace sat = logical::sat;

  using sat::literal;

  literal pos(std::uint32_t v)
  {
    return literal::positive(v);
  }

  literal neg(std::uint32_t v)
  {
    return literal::negative(v);
  }

  //! \brief Whether `formula` (at most 20 variables) has a model making every assumption true, by enumeration.
  bool brute_force(const sat::cnf&             formula,
                   const std::vector<literal>& assumptions = {})
  {
    const std::uint32_t n {formula.num_vars()};
    std::vector<bool>   assignment(n);
    for (std::uint64_t bits {0}; bits < (std::uint64_t {1} << n); ++bits) {
      for (std::uint32_t v {0}; v < n; ++v) {
        assignment[v] = ((bits >> v) & 1U) != 0;
      }
      bool ok {sat::satisfies(formula, assignment)};
      for (const literal a : assumptions) {
        ok = ok && assignment[a.var()] != a.sign();
      }
      if (ok) {
        return true;
      }
    }
    return false;
  }
} // namespace

TEST(solver_agrees_with_brute_force_on_random_formulas)
{
  int satisfiable   {0};
  int unsatisfiable {0};
  for (std::uint64_t seed {0}; seed < 120; ++seed) {
    const std::uint32_t                n                        {6 + static_cast<std::uint32_t>(seed % 9)};
    const std::uint32_t                k                        {2 + static_cast<std::uint32_t>(seed % 3)};
    const std::array<std::uint32_t, 3> clauses_per_variable_x10 {10, 43, 100}; // near each k's threshold
    const std::uint32_t                m                        {(n * clauses_per_variable_x10[k - 2]) / 10};
    const sat::cnf                     formula                  {sat::random_k_cnf(n, m, k, seed)};
    sat::solver                        solver                   {formula};
    const sat::status                  answer                   {solver.solve()};
    const bool                         expected                 {brute_force(formula)};
    EXPECT(answer == (expected ? sat::status::satisfiable : sat::status::unsatisfiable));
    if (answer == sat::status::satisfiable) {
      ++satisfiable;
      EXPECT(sat::satisfies(formula, solver.model()));
      EXPECT_EQ(solver.model().size(), n);
    }
    else {
      ++unsatisfiable;
      EXPECT(solver.model().empty());
      EXPECT(solver.core().empty());
    }
  }
  EXPECT(satisfiable > 10);
  EXPECT(unsatisfiable > 10);
}

TEST(solver_decides_threshold_random_3sat_and_pigeonhole)
{
  int satisfiable {0};
  for (std::uint64_t seed {0}; seed < 8; ++seed) {
    const sat::cnf    formula {sat::random_k_cnf(100, 426, 3, seed)};
    sat::solver       solver  {formula};
    const sat::status answer  {solver.solve()};
    EXPECT(answer != sat::status::unknown);
    if (answer == sat::status::satisfiable) {
      ++satisfiable;
      EXPECT(sat::satisfies(formula, solver.model()));
    }
  }
  EXPECT(satisfiable > 0);
  for (std::uint32_t holes {1}; holes <= 6; ++holes) {
    sat::solver unsat {sat::pigeonhole(holes + 1, holes)};
    EXPECT(unsat.solve() == sat::status::unsatisfiable);
    EXPECT(!unsat.okay());
    sat::solver fits {sat::pigeonhole(holes, holes)};
    EXPECT(fits.solve() == sat::status::satisfiable);
    EXPECT(sat::satisfies(sat::pigeonhole(holes, holes), fits.model()));
  }
}

TEST(add_clause_simplifies_at_the_root)
{
  sat::solver solver;
  EXPECT_EQ(solver.num_vars(), 0U);
  EXPECT(solver.solve() == sat::status::satisfiable);  // no variable: the empty model
  EXPECT(solver.model().empty());
  EXPECT(solver.add_clause({pos(0), neg(0)}));         // a tautology: not stored
  EXPECT_EQ(solver.num_clauses(), 0U);
  EXPECT_EQ(solver.num_vars(), 1U);
  EXPECT(solver.add_clause({pos(1), pos(1), pos(2)})); // duplicates merged
  EXPECT_EQ(solver.num_clauses(), 1U);
  EXPECT(solver.add_clause({neg(3)}));                 // a unit: assigned at the root
  EXPECT(solver.add_clause({neg(3), pos(1)}));         // satisfied at the root: not stored
  EXPECT_EQ(solver.num_clauses(), 1U);
  EXPECT(solver.add_clause({pos(3), pos(4), pos(5)})); // shortened to (4 ∨ 5)
  EXPECT_EQ(solver.num_clauses(), 2U);
  EXPECT(solver.add_clause({pos(3), pos(6)}));         // shortened to a unit
  EXPECT(solver.solve() == sat::status::satisfiable);
  EXPECT(!solver.model_value(pos(3)));
  EXPECT(solver.model_value(pos(6)));
  EXPECT(solver.model_value(neg(3)));
  EXPECT(!solver.add_clause({pos(3)}));                 // false at the root: shortened to the empty clause
  EXPECT(!solver.okay());
  EXPECT(!solver.add_clause({pos(7)}));                 // once unsatisfiable, always: the variable is still created
  EXPECT_EQ(solver.num_vars(), 8U);
  EXPECT(solver.solve() == sat::status::unsatisfiable);
  EXPECT_THROWS((void)solver.model_value(pos(0)), std::out_of_range);
  EXPECT_THROWS(solver.add_clause({literal {0xFFFFFFFEU}}), std::length_error);
}

TEST(add_clause_detects_a_root_conflict_by_propagation)
{
  sat::solver solver;
  EXPECT(solver.add_clause({neg(0), pos(1)}));
  EXPECT(solver.add_clause({neg(1), pos(2)}));
  EXPECT(solver.add_clause({neg(0), neg(2)}));
  EXPECT(!solver.add_clause({pos(0)}));
  EXPECT(!solver.okay());
  sat::solver empty;
  EXPECT(!empty.add_clause(std::vector<literal> {}));
  EXPECT(empty.solve() == sat::status::unsatisfiable);
}

TEST(new_var_and_add_cnf_create_variables)
{
  sat::solver solver;
  EXPECT_EQ(solver.new_var(), 0U);
  EXPECT_EQ(solver.new_var(), 1U);
  EXPECT(solver.add_cnf(sat::cnf {5}));
  EXPECT_EQ(solver.num_vars(), 5U);
  EXPECT(solver.add_cnf(sat::cnf {}));
  EXPECT_EQ(solver.num_vars(), 5U);
  EXPECT(solver.solve() == sat::status::satisfiable);
  EXPECT_EQ(solver.model().size(), 5U);
  EXPECT_EQ(solver.stats().solves, 1U);
}

TEST(options_are_validated)
{
  sat::solver_options options;
  options.variable_decay = 1.0;
  EXPECT_THROWS(sat::solver {options}, std::invalid_argument);
  options.variable_decay = 0.0;
  EXPECT_THROWS(sat::solver {options}, std::invalid_argument);
  options.variable_decay = 0.9;
  options.clause_decay   = 1.5;
  EXPECT_THROWS(sat::solver {options}, std::invalid_argument);
  options.clause_decay = -0.5;
  EXPECT_THROWS(sat::solver {options}, std::invalid_argument);
  options.clause_decay = 0.9;
  options.luby_unit    = 0;
  EXPECT_THROWS(sat::solver {options}, std::invalid_argument);
  options.luby_unit = 10;
  // Decays below one half would grow the activity increments past what a rescaling can bring back.
  options.clause_decay = 1e-100;
  EXPECT_THROWS(sat::solver {options}, std::invalid_argument);
  options.clause_decay   = 0.9;
  options.variable_decay = 0.49;
  EXPECT_THROWS(sat::solver {options}, std::invalid_argument);
  options.variable_decay = 0.5;
  options.clause_decay   = 0.5;
  const sat::solver solver {options};
  EXPECT_EQ(solver.options().luby_unit, 10U);
}

TEST(assumptions_restrict_models_and_yield_cores)
{
  int cores {0};
  for (std::uint64_t seed {0}; seed < 60; ++seed) {
    const sat::cnf      formula {sat::random_k_cnf(12, 30, 3, seed)};
    sat::solver         solver  {formula};
    logical::splitmix64 random  {seed};
    for (int round {0}; round < 6; ++round) {
      std::vector<literal> assumptions;
      const auto           count {random.below(7)};
      for (std::uint64_t a {0}; a < count; ++a) {
        const auto variable {static_cast<std::uint32_t>(random.below(12))};
        assumptions.push_back(literal::make(variable, (random.next() & 1U) != 0));
      }
      const sat::status answer   {solver.solve(assumptions)};
      const bool        expected {brute_force(formula, assumptions)};
      EXPECT(answer == (expected ? sat::status::satisfiable : sat::status::unsatisfiable));
      if (answer == sat::status::satisfiable) {
        EXPECT(sat::satisfies(formula, solver.model()));
        for (const literal a : assumptions) {
          EXPECT(solver.model_value(a));
        }
        continue;
      }
      // The core is a subset of the assumptions, unsatisfiable with the clauses.
      for (const literal c : solver.core()) {
        bool found {false};
        for (const literal a : assumptions) {
          found = found || a == c;
        }
        EXPECT(found);
      }
      EXPECT(!brute_force(formula, solver.core()));
      cores += solver.core().empty() ? 0 : 1;
    }
  }
  EXPECT(cores > 20);
}

TEST(assumption_cores_cover_the_special_cases)
{
  sat::solver solver;
  EXPECT(solver.add_clause({neg(0)}));
  EXPECT(solver.add_clause({neg(1), pos(2)}));
  EXPECT(solver.add_clause({neg(2), pos(3)}));
  // An assumption false at the root: the core is that assumption alone.
  EXPECT(solver.solve({pos(1), pos(0)}) == sat::status::unsatisfiable);
  EXPECT(solver.core() == (std::vector<literal> {pos(0)}));
  // An assumption already implied by earlier ones (an empty decision level), then one they contradict.
  EXPECT(solver.solve({pos(1), pos(3), pos(2), neg(3)}) == sat::status::unsatisfiable);
  EXPECT(solver.core() == (std::vector<literal> {neg(3), pos(1)}));
  // Contradictory assumptions, and a repeated one.
  EXPECT(solver.solve({pos(5), pos(5), neg(5)}) == sat::status::unsatisfiable);
  EXPECT(solver.core() == (std::vector<literal> {neg(5), pos(5)}));
  EXPECT_EQ(solver.num_vars(), 6U); // the assumption's variable was created
  // The solver is still satisfiable without them; assumptions on fresh variables are created too.
  EXPECT(solver.okay());
  EXPECT(solver.solve({neg(9)}) == sat::status::satisfiable);
  EXPECT(solver.core().empty());
  EXPECT_EQ(solver.model().size(), 10U);
  EXPECT(solver.model_value(neg(9)));
  EXPECT(solver.solve(std::vector<literal> {pos(1)}) == sat::status::satisfiable);
  EXPECT(solver.model_value(pos(3)));
  EXPECT_THROWS(solver.solve({literal {0xFFFFFFFEU}}), std::length_error);
}

TEST(incremental_solving_keeps_learnt_clauses)
{
  // Grow a random formula clause by clause, solving after each batch: answers match a fresh brute force, and once
  // UNSAT, the solver stays so.
  const sat::cnf all       {sat::random_k_cnf(14, 90, 3, 1234)};
  sat::solver    solver;
  sat::cnf       prefix    {14};
  bool           was_unsat {false};
  for (std::size_t c {0}; c < all.num_clauses(); ++c) {
    solver.add_clause(all.clauses()[c]);
    prefix.add_clause(all.clauses()[c]);
    if (c % 10 != 9) {
      continue;
    }
    const sat::status answer   {solver.solve()};
    const bool        expected {brute_force(prefix)};
    EXPECT(answer == (expected ? sat::status::satisfiable : sat::status::unsatisfiable));
    EXPECT(!(was_unsat && expected));
    was_unsat = !expected;
    if (expected) {
      EXPECT(sat::satisfies(prefix, solver.model()));
    }
  }
  EXPECT(was_unsat);
}

TEST(conflict_budget_returns_unknown_and_keeps_progress)
{
  sat::solver solver {sat::pigeonhole(8, 7)};
  EXPECT(solver.solve({}, 10) == sat::status::unknown);
  EXPECT_EQ(solver.stats().conflicts, 10U);
  EXPECT(solver.model().empty());
  EXPECT(solver.okay());
  EXPECT(solver.solve({}, 0) == sat::status::unknown); // a zero budget still stops at the first conflict
  EXPECT_EQ(solver.stats().conflicts, 11U);
  std::uint64_t calls  {2};
  sat::status   answer {sat::status::unknown};
  while (answer == sat::status::unknown) {
    answer = solver.solve({}, 500);
    ++calls;
  }
  EXPECT(answer == sat::status::unsatisfiable);
  EXPECT_EQ(solver.stats().solves, calls);
  // A budget that would overflow the conflict counter means no budget.
  sat::solver large {sat::pigeonhole(5, 4)};
  EXPECT(large.solve({}, 1) == sat::status::unknown);
  EXPECT(large.solve({}, sat::unlimited - 1) == sat::status::unsatisfiable);
  sat::solver easy {sat::pigeonhole(4, 4)};
  EXPECT(easy.solve({}, 1) == sat::status::satisfiable);
  EXPECT(easy.solve({}, 1) == sat::status::satisfiable); // no conflict needed under the saved phases
}

TEST(drat_proofs_check_on_unsatisfiable_formulas)
{
  sat::solver_options options;
  options.record_proof     = true;
  options.first_reduce     = 30;
  options.reduce_increment = 10;
  for (std::uint32_t holes {2}; holes <= 5; ++holes) {
    const sat::cnf formula {sat::pigeonhole(holes + 1, holes)};
    sat::solver    solver  {formula, options};
    EXPECT(solver.solve() == sat::status::unsatisfiable);
    EXPECT(!solver.proof().empty());
    EXPECT(solver.proof().back().literals.empty());
    EXPECT(sat::check_rup_proof(formula, solver.proof()));
  }
  int checked {0};
  for (std::uint64_t seed {0}; seed < 40; ++seed) {
    const sat::cnf formula {sat::random_k_cnf(30, 150, 3, seed)};
    sat::solver    solver  {formula, options};
    if (solver.solve() == sat::status::unsatisfiable) {
      EXPECT(sat::check_rup_proof(formula, solver.proof()));
      ++checked;
    }
  }
  EXPECT(checked > 5);
  // Clauses shortened or refuted at the root are part of the proof too.
  sat::solver root {options};
  root.add_clause({pos(0)});
  root.add_clause({neg(0), pos(1), pos(2)});
  root.add_clause({neg(0), neg(1)});
  root.add_clause({neg(2)});
  sat::cnf formula {3};
  formula.add_clause({pos(0)});
  formula.add_clause({neg(0), pos(1), pos(2)});
  formula.add_clause({neg(0), neg(1)});
  formula.add_clause({neg(2)});
  EXPECT(!root.okay());
  EXPECT(sat::check_rup_proof(formula, root.proof()));
  // Without the option, nothing is recorded.
  sat::solver silent {sat::pigeonhole(4, 3)};
  EXPECT(silent.solve() == sat::status::unsatisfiable);
  EXPECT(silent.proof().empty());
}

TEST(proofs_survive_root_simplification_and_incremental_additions)
{
  // Random formulas made UNSAT by unit clauses added between solves: the root simplification deletes satisfied
  // clauses (the reasons of root literals among them), and the proof must still check.
  sat::solver_options options;
  options.record_proof = true;
  int checked {0};
  for (std::uint64_t seed {0}; seed < 30; ++seed) {
    sat::cnf            formula {sat::random_k_cnf(25, 90, 3, seed + 100)};
    sat::solver         solver  {formula, options};
    logical::splitmix64 random  {seed};
    while (solver.solve() == sat::status::satisfiable) {
      const auto    variable {static_cast<std::uint32_t>(random.below(25))};
      const literal unit     {literal::make(variable, (random.next() & 1U) != 0)};
      formula.add_clause({unit});
      solver.add_clause({unit});
    }
    EXPECT(sat::check_rup_proof(formula, solver.proof()));
    ++checked;
  }
  EXPECT_EQ(checked, 30);
}

TEST(luby_restarts_decide_the_same_formulas)
{
  sat::solver_options options;
  options.restarts  = sat::restart_policy::luby;
  options.luby_unit = 4;
  for (std::uint64_t seed {0}; seed < 30; ++seed) {
    const sat::cnf    formula {sat::random_k_cnf(14, 60, 3, seed)};
    sat::solver       solver  {formula, options};
    const sat::status answer  {solver.solve()};
    EXPECT(answer == (brute_force(formula) ? sat::status::satisfiable : sat::status::unsatisfiable));
  }
  sat::solver php {sat::pigeonhole(7, 6), options};
  EXPECT(php.solve() == sat::status::unsatisfiable);
  EXPECT(php.stats().restarts > 10);
  static_assert(sat::detail::luby(0) == 1 && sat::detail::luby(1) == 1 && sat::detail::luby(2) == 2);
  static_assert(sat::detail::luby(5) == 2 && sat::detail::luby(6) == 4 && sat::detail::luby(14) == 8);
  EXPECT_EQ(sat::detail::luby(~std::uint64_t {0}), 1U); // the 2^64-th term, past the counter's range
  const std::array<std::uint64_t, 15> sequence {1, 1, 2, 1, 1, 2, 4, 1, 1, 2, 1, 1, 2, 4, 8};
  for (std::uint64_t i {0}; i < sequence.size(); ++i) {
    EXPECT_EQ(sat::detail::luby(i), sequence[i]);
  }
}

TEST(database_maintenance_under_aggressive_options)
{
  // Fast decays drive both activity rescalings; frequent reductions delete learnt clauses (some locked as reasons)
  // and compact the arena. The answers must not change.
  sat::solver_options options;
  options.variable_decay   = 0.5;
  options.clause_decay     = 0.5;
  options.first_reduce     = 20;
  options.reduce_increment = 5;
  const sat::cnf php    {sat::pigeonhole(8, 7)};
  sat::solver    solver {php, options};
  EXPECT(solver.solve() == sat::status::unsatisfiable);
  EXPECT(solver.stats().reductions > 10);
  int satisfiable {0};
  for (std::uint64_t seed {0}; seed < 6; ++seed) {
    const sat::cnf    formula       {sat::random_k_cnf(120, 500, 3, seed)};
    sat::solver       random_solver {formula, options};
    const sat::status answer        {random_solver.solve()};
    EXPECT(answer != sat::status::unknown);
    if (answer == sat::status::satisfiable) {
      EXPECT(sat::satisfies(formula, random_solver.model()));
      ++satisfiable;
    }
    EXPECT(random_solver.num_learnts() < random_solver.stats().conflicts);
  }
  EXPECT(satisfiable > 0);
}

TEST(glucose_restart_blocking_postpones_restarts_on_deep_trails)
{
  // Blocking engages after `blocking_after` conflicts (10 000 by default, as in Glucose); engaged early, it postpones
  // restarts on satisfiable random formulas, whose answers do not change. The statistics stay consistent.
  sat::solver_options options;
  options.blocking_after = 100;
  std::uint64_t blocked {0};
  for (std::uint64_t seed {0}; seed < 10; ++seed) {
    const sat::cnf    formula {sat::random_k_cnf(150, 600, 3, seed)};
    sat::solver       solver  {formula, options};
    const sat::status answer  {solver.solve()};
    EXPECT(answer != sat::status::unknown);
    if (answer == sat::status::satisfiable) {
      EXPECT(sat::satisfies(formula, solver.model()));
    }
    const sat::statistics& stats {solver.stats()};
    EXPECT(stats.decisions >= stats.conflicts);
    EXPECT(stats.propagations > stats.decisions);
    blocked += stats.blocked_restarts;
  }
  EXPECT(blocked > 0);
  sat::solver php {sat::pigeonhole(8, 7)};
  EXPECT(php.solve() == sat::status::unsatisfiable);
  EXPECT(php.stats().restarts > 0);
  EXPECT(php.stats().learnt_literals > 0);
  EXPECT(php.stats().minimised_literals > 0);
  EXPECT_EQ(php.stats().blocked_restarts, 0U); // fewer than 10 000 conflicts
}

TEST(the_clause_arena_offsets_are_bounded)
{
  constexpr std::size_t limit {0xFFFFFFFFU};
  EXPECT_EQ(sat::detail::arena_offset(0, 5), 0U);
  EXPECT_EQ(sat::detail::arena_offset(limit - 6, 5), limit - 6);
  EXPECT_THROWS((void)sat::detail::arena_offset(limit - 5, 5), std::length_error);
  EXPECT_THROWS((void)sat::detail::arena_offset(limit, 1), std::length_error);
  EXPECT_THROWS((void)sat::detail::arena_offset(10, limit), std::length_error);
}

TEST(incremental_assumptions_and_clause_additions_maintain_the_database)
{
  // Tight reduction and restart limits exercise restarts under assumptions (which keep the assumption prefix on the
  // trail) and database reductions where binary and active glue clauses outnumber the target capacity.
  sat::solver_options options;
  options.restarts         = sat::restart_policy::luby;
  options.luby_unit        = 1;
  options.first_reduce     = 2;
  options.reduce_increment = 0;
  sat::cnf            formula {14};
  sat::solver         solver  {formula, options};
  logical::splitmix64 random  {77};
  const sat::cnf      pool    {sat::random_k_cnf(14, 70, 3, 77)};
  for (std::size_t step {0}; step < pool.num_clauses(); ++step) {
    formula.add_clause(pool.clauses()[step]);
    solver.add_clause(pool.clauses()[step]);
    if (step % 3 != 2) {
      continue;
    }
    std::vector<literal> assumptions;
    for (int a {0}; a < 3; ++a) {
      const auto v {static_cast<std::uint32_t>(random.below(14))};
      assumptions.push_back(literal::make(v, (random.next() & 1U) != 0));
    }
    const sat::status answer   {solver.solve(assumptions)};
    const bool        expected {brute_force(formula, assumptions)};
    EXPECT(answer == (expected ? sat::status::satisfiable : sat::status::unsatisfiable));
    if (answer == sat::status::satisfiable) {
      EXPECT(sat::satisfies(formula, solver.model()));
      for (const literal a : assumptions) {
        EXPECT(solver.model_value(a));
      }
    }
    else {
      EXPECT(!brute_force(formula, solver.core()));
    }
  }
  EXPECT(solver.stats().restarts > 0);
  EXPECT(solver.stats().reductions > 0);
}

TEST(copies_are_independent)
{
  sat::solver original {sat::random_k_cnf(10, 30, 3, 5)};
  sat::solver copy     {original};
  copy.add_clause({pos(0)});
  copy.add_clause({neg(0)});
  EXPECT(copy.solve() == sat::status::unsatisfiable);
  EXPECT(original.okay());
  EXPECT(original.solve() != sat::status::unknown);
}

TEST(solver_long_implication_chain)
{
  // Unit-propagation and 1-UIP analysis along a chain of 50000 binary clauses: reason walking for clause
  // minimisation uses an explicit stack, not native recursion.
  constexpr std::uint32_t n {50000};
  sat::solver             s;
  s.add_clause({pos(0)});
  for (std::uint32_t i {0}; i + 1 < n; ++i) {
    s.add_clause({neg(i), pos(i + 1)});
  }
  s.add_clause({neg(n - 1)});
  EXPECT(s.solve() == sat::status::unsatisfiable);
  EXPECT(s.stats().propagations >= n);
}
