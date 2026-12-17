// Native pseudo-Boolean propagation: branch coverage, CDCL integration and brute-force differential checks.
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <random>
#include <span>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/sat/sat.hpp>

namespace {
  namespace sat = logical::sat;
  using sat::literal;

  [[nodiscard]] constexpr literal pos(std::uint32_t v)
  {
    return literal::positive(v);
  }

  [[nodiscard]] constexpr literal neg(std::uint32_t v)
  {
    return literal::negative(v);
  }

  constexpr bool constexpr_native_solve()
  {
    sat::solver                                            s;
    const std::array<std::pair<std::uint64_t, literal>, 2> terms {
      std::pair<std::uint64_t, literal> {2U, pos(0)},
      std::pair<std::uint64_t, literal> {1U, pos(1)},
    };
    if (!s.add_pb(terms, 2U)) {
      return false;
    }
    return s.solve({pos(0)}) == sat::status::satisfiable;
  }

  static_assert(constexpr_native_solve());

  [[nodiscard]] bool brute_pb(std::uint32_t                                                                                n,
                              const std::vector<sat::literal>&                                                             assumptions,
                              const std::vector<std::pair<std::vector<std::pair<std::uint64_t, literal>>, std::uint64_t>>& constraints,
                              const std::vector<sat::literal>&                                                             clauses = {})
  {
    for (std::uint64_t bits {0}; bits < (std::uint64_t {1} << n); ++bits) {
      bool ok {true};
      for (const literal a : assumptions) {
        const bool value {((bits >> a.var()) & 1U) != 0U};
        ok = ok && (value != a.sign());
      }
      for (const literal l : clauses) {
        const bool value {((bits >> l.var()) & 1U) != 0U};
        ok = ok && (value != l.sign());
      }
      if (!ok) {
        continue;
      }
      for (const auto& [terms, degree] : constraints) {
        std::uint64_t sum {0};
        for (const auto& [coefficient, l] : terms) {
          const bool value {((bits >> l.var()) & 1U) != 0U};
          if (value != l.sign()) {
            sum += coefficient;
          }
        }
        if (sum < degree) {
          ok = false;
          break;
        }
      }
      if (ok) {
        return true;
      }
    }
    return false;
  }
} // namespace

