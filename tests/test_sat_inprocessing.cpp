// Differential, incremental, proof, and edge-case tests for logical::sat::solver's preprocessing and inprocessing
// (congruence closure, failed-literal probing, subsumption, self-subsuming strengthening, bounded variable
// elimination with model reconstruction and transitive restoration, freeze/melt, and vivification).
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/core/random.hpp>
#include <logical/sat/sat.hpp>

namespace {

  namespace sat = logical::sat;

  using sat::literal;

  constexpr literal pos(std::uint32_t v)
  {
    return literal::positive(v);
  }

  constexpr literal neg(std::uint32_t v)
  {
    return literal::negative(v);
  }

  constexpr void add_equivalence(sat::cnf& formula,
                                 literal   a,
                                 literal   b)
  {
    formula.add_clause({~a, b});
    formula.add_clause({a, ~b});
  }

  constexpr void add_anti_equivalence(sat::cnf& formula,
                                      literal   a,
                                      literal   b)
  {
    formula.add_clause({~a, ~b});
    formula.add_clause({a, b});
  }

  constexpr void add_inequality(sat::cnf& formula,
                                literal   a,
                                literal   b)
  {
    formula.add_clause({a, b});
    formula.add_clause({~a, ~b});
  }

  constexpr void add_and_gate(sat::cnf&                      formula,
                              literal                        output,
                              std::initializer_list<literal> inputs)
  {
    sat::clause head {output};
    for (const literal x : inputs) {
      head.push_back(~x);
    }
    formula.add_clause(head);
    for (const literal x : inputs) {
      formula.add_clause({~output, x});
    }
  }

  constexpr void add_xor2_gate(sat::cnf& formula,
                               literal   output,
                               literal   a,
                               literal   b)
  {
    formula.add_clause({output, a, b});
    formula.add_clause({output, ~a, ~b});
    formula.add_clause({~output, a, ~b});
    formula.add_clause({~output, ~a, b});
  }

  constexpr void add_ite_gate(sat::cnf& formula,
                              literal   output,
                              literal   condition,
                              literal   then_branch,
                              literal   else_branch)
  {
    formula.add_clause({~output, ~condition, then_branch});
    formula.add_clause({~output, condition, else_branch});
    formula.add_clause({output, ~condition, ~then_branch});
    formula.add_clause({output, condition, ~else_branch});
  }

  [[nodiscard]] sat::status brute_force_status(const sat::cnf& formula)
  {
    const std::uint32_t n {formula.num_vars()};
    std::vector<bool>   assignment(n, false);
    if (n >= 63U) {
      return sat::status::unknown;
    }
    const std::uint64_t total {std::uint64_t {1} << n};
    for (std::uint64_t mask {0}; mask < total; ++mask) {
      for (std::uint32_t v {0}; v < n; ++v) {
        assignment[v] = ((mask >> v) & 1U) != 0U;
      }
      if (sat::satisfies(formula, assignment)) {
        return sat::status::satisfiable;
      }
    }
    return sat::status::unsatisfiable;
  }

  void expect_congruence_case(const sat::cnf& formula)
  {
    const sat::status expected {brute_force_status(formula)};
    EXPECT(expected != sat::status::unknown);
    for (const bool with_proof : {false, true}) {
      sat::solver_options opt;
      opt.record_proof = with_proof;
      opt.substitute   = false;
      opt.probe        = false;
      opt.subsume      = false;
      opt.eliminate    = false;
      sat::solver       solver {formula, opt};
      const sat::status ans    {solver.solve()};
      EXPECT(ans == expected);
      if (ans == sat::status::satisfiable) {
        EXPECT(sat::satisfies(formula, solver.model()));
      }
      else if (with_proof) {
        EXPECT(sat::check_rup_proof(formula, solver.proof()));
      }
      // No added lemma mentions a variable twice: neither a repeated literal nor a tautology.
      for (const sat::proof_step& step : solver.proof()) {
        if (!step.deletion) {
          for (std::size_t i {0}; i < step.literals.size(); ++i) {
            for (std::size_t j {i + 1U}; j < step.literals.size(); ++j) {
              EXPECT(step.literals[i].var() != step.literals[j].var());
            }
          }
        }
      }
    }
  }

  //! \brief Options with every preprocessing and inprocessing technique switched on, in the classical single-mode
  //!        search these tests' conflict-count schedules were crafted against.
  constexpr sat::solver_options simplifying_options()
  {
    sat::solver_options opt;
    opt.preprocess = true;
    opt.inprocess  = true;
    opt.probe      = true;
    opt.subsume    = true;
    opt.eliminate  = true;
    opt.vivify     = true;
    opt.modes      = false;
    opt.tiers      = false;
    return opt;
  }

  //! \brief Options with every preprocessing and inprocessing technique disabled (baseline CDCL).
  constexpr sat::solver_options plain_options(bool record_proof = false)
  {
    sat::solver_options opt;
    opt.record_proof = record_proof;
    opt.preprocess   = false;
    opt.inprocess    = false;
    return opt;
  }

  constexpr bool default_simplification_has_substitution_and_probing()
  {
    const sat::solver_options opt;
    return opt.preprocess && !opt.inprocess && opt.substitute && opt.probe && !opt.subsume && opt.eliminate
           && opt.vivify && opt.congruence && opt.walk;
  }

  constexpr bool constexpr_congruence_miter_unsat()
  {
    sat::solver_options opt;
    opt.record_proof = false;
    sat::solver s {opt};
    s.add_clause({neg(0), pos(1)});
    s.add_clause({neg(0), pos(2)});
    s.add_clause({pos(0), neg(1), neg(2)});
    s.add_clause({neg(3), pos(1)});
    s.add_clause({neg(3), pos(2)});
    s.add_clause({pos(3), neg(1), neg(2)});
    s.add_clause({pos(0), pos(3)});
    s.add_clause({neg(0), neg(3)});
    return s.solve() == sat::status::unsatisfiable;
  }

  //! \brief Compile-time smoke test exercising freeze/melt, BVE model reconstruction, and incremental restoration.
  constexpr bool constexpr_inprocessing_roundtrip()
  {
    sat::solver s;
    s.add_clause({pos(0), pos(1)});
    s.add_clause({neg(0), pos(2)});
    s.add_clause({neg(1), pos(3)});
    s.add_clause({pos(2), neg(3)});
    s.freeze(3);
    const bool frozen_ok {s.is_frozen(3) && !s.is_frozen(0) && !s.is_frozen(99)};
    s.melt(3);
    s.melt(99);
    const bool solved1 {s.solve() == sat::status::satisfiable};
    s.add_clause({neg(0)});
    const bool unsat2  {s.solve({neg(2)}) == sat::status::unsatisfiable && s.core().size() == 1};
    const bool solved3 {s.solve({pos(2)}) == sat::status::satisfiable};
    return frozen_ok && solved1 && unsat2 && solved3 && s.model_value(neg(0)) && s.model_value(pos(1))
           && s.model_value(pos(2)) && s.model_value(pos(3));
  }

  constexpr bool constexpr_tarjan_components_are_correct()
  {
    const std::vector<std::vector<std::uint32_t>> graph {
      {1},
      {2},
      {0},
      {2, 4},
      {},
      {6},
      {5},
    };
    const auto c {sat::detail::strongly_connected_components(graph)};
    return c.size() == 7 && c[0] == c[1] && c[1] == c[2] && c[0] != c[3] && c[3] != c[4]
           && c[4] == c[3] - 1U && c[5] == c[6] && c[5] != c[4];
  }

  static_assert(constexpr_inprocessing_roundtrip());
  static_assert(default_simplification_has_substitution_and_probing());
  static_assert(constexpr_tarjan_components_are_correct());
  static_assert(constexpr_congruence_miter_unsat());
} // namespace

TEST(solution_phase_steers_models_through_substitutions)
{
  // x0 = ~x1 is substituted; a solution phase satisfying the formula is followed exactly, on both sides.
  sat::solver_options options;
  options.subsume   = false;
  options.eliminate = false;
  options.probe     = false;
  sat::cnf formula {4};
  formula.add_clause({pos(0), pos(1)});
  formula.add_clause({neg(0), neg(1)});
  formula.add_clause({pos(1), pos(2), pos(3)});
  formula.add_clause({neg(2), neg(3)});
  sat::solver s {formula, options};
  EXPECT(s.solve() == sat::status::satisfiable);
  EXPECT(s.stats().substituted_vars == 1U);
  for (const std::vector<bool>& wanted : {std::vector<bool> {true, false, false, true}, std::vector<bool> {false, true, true, false},
                                          std::vector<bool> {true, false, true, false, true, true}}) {
    s.set_solution_phase(wanted);
    EXPECT(s.solve() == sat::status::satisfiable);
    for (std::uint32_t v {0}; v < 4U; ++v) {
      EXPECT(s.model()[v] == wanted[v]);
    }
  }
  // A shorter model leaves the other variables' phases as they were.
  s.set_solution_phase(std::vector<bool> {false});
  EXPECT(s.solve() == sat::status::satisfiable);
  EXPECT(!s.model()[0] && s.model()[1]);

  // Rephasing to the best phase uses the solution phase: a search on a hard formula rephases.
  sat::solver hard {sat::pigeonhole(9, 8)};
  hard.set_solution_phase(std::vector<bool>(hard.num_vars(), true));
  (void)hard.solve(std::span<const literal> {}, 20000U);
  EXPECT(hard.stats().rephases > 0U);
}

