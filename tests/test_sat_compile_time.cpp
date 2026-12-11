// logical::sat during compilation: the solver refutes the pigeonhole formula PHP(5, 4) and certifies the refutation
// with its own DRAT proof, solves a satisfiable formula whose model is frozen into the program with logical::freeze,
// and decides under assumptions, all in static_asserts.
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/sat/sat.hpp>

namespace {

  namespace sat = logical::sat;

  using sat::literal;

  constexpr bool pigeonhole_refuted(std::uint32_t holes)
  {
    sat::solver solver {sat::pigeonhole(holes + 1, holes)};
    return solver.solve() == sat::status::unsatisfiable;
  }

  static_assert(pigeonhole_refuted(4)); // PHP(5, 4): 20 variables, 45 clauses, a few dozen conflicts

  constexpr bool modes_run_at_compile_time()
  {
    // A tiny first mode segment makes the focused/stable switch, the phase records, a stable-mode restart and the
    // learnt-clause vivification pass all run during the compilation.
    sat::solver_options options;
    options.modes         = true;
    options.tiers         = true;
    options.mode_interval = 4;
    sat::solver solver {sat::pigeonhole(5, 4), options};
    return solver.solve() == sat::status::unsatisfiable && solver.stats().mode_switches > 0;
  }

  static_assert(modes_run_at_compile_time());

  constexpr bool focused_vmtf_decides_at_compile_time()
  {
    sat::solver_options options;
    options.modes         = true;
    options.vmtf          = true;
    options.mode_interval = 256;
    sat::solver solver {sat::parse_dimacs("p cnf 3 3\n1 2 0\n-2 3 0\n-1 -3 0\n"), options};
    return solver.solve() == sat::status::satisfiable && solver.stats().decisions > 0U
           && solver.stats().mode_switches == 0U;
  }

  static_assert(focused_vmtf_decides_at_compile_time());

  constexpr bool pigeonhole_proof_checks()
  {
    sat::solver_options options;
    options.record_proof = true;
    const sat::cnf formula {sat::pigeonhole(4, 3)};
    sat::solver    solver  {formula, options};
    return solver.solve() == sat::status::unsatisfiable && sat::check_rup_proof(formula, solver.proof());
  }

  static_assert(pigeonhole_proof_checks());

  //! \brief A satisfiable formula: a random 3-CNF of 30 variables below the threshold, with exactly one of the first
  //!        five variables true.
  constexpr sat::cnf satisfiable_formula()
  {
    sat::cnf                     formula {sat::random_k_cnf(30, 90, 3, 42)};
    const std::array<literal, 5> first   {literal::positive(0), literal::positive(1), literal::positive(2),
                                          literal::positive(3), literal::positive(4)};
    sat::exactly_one(formula, first);
    return formula;
  }

  constexpr std::vector<bool> compile_time_model()
  {
    sat::solver solver {satisfiable_formula()};
    (void)solver.solve();
    return solver.model();
  }

  constexpr auto frozen_model {logical::freeze<[] { return compile_time_model(); }>()};
  static_assert(frozen_model.size() == satisfiable_formula().num_vars());

  constexpr bool frozen_model_satisfies()
  {
    const std::vector<bool> model(frozen_model.begin(), frozen_model.end());
    return sat::satisfies(satisfiable_formula(), model);
  }

  static_assert(frozen_model_satisfies());

  constexpr bool assumptions_at_compile_time()
  {
    sat::solver solver   {satisfiable_formula()};
    // Two of the first five cannot both hold; the core names them.
    const bool unsat     {solver.solve({literal::positive(1), literal::positive(3)}) == sat::status::unsatisfiable};
    const bool core_ok   {solver.core().size() == 2};
    const bool sat_again {solver.solve({literal::positive(3)}) == sat::status::satisfiable && solver.model_value(literal::positive(3))};
    return unsat && core_ok && sat_again;
  }

  static_assert(assumptions_at_compile_time());

  //! \brief Many consecutive learnt units under the fastest decay: the clause increment must be rescaled without any
  //!        clause being bumped, or its conversion to a clause activity overflows (a compile error here).
  constexpr bool fastest_decays_stay_finite()
  {
    sat::solver_options options;
    options.clause_decay   = 0.5;
    options.variable_decay = 0.5;
    sat::solver solver {sat::parse_dimacs("p cnf 6 4\n1 6 2 0\n1 6 -2 0\n4 3 5 0\n4 3 -5 0\n"), options};
    const bool  first  {solver.solve() == sat::status::satisfiable};
    sat::solver chain  {sat::pigeonhole(5, 4), options};
    return first && chain.solve() == sat::status::unsatisfiable;
  }

  static_assert(fastest_decays_stay_finite());

  constexpr std::size_t dimacs_round_trip()
  {
    return sat::parse_dimacs(sat::to_dimacs(satisfiable_formula())).num_clauses();
  }

  static_assert(dimacs_round_trip() == satisfiable_formula().num_clauses());
} // namespace

TEST(the_frozen_model_satisfies_the_formula_at_run_time)
{
  const sat::cnf    formula {satisfiable_formula()};
  std::vector<bool> model(frozen_model.begin(), frozen_model.end());
  EXPECT(sat::satisfies(formula, model));
  std::size_t first_true {0};
  for (std::size_t v {0}; v < 5; ++v) {
    first_true += model[v] ? std::size_t {1} : std::size_t {0};
  }
  EXPECT_EQ(first_true, 1U);
  // The run-time solver, deterministic, finds the same model when it skips preprocessing as constant evaluation does.
  sat::solver_options options;
  options.preprocess = false;
  sat::solver solver {formula, options};
  EXPECT(solver.solve() == sat::status::satisfiable);
  EXPECT(solver.model() == model);
}

TEST(compile_time_checks_hold_at_run_time)
{
  EXPECT(pigeonhole_refuted(4));
  EXPECT(pigeonhole_proof_checks());
  EXPECT(assumptions_at_compile_time());
  EXPECT_EQ(dimacs_round_trip(), satisfiable_formula().num_clauses());
}
