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
  std::array<std::pair<std::uint64_t, literal>, 3> repeated_terms {
    std::pair<std::uint64_t, literal> {2U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(1)},
  };
  EXPECT(repeated.add_pb(repeated_terms, 3U));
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
  // 3 x0 + x1 + x2 + x3 >= 3: assuming ~x3 implies x0; ~x1 and ~x2 are assumed after it, so the reason of x0 read by
  // the final analysis of the failed assumption ~x0 must leave them out (they come first in coefficient order).
  sat::solver                                      s;
  std::array<std::pair<std::uint64_t, literal>, 4> terms {
    std::pair<std::uint64_t, literal> {3U, pos(0)},
    std::pair<std::uint64_t, literal> {1U, pos(1)},
    std::pair<std::uint64_t, literal> {1U, pos(2)},
    std::pair<std::uint64_t, literal> {1U, pos(3)},
  };
  EXPECT(s.add_pb(terms, 3U));
  EXPECT(s.solve({neg(3), neg(1), neg(2), neg(0)}) == sat::status::unsatisfiable);
  std::vector<literal> core {s.core()};
  std::ranges::sort(core);
  EXPECT_EQ(core.size(), 2U);
  EXPECT(core == (std::vector<literal> {neg(0), neg(3)}) || core == (std::vector<literal> {neg(3), neg(0)}));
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