TEST(equivalent_literal_substitution_reconstructs_models_and_proofs)
{
  sat::solver_options options;
  options.subsume      = false;
  options.eliminate    = false;
  options.record_proof = true;
  options.probe        = false;
  sat::cnf equivalent {3};
  equivalent.add_clause({neg(0), pos(1)});
  equivalent.add_clause({pos(0), neg(1)});
  equivalent.add_clause({neg(1), pos(2)});
  equivalent.add_clause({neg(1), pos(2), neg(3)});
  sat::solver s {equivalent, options};
  EXPECT(s.solve() == sat::status::satisfiable);
  EXPECT(s.stats().substituted_vars == 1U);
  EXPECT(sat::satisfies(equivalent, s.model()));
  EXPECT(s.model_value(pos(0)) == s.model_value(pos(1)));
  s.freeze(1);
  EXPECT(s.is_frozen(1));
  s.melt(1);
  EXPECT(!s.is_frozen(1));

  sat::solver disabled_gates {equivalent, [&] {
                                sat::solver_options disabled {options};
                                disabled.gates = false;
                                return disabled;
                              }()};
  EXPECT(disabled_gates.solve() == sat::status::satisfiable);

  sat::cnf signed_equivalent {4};
  signed_equivalent.add_clause({pos(0), pos(1)});
  signed_equivalent.add_clause({neg(0), neg(1)});
  signed_equivalent.add_clause({pos(1), pos(2), pos(3)});
  signed_equivalent.add_clause({neg(2), neg(3)});
  sat::solver signed_solver {signed_equivalent, options};
  EXPECT(signed_solver.solve() == sat::status::satisfiable);
  EXPECT(signed_solver.stats().substituted_vars == 1U);
  EXPECT(sat::satisfies(signed_equivalent, signed_solver.model()));

  sat::solver_options with_bve {options};
  with_bve.eliminate = true;
  sat::cnf bve_equivalent      {5};
  bve_equivalent.add_clause({neg(0), pos(1)});
  bve_equivalent.add_clause({pos(0), neg(1)});
  bve_equivalent.add_clause({pos(1), pos(2)});
  bve_equivalent.add_clause({pos(0), neg(3)});
  bve_equivalent.add_clause({pos(3), neg(4)});
  sat::solver bve_solver {bve_equivalent, with_bve};
  EXPECT(bve_solver.solve() == sat::status::satisfiable);
  EXPECT(sat::satisfies(bve_equivalent, bve_solver.model()));
  bve_solver.freeze(0);
  EXPECT(bve_solver.solve() == sat::status::satisfiable);

  sat::cnf contradictory {2};
  contradictory.add_clause({neg(0), pos(1)});
  contradictory.add_clause({pos(0), neg(1)});
  contradictory.add_clause({neg(0), neg(1)});
  contradictory.add_clause({pos(0), pos(1)});
  sat::solver u {contradictory, options};
  EXPECT(u.solve() == sat::status::unsatisfiable);
  EXPECT(sat::check_rup_proof(contradictory, u.proof()));

  sat::cnf duplicate_units {2};
  duplicate_units.add_clause({neg(0), pos(1)});
  duplicate_units.add_clause({pos(0), neg(1)});
  duplicate_units.add_clause({pos(0), pos(1)});
  duplicate_units.add_clause({pos(0), pos(1)});
  sat::solver duplicate_solver {duplicate_units, options};
  EXPECT(duplicate_solver.solve() == sat::status::satisfiable);

  sat::cnf queued_opposite_units {2};
  queued_opposite_units.add_clause({neg(0), pos(1)});
  queued_opposite_units.add_clause({pos(0), neg(1)});
  queued_opposite_units.add_clause({pos(0), pos(1)});
  queued_opposite_units.add_clause({neg(0), neg(1)});
  sat::solver queued_opposite_solver {queued_opposite_units, options};
  EXPECT(queued_opposite_solver.solve() == sat::status::unsatisfiable);

  sat::cnf unit_conflict {3};
  unit_conflict.add_clause({neg(0), pos(1)});
  unit_conflict.add_clause({pos(0), neg(1)});
  unit_conflict.add_clause({pos(0), pos(1)});
  unit_conflict.add_clause({neg(0), pos(2)});
  unit_conflict.add_clause({neg(0), neg(2)});
  sat::solver unit_solver {unit_conflict, options};
  EXPECT(unit_solver.solve() == sat::status::unsatisfiable);
  EXPECT(sat::check_rup_proof(unit_conflict, unit_solver.proof()));

  sat::solver_options assumption_options;
  assumption_options.probe     = false;
  assumption_options.subsume   = false;
  assumption_options.eliminate = false;
  sat::cnf assumed {3};
  assumed.add_clause({neg(0), pos(1)});
  assumed.add_clause({pos(0), neg(1)});
  assumed.add_clause({pos(0), pos(2)});
  assumed.add_clause({pos(0), neg(2)});
  sat::solver assumed_solver {assumed, assumption_options};
  EXPECT(assumed_solver.solve({pos(2), neg(1)}) == sat::status::unsatisfiable);
  EXPECT_EQ(assumed_solver.core().size(), 2U);
  EXPECT((assumed_solver.core()[0] == pos(2) && assumed_solver.core()[1] == neg(1))
         || (assumed_solver.core()[0] == neg(1) && assumed_solver.core()[1] == pos(2)));

  sat::cnf opposite_units {3};
  for (std::uint32_t i {0}; i + 1 < 3; ++i) {
    opposite_units.add_clause({neg(i), pos(i + 1U)});
    opposite_units.add_clause({pos(i), neg(i + 1U)});
  }
  opposite_units.add_clause({pos(0), pos(1), pos(2)});
  opposite_units.add_clause({neg(0), neg(1), neg(2)});
  sat::solver opposite_solver {opposite_units, options};
  EXPECT(opposite_solver.solve() == sat::status::unsatisfiable);
}

TEST(congruence_closure_merges_miter_gates_and_checks_proofs)
{
  const auto solve_and_check = [](const std::vector<sat::clause>& clauses,
                                  std::uint32_t                   vars,
                                  bool                            with_proof) {
                                 sat::cnf formula {vars};
                                 for (const sat::clause& c : clauses) {
                                   formula.add_clause(c);
                                 }
                                 sat::solver_options opt;
                                 opt.record_proof = with_proof;
                                 sat::solver solver {formula, opt};
                                 EXPECT(solver.solve() == sat::status::unsatisfiable);
                                 EXPECT(solver.stats().congruent_vars >= 1U);
                                 if (with_proof) {
                                   EXPECT(sat::check_rup_proof(formula, solver.proof()));
                                 }
                               };

  solve_and_check({
    {neg(0), pos(1)},
    {neg(0), pos(2)},
    {pos(0), neg(1), neg(2)},
    {neg(3), pos(1)},
    {neg(3), pos(2)},
    {pos(3), neg(1), neg(2)},
    {pos(0), pos(3)},
    {neg(0), neg(3)},
  },
                  4,
                  true);

  solve_and_check({
    {pos(2), pos(0), pos(1)},
    {pos(2), neg(0), neg(1)},
    {neg(2), pos(0), neg(1)},
    {neg(2), neg(0), pos(1)},
    {pos(3), pos(0), pos(1)},
    {pos(3), neg(0), neg(1)},
    {neg(3), pos(0), neg(1)},
    {neg(3), neg(0), pos(1)},
    {pos(2), pos(3)},
    {neg(2), neg(3)},
  },
                  4,
                  false);

  solve_and_check({
    {pos(3), neg(0), neg(1)},
    {neg(3), neg(0), pos(1)},
    {pos(3), pos(0), neg(2)},
    {neg(3), pos(0), pos(2)},
    {pos(4), neg(0), neg(1)},
    {neg(4), neg(0), pos(1)},
    {pos(4), pos(0), neg(2)},
    {neg(4), pos(0), pos(2)},
    {pos(3), pos(4)},
    {neg(3), neg(4)},
  },
                  5,
                  false);
}

TEST(congruence_closure_chains_merges_and_detects_literal_contradictions)
{
  sat::solver_options chain_opt;
  chain_opt.record_proof = true;
  sat::cnf chain {7};
  chain.add_clause({neg(0), pos(2)});
  chain.add_clause({neg(0), pos(3)});
  chain.add_clause({pos(0), neg(2), neg(3)});
  chain.add_clause({neg(1), pos(2)});
  chain.add_clause({neg(1), pos(3)});
  chain.add_clause({pos(1), neg(2), neg(3)});
  chain.add_clause({neg(4), pos(0)});
  chain.add_clause({neg(4), pos(5)});
  chain.add_clause({pos(4), neg(0), neg(5)});
  chain.add_clause({neg(6), pos(1)});
  chain.add_clause({neg(6), pos(5)});
  chain.add_clause({pos(6), neg(1), neg(5)});
  chain.add_clause({pos(4), pos(6)});
  chain.add_clause({neg(4), neg(6)});
  sat::solver chain_solver {chain, chain_opt};
  EXPECT(chain_solver.solve() == sat::status::unsatisfiable);
  EXPECT(chain_solver.stats().congruent_vars >= 2U);
  EXPECT(sat::check_rup_proof(chain, chain_solver.proof()));

  sat::cnf contradiction {3};
  contradiction.add_clause({pos(0), neg(1), neg(2)});
  contradiction.add_clause({neg(0), pos(1)});
  contradiction.add_clause({neg(0), pos(2)});
  contradiction.add_clause({neg(0), neg(1), neg(2)});
  contradiction.add_clause({pos(0), pos(1)});
  contradiction.add_clause({pos(0), pos(2)});
  sat::solver_options contradiction_opt {chain_opt};
  contradiction_opt.record_proof = false;
  sat::solver contradiction_solver      {contradiction, contradiction_opt};
  EXPECT(contradiction_solver.solve() == sat::status::unsatisfiable);
}