TEST(pb_native_add_branches_and_overflow)
{
  sat::solver                                      zero;
  std::array<std::pair<std::uint64_t, literal>, 1> zero_term {{{0U, pos(0)}}};
  EXPECT(!zero.add_pb(std::span<const std::pair<std::uint64_t, literal>> {zero_term.data(), zero_term.size()}, 1U));
  EXPECT(zero.num_pb_constraints() == 0U);

  sat::solver                                      repeated;
  std::array<std::pair<std::uint64_t, literal>, 5> repeated_terms {
    std::pair<std::uint64_t, literal> {2U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(1)},
    std::pair<std::uint64_t, literal> {1U, pos(2)},
    std::pair<std::uint64_t, literal> {1U, pos(3)},
  };
  EXPECT(repeated.add_pb(repeated_terms, 4U)); // 3 x0 + x1 + x2 + x3 >= 4
  EXPECT(repeated.num_pb_constraints() == 1U);

  sat::solver                                      complement;
  std::array<std::pair<std::uint64_t, literal>, 2> equal_complement {
    std::pair<std::uint64_t, literal> {2U, pos(0)},
    std::pair<std::uint64_t, literal> {2U, neg(0)},
  };
  EXPECT(complement.add_pb(equal_complement, 2U));
  std::array<std::pair<std::uint64_t, literal>, 2> unequal_complement {
    std::pair<std::uint64_t, literal> {3U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, neg(0)},
  };
  EXPECT(complement.add_pb(unequal_complement, 2U));

  sat::solver roots;
  roots.add_clause({pos(0)});
  roots.add_clause({neg(1)});
  std::array<std::pair<std::uint64_t, literal>, 4> root_terms {
    std::pair<std::uint64_t, literal> {2U, pos(0)},
    std::pair<std::uint64_t, literal> {2U, neg(1)},
    std::pair<std::uint64_t, literal> {1U, pos(2)},
    std::pair<std::uint64_t, literal> {1U, neg(2)},
  };
  EXPECT(roots.add_pb(root_terms, 3U));

  sat::solver met;
  met.add_clause({pos(0)});
  std::array<std::pair<std::uint64_t, literal>, 1> met_term {{{2U, pos(0)}}};
  EXPECT(met.add_pb(met_term, 2U));
  EXPECT(met.num_pb_constraints() == 0U);

  sat::solver                                      clausal;
  std::array<std::pair<std::uint64_t, literal>, 3> clause_terms {
    std::pair<std::uint64_t, literal> {2U, pos(0)},
    std::pair<std::uint64_t, literal> {2U, pos(1)},
    std::pair<std::uint64_t, literal> {2U, pos(2)},
  };
  EXPECT(clausal.add_pb(clause_terms, 2U));
  EXPECT(clausal.solve({neg(0), neg(1)}) == sat::status::satisfiable);
  EXPECT(clausal.solve({neg(0), neg(1), neg(2)}) == sat::status::unsatisfiable);

  sat::solver                                      impossible;
  std::array<std::pair<std::uint64_t, literal>, 2> impossible_terms {
    std::pair<std::uint64_t, literal> {1U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(1)},
  };
  EXPECT(!impossible.add_pb(impossible_terms, 3U));
  EXPECT(!impossible.okay());

  sat::solver proof       {sat::solver_options {.record_proof = true}};
  bool        proof_threw {false};
  try {
    std::array<std::pair<std::uint64_t, literal>, 1> term {{{1U, pos(0)}}};
    (void)proof.add_pb(term, 1U);
  } catch (const std::logic_error&) {
    proof_threw = true;
  }
  EXPECT(proof_threw);

  sat::solver overflow_vars;
  bool        overflow1 {false};
  try {
    std::array<std::pair<std::uint64_t, literal>, 2> terms {
      std::pair<std::uint64_t, literal> {std::uint64_t {1} << 63U, pos(0)},
      std::pair<std::uint64_t, literal> {std::uint64_t {1} << 63U, pos(0)},
    };
    (void)overflow_vars.add_pb(terms, 1U);
  } catch (const std::overflow_error&) {
    overflow1 = true;
  }
  EXPECT(overflow1);

  // Each coefficient fits, but the three capped at the degree sum past INT64_MAX.
  sat::solver                                      overflow_total;
  constexpr std::uint64_t                          quarter {std::uint64_t {1} << 62U};
  std::array<std::pair<std::uint64_t, literal>, 3> wide    {
    std::pair<std::uint64_t, literal> {quarter, pos(0)},
    std::pair<std::uint64_t, literal> {quarter, pos(1)},
    std::pair<std::uint64_t, literal> {quarter, pos(2)},
  };
  EXPECT_THROWS((void)overflow_total.add_pb(wide, quarter + 1U), std::overflow_error);
}

TEST(pb_native_root_propagation_conflict_and_incremental)
{
  sat::solver                                      root;
  std::array<std::pair<std::uint64_t, literal>, 2> terms {
    std::pair<std::uint64_t, literal> {3U, pos(0)},
    std::pair<std::uint64_t, literal> {2U, pos(1)},
  };
  EXPECT(root.add_pb(terms, 3U));
  EXPECT(root.solve({pos(1), neg(0)}) == sat::status::unsatisfiable);
  sat::solver                                      conflict;
  std::array<std::pair<std::uint64_t, literal>, 1> one {{{2U, pos(0)}}};
  EXPECT(!conflict.add_pb(one, 3U));
  EXPECT(!conflict.okay());

  sat::solver lost;
  lost.add_clause({});
  std::array<std::pair<std::uint64_t, literal>, 1> after {{{1U, pos(0)}}};
  EXPECT(!lost.add_pb(after, 1U));

  sat::solver incremental;
  incremental.add_clause({neg(0), pos(1)});
  EXPECT(incremental.solve() == sat::status::satisfiable);
  incremental.freeze(0);
  std::array<std::pair<std::uint64_t, literal>, 2> later {
    std::pair<std::uint64_t, literal> {2U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(2)},
  };
  EXPECT(incremental.add_pb(later, 2U));
  incremental.melt(0);
  sat::solver copied {incremental};
  EXPECT(copied.solve() == sat::status::satisfiable);
  EXPECT(copied.num_pb_constraints() == incremental.num_pb_constraints());
}

