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
  options.luby_unit     = 10;
  options.mode_interval = 0;
  EXPECT_THROWS(sat::solver {options}, std::invalid_argument);
  options.mode_interval = 1024;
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

TEST(focused_stable_modes_switch_rephase_and_keep_answers)
{
  // PHP(9, 8) crosses multiple focused/stable segments and rephases, and the answer is unchanged. With modes off, or
  // under Luby restarts, the mode machinery stays out of the way and no switch is counted.
  sat::solver_options on;
  on.modes = true;
  sat::solver php {sat::pigeonhole(9, 8), on};
  EXPECT(php.solve() == sat::status::unsatisfiable);
  EXPECT(php.stats().mode_switches >= 2U);
  EXPECT(php.stats().rephases >= 1U);
  EXPECT(php.stats().restarts > 0U);
  // A long stable segment on PHP(11, 10) (plus one pure variable eliminated in preprocessing so it stays unset in
  // `best_phase_`) runs through a full 6-step rephase cycle (best, original, best, inverted, best, flipped).
  sat::cnf            cycle_formula {sat::pigeonhole(11, 10)};
  const std::uint32_t extra         {cycle_formula.num_vars()};
  cycle_formula.add_clause({pos(extra), pos(extra + 1U)});
  sat::solver_options cycle;
  cycle.modes         = true;
  cycle.mode_interval = 21500;
  cycle.preprocess    = true;
  cycle.probe         = false;
  cycle.subsume       = false;
  sat::solver php_cycle {cycle_formula, cycle};
  for (std::uint32_t v {0}; v < extra; ++v) {
    php_cycle.freeze(v);
  }
  EXPECT(php_cycle.solve({}, 44000) == sat::status::unknown);
  EXPECT(php_cycle.stats().rephases >= 6U);
  sat::solver_options off;
  off.modes = false;
  sat::solver no_modes {sat::pigeonhole(8, 7), off};
  EXPECT(no_modes.solve() == sat::status::unsatisfiable);
  EXPECT_EQ(no_modes.stats().mode_switches, 0U);
  EXPECT_EQ(no_modes.stats().rephases, 0U);
  sat::solver_options luby;
  luby.modes     = true;
  luby.restarts  = sat::restart_policy::luby;
  luby.luby_unit = 4;
  sat::solver luby_solver {sat::pigeonhole(8, 7), luby};
  EXPECT(luby_solver.solve() == sat::status::unsatisfiable);
  EXPECT_EQ(luby_solver.stats().mode_switches, 0U);
  // A stable-mode entry with vivification off simply restarts.
  sat::solver_options no_vivify;
  no_vivify.modes         = true;
  no_vivify.vivify        = false;
  no_vivify.mode_interval = 256;
  sat::solver no_vivify_solver {sat::pigeonhole(8, 7), no_vivify};
  EXPECT(no_vivify_solver.solve() == sat::status::unsatisfiable);
  EXPECT(no_vivify_solver.stats().mode_switches >= 1U);
  for (std::uint64_t seed {0}; seed < 6; ++seed) {
    const sat::cnf    formula    {sat::random_k_cnf(120, 500, 3, seed)};
    sat::solver       with_modes {formula, on};
    sat::solver       without    {formula, off};
    const sat::status answer     {with_modes.solve()};
    EXPECT(answer == without.solve());
    if (answer == sat::status::satisfiable) {
      EXPECT(sat::satisfies(formula, with_modes.model()));
      EXPECT(sat::satisfies(formula, without.model()));
    }
  }
}

TEST(vmtf_is_off_by_default)
{
  EXPECT(!sat::solver_options {}.vmtf);
}

TEST(random_decision_scaling_is_a_constexpr_log10)
{
  // logn(n) = log10(n + 9), evaluable at compile time (std::log10 is not constexpr before C++26). Powers of ten are
  // exact (a zero series); a mantissa near 10 stops at the iteration cap rather than at an underflowing term.
  static_assert(sat::detail::logn(1) == 1.0 && sat::detail::logn(91) == 2.0);
  static_assert(sat::detail::logn(90) > 1.9956351945975 && sat::detail::logn(90) < 1.9956351945976);
  EXPECT(sat::detail::logn(0) > 0.9542425094393 && sat::detail::logn(0) < 0.9542425094394);
  EXPECT(sat::detail::logn(~std::uint64_t {0} - 9U) > 19.2659197224 && sat::detail::logn(~std::uint64_t {0} - 9U) < 19.2659197225);
}