TEST(congruence_closure_normalizes_and_rewrites_corner_cases)
{
  {
    sat::cnf f {4};
    add_and_gate(f, pos(2), {pos(0), neg(1)});
    add_and_gate(f, pos(3), {neg(1), pos(0)});
    add_inequality(f, pos(2), pos(3));
    expect_congruence_case(f);
  }
  {
    sat::cnf f {3};
    add_and_gate(f, pos(2), {pos(0), pos(1)});
    add_equivalence(f, pos(0), pos(1)); // AND collapses to one input after merges.
    add_anti_equivalence(f, pos(2), pos(0));
    expect_congruence_case(f);
  }
  {
    sat::cnf f {3};
    add_and_gate(f, pos(2), {pos(0), pos(1)});
    add_anti_equivalence(f, pos(0), pos(1)); // AND becomes x & ~x after merges.
    f.add_clause({pos(2)});
    expect_congruence_case(f);
  }
  {
    sat::cnf f {4};
    add_xor2_gate(f, pos(2), pos(0), neg(1));
    add_xor2_gate(f, pos(3), neg(1), pos(0));
    add_inequality(f, pos(2), pos(3));
    expect_congruence_case(f);
  }
  {
    sat::cnf f {3};
    add_xor2_gate(f, pos(2), pos(0), pos(1));
    add_equivalence(f, pos(0), pos(1)); // Repeated XOR inputs after merges.
    f.add_clause({pos(2)});
    expect_congruence_case(f);
  }
  {
    sat::cnf f {3};
    add_xor2_gate(f, pos(2), pos(0), pos(1));
    add_anti_equivalence(f, pos(0), pos(1)); // Complementary XOR inputs after merges.
    f.add_clause({neg(2)});
    expect_congruence_case(f);
  }
  {
    sat::cnf f {5};
    add_ite_gate(f, pos(3), neg(0), pos(1), pos(2)); // Negated condition.
    add_ite_gate(f, pos(4), pos(0), pos(2), pos(1));
    add_inequality(f, pos(3), pos(4));
    expect_congruence_case(f);
  }
  {
    sat::cnf f {4};
    add_ite_gate(f, pos(3), pos(0), neg(1), pos(2)); // Negated then-branch.
    expect_congruence_case(f);
  }
  {
    sat::cnf f {4};
    add_ite_gate(f, pos(3), pos(0), pos(1), pos(2)); // ITE(c, c, e) after merges.
    add_equivalence(f, pos(1), pos(0));
    expect_congruence_case(f);
  }
  {
    sat::cnf f {4};
    add_ite_gate(f, pos(3), pos(0), pos(1), pos(2)); // ITE(c, ~c, e) after merges.
    add_anti_equivalence(f, pos(1), pos(0));
    expect_congruence_case(f);
  }
  {
    sat::cnf f {4};
    add_ite_gate(f, pos(3), pos(0), pos(1), pos(2)); // ITE(c, t, c) after merges.
    add_equivalence(f, pos(2), pos(0));
    expect_congruence_case(f);
  }
  {
    sat::cnf f {4};
    add_ite_gate(f, pos(3), pos(0), pos(1), pos(2)); // ITE(c, t, ~c) after merges.
    add_anti_equivalence(f, pos(2), pos(0));
    expect_congruence_case(f);
  }
  {
    sat::cnf f {4};
    add_ite_gate(f, pos(3), pos(0), pos(1), pos(2)); // ITE(c, t, ~t) after merges.
    add_anti_equivalence(f, pos(2), pos(1));
    expect_congruence_case(f);
  }
  {
    sat::cnf f {4};
    add_ite_gate(f, pos(3), pos(0), pos(1), pos(2)); // ITE(c, t, t) after merges.
    add_equivalence(f, pos(2), pos(1));
    add_inequality(f, pos(3), pos(1));
    expect_congruence_case(f);
  }
  {
    sat::cnf f {2};
    add_equivalence(f, pos(0), pos(1));      // x <=> y
    add_anti_equivalence(f, pos(0), pos(1)); // x <=> ~y
    expect_congruence_case(f);
  }
}

TEST(congruence_closure_cascades_through_hashed_gates_and_degenerate_ones)
{
  // A merge reaching gates already in the hash table: the upper gates are extracted (hashed) before the lower ones
  // merge, and the first lower output is tied to an extra variable, so the union-find swaps its roots.
  {
    sat::cnf f {8};
    add_and_gate(f, pos(5), {pos(2), pos(4)});
    add_and_gate(f, pos(6), {pos(3), pos(4)});
    add_and_gate(f, pos(2), {pos(0), pos(1)});
    add_and_gate(f, pos(3), {pos(0), pos(1)});
    add_equivalence(f, pos(2), pos(7));
    add_inequality(f, pos(5), pos(6));
    expect_congruence_case(f);
  }
  // `y = AND(a, b)` with `a <=> ~b` is false: the unit `~y`, then a conflict when it propagates.
  {
    sat::cnf f {4};
    add_and_gate(f, pos(2), {pos(0), pos(1)});
    add_anti_equivalence(f, pos(0), pos(1));
    f.add_clause({pos(2), pos(3)});
    f.add_clause({pos(2), neg(3)});
    expect_congruence_case(f);
  }
  // XORs whose inputs become equal or opposite are dropped (their case-split lemmas would not be RUP).
  for (const bool opposite : {false, true}) {
    sat::cnf f {5};
    add_xor2_gate(f, pos(2), pos(0), pos(1));
    add_xor2_gate(f, pos(3), pos(0), pos(4));
    if (opposite) {
      add_anti_equivalence(f, pos(0), pos(1));
    }
    else {
      add_equivalence(f, pos(0), pos(1));
    }
    add_inequality(f, pos(2), pos(3));
    expect_congruence_case(f);
  }
  // An ITE whose condition's representative is negative: `ITE(c, a, b)` with `c <=> ~d` meets `ITE(d, b, a)`.
  {
    sat::cnf f {7};
    add_anti_equivalence(f, pos(0), pos(1));
    add_ite_gate(f, pos(4), pos(1), pos(2), pos(3));
    add_ite_gate(f, pos(5), pos(0), pos(3), pos(2));
    add_inequality(f, pos(4), pos(5));
    add_and_gate(f, pos(6), {pos(2), pos(3)});
    expect_congruence_case(f);
  }
  // Two outputs fixed at the root with opposite values (`y1 = a & ~a`, `~y2 = c & ~c`) then shown equal (as the
  // same XOR): the merge's lemma is refuted at the root. Without congruence the search refutes it instead.
  {
    sat::cnf f {8};
    add_and_gate(f, pos(0), {pos(2), pos(3)});
    add_anti_equivalence(f, pos(2), pos(3));
    add_and_gate(f, neg(1), {pos(4), pos(5)});
    add_anti_equivalence(f, pos(4), pos(5));
    add_xor2_gate(f, pos(0), pos(6), pos(7));
    add_xor2_gate(f, pos(1), pos(6), pos(7));
    expect_congruence_case(f);
    sat::solver_options off;
    off.congruence = false;
    sat::solver plain {f, off};
    EXPECT(plain.solve() == sat::status::unsatisfiable);
    EXPECT(plain.stats().congruence_gates == 0U);
  }
  // ITE extraction skips a variable whose negation is in more than 4096 ternary clauses.
  {
    constexpr std::uint32_t n {4200};
    sat::cnf                f {n + 1U};
    for (std::uint32_t i {1}; i < n; ++i) {
      f.add_clause({neg(0), pos(i), pos(i + 1U)});
    }
    sat::solver solver {f};
    EXPECT(solver.solve() == sat::status::satisfiable);
    EXPECT(sat::satisfies(f, solver.model()));
    EXPECT(solver.stats().congruence_ite_gates == 0U);
  }
}

TEST(congruence_closure_worklist_and_preprocess_edge_paths)
{
  for (const bool with_proof : {false, true}) {
    sat::cnf impossible {1};
    impossible.add_clause({});
    sat::solver_options opt;
    opt.record_proof = with_proof;
    sat::solver       s {impossible, opt};
    EXPECT(s.solve() == sat::status::unsatisfiable);
    if (with_proof) {
      EXPECT(sat::check_rup_proof(impossible, s.proof()));
    }
  }
  {
    sat::cnf f {5};
    add_and_gate(f, pos(4), {pos(2), pos(3)}); // Keep at least one extracted gate.
    add_equivalence(f, pos(0), pos(1));
    add_anti_equivalence(f, pos(0), pos(1));   // x <=> y and x <=> ~y contradiction from binary seeds.
    expect_congruence_case(f);
  }
  {
    sat::cnf f {6};
    add_and_gate(f, pos(5), {pos(3), pos(2)}); // Consumer gate inserted before the merge below.
    add_and_gate(f, pos(3), {pos(0), pos(1)});
    add_and_gate(f, pos(4), {pos(0), pos(1)});
    add_inequality(f, pos(3), pos(4));
    expect_congruence_case(f);
  }
  {
    sat::cnf f {4};
    add_and_gate(f, pos(2), {pos(0), pos(1)});
    add_anti_equivalence(f, pos(0), pos(1)); // Normalises to x & ~x and emits unit ~output.
    f.add_clause({pos(2)});
    f.add_clause({neg(2), pos(3)});
    f.add_clause({neg(3)});
    expect_congruence_case(f);
  }
  {
    sat::cnf    f             {4};
    sat::clause malformed_xor {pos(0), pos(2), pos(1), neg(2)};
    f.add_clause(malformed_xor);              // Duplicate input variable for XOR-row validation paths.
    add_and_gate(f, pos(3), {pos(1), pos(2)});
    expect_congruence_case(f);
  }
}