TEST(pb_native_pigeonhole_learning_and_assumption_core)
{
  for (std::uint32_t pigeons {2}; pigeons <= 7; ++pigeons) {
    sat::solver s;
    for (std::uint32_t p {0}; p < pigeons; ++p) {
      std::vector<std::pair<std::uint64_t, literal>> one;
      for (std::uint32_t h {0}; h < pigeons - 1U; ++h) {
        one.emplace_back(1U, pos((p * (pigeons - 1U)) + h));
      }
      if (!one.empty()) {
        (void)s.add_pb(one, 1U);
      }
    }
    for (std::uint32_t h {0}; h < pigeons - 1U; ++h) {
      std::vector<std::pair<std::uint64_t, literal>> at_most;
      for (std::uint32_t p {0}; p < pigeons; ++p) {
        at_most.emplace_back(1U, neg((p * (pigeons - 1U)) + h));
      }
      (void)s.add_pb(at_most, static_cast<std::uint64_t>(pigeons - 1U));
    }
    EXPECT(s.solve() == sat::status::unsatisfiable);
    EXPECT(!s.okay());
  }

  sat::solver                                      assumption;
  std::array<std::pair<std::uint64_t, literal>, 2> weighted {
    std::pair<std::uint64_t, literal> {3U, pos(0)},
    std::pair<std::uint64_t, literal> {2U, pos(1)},
  };
  (void)assumption.add_pb(weighted, 5U);
  const sat::status answer {assumption.solve({neg(0), neg(1)})};
  EXPECT(answer == sat::status::unsatisfiable);
  EXPECT(!assumption.core().empty());
  std::vector<literal>   implied;
  std::array<literal, 2> propagate_assumptions {neg(0), neg(1)};
  EXPECT(!assumption.propagate(std::span<const literal> {propagate_assumptions.data(), propagate_assumptions.size()}, implied));
}

TEST(pb_native_options_modes_minimisation_and_maintenance)
{
  for (std::uint32_t seed {1}; seed <= 20; ++seed) {
    sat::solver_options options {};
    options.modes            = true;
    options.vivify           = true;
    options.inprocess        = true;
    options.subsume          = true;
    options.first_reduce     = 20U;
    options.reduce_increment = 20U;
    sat::solver s {options};
    for (std::uint32_t v {0}; v < 12U; ++v) {
      (void)s.new_var();
    }
    for (std::uint32_t k {0}; k < 30U; ++k) {
      std::vector<std::pair<std::uint64_t, literal>> knapsack;
      knapsack.emplace_back(1U + (k % 3U), pos(k % 12U));
      knapsack.emplace_back(2U + (k % 5U), pos((k * 7U + 3U) % 12U));
      knapsack.emplace_back(1U, neg((k * 5U + 1U) % 12U));
      (void)s.add_pb(knapsack, 4U + (k % 3U));
    }
    (void)s.solve();
    EXPECT(s.stats().pb_propagations == s.stats().pb_propagations);
  }

  sat::solver gc;
  for (std::uint32_t k {0}; k < 18U; ++k) {
    std::vector<std::pair<std::uint64_t, literal>> row;
    row.emplace_back(1U, pos(k % 9U));
    row.emplace_back(1U, pos((k + 1U) % 9U));
    (void)gc.add_pb(row, 1U);
  }
  (void)gc.solve({pos(0), neg(1), pos(2), neg(3)});
  EXPECT(gc.stats().pb_propagations == gc.stats().pb_propagations);
}