TEST(vmtf_can_be_disabled_without_changing_answers)
{
  sat::solver_options with_vmtf;
  with_vmtf.vmtf          = true;
  with_vmtf.modes         = true;
  with_vmtf.mode_interval = 32;
  sat::solver_options without_vmtf {with_vmtf};
  without_vmtf.vmtf = false;
  const sat::cnf formula           {sat::pigeonhole(8, 7)};
  sat::solver    vmtf_solver       {formula, with_vmtf};
  sat::solver    vsids_solver      {formula, without_vmtf};
  EXPECT(vmtf_solver.solve() == sat::status::unsatisfiable);
  EXPECT(vsids_solver.solve() == sat::status::unsatisfiable);
  EXPECT(vmtf_solver.stats().mode_switches > 0U);
  EXPECT(vsids_solver.stats().mode_switches > 0U);

  // With `modes == false`, `vmtf` has no effect: EVSIDS decides throughout.
  sat::solver_options single_mode;
  single_mode.modes = false;
  single_mode.vmtf  = true;
  sat::solver_options single_mode_no_vmtf {single_mode};
  single_mode_no_vmtf.vmtf = false;
  const sat::cnf small                    {sat::pigeonhole(6, 5)};
  sat::solver    a                        {small, single_mode};
  sat::solver    b                        {small, single_mode_no_vmtf};
  EXPECT(a.solve() == sat::status::unsatisfiable);
  EXPECT(b.solve() == sat::status::unsatisfiable);
  EXPECT_EQ(a.stats().conflicts, b.stats().conflicts);
  EXPECT_EQ(a.stats().decisions, b.stats().decisions);
  EXPECT_EQ(a.stats().propagations, b.stats().propagations);
}

TEST(focused_randec_sequences_follow_vmtf_and_can_be_disabled)
{
  sat::solver_options with_randec;
  with_randec.modes         = true;
  with_randec.vmtf          = true;
  with_randec.randec        = true;
  with_randec.mode_interval = 4096;
  sat::solver randomised {sat::pigeonhole(9, 8), with_randec};
  EXPECT(randomised.solve() == sat::status::unsatisfiable);
  EXPECT(randomised.stats().random_sequences > 0U);
  EXPECT(randomised.stats().random_decisions > 0U);

  sat::solver_options without_randec {with_randec};
  without_randec.randec = false;
  sat::solver deterministic          {sat::pigeonhole(9, 8), without_randec};
  EXPECT(deterministic.solve() == sat::status::unsatisfiable);
  EXPECT_EQ(deterministic.stats().random_sequences, 0U);
  EXPECT_EQ(deterministic.stats().random_decisions, 0U);

  sat::solver_options no_vmtf {with_randec};
  no_vmtf.vmtf = false;
  sat::solver vsids_only      {sat::pigeonhole(9, 8), no_vmtf};
  EXPECT(vsids_only.solve() == sat::status::unsatisfiable);
  EXPECT_EQ(vsids_only.stats().random_sequences, 0U);
  EXPECT_EQ(vsids_only.stats().random_decisions, 0U);
}

TEST(randec_sequences_survive_unknown_and_fallback_to_vmtf)
{
  // A hard branch (`~g`) starts focused random sequences under tiny budgets; switching to `g` makes the guarded hard
  // clauses trivially true, so the continued search reaches SAT with `randec_` still active and may need to fall
  // back to the VMTF pick when no random draw hits an unassigned variable.
  const sat::cnf      hard {sat::pigeonhole(11, 10)};
  const std::uint32_t g    {0};
  sat::cnf            guarded;
  for (const sat::clause& c : hard.clauses()) {
    sat::clause lifted;
    lifted.reserve(c.size() + 1U);
    lifted.push_back(pos(g));
    for (const literal l : c) {
      lifted.push_back(literal::make(l.var() + 1U, l.sign()));
    }
    guarded.add_clause(lifted);
  }
  sat::solver_options options;
  options.modes         = true;
  options.vmtf          = true;
  options.randec        = true;
  options.preprocess    = false;
  options.mode_interval = 256;
  sat::solver solver  {guarded, options};
  bool        started {false};
  for (std::size_t step {0}; step < 3000; ++step) {
    const sat::status status {solver.solve({neg(g)}, 1)};
    if (solver.stats().random_sequences > 0U) {
      EXPECT(status == sat::status::unknown);
      started = true;
      break;
    }
    if (status != sat::status::unknown) {
      break;
    }
  }
  EXPECT(started);
  EXPECT(solver.solve({pos(g)}) == sat::status::satisfiable);
  EXPECT(solver.stats().random_sequences > 0U);
  EXPECT(solver.stats().random_decisions > 0U);
}