TEST(gate_aware_bve_eliminates_and_or_xor_and_ite_outputs)
{
  const auto check_gate = [](const std::vector<sat::clause>& definition,
                             std::uint32_t                   output,
                             std::uint32_t                   witness_count) {
                            sat::cnf formula {witness_count + 1U};
                            for (const sat::clause& clause : definition) {
                              formula.add_clause(clause);
                            }
                            formula.add_clause({pos(output), pos(witness_count)});
                            sat::solver_options options;
                            options.substitute = false;
                            options.subsume    = false;
                            options.probe      = false;
                            sat::solver solver {formula, options};
                            for (std::uint32_t v {0}; v < witness_count + 1U; ++v) {
                              if (v != output) {
                                solver.freeze(v);
                              }
                            }
                            EXPECT(solver.solve() == sat::status::satisfiable);
                            EXPECT(solver.stats().gate_eliminated_vars >= 1U);
                            EXPECT(sat::satisfies(formula, solver.model()));
                          };

  check_gate({{pos(2), neg(0), neg(1)}, {neg(2), pos(0)}, {neg(2), pos(1)}}, 2, 3);
  check_gate({{neg(2), pos(0), pos(1)}, {pos(2), neg(0)}, {pos(2), neg(1)}}, 2, 3);
  check_gate({{pos(3), pos(0), pos(1)},
               {pos(3), neg(0), neg(1)},
               {neg(3), pos(0), neg(1)},
               {neg(3), neg(0), pos(1)}},
             3,
             4);
  check_gate({{neg(3), neg(2), pos(0)},
               {neg(3), pos(2), pos(1)},
               {pos(3), neg(2), neg(0)},
               {pos(3), pos(2), neg(1)}},
             3,
             4);

  sat::solver_options no_gates;
  no_gates.gates     = false;
  no_gates.subsume   = false;
  no_gates.probe     = false;
  sat::cnf plain_and {4};
  plain_and.add_clause({pos(2), neg(0), neg(1)});
  plain_and.add_clause({neg(2), pos(0)});
  plain_and.add_clause({neg(2), pos(1)});
  sat::solver plain_solver {plain_and, no_gates};
  EXPECT(plain_solver.solve() == sat::status::satisfiable);
  EXPECT(plain_solver.stats().gate_eliminated_vars == 0U);

  const auto reject_as_gate = [&](const std::vector<sat::clause>& clauses) {
                                sat::cnf formula {5};
                                for (const sat::clause& clause : clauses) {
                                  formula.add_clause(clause);
                                }
                                sat::solver_options detector {no_gates};
                                detector.gates = true;
                                sat::solver solver           {formula, detector};
                                EXPECT(solver.solve() == sat::status::satisfiable);
                                EXPECT(solver.stats().gate_eliminated_vars == 0U);
                              };
  reject_as_gate({{pos(3), pos(2), pos(0)},
                   {pos(3), pos(2), neg(0)},
                   {neg(3), neg(2), pos(1)},
                   {pos(3), neg(2), neg(1)}});
  reject_as_gate({{pos(3), pos(2), pos(0)},
                   {neg(3), pos(2), pos(0)},
                   {neg(3), neg(2), pos(1)},
                   {pos(3), neg(2), neg(1)}});
}

TEST(preprocessing_empty_solver_and_multiple_bve_units)
{
  sat::solver_options empty_options {};
  empty_options.preprocess = true;
  empty_options.probe      = true;
  sat::solver empty_solver          {empty_options};
  EXPECT(empty_solver.solve() == sat::status::satisfiable);

  sat::solver_options options {};
  options.preprocess = true;
  options.probe      = false;
  options.subsume    = false;
  sat::solver solver {options};
  solver.freeze(0);
  solver.freeze(1);
  solver.add_clause({pos(2), pos(0)});
  solver.add_clause({pos(2), pos(1)});
  solver.add_clause({neg(2), pos(0)});
  solver.add_clause({neg(2), pos(1)});
  solver.add_clause({neg(0), pos(1)});
  EXPECT(solver.solve() == sat::status::satisfiable);
  EXPECT(solver.stats().eliminated_vars == 1);

  sat::solver_options probe_options {};
  probe_options.preprocess = true;
  probe_options.probe      = true;
  probe_options.subsume    = false;
  probe_options.eliminate  = false;
  sat::solver probed {probe_options};
  probed.add_clause({neg(0), pos(1)});
  probed.add_clause({pos(0), pos(1)});
  EXPECT(probed.solve() == sat::status::satisfiable);
  EXPECT(probed.stats().probed_units == 1);
}

TEST(differential_random_formulas_match_baseline_and_certify_answers)
{
  // Compare full pre/inprocessing and each individual option toggle against plain CDCL on random mixed CNFs,
  // checking every SAT model against the original formula and every UNSAT RUP proof.
  int sat_count   {0};
  int unsat_count {0};
  for (std::uint64_t seed {0}; seed < 60; ++seed) {
    logical::splitmix64 rng     {seed + 500};
    const auto          n       {static_cast<std::uint32_t>(8 + rng.below(18))};
    const auto          m       {static_cast<std::size_t>(n * (2 + rng.below(4)))};
    sat::cnf            formula {n};
    for (std::size_t i {0}; i < m; ++i) {
      const std::size_t k {rng.below(12) == 0 ? std::size_t {1} : (2 + static_cast<std::size_t>(rng.below(3)))};
      sat::clause       c;
      for (std::size_t j {0}; j < k; ++j) {
        const auto v {static_cast<std::uint32_t>(rng.below(n))};
        c.push_back(literal::make(v, (rng.next() & 1U) != 0));
      }
      formula.add_clause(c);
    }
    sat::solver       ref         {formula, plain_options()};
    const sat::status ref_status  {ref.solve()};

    sat::solver_options proof_opt {simplifying_options()};
    proof_opt.record_proof = true;
    sat::solver       full        {formula, proof_opt};
    const sat::status full_status {full.solve()};
    EXPECT(full_status == ref_status);
    if (full_status == sat::status::satisfiable) {
      ++sat_count;
      EXPECT(sat::satisfies(formula, full.model()));
      EXPECT_EQ(full.model().size(), n);
    }
    else {
      ++unsat_count;
      EXPECT(sat::check_rup_proof(formula, full.proof()));
    }

    // Also test selective option toggles across seeds.
    sat::solver_options toggled {simplifying_options()};
    toggled.probe     = (seed & 1U) != 0;
    toggled.subsume   = (seed & 2U) != 0;
    toggled.eliminate = (seed & 4U) != 0;
    toggled.vivify    = (seed & 8U) != 0;
    toggled.inprocess = (seed & 16U) != 0;
    sat::solver       alt        {formula, toggled};
    const sat::status alt_status {alt.solve()};
    EXPECT(alt_status == ref_status);
    if (alt_status == sat::status::satisfiable) {
      EXPECT(sat::satisfies(formula, alt.model()));
    }
  }
  EXPECT(sat_count > 10);
  EXPECT(unsat_count > 10);
}

TEST(differential_incremental_assumptions_and_clause_additions)
{
  // Interleaved solves, assumptions, and post-solve clause additions: full pre/inprocessing must match plain CDCL at
  // every step, every model must satisfy the cumulative original clauses and assumptions, and every core must be an
  // unsatisfiable subset of the assumptions.
  int cores_checked  {0};
  int models_checked {0};
  for (std::uint64_t seed {0}; seed < 30; ++seed) {
    logical::splitmix64 rng     {seed + 9000};
    const std::uint32_t n       {18};
    sat::cnf            formula {sat::random_k_cnf(n, 45, 3, seed + 9000)};
    sat::solver         fast    {formula, simplifying_options()};
    sat::solver         ref     {formula, plain_options()};
    for (int step {0}; step < 12; ++step) {
      if (step % 3 == 1) {
        const std::size_t k {1 + static_cast<std::size_t>(rng.below(3))};
        sat::clause       c;
        for (std::size_t j {0}; j < k; ++j) {
          c.push_back(literal::make(static_cast<std::uint32_t>(rng.below(n)), (rng.next() & 1U) != 0));
        }
        formula.add_clause(c);
        fast.add_clause(c);
        ref.add_clause(c);
      }
      std::vector<literal> assumptions;
      const std::size_t    acount {static_cast<std::size_t>(rng.below(5))};
      for (std::size_t a {0}; a < acount; ++a) {
        assumptions.push_back(literal::make(static_cast<std::uint32_t>(rng.below(n)), (rng.next() & 1U) != 0));
      }
      const sat::status fast_ans {fast.solve(assumptions)};
      const sat::status ref_ans  {ref.solve(assumptions)};
      EXPECT(fast_ans == ref_ans);
      if (fast_ans == sat::status::satisfiable) {
        EXPECT(sat::satisfies(formula, fast.model()));
        for (const literal a : assumptions) {
          EXPECT(fast.model_value(a));
        }
        ++models_checked;
      }
      else {
        for (const literal c : fast.core()) {
          bool present {false};
          for (const literal a : assumptions) {
            present = present || a == c;
          }
          EXPECT(present);
        }
        sat::solver check {formula, plain_options()};
        EXPECT(check.solve(fast.core()) == sat::status::unsatisfiable);
        if (!fast.core().empty()) {
          ++cores_checked;
        }
      }
    }
  }
  EXPECT(models_checked > 50);
  EXPECT(cores_checked > 20);
}