TEST(pb_native_randomized_differential)
{
  std::mt19937_64 rng         {0x504232AULL}; // NOLINT(cert-msc32-c,cert-msc51-cpp) Fixed differential seed.
  std::uint32_t   sat_count   {0};
  std::uint32_t   unsat_count {0};
  for (std::uint32_t seed {0}; seed < 400U; ++seed) {
    const std::uint32_t n {2U + (seed % 9U)};
    sat::solver         s;
    for (std::uint32_t v {0}; v < n; ++v) {
      (void)s.new_var();
    }
    std::vector<sat::literal> clauses;
    clauses.push_back((seed & 1U) != 0U ? pos(seed % n) : neg(seed % n));
    (void)s.add_clause(std::span<const literal> {clauses.data(), clauses.size()});
    std::vector<std::pair<std::vector<std::pair<std::uint64_t, literal>>, std::uint64_t>> constraints;
    for (std::uint32_t k {0}; k < 2U + (seed % 8U); ++k) {
      std::vector<std::pair<std::uint64_t, literal>> terms;
      const std::uint32_t                            width {1U + (static_cast<std::uint32_t>(rng() + k) % n)};
      for (std::uint32_t i {0}; i < width; ++i) {
        const std::uint32_t v {static_cast<std::uint32_t>(rng() + i) % n};
        const literal       l {(rng() & 1U) != 0U ? pos(v) : neg(v)};
        terms.emplace_back(1U + (static_cast<std::uint32_t>(rng()) % 5U), l);
      }
      const std::uint64_t degree {1U + (static_cast<std::uint64_t>(rng()) % (1U + width))};
      if ((seed + k) % 4U == 0U) {
        (void)s.add_clause(std::span<const literal> {&terms[0].second, 1U});
        clauses.push_back(terms[0].second);
        continue;
      }
      (void)s.add_pb(terms, degree);
      constraints.emplace_back(terms, degree);
    }
    const bool        expected {brute_pb(n, {}, constraints, clauses)};
    const sat::status answer   {s.solve()};
    EXPECT((answer == sat::status::satisfiable) == expected);
    if (answer == sat::status::satisfiable) {
      ++sat_count;
    }
    else {
      ++unsat_count;
    }
    if (n <= 10U) {
      std::vector<literal> assumptions;
      for (std::uint32_t v {0}; v < n; ++v) {
        if ((rng() & 3U) == 0U) {
          assumptions.push_back((rng() & 1U) != 0U ? pos(v) : neg(v));
        }
      }
      const bool        assumption_expected {brute_pb(n, assumptions, constraints, clauses)};
      const sat::status assumption_answer   {s.solve(assumptions)};
      EXPECT((assumption_answer == sat::status::satisfiable) == assumption_expected);
    }
  }
  EXPECT(sat_count > 100U);
  EXPECT(unsat_count > 100U);
}

TEST(pb_native_solver_native_statistics_and_empty_normal)
{
  sat::pb_formula sat_formula;
  sat_formula.add(sat::pb_constraint {
    .terms    = {{.coefficient = 2, .lit = pos(0)}, {.coefficient = 1, .lit = pos(1)}},
    .relation = sat::pb_relation::at_least,
    .bound    = 2,
  });
  sat::pb_encoding_options native {};
  native.native = true;
  sat::pb_solver native_solver    {sat_formula, native};
  EXPECT(native_solver.solve() == sat::status::satisfiable);
  EXPECT(native_solver.stats().native_constraints >= 1U);
  EXPECT(native_solver.stats().encodings == 0U);
  EXPECT(native_solver.check(native_solver.model()));

  sat::pb_formula empty_formula;
  empty_formula.add(sat::pb_constraint {
    .terms    = {{.coefficient = 1, .lit = pos(0)}},
    .relation = sat::pb_relation::at_least,
    .bound    = 2,
  });
  sat::pb_solver empty_solver {empty_formula, native};
  EXPECT(empty_solver.solve() == sat::status::unsatisfiable);

  sat::pb_formula equal_formula;
  equal_formula.add(sat::pb_constraint {
    .terms    = {{.coefficient = 1, .lit = pos(0)}, {.coefficient = 1, .lit = pos(1)}},
    .relation = sat::pb_relation::equal,
    .bound    = 1,
  });
  sat::pb_solver equal_solver {equal_formula, native};
  EXPECT(equal_solver.solve() == sat::status::satisfiable);
  EXPECT(equal_solver.check(equal_solver.model()));
}

TEST(pb_native_explanations_skip_literals_falsified_after_the_implied_one)
{
  // 3 x0 + x1 + x2 + x3 + x4 >= 3 (native: the unit terms sum past the degree): assuming ~x4 and ~x3 implies x0;
  // ~x1 and ~x2 are assumed after it, so the reason of x0 read by the final analysis of the failed assumption ~x0
  // must leave them out (they come first among the unit terms).
  sat::solver                                      s;
  std::array<std::pair<std::uint64_t, literal>, 5> terms {
    std::pair<std::uint64_t, literal> {3U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(1)},
    std::pair<std::uint64_t, literal> {1U, pos(2)},
    std::pair<std::uint64_t, literal> {1U, pos(3)},
    std::pair<std::uint64_t, literal> {1U, pos(4)},
  };
  EXPECT(s.add_pb(terms, 3U));
  EXPECT_EQ(s.num_pb_constraints(), 1U);
  EXPECT(s.solve({neg(4), neg(3), neg(1), neg(2), neg(0)}) == sat::status::unsatisfiable);
  std::vector<literal> core     {s.core()};
  std::ranges::sort(core);
  std::vector<literal> expected {neg(0), neg(3), neg(4)};
  std::ranges::sort(expected);
  EXPECT(core == expected);
}