TEST(restart_trail_reuse_keeps_full_assignment)
{
  // When a stable-mode restart triggers right after propagating an asserting literal that assigns the last remaining
  // variable, `reuse_level()` drains the assigned heap entries and keeps the complete assignment intact.
  const sat::cnf      php {sat::pigeonhole(10, 9)};
  const std::uint32_t g   {php.num_vars()};
  const std::uint32_t x   {g + 1U};
  const std::uint32_t y   {g + 2U};
  const std::uint32_t z   {g + 3U};
  sat::cnf            formula;
  for (const sat::clause& c : php.clauses()) {
    sat::clause guarded {c};
    guarded.push_back(neg(g));
    formula.add_clause(guarded);
  }
  // Under `~g`, these four clauses enforce "at least two of {x, y, z} are true": whichever two are decided false
  // first trigger a single conflict whose asserting literal forces the third variable true, completing a full
  // assignment at `decision_level() == assumptions.size() + 1` for every branching order.
  formula.add_clause({pos(g), pos(x), pos(y), pos(z)});
  formula.add_clause({pos(g), pos(x), pos(y), neg(z)});
  formula.add_clause({pos(g), pos(x), neg(y), pos(z)});
  formula.add_clause({pos(g), neg(x), pos(y), pos(z)});
  sat::solver_options options;
  options.modes         = true;
  options.tiers         = true;
  options.mode_interval = 4500;
  options.vivify        = false;
  options.preprocess    = false;
  sat::solver solver {formula, options};
  // Advance into stable mode until the second rephase (original-false) resets all saved phases to false and resets
  // `conflicts_since_restart_`, then stop one conflict shy of the reluctant-doubling restart at 1024 conflicts.
  EXPECT(solver.solve({pos(g)}, 7490) == sat::status::unknown);
  while (solver.stats().rephases < 2U) {
    EXPECT(solver.solve({pos(g)}, 1) == sat::status::unknown);
  }
  EXPECT(solver.solve({pos(g)}, 1022) == sat::status::unknown);
  // Assign `~g` and every PHP variable via assumptions: the single conflict on `{x, y, z}` reaches 1024 conflicts
  // since the last restart with all variables assigned, firing `reuse_level()` on an empty branchable heap.
  std::vector<literal> assumptions;
  assumptions.reserve(std::size_t {g} + 1U);
  assumptions.push_back(neg(g));
  for (std::uint32_t v {0}; v < g; ++v) {
    assumptions.push_back(pos(v));
  }
  const std::uint64_t restarts_before {solver.stats().restarts};
  EXPECT(solver.solve(assumptions) == sat::status::satisfiable);
  EXPECT(solver.stats().restarts == restarts_before + 1U);
  EXPECT(sat::satisfies(formula, solver.model()));
}

TEST(three_tier_reduction_keeps_answers)
{
  // The tiered reduction (core / tier-2 / local, default) and the flat LBD sort (opt-out) both refute PHP(9, 8),
  // with reductions on the way.
  sat::solver_options tiers_on;
  tiers_on.tiers = true;
  sat::solver tiered {sat::pigeonhole(9, 8), tiers_on};
  EXPECT(tiered.solve() == sat::status::unsatisfiable);
  EXPECT(tiered.stats().reductions > 0U);
  sat::solver_options flat;
  flat.tiers = false;
  sat::solver legacy {sat::pigeonhole(9, 8), flat};
  EXPECT(legacy.solve() == sat::status::unsatisfiable);
  EXPECT(legacy.stats().reductions > 0U);
  // With modes on, short mode segments and frequent reductions, the learnt clauses of PHP(8, 7) include local
  // clauses of equal activity, so the tier's sort breaks ties by LBD and then by arena position.
  tiers_on.modes            = true;
  tiers_on.mode_interval    = 32;
  tiers_on.first_reduce     = 40;
  tiers_on.reduce_increment = 10;
  sat::solver ties {sat::pigeonhole(8, 7), tiers_on};
  EXPECT(ties.solve() == sat::status::unsatisfiable);
  EXPECT(ties.stats().reductions > 0U);
}