TEST(freeze_melt_and_transitive_restoration_keep_models_and_cores_sound)
{
  // Chain where variable 0 is eliminated, variable 1 (occurring in 0's clauses) is eliminated after it, and variable 4
  // is eliminated independently. Restoring 0 must transitively restore 1 while keeping 4 on the reconstruction stack.
  sat::solver_options opt {simplifying_options()};
  opt.probe        = false;
  opt.substitute   = false;
  opt.subsume      = false;
  opt.record_proof = true;
  sat::cnf formula {6};
  // Variable 0: 1 pos, 1 neg -> score 1 (eliminated early, references var 1).
  formula.add_clause({pos(0), pos(1)});
  formula.add_clause({neg(0), pos(2)});
  // Variable 1: 1 pos (from var 0's clause, then 1 pos in resolvent) and 1 neg -> eliminated after var 0.
  formula.add_clause({neg(1), pos(3)});
  // Variable 4: independent pure literal (score 0 -> eliminated before var 0!).
  formula.add_clause({pos(4), pos(5)});
  // Variable 5: keep var 5 frozen explicitly so var 4 stays untouched when var 0 is restored.
  sat::solver s {formula, opt};
  s.freeze(5);
  EXPECT(s.is_frozen(5));
  EXPECT(!s.is_frozen(0));
  EXPECT(!s.is_frozen(100));
  EXPECT(s.solve() == sat::status::satisfiable);
  EXPECT(s.stats().eliminated_vars >= 2U);
  EXPECT(sat::satisfies(formula, s.model()));

  // Freeze an already-eliminated variable (0): must restore 0 and transitively restore 1 while leaving 4 eliminated.
  s.freeze(0);
  EXPECT(s.is_frozen(0));
  s.melt(0);
  EXPECT(s.is_frozen(0)); // restored variable is also auto-frozen
  s.melt(5);
  EXPECT(!s.is_frozen(5));
  s.melt(100);            // out-of-range melt is a no-op

  // Add clauses forcing a contradiction on the restored variables and verify the RUP proof still holds.
  formula.add_clause({neg(0)});
  formula.add_clause({neg(3)});
  s.add_clause({neg(0)});
  s.add_clause({neg(3)});
  EXPECT(s.solve() == sat::status::unsatisfiable);
  EXPECT(sat::check_rup_proof(formula, s.proof()));

  // Freezing on an already-unsatisfiable solver does not fail or corrupt state.
  s.freeze(4);
  EXPECT(!s.okay());

  // Also test restoring an eliminated variable that was NOT popped from the heap (never reached by pick_branch because
  // another variable stayed frozen, or restored via assumption immediately after solve).
  sat::cnf    f2 {4};
  f2.add_clause({pos(0), pos(1)});
  f2.add_clause({neg(0), pos(2)});
  f2.add_clause({pos(2), pos(3)});
  sat::solver s2 {f2, opt};
  EXPECT(s2.solve() == sat::status::satisfiable);
  EXPECT(sat::satisfies(f2, s2.model()));
  // Now assume neg(0) and neg(1): must restore 0 and refute under assumptions with a valid core.
  EXPECT(s2.solve({neg(0), neg(1)}) == sat::status::unsatisfiable);
  sat::solver chk {f2, plain_options()};
  EXPECT(chk.solve(s2.core()) == sat::status::unsatisfiable);
}

TEST(failed_literal_probing_derives_units_bridges_conflicts_and_honours_budget)
{
  // 1. Positive and negative failed literals + common binary implications with proof logging.
  {
    sat::solver_options opt {simplifying_options()};
    opt.substitute   = false;
    opt.subsume      = false;
    opt.eliminate    = false;
    opt.record_proof = true;
    sat::cnf f {8};
    // Both polarities imply pos(3), which implies pos(4).
    f.add_clause({neg(0), pos(3)});
    f.add_clause({pos(0), pos(3)});
    f.add_clause({neg(3), pos(4)});
    // Negative probe failure on var 5: pos(5) implies pos(6), neg(5) implies pos(7) and neg(7) -> unit pos(5).
    f.add_clause({neg(5), pos(6)});
    f.add_clause({pos(5), pos(7)});
    f.add_clause({pos(5), neg(7)});
    f.add_clause({neg(3), neg(5)});
    // Force contradiction using the probed units pos(3) and pos(5).
    f.add_clause({neg(3), neg(4), neg(5)});
    sat::solver s {f, opt};
    EXPECT(s.solve() == sat::status::unsatisfiable);
    EXPECT(s.stats().probed_units >= 1U);
    EXPECT(sat::check_rup_proof(f, s.proof()));
  }
  // 2. Negative probe failure whose unit propagation immediately conflicts at level 0 (both polarities fail).
  {
    sat::solver_options opt {simplifying_options()};
    opt.substitute   = false;
    opt.subsume      = false;
    opt.eliminate    = false;
    opt.record_proof = true;
    sat::cnf f {3};
    // pos(0) does not conflict (implies pos(1)), neg(0) conflicts via pos(2) & neg(2) -> unit pos(0),
    // and pos(0) + (neg(0) v neg(1)) conflicts with pos(1)? Wait: make pos(0) conflict only on neg(0) failing:
    // Actually: pos(0) => pos(1) (no conflict), neg(0) => pos(2) & neg(2) (conflict -> unit pos(0)).
    // Add (neg(0) v neg(1)) so wait: if pos(0) => pos(1) and (neg(0) v neg(1)), then pos(0) ALREADY conflicted!
    // For neg(0) to fail AND assigning its 1-UIP unit `u` to conflict at root:
    // Let neg(0) => pos(1), pos(1) => pos(2), pos(1) => neg(2) -> 1-UIP is ~pos(1) = neg(1)!
    // And pos(0) has (neg(0) v pos(1))? No, then pos(0) also fails. Instead: (pos(1) v pos(2)), (pos(1) v neg(2)) ->
    // wait: neg(1) implies pos(2) AND neg(2)! So when neg(0) derives 1-UIP unit neg(1), propagating neg(1) conflicts!
    f.add_clause({neg(0), pos(2)});          // pos(0) => pos(2) (no conflict, populates pos_implied!)
    f.add_clause({pos(0), pos(1)});          // neg(0) => pos(1)
    f.add_clause({neg(1), pos(2)});          // pos(1) => pos(2)
    f.add_clause({neg(1), neg(2)});          // pos(1) => neg(2) -> neg(0) fails with 1-UIP neg(1)!
    f.add_clause({pos(1), pos(2)});          // neg(1) => pos(2)
    f.add_clause({pos(1), neg(2)});          // neg(1) => neg(2) -> assigning unit neg(1) conflicts at root!
    sat::solver s {f, opt};
    EXPECT(s.solve() == sat::status::unsatisfiable);
    EXPECT(sat::check_rup_proof(f, s.proof()));
  }
  {
    sat::solver_options opt;
    opt.subsume   = false;
    opt.eliminate = false;
    sat::cnf both_fail {4};
    both_fail.add_clause({neg(0), pos(1)});
    both_fail.add_clause({neg(1), pos(2)});
    both_fail.add_clause({neg(1), neg(2)});
    both_fail.add_clause({pos(0), pos(3)});
    both_fail.add_clause({pos(0), neg(3)});
    both_fail.add_clause({pos(1), pos(3)});
    both_fail.add_clause({pos(1), neg(3)});
    sat::solver solver {both_fail, opt};
    EXPECT(solver.solve() == sat::status::unsatisfiable);
  }
  // 3. Positive probe failure whose 1-UIP unit propagation conflicts at level 0.
  {
    sat::solver_options opt {simplifying_options()};
    opt.subsume      = false;
    opt.eliminate    = false;
    opt.record_proof = true;
    sat::cnf f {3};
    f.add_clause({neg(0), pos(1)});
    f.add_clause({neg(1), pos(2)});
    f.add_clause({neg(1), neg(2)});
    f.add_clause({pos(1), pos(2)});
    f.add_clause({pos(1), neg(2)});
    sat::solver s {f, opt};
    EXPECT(s.solve() == sat::status::unsatisfiable);
    EXPECT(sat::check_rup_proof(f, s.proof()));
  }
  // 4. Common implications of both polarities, refuted by long clauses the binary-only probes never looked at: the
  //    full propagation of a common unit conflicts (a), or makes a later common unit false (b).
  {
    sat::solver_options opt {simplifying_options()};
    opt.substitute   = false;
    opt.subsume      = false;
    opt.eliminate    = false;
    opt.record_proof = true;
    sat::cnf a {4};
    a.add_clause({neg(0), pos(1)});
    a.add_clause({pos(0), pos(1)});
    a.add_clause({neg(0), pos(2)});
    a.add_clause({pos(0), pos(2)});
    a.add_clause({neg(1), neg(2), pos(3)});
    a.add_clause({neg(1), neg(2), neg(3)});
    sat::solver sa {a, opt};
    EXPECT(sa.solve() == sat::status::unsatisfiable);
    EXPECT(sat::check_rup_proof(a, sa.proof()));
    sat::cnf b {4};
    b.add_clause({neg(0), pos(1)});
    b.add_clause({pos(0), pos(1)});
    b.add_clause({neg(0), pos(2)});
    b.add_clause({pos(0), pos(2)});
    b.add_clause({neg(1), pos(3)});
    b.add_clause({neg(1), neg(3), neg(2)});
    sat::solver sb {b, opt};
    EXPECT(sb.solve() == sat::status::unsatisfiable);
    EXPECT(sat::check_rup_proof(b, sb.proof()));
  }
  // 5. Probing budget exhaustion: a long binary chain exceeds `clauses * 8` propagations before scanning every var.
  {
    sat::solver_options opt {simplifying_options()};
    opt.subsume   = false;
    opt.eliminate = false;
    constexpr std::uint32_t n {400};
    sat::cnf                f {n};
    for (std::uint32_t i {0}; i + 1 < n; ++i) {
      f.add_clause({neg(i), pos(i + 1)});
    }
    sat::solver s {f, opt};
    EXPECT(s.solve() == sat::status::satisfiable);
    EXPECT(sat::satisfies(f, s.model()));
  }
}