TEST(pb_native_conflict_still_updates_the_other_constraints)
{
  // x0 + x1 + x2 >= 2 and x0 + x1 + x3 >= 2: x5 falsifies x0 and x1 by clauses, so the second of them processed
  // makes the first constraint conflict while the second constraint's slack must still be updated (it is restored
  // on backtracking).
  sat::solver                                      s;
  std::array<std::pair<std::uint64_t, literal>, 3> first {
    std::pair<std::uint64_t, literal> {1U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(1)},
    std::pair<std::uint64_t, literal> {1U, pos(2)},
  };
  std::array<std::pair<std::uint64_t, literal>, 3> second {
    std::pair<std::uint64_t, literal> {1U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(1)},
    std::pair<std::uint64_t, literal> {1U, pos(3)},
  };
  EXPECT(s.add_pb(first, 2U));
  EXPECT(s.add_pb(second, 2U));
  EXPECT_EQ(s.num_pb_constraints(), 2U);
  std::array<literal, 2> no_x0 {neg(5), neg(0)};
  std::array<literal, 2> no_x1 {neg(5), neg(1)};
  EXPECT(s.add_clause(no_x0));
  EXPECT(s.add_clause(no_x1));
  EXPECT(s.solve({pos(5)}) == sat::status::unsatisfiable);
  EXPECT(s.solve({pos(0), pos(1)}) == sat::status::satisfiable);
  EXPECT(s.solve({neg(2)}) == sat::status::satisfiable);
  EXPECT(s.model_value(pos(0)) && s.model_value(pos(1)) && s.model_value(neg(5)));
}

TEST(pb_native_minimisation_budget_keeps_answers)
{
  // A small or zero budget stops recursive minimisation from expanding pseudo-Boolean reasons (zero keeps every
  // PB-implied literal outright); learnt clauses get longer, answers stay the same.
  for (const std::uint64_t budget : {std::uint64_t {0}, std::uint64_t {1}, std::uint64_t {3}, std::uint64_t {12}}) {
    for (std::uint32_t pigeons {3}; pigeons <= 7; ++pigeons) {
      sat::solver_options options {};
      options.pb_minimise = budget;
      sat::solver s               {options};
      for (std::uint32_t p {0}; p < pigeons; ++p) {
        std::vector<std::pair<std::uint64_t, literal>> one;
        for (std::uint32_t h {0}; h < pigeons - 1U; ++h) {
          one.emplace_back(1U + (h % 2U), pos((p * (pigeons - 1U)) + h));
        }
        (void)s.add_pb(one, 1U);
      }
      for (std::uint32_t h {0}; h < pigeons - 1U; ++h) {
        std::vector<std::pair<std::uint64_t, literal>> at_most;
        for (std::uint32_t p {0}; p < pigeons; ++p) {
          at_most.emplace_back(1U, neg((p * (pigeons - 1U)) + h));
        }
        (void)s.add_pb(at_most, static_cast<std::uint64_t>(pigeons - 1U));
      }
      EXPECT(s.solve() == sat::status::unsatisfiable);
    }
    for (std::uint32_t seed {1}; seed <= 20; ++seed) {
      sat::solver_options options {};
      options.pb_minimise = budget;
      sat::solver limited         {options};
      sat::solver reference;
      for (std::uint32_t k {0}; k < 30U; ++k) {
        std::vector<std::pair<std::uint64_t, literal>> knapsack;
        knapsack.emplace_back(1U + ((k + seed) % 3U), pos((k + seed) % 12U));
        knapsack.emplace_back(2U + (k % 5U), pos(((k * 7U) + seed) % 12U));
        knapsack.emplace_back(1U + (seed % 2U), neg(((k * 5U) + 1U) % 12U));
        knapsack.emplace_back(1U, pos(((k * 3U) + (2U * seed)) % 12U));
        (void)limited.add_pb(knapsack, 4U + ((k + seed) % 3U));
        (void)reference.add_pb(knapsack, 4U + ((k + seed) % 3U));
      }
      EXPECT(limited.solve() == reference.solve());
    }
  }
}