TEST(stable_mode_vivification_can_close_a_query)
{
  // A learnt clause that vivifies to a root-conflicting unit ends the search inside the vivification pass of a
  // stable-mode entry. The gadget (u∨t∨w),(u∨t∨¬w) learns (u∨t) under the assumptions ¬u, ¬t; PHP(8, 7), its
  // variables shifted past the gadget's so the gadget's are decided last, keeps a budget slice of 8 conflicts
  // busy; the resuming call adds (u∨w2),(u∨¬w2) (so assigning ¬u, which vivification tries first, is
  // contradictory by itself) and (¬u∨w3),(¬u∨¬w3) (so the vivified unit u cannot stand at the root). At the
  // first stable-mode entry, vivifying (u∨t) yields u, whose root propagation closes the query long before the
  // pigeonhole part is refuted on its own.
  const std::uint32_t u  {1};
  const std::uint32_t t  {2};
  const std::uint32_t w  {3};
  const std::uint32_t w2 {4};
  const std::uint32_t w3 {5};
  sat::cnf            gadget;
  gadget.add_clause({literal::positive(u), literal::positive(t), literal::positive(w)});
  gadget.add_clause({literal::positive(u), literal::positive(t), literal::negative(w)});
  sat::solver_options options;
  options.modes         = true;
  options.tiers         = true;
  options.mode_interval = 8;
  options.record_proof  = true;
  options.preprocess    = false;
  sat::solver                solver      {gadget, options};
  const std::vector<literal> assumptions {literal::negative(u), literal::negative(t)};
  EXPECT(solver.solve(assumptions) == sat::status::unsatisfiable);
  EXPECT(solver.stats().conflicts <= 2U);
  sat::cnf mirror {gadget};
  auto     add_both {[&](std::span<const literal> c) {
                       mirror.add_clause(c);
                       return solver.add_clause(c);
                     }};
  const sat::cnf php {sat::pigeonhole(8, 7)};
  for (const auto& c : php.clauses()) {
    std::vector<literal> shifted;
    shifted.reserve(c.size());
    for (const literal l : c) {
      shifted.push_back(literal::make(l.var() + 6U, l.sign()));
    }
    EXPECT(add_both(shifted));
  }
  EXPECT(solver.solve({}, 8) == sat::status::unknown);
  EXPECT(add_both(std::vector<literal> {literal::positive(u), literal::positive(w2)}));
  EXPECT(add_both(std::vector<literal> {literal::positive(u), literal::negative(w2)}));
  EXPECT(add_both(std::vector<literal> {literal::negative(u), literal::positive(w3)}));
  EXPECT(add_both(std::vector<literal> {literal::negative(u), literal::negative(w3)}));
  EXPECT(solver.solve() == sat::status::unsatisfiable);
  EXPECT(solver.stats().mode_switches >= 1U);
  EXPECT(solver.stats().conflicts <= 20U);
  EXPECT(sat::check_rup_proof(mirror, solver.proof()));
}

TEST(stable_mode_vivification_skips_wide_low_lbd_clauses)
{
  // The learnt-clause vivification pass at a stable-mode entry skips clauses wider than 64 literals, however good
  // their LBD: under the assumptions ¬b0 … ¬b5 the gadget below learns a single clause of 71 literals with LBD 6
  // (each ¬bi forces fourteen a{i,j}, and the two wide clauses then force w both ways; the first UIP keeps b5 and
  // the seventy ¬a{i,j} of the five earlier levels). It survives until the first stable-mode entry of the resuming
  // solve on PHP(8, 7), where the pass considers and skips it.
  sat::cnf   gadget;
  const auto a_var {[](std::uint32_t i, std::uint32_t j) { return 6U + (14U * i) + j; }};
  for (std::uint32_t i {0}; i < 6; ++i) {
    for (std::uint32_t j {0}; j < 14; ++j) {
      gadget.add_clause({literal::positive(i), literal::positive(a_var(i, j))});
    }
  }
  std::vector<literal> wide;
  for (std::uint32_t i {0}; i < 6; ++i) {
    for (std::uint32_t j {0}; j < 14; ++j) {
      wide.push_back(literal::negative(a_var(i, j)));
    }
  }
  wide.push_back(literal::positive(90)); // w
  gadget.add_clause(wide);
  wide.back() = literal::negative(90);
  gadget.add_clause(wide);
  sat::solver_options options;
  options.modes         = true;
  options.tiers         = true;
  options.mode_interval = 8;
  sat::solver          solver {gadget, options};
  std::vector<literal> assumptions;
  for (std::uint32_t i {0}; i < 6; ++i) {
    assumptions.push_back(literal::negative(i));
  }
  EXPECT(solver.solve(assumptions) == sat::status::unsatisfiable);
  const sat::cnf php {sat::pigeonhole(8, 7)};
  for (const auto& c : php.clauses()) {
    std::vector<literal> shifted;
    shifted.reserve(c.size());
    for (const literal l : c) {
      shifted.push_back(literal::make(l.var() + 92U, l.sign()));
    }
    EXPECT(solver.add_clause(shifted));
  }
  EXPECT(solver.solve({}, 30) == sat::status::unknown);
  EXPECT(solver.stats().mode_switches >= 1U);
}

TEST(the_clause_arena_offsets_are_bounded)
{
  constexpr std::size_t limit {0xFFFFFFFDU}; // 2^32 - 1 less the pseudo-Boolean reason and conflict markers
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