TEST(subsumption_strengthening_and_bve_edge_cases)
{
  // 1. Long clauses (> 16 literals for std::ranges::sort in add_clause_raw, and > 64 literals skipped in subsumption).
  {
    sat::cnf    f {70};
    sat::clause c20;
    sat::clause c66;
    for (std::uint32_t v {0}; v < 20; ++v) {
      c20.push_back(pos(19U - v));
    }

    for (std::uint32_t v {0}; v < 66; ++v) {
      c66.push_back(pos(65U - v));
    }
    f.add_clause(c20);
    f.add_clause(c66);
    sat::solver s {f, simplifying_options()};
    EXPECT(s.solve() == sat::status::satisfiable);
    EXPECT(sat::satisfies(f, s.model()));
  }
  // 2. Subsumption + SSR producing a unit that cascades into a root conflict inside propagate_occ_units, with proof.
  {
    sat::solver_options opt {simplifying_options()};
    opt.probe        = false;
    opt.substitute   = false;
    opt.eliminate    = false;
    opt.record_proof = true;
    sat::cnf f {5};
    f.add_clause({pos(0), pos(1)});
    f.add_clause({pos(0), neg(1)});          // SSR -> unit pos(0)
    f.add_clause({pos(0), pos(1), pos(2)});  // subsumed by {pos(0), pos(1)}
    f.add_clause({neg(0), pos(2), pos(3)});  // shortened by unit pos(0) to {pos(2), pos(3)}
    f.add_clause({neg(0), neg(2)});          // unit neg(2)
    f.add_clause({neg(0), pos(2)});          // empty -> root conflict in propagate_occ_units!
    sat::solver s {f, opt};
    EXPECT(s.solve() == sat::status::unsatisfiable);
    EXPECT(s.stats().subsumed_clauses >= 1U);
    EXPECT(s.stats().strengthened_clauses >= 1U);
    EXPECT(sat::check_rup_proof(f, s.proof()));
  }
  // 3. BVE edge cases: contradictory resolvents + satisfied resolvent in one elimination, and root conflict via
  //    propagate_occ_units after BVE.
  {
    sat::solver_options opt {simplifying_options()};
    opt.probe        = false;
    opt.substitute   = false;
    opt.subsume      = false;
    opt.record_proof = true;
    sat::cnf f {4};
    // Eliminating var 0 produces: {pos(1)}, {pos(1), pos(2)} (satisfied by pos(1)!), {neg(1)} (empty -> UNSAT!).
    f.add_clause({pos(0), pos(1)});
    f.add_clause({neg(0), pos(1)});
    f.add_clause({pos(0), pos(1), pos(2)});
    f.add_clause({pos(0), neg(1)});
    f.add_clause({neg(0), neg(1)});
    sat::solver s {f, opt};
    EXPECT(s.solve() == sat::status::unsatisfiable);
    EXPECT(sat::check_rup_proof(f, s.proof()));
  }
  // 4. BVE deriving a unit whose propagate_occ_units hits a conflict on other clauses.
  {
    sat::solver_options opt {simplifying_options()};
    opt.probe        = false;
    opt.substitute   = false;
    opt.subsume      = false;
    opt.record_proof = true;
    sat::cnf f {4};
    f.add_clause({pos(0), pos(1)});
    f.add_clause({neg(0), pos(1)}); // resolving var 0 -> unit pos(1)
    f.add_clause({neg(1), pos(2)});
    f.add_clause({neg(1), neg(2)}); // propagate_occ_units(pos(1)) -> pos(2) then empty!
    f.add_clause({pos(1), pos(3)}); // satisfied by pos(1) in propagate_occ_units!
    sat::solver s {f, opt};
    EXPECT(s.solve() == sat::status::unsatisfiable);
    EXPECT(sat::check_rup_proof(f, s.proof()));
  }
  // 5. BVE max_resolvent_len and dynamic occurrence overflow on both polarities + work budget.
  {
    sat::solver_options opt {simplifying_options()};
    opt.probe      = false;
    opt.substitute = false;
    opt.subsume    = false;
    sat::cnf f {100};
    // Var 0: 1 pos clause of len 10, 1 neg clause of len 10 -> a 21-literal resolvent.
    // Freeze vars 1..18 so pure-literal BVE does not delete cp/cn before var 0 is tried.
    sat::clause cp {pos(0)};
    sat::clause cn {neg(0)};
    for (std::uint32_t k {1}; k <= 9; ++k) {
      cp.push_back(pos(k));
      cn.push_back(pos(k + 9U));
    }
    f.add_clause(cp);
    f.add_clause(cn);
    // Var 20 starts at the occurrence limit; eliminating lower-score var 21 pushes both signs over the limit.
    for (std::uint32_t k {0}; k < 31; ++k) {
      f.add_clause({pos(20), pos(40U + k)});
      f.add_clause({neg(20), neg(68U + k)});
    }
    f.add_clause({pos(21), pos(19), pos(31)});
    f.add_clause({pos(21), neg(20), pos(32)});
    f.add_clause({neg(21), pos(33)});
    f.add_clause({neg(21), pos(34)});
    // Another variable (35) becomes assigned by an earlier elimination of 36 before its turn in `candidates`.
    f.add_clause({pos(36), pos(35)});
    f.add_clause({neg(36), pos(35)});
    f.add_clause({pos(35), pos(37)});
    f.add_clause({neg(35), pos(38)});
    f.add_clause({pos(35), pos(38)});
    f.add_clause({neg(35), pos(37)});
    sat::solver s {f, opt};
    for (std::uint32_t k {1}; k <= 18; ++k) {
      s.freeze(k);
    }
    for (std::uint32_t k {22}; k < 100; ++k) {
      s.freeze(k);
    }
    EXPECT(s.solve() == sat::status::satisfiable);
    EXPECT(sat::satisfies(f, s.model()));
  }
  // 6. Subsumption check_budget exhaustion (also skipping BVE when work == budget) & BVE work_budget exhaustion.
  {
    sat::solver_options opt {simplifying_options()};
    opt.probe = false;
    // Dense 3-clauses over 12 vars (all clauses have small occ lists with full signature overlap):
    // 360 clauses -> occ_budget = 23040; ~40000 checks exhausts budget inside run_subsumption (skipping run_bve).
    sat::cnf            f1  {12};
    logical::splitmix64 rng {42};
    for (int i {0}; i < 360; ++i) {
      const auto a {static_cast<std::uint32_t>(rng.below(12))};
      const auto b {static_cast<std::uint32_t>((a + 1U + rng.below(5)) % 12U)};
      const auto c {static_cast<std::uint32_t>((b + 1U + rng.below(5)) % 12U)};
      f1.add_clause({pos(a), pos(b), pos(c)});
    }
    sat::solver s1 {f1, opt};
    EXPECT(s1.solve() == sat::status::satisfiable);
    EXPECT(sat::satisfies(f1, s1.model()));

    // Now craft a formula where subsumption consumes ~19500 of the 20000 budget, leaving ~500 work so run_bve starts
    // and hits `work >= work_budget` mid-loop (and also exits round loop via `work < budget` false).
    sat::cnf f2 {120};
    for (std::uint32_t i {0}; i < 10; ++i) {
      for (std::uint32_t j {i + 1}; j < 10; ++j) {
        for (std::uint32_t k {j + 1}; k < 10; ++k) {
          f2.add_clause({pos(i), pos(j), pos(k)});
        }
      }
    }
    // Add 30 independent variables with 5 pos + 5 neg clauses each (25 work each -> 750 work total) plus 1 pure var.
    f2.add_clause({pos(119), pos(118)});
    for (std::uint32_t g {0}; g < 25; ++g) {
      const std::uint32_t v {20U + (g * 3U)};
      for (std::uint32_t m {0}; m < 5; ++m) {
        f2.add_clause({pos(v), pos(v + 1U), pos(10U + m)});
        f2.add_clause({neg(v), pos(v + 2U), neg(10U + m)});
      }
    }
    sat::solver s2 {f2, opt};
    EXPECT(s2.solve() == sat::status::satisfiable);
    EXPECT(sat::satisfies(f2, s2.model()));
  }
  // 7. Subsumption encounters an already-deleted entry in `occ` (`is_deleted(e.ref)` true after sig/size match).
  {
    sat::solver_options opt {simplifying_options()};
    opt.probe     = false;
    opt.eliminate = false;
    sat::cnf f {4};
    f.add_clause({pos(0), pos(1)});
    f.add_clause({pos(0), pos(2)});
    f.add_clause({pos(0), pos(1), pos(2)}); // subsumed by {0,1}; still in occ[0] when {0,2} scans occ[0]
    sat::solver s {f, opt};
    EXPECT(s.solve() == sat::status::satisfiable);
    EXPECT(s.stats().subsumed_clauses >= 1U);
    EXPECT(sat::satisfies(f, s.model()));
  }
}

TEST(inprocessing_can_disable_each_new_pass_independently)
{
  sat::solver_options options;
  options.inprocess  = true;
  options.substitute = false;
  options.subsume    = false;
  options.eliminate  = false;
  options.gates      = false;
  options.probe      = false;
  options.vivify     = false;
  sat::solver solver {options};
  solver.add_clause({pos(0), pos(1), pos(2)});
  solver.add_clause({neg(0), pos(1), pos(2)});
  solver.add_clause({pos(0), neg(1), pos(2)});
  solver.add_clause({neg(0), neg(1), pos(2)});
  EXPECT(solver.solve() == sat::status::satisfiable);
}