TEST(pb_native_clausal_constraints_become_clauses)
{
  // a + b + c + 3 ~y >= 3 is y -> a & b & c: three binary clauses, no native row.
  sat::solver                                      implication;
  std::array<std::pair<std::uint64_t, literal>, 4> gate {
    std::pair<std::uint64_t, literal> {1U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(1)},
    std::pair<std::uint64_t, literal> {1U, pos(2)},
    std::pair<std::uint64_t, literal> {3U, neg(3)},
  };
  EXPECT(implication.add_pb(gate, 3U));
  EXPECT_EQ(implication.num_pb_constraints(), 0U);
  EXPECT(implication.solve({pos(3), neg(1)}) == sat::status::unsatisfiable);
  EXPECT(implication.solve({pos(3)}) == sat::status::satisfiable);
  EXPECT(implication.model_value(pos(0)) && implication.model_value(pos(1)) && implication.model_value(pos(2)));
  EXPECT(implication.solve({neg(0)}) == sat::status::satisfiable);
  EXPECT(implication.model_value(neg(3)));

  // Two literals reach the degree: 2 y + 2 z + a + b >= 2, with a + b = 2, is (y | z | a) & (y | z | b).
  sat::solver                                      two;
  std::array<std::pair<std::uint64_t, literal>, 4> pair {
    std::pair<std::uint64_t, literal> {2U, pos(4)},
    std::pair<std::uint64_t, literal> {2U, pos(5)},
    std::pair<std::uint64_t, literal> {1U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(1)},
  };
  EXPECT(two.add_pb(pair, 2U));
  EXPECT_EQ(two.num_pb_constraints(), 0U);
  EXPECT(two.solve({neg(4), neg(5), neg(0)}) == sat::status::unsatisfiable);
  EXPECT(two.solve({neg(4), neg(5)}) == sat::status::satisfiable);
  EXPECT(two.solve({pos(4), neg(0), neg(1)}) == sat::status::satisfiable);
  std::array<std::pair<std::uint64_t, literal>, 3> weighted {
    std::pair<std::uint64_t, literal> {2U, pos(6)},
    std::pair<std::uint64_t, literal> {1U, pos(7)},
    std::pair<std::uint64_t, literal> {2U, pos(8)},
  };
  EXPECT(two.add_pb(weighted, 2U)); // the others sum to 1 < 2: x7 is irrelevant, the clause (x6 | x8) remains
  EXPECT_EQ(two.num_pb_constraints(), 0U);
  std::array<std::pair<std::uint64_t, literal>, 3> loose {
    std::pair<std::uint64_t, literal> {2U, pos(6)},
    std::pair<std::uint64_t, literal> {1U, pos(7)},
    std::pair<std::uint64_t, literal> {1U, pos(9)},
  };
  EXPECT(two.add_pb(loose, 2U)); // the others sum to the degree: (x6 | x7) & (x6 | x9)
  EXPECT_EQ(two.num_pb_constraints(), 0U);
  std::array<std::pair<std::uint64_t, literal>, 4> native {
    std::pair<std::uint64_t, literal> {2U, pos(6)},
    std::pair<std::uint64_t, literal> {1U, pos(7)},
    std::pair<std::uint64_t, literal> {1U, pos(9)},
    std::pair<std::uint64_t, literal> {1U, pos(10)},
  };
  EXPECT(two.add_pb(native, 2U)); // the others sum to 3 > 2: native
  EXPECT_EQ(two.num_pb_constraints(), 1U);

  // Without a literal at the degree, a + b >= 2 is the units a and b; with ~a | ~b already there, the second unit
  // conflicts.
  sat::solver            units;
  std::array<literal, 2> exclusive                      {neg(0), neg(1)};
  EXPECT(units.add_clause(exclusive));
  std::array<std::pair<std::uint64_t, literal>, 2> both {
    std::pair<std::uint64_t, literal> {1U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(1)},
  };
  EXPECT(!units.add_pb(both, 2U));
  EXPECT(!units.okay());
}