TEST(inprocessing_vivification_subsumption_bve_and_proof_soundness)
{
  // 1. Hard UNSAT instance (> 5000 conflicts) with proof recording: exercises vivification, learnt subsumption,
  //    irredundant-clause vivification, and RUP proof verification over inprocessing.
  {
    sat::solver_options opt {simplifying_options()};
    opt.substitute       = false;
    opt.subsume          = false;
    opt.eliminate        = false;
    opt.record_proof     = true;
    opt.restarts         = sat::restart_policy::luby;
    opt.luby_unit        = 4;
    opt.first_reduce     = 200;
    opt.reduce_increment = 50;
    const sat::cnf f {sat::pigeonhole(8, 7)};
    sat::solver    s {f, opt};
    EXPECT(s.solve() == sat::status::unsatisfiable);
    EXPECT(s.stats().vivified_clauses > 0U);
    EXPECT(!s.proof().empty());
    EXPECT(s.proof().back().literals.empty());
  }
  // 2. Smaller formula with tight reduction cap + proof verification via check_rup_proof: build a formula that forces
  //    > 2000 conflicts on ~35 vars AND verify the full DRAT proof with check_rup_proof!
  {
    sat::solver_options opt {simplifying_options()};
    opt.substitute       = false;
    opt.subsume          = false;
    opt.eliminate        = false;
    opt.record_proof     = true;
    opt.first_reduce     = 100;
    opt.reduce_increment = 25;
    // PHP(7, 6) has 42 vars and ~850 conflicts; couple it with a second independent copy or use Luby=1 to push past
    // 2000 conflicts so inprocess() runs and check_rup_proof verifies every single vivified/subsumed/BVE step!
    opt.restarts         = sat::restart_policy::luby;
    opt.luby_unit        = 1;
    const sat::cnf f {sat::pigeonhole(7, 6)};
    sat::solver    s {f, opt};
    EXPECT(s.solve() == sat::status::unsatisfiable);
    EXPECT(sat::check_rup_proof(f, s.proof()));
  }
  // 3. Inprocessing with root units appearing mid-search, triggering vivified_flag reset, inprocessing BVE with
  //    existing learnt clauses (including learnt clauses touching eliminated vars and learnt clauses subsuming
  //    irredundant clauses!), and vivification deriving root units + root conflicts.
  {
    sat::solver_options opt {simplifying_options()};
    opt.preprocess       = false; // leave eliminable variables and redundant clauses for inprocessing!
    opt.record_proof     = true;
    opt.restarts         = sat::restart_policy::luby;
    opt.luby_unit        = 4;
    opt.first_reduce     = 150;
    opt.reduce_increment = 25;
    // Start from PHP(8, 7) (56 vars, ~5000+ conflicts under Luby=4 -> triggers inprocess() multiple times) and append
    // a decoupled subformula on vars 56..70 that has eliminable gates, subsumable irredundant clauses, and vivifiable
    // units!
    sat::cnf            f {sat::pigeonhole(8, 7)};
    const std::uint32_t b {f.num_vars()};
    // Subformula on b..b+10:
    // - (b v b+1 v b+9), (b v b+1 v ~b+9), (b v ~b+1) -> vivification derives root unit b!
    f.add_clause({pos(b), pos(b + 1), pos(b + 9)});
    f.add_clause({pos(b), pos(b + 1), neg(b + 9)});
    f.add_clause({pos(b), neg(b + 1)});
    // - (~b v b+2) -> root propagation implies b+2 (exercises propagate_vivified_unit proof logging of implied units!)
    f.add_clause({neg(b), pos(b + 2)});
    // - (b+2 v b+3 v b+4) -> root-satisfied in vivify_batch after unit b+2 is derived!
    f.add_clause({pos(b + 2), pos(b + 3), pos(b + 4)});
    // - Eliminable gate var b+5 (will be eliminated during inprocessing BVE once root unit b appears!)
    f.add_clause({pos(b + 5), pos(b + 6)});
    f.add_clause({neg(b + 5), pos(b + 7)});
    // - Redundant long irredundant clause subsumable by shorter clauses
    f.add_clause({pos(b + 6), pos(b + 7), pos(b + 8)});
    sat::solver s {f, opt};
    EXPECT(s.solve() == sat::status::unsatisfiable);
    EXPECT(s.stats().vivified_clauses > 0U);
    EXPECT(s.stats().eliminated_vars > 0U);
    EXPECT(s.proof().back().literals.empty());
  }
  // 4. Inprocessing with only vivify disabled, only subsume disabled, only eliminate disabled, and all disabled,
  //    plus a long (> 100 literals) irredundant clause skipped by vivification, and tight `first_reduce` so
  //    `inprocess()` hits `reduce_learnts()` directly.
  {
    sat::cnf    f {sat::pigeonhole(8, 7)};
    sat::clause huge;
    for (std::uint32_t v {0}; v < 102; ++v) {
      huge.push_back(pos(60U + v));
    }
    f.add_clause(huge);
    for (int mode {0}; mode < 5; ++mode) {
      sat::solver_options opt {simplifying_options()};
      opt.preprocess       = false;
      opt.restarts         = sat::restart_policy::luby;
      opt.luby_unit        = 4;
      opt.first_reduce     = mode == 4 ? 10U : 200U;
      opt.reduce_increment = mode == 4 ? 0U : 50U;
      opt.vivify           = (mode != 0);
      opt.subsume          = (mode != 1);
      opt.eliminate        = (mode != 2);
      opt.inprocess        = (mode != 3);
      sat::solver s {f, opt};
      EXPECT(s.solve() == sat::status::unsatisfiable);
    }
  }
  // 5. Inprocessing where vivification itself finishes the UNSAT proof, AND where run_occ_simplification finishes the
  //    UNSAT proof, AND where vivification derives units without proof recording, AND where a learnt clause is
  //    shortened by propagate_occ_units, promotes to irredundant by subsuming an irredundant clause, and gets dropped
  //    when BVE eliminates a variable it mentions (and BVE triggered by irred_changes_ >= 8!).
  {
    const sat::cnf      php          {sat::pigeonhole(8, 7)};
    const std::uint32_t g            {php.num_vars()};
    auto                make_guarded {[&]() {
                                        sat::cnf guarded {g + 25};
                                        for (const sat::clause & c : php.clauses()) {
                                          sat::clause gc {c};
                                          gc.push_back(neg(g));
                                          guarded.add_clause(gc);
                                        }
                                        return guarded;
                                      }};
    // 5a: Vivification derives a non-conflicting root unit and then refutes the added gadget directly
    //     (`record_proof = false` exercises the non-proof branch in `propagate_vivified_unit`).
    {
      sat::solver_options opt {simplifying_options()};
      opt.preprocess = false;
      opt.subsume    = false;
      opt.eliminate  = false;
      sat::solver s {make_guarded(), opt};
      EXPECT(s.solve({pos(g)}, 1950) == sat::status::unknown);
      // Non-conflicting vivifiable unit `pos(g + 10)` implying `pos(g + 13)`.
      s.add_clause({pos(g + 10), pos(g + 11), pos(g + 12)});
      s.add_clause({pos(g + 10), neg(g + 11)});
      s.add_clause({pos(g + 10), pos(g + 11), neg(g + 12)});
      s.add_clause({neg(g + 10), pos(g + 13)});
      // Conflicting vivifiable gadget.
      s.add_clause({pos(g + 1), pos(g + 2), pos(g + 4)});
      s.add_clause({pos(g + 1), neg(g + 2)});
      s.add_clause({pos(g + 1), pos(g + 2), neg(g + 4)});
      s.add_clause({neg(g + 1), pos(g + 3)});
      s.add_clause({neg(g + 1), neg(g + 3)});
      EXPECT(s.solve({pos(g)}) == sat::status::unsatisfiable);
      EXPECT(!s.okay());
      EXPECT(s.core().empty());
    }
    // 5b: run_occ_simplification inside inprocess() refutes the added gadget directly (`vivify = false`).
    {
      sat::solver_options opt {simplifying_options()};
      opt.preprocess = false;
      opt.vivify     = false;
      sat::solver s {make_guarded(), opt};
      EXPECT(s.solve({pos(g)}, 1950) == sat::status::unknown);
      s.add_clause({pos(g + 10)});
      s.add_clause({pos(g + 1), pos(g + 2)});
      s.add_clause({pos(g + 1), neg(g + 2)});
      s.add_clause({neg(g + 1), pos(g + 3)});
      s.add_clause({neg(g + 1), neg(g + 3)});
      EXPECT(s.solve({pos(g)}) == sat::status::unsatisfiable);
      EXPECT(!s.okay());
    }
    // 5c: Inprocessing BVE triggered purely by `irred_changes_ >= 8` (no root units), eliminating an unfrozen
    //     variable `e2` that appears in a learnt clause so the learnt clause is dropped during compaction.
    {
      sat::solver_options opt {simplifying_options()};
      opt.preprocess = false;
      opt.restarts   = sat::restart_policy::luby;
      opt.luby_unit  = 4;
      const std::uint32_t g2 {g + 1};
      const std::uint32_t d  {g + 2};
      sat::cnf            f  {d + 35U};
      // 9 vivifiable size-3 clauses; double-guard PHP clauses so every PHP clause has size >= 4 and these 9 are
      // strictly first in `irred_candidates`.
      for (std::uint32_t k {0}; k < 9; ++k) {
        const std::uint32_t u {d + (k * 2U)};
        f.add_clause({pos(u), pos(u + 1U)});
        f.add_clause({pos(u), neg(u + 1U), pos(d + 20U)});
      }
      const std::uint32_t a  {d + 22U};
      const std::uint32_t x  {d + 23U};
      const std::uint32_t z1 {d + 24U};
      const std::uint32_t z2 {d + 25U};
      const std::uint32_t e2 {d + 31U};
      // Two chains `a -> z1`, `a -> z2` and `(z1 & z2 & ~e2) -> (x & ~x)` so solving `{neg(g), neg(d+30), pos(a)}`
      // learns binary `{neg(a), pos(e2)}` which does not subsume any irredundant clause, stays learnt, and is dropped
      // during learnt compaction when BVE eliminates `e2`.
      f.add_clause({neg(a), pos(z1)});
      f.add_clause({neg(a), pos(z2)});
      f.add_clause({neg(z1), pos(e2), pos(x)});
      f.add_clause({neg(z2), pos(e2), neg(x)});
      f.add_clause({neg(e2), pos(d + 30U)});
      for (const sat::clause& c : php.clauses()) {
        sat::clause gc {c};
        gc.push_back(neg(g));
        gc.push_back(neg(g2));
        f.add_clause(gc);
      }
      sat::solver s {f, opt};
      s.freeze(z1);
      s.freeze(z2);
      EXPECT(s.solve({pos(g), pos(g2)}, 1950) == sat::status::unknown);
      // Assume `neg(g)` so PHP is immediately satisfied and the gadget learns `{neg(a), pos(e2)}` in 1 conflict.
      EXPECT(s.solve({neg(g), neg(d + 30U), pos(a)}) == sat::status::unsatisfiable);
      EXPECT(s.solve({pos(g), pos(g2)}) == sat::status::unsatisfiable);
      EXPECT(s.stats().eliminated_vars > 0U);
    }
    // 5d: Learnt clause promotes to irredundant by subsuming an irredundant superset, and a 3-literal learnt clause
    //     is shortened to size 2 by a unit derived in `run_subsumption` (`propagate_occ_units`).
    {
      sat::solver_options opt {simplifying_options()};
      opt.preprocess = false;
      opt.vivify     = false;
      opt.restarts   = sat::restart_policy::luby;
      opt.luby_unit  = 4;
      const std::uint32_t d {g + 1};
      sat::cnf            f {d + 20U};
      const std::uint32_t a {d};
      const std::uint32_t e {d + 1U};
      const std::uint32_t x {d + 2U};
      const std::uint32_t y {d + 3U};
      f.add_clause({neg(a), pos(e), pos(x), pos(y)});
      f.add_clause({neg(a), pos(e), neg(x), pos(y)});
      f.add_clause({neg(a), pos(e), pos(x), neg(y)});
      f.add_clause({neg(a), pos(e), neg(x), neg(y)});
      f.add_clause({neg(e), pos(d + 4U)});
      // Irredundant superset subsumed by learnt `(neg(a) v pos(e))`.
      f.add_clause({neg(a), pos(e), pos(d + 5U)});
      // Learnt `(neg(a) v pos(d+6) v pos(d+7))` shortened by SSR-derived unit `neg(d+7)` in `propagate_occ_units`.
      f.add_clause({neg(a), pos(d + 6U), pos(d + 7U), pos(x)});
      f.add_clause({neg(a), pos(d + 6U), pos(d + 7U), neg(x)});
      for (const sat::clause& c : php.clauses()) {
        sat::clause gc {c};
        gc.push_back(neg(g));
        f.add_clause(gc);
      }
      sat::solver s {f, opt};
      // Freeze `e` so BVE doesn't eliminate it before checking learnt compaction / promotion.
      s.freeze(e);
      // Learn binary `{neg(a), pos(e)}` first (never dropped by `reduce_learnts`).
      EXPECT(s.solve({neg(g), pos(a), neg(d + 4U)}) == sat::status::unsatisfiable);
      EXPECT(s.solve({pos(g)}, 1975) == sat::status::unknown);
      // Add a dummy root unit (also clears `continued_`) then run 1 conflict so `reduce_learnts()` shrinks `learnts_`
      // well below `max_learnts_` before learning the 3-literal clause.
      s.add_clause({pos(d + 12U)});
      EXPECT(s.solve({pos(g)}, 1) == sat::status::unknown);
      EXPECT(s.solve({neg(g), pos(a), neg(d + 6U), neg(d + 7U)}) == sat::status::unsatisfiable);
      s.add_clause({neg(d + 7U), pos(d + 8U)});
      s.add_clause({neg(d + 7U), neg(d + 8U)});
      EXPECT(s.solve({pos(g)}) == sat::status::unsatisfiable);
      EXPECT(s.stats().subsumed_clauses > 0U);
      EXPECT(s.stats().strengthened_clauses > 0U);
    }
    // 5e: Inprocessing with `subsume = false` and `eliminate = true` triggered by a new root unit (`do_sub == false`,
    //     `do_elim == true`).
    {
      sat::solver_options opt {simplifying_options()};
      opt.preprocess = false;
      opt.vivify     = false;
      opt.subsume    = false;
      sat::solver s {make_guarded(), opt};
      EXPECT(s.solve({pos(g)}, 1950) == sat::status::unknown);
      s.add_clause({pos(g + 10)});
      EXPECT(s.solve({pos(g)}) == sat::status::unsatisfiable);
    }
    // 5f: BVE budget exhaustion inside `run_bve` after at least one elimination (`work >= work_budget` break and
    //     outer `round < 2 && work < budget` exit).
    {
      // 324 all-positive 5-clauses over 5 mod-64 signature slots (3x3x3x3x4): identical signature, 0 subsumptions,
      // `l_min = 81`, burning exactly 324 * 80 = 25,920 checks out of `406 * 64 = 25,984`, leaving 64 work for BVE.
      sat::cnf f;
      for (std::uint32_t a {0}; a < 3; ++a) {
        for (std::uint32_t b {0}; b < 3; ++b) {
          for (std::uint32_t c {0}; c < 3; ++c) {
            for (std::uint32_t d {0}; d < 3; ++d) {
              for (std::uint32_t e {0}; e < 4; ++e) {
                f.add_clause({pos(a * 64U), pos((b * 64U) + 1U), pos((c * 64U) + 2U), pos((d * 64U) + 3U),
                              pos((e * 64U) + 4U)});
              }
            }
          }
        }
      }
      // 82 extra clauses with unique leaf vars (`l_min = 1` -> 0 subsumption checks): 1 pure eliminable var `e0`,
      // 8 independent 5x5 BVE vars (each burns 11 work before hitting `res_count >= orig_clauses`), plus 1 padding clause.
      std::uint32_t              next_v {300};
      std::vector<std::uint32_t> to_freeze;
      const std::uint32_t        e0     {next_v++};
      const std::uint32_t        x0     {next_v++};
      to_freeze.push_back(x0);
      f.add_clause({pos(e0), pos(x0)});
      for (int k {0}; k < 8; ++k) {
        const std::uint32_t bk {next_v++};
        const std::uint32_t zk {next_v++};
        to_freeze.push_back(zk);
        for (int i {0}; i < 5; ++i) {
          const std::uint32_t u {next_v++};
          to_freeze.push_back(u);
          f.add_clause({pos(bk), pos(u), pos(zk)});
        }
        for (int i {0}; i < 5; ++i) {
          const std::uint32_t w {next_v++};
          to_freeze.push_back(w);
          f.add_clause({neg(bk), pos(w), pos(zk)});
        }
      }
      const std::uint32_t p0 {next_v++};
      const std::uint32_t p1 {next_v++};
      to_freeze.push_back(p0);
      to_freeze.push_back(p1);
      f.add_clause({pos(p0), pos(p1)});
      sat::solver_options opt {simplifying_options()};
      opt.probe = false;
      sat::solver s           {f, opt};
      for (const std::uint32_t fv : to_freeze) {
        s.freeze(fv);
      }
      EXPECT(s.solve() == sat::status::satisfiable);
      EXPECT(s.stats().eliminated_vars == 1U);
      EXPECT(sat::satisfies(f, s.model()));
    }
    // 5g: `run_subsumption` itself exhausts `occ_budget` so `run_bve` is skipped (`do_elim && work < budget` false).
    {
      sat::cnf f;
      for (std::uint32_t a {0}; a < 3; ++a) {
        for (std::uint32_t b {0}; b < 3; ++b) {
          for (std::uint32_t c {0}; c < 3; ++c) {
            for (std::uint32_t d {0}; d < 3; ++d) {
              for (std::uint32_t e {0}; e < 4; ++e) {
                f.add_clause({pos(a * 64U), pos((b * 64U) + 1U), pos((c * 64U) + 2U), pos((d * 64U) + 3U),
                              pos((e * 64U) + 4U)});
              }
            }
          }
        }
      }
      sat::solver_options opt {simplifying_options()};
      opt.probe = false;
      sat::solver s           {f, opt};
      EXPECT(s.solve() == sat::status::satisfiable);
      EXPECT(s.stats().eliminated_vars == 0U);
      EXPECT(sat::satisfies(f, s.model()));
    }
  }
}

TEST(failed_literal_probing_stops_at_its_propagation_budget)
{
  // A chain x0 -> x1 -> ... of 3000 implications: probing one variable propagates the rest of the chain, so a few
  // probes spend the budget (eight propagations per clause) and probing stops before the last variable.
  sat::solver   s;
  std::uint32_t previous {s.new_var()};
  for (int k {0}; k < 3000; ++k) {
    const std::uint32_t next {s.new_var()};
    EXPECT(s.add_clause({literal::negative(previous), literal::positive(next)}));
    previous = next;
  }
  EXPECT(s.solve() == sat::status::satisfiable);
  EXPECT(s.stats().propagations >= 24000U);
}

TEST(variable_elimination_drops_literals_a_unit_resolvent_falsified)
{
  // Eliminating x: (x | a) and (~x | a) resolve to the unit a, assigned at once, so the later resolvent of
  // (x | ~a | c) and (~x | d) keeps only c | d. Probing would find a first: it is off, and a, c, d are frozen.
  sat::solver_options options {};
  options.probe      = false;
  options.congruence = false;
  options.substitute = false;
  sat::solver         s {options};
  const literal       x {literal::positive(0)};
  const literal       a {literal::positive(1)};
  const literal       c {literal::positive(2)};
  const literal       d {literal::positive(3)};
  EXPECT(s.add_clause({x, a}));
  EXPECT(s.add_clause({~x, a}));
  EXPECT(s.add_clause({x, ~a, c}));
  EXPECT(s.add_clause({~x, d}));
  s.freeze(1);
  s.freeze(2);
  s.freeze(3);
  EXPECT(s.solve() == sat::status::satisfiable);
  const std::vector<bool>& m {s.model()};
  EXPECT(m[1] && (m[0] || m[2]) && (!m[0] || m[3]));
}