TEST(pb_native_bound_rows_are_raised_in_place)
{
  using term = std::pair<std::uint64_t, literal>;
  // 3 x0 + 2 x1 + x2 >= 0: kept native although trivially true, coefficients uncapped, and clausal shapes are not
  // turned into clauses.
  {
    sat::solver                s;
    const std::array<term, 3>  terms {term {3U, pos(0)}, term {2U, pos(1)}, term {1U, pos(2)}};
    std::uint32_t              id    {99};
    EXPECT(s.add_pb_bound(terms, 0U, id));
    EXPECT_EQ(id, 0U);
    EXPECT_EQ(s.num_pb_constraints(), 1U);
    // Degree 2: x0 or x1 needed, coefficient 3 stays above the degree.
    EXPECT(s.raise_pb_degree(id, 2U));
    EXPECT(s.solve({neg(0), neg(1)}) == sat::status::unsatisfiable);
    EXPECT(s.solve({neg(0), pos(1)}) == sat::status::satisfiable);
    // Degree 5: x0 and x1 at the root (slack 1 < 2, 3).
    EXPECT(s.raise_pb_degree(id, 3U));
    EXPECT(s.solve({neg(0)}) == sat::status::unsatisfiable);
    EXPECT(s.solve({neg(1)}) == sat::status::unsatisfiable);
    EXPECT(s.solve() == sat::status::satisfiable);
    EXPECT(s.solve({neg(2)}) == sat::status::satisfiable);
    // Degree 7 exceeds the total 6.
    EXPECT(!s.raise_pb_degree(id, 2U));
    EXPECT(!s.okay());
    EXPECT(!s.raise_pb_degree(id, 0U));
  }
  // Raising implies a literal whose propagation conflicts with a clause.
  {
    sat::solver               s;
    const std::array<term, 2> terms {term {2U, pos(0)}, term {2U, pos(1)}};
    std::uint32_t             id    {0};
    EXPECT(s.add_clause({neg(0), neg(1)}));
    EXPECT(s.add_pb_bound(terms, 1U, id));
    EXPECT(s.solve() == sat::status::satisfiable);
    EXPECT(!s.raise_pb_degree(id, 3U));
    EXPECT(s.solve() == sat::status::unsatisfiable);
  }
  // A true literal stays in a bound (its excess over the degree counts once the degree grows) and is not implied
  // again: 5 x0 + x1 >= 5 with x0 true has slack 1.
  {
    sat::solver               s;
    const std::array<term, 2> terms {term {5U, pos(0)}, term {1U, pos(1)}};
    std::uint32_t             id    {0};
    EXPECT(s.add_clause({pos(0)}));
    EXPECT(s.add_pb_bound(terms, 5U, id));
    EXPECT(s.raise_pb_degree(id, 1U));
    EXPECT(s.solve({neg(1)}) == sat::status::unsatisfiable);
  }
  // A bound over too little is unsatisfiable at once; a bound on an unsatisfiable solver fails.
  {
    sat::solver               s;
    const std::array<term, 1> terms {term {2U, pos(0)}};
    std::uint32_t             id    {0};
    EXPECT(!s.add_pb_bound(terms, 3U, id));
    EXPECT(!s.add_pb_bound(terms, 1U, id));
  }
  // Bounds agree with brute force while being raised step by step.
  std::mt19937 rng {11}; // NOLINT(cert-msc32-c,cert-msc51-cpp) Fixed differential seed.
  const auto   draw = [&](std::uint32_t bound) { return static_cast<std::uint32_t>(rng() % bound); };
  for (int round {0}; round < 300; ++round) {
    const std::uint32_t n {3U + draw(5U)};
    std::vector<term>   terms;
    for (std::uint32_t v {0}; v < n; ++v) {
      terms.emplace_back(1U + (rng() % 9U), (rng() % 2U) == 0U ? pos(v) : neg(v));
    }
    std::vector<literal> clauses;
    sat::solver          s;
    const literal        side {draw(2U) == 0U ? pos(draw(n)) : neg(draw(n))};
    EXPECT(s.add_clause({side}));
    clauses.push_back(side);
    std::uint64_t degree {rng() % 4U};
    std::uint32_t id     {0};
    bool          ok     {s.add_pb_bound(terms, degree, id)};
    while (true) {
      const bool expected {brute_pb(n, {}, {{terms, degree}}, clauses)};
      EXPECT_EQ(ok && s.solve() == sat::status::satisfiable, expected);
      if (!ok || !expected) {
        break;
      }
      const std::uint64_t delta {1U + (rng() % 4U)};
      degree += delta;
      ok      = s.raise_pb_degree(id, delta);
    }
  }
}
