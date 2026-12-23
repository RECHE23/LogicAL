// logical::sat::pb exhaustive checks: normalisation, OPB I/O, each encoding path, propagation strength and solver.
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/sat/sat.hpp>

namespace {

  namespace sat = logical::sat;

  [[nodiscard]] constexpr std::uint64_t eval_normal(const sat::pb_normal& normal,
                                                    std::uint32_t         bits)
  {
    std::uint64_t sum {0};
    for (const auto& [coefficient, lit] : normal.terms) {
      const bool value {((bits >> lit.var()) & 1U) != 0U};
      if (value != lit.sign()) {
        sum += coefficient;
      }
    }
    return sum;
  }

  [[nodiscard]] bool satisfies_normal(const sat::pb_normal& normal,
                                      std::uint32_t         bits)
  {
    return eval_normal(normal, bits) >= normal.degree;
  }

  [[nodiscard]] bool sat_with_assumptions(const sat::cnf&                  cnf,
                                          const std::vector<sat::literal>& assumptions,
                                          std::uint32_t                    vars)
  {
    sat::solver solver {cnf};
    while (solver.num_vars() < vars) {
      (void)solver.new_var();
    }
    return solver.solve(assumptions) == sat::status::satisfiable;
  }

  [[nodiscard]] bool exhaustive_equivalence(const sat::pb_normal&            normal,
                                            sat::pb_encoding_options         options,
                                            sat::pb_encoding_kind            expected_kind,
                                            std::uint32_t                    vars)
  {
    sat::cnf cnf;
    for (std::uint32_t v {0}; v < vars; ++v) {
      (void)cnf.new_var();
    }
    const sat::pb_encoding_result result {sat::encode_pb(cnf, normal, options)};
    if (result.kind != expected_kind) {
      return false;
    }
    for (std::uint32_t bits {0}; bits < (std::uint32_t {1} << vars); ++bits) {
      std::vector<sat::literal> assumptions;
      assumptions.reserve(vars);
      for (std::uint32_t v {0}; v < vars; ++v) {
        const bool value {((bits >> v) & 1U) != 0U};
        assumptions.push_back(value ? sat::literal::positive(v) : sat::literal::negative(v));
      }
      const bool sat_answer {sat_with_assumptions(cnf, assumptions, vars)};
      if (sat_answer != satisfies_normal(normal, bits)) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] bool literal_in(const std::vector<sat::literal>& implied,
                                sat::literal                     lit)
  {
    return std::ranges::any_of(implied, [&](const sat::literal item) {
                                 return item.code == lit.code;
                               });
  }

  [[nodiscard]] bool gac_check_via_solver(const sat::pb_normal&           normal,
                                          sat::pb_encoding_options        options,
                                          std::uint32_t                   vars)
  {
    sat::solver solver;
    for (std::uint32_t v {0}; v < vars; ++v) {
      (void)solver.new_var();
    }
    (void)sat::encode_pb(solver, normal, options);

    for (std::uint32_t fixed_mask {0}; fixed_mask < (std::uint32_t {1} << vars); ++fixed_mask) {
      for (std::uint32_t value_mask {0}; value_mask < (std::uint32_t {1} << vars); ++value_mask) {
        std::vector<sat::literal> assumptions;
        std::vector<bool>         is_fixed(vars, false);
        for (std::uint32_t v {0}; v < vars; ++v) {
          if (((fixed_mask >> v) & 1U) != 0U) {
            const bool value {((value_mask >> v) & 1U) != 0U};
            assumptions.push_back(value ? sat::literal::positive(v) : sat::literal::negative(v));
            is_fixed[v] = true;
          }
        }
        std::vector<sat::literal> implied;
        const bool                consistent {solver.propagate(assumptions, implied)};
        if (!consistent) {
          continue;
        }
        for (std::uint32_t var {0}; var < vars; ++var) {
          if (is_fixed[var]) {
            continue;
          }
          for (const bool value : {false, true}) {
            std::vector<sat::literal> test {assumptions};
            const sat::literal        lit  {value ? sat::literal::positive(var) : sat::literal::negative(var)};
            test.push_back(lit);
            const bool sat_answer          {solver.solve(test) == sat::status::satisfiable};
            if (!sat_answer) {
              const sat::literal        forced   {~lit};
              std::vector<sat::literal> opposite {assumptions};
              opposite.push_back(lit);
              std::vector<sat::literal> opposite_implied;
              const bool                opposite_consistent {solver.propagate(opposite, opposite_implied)};
              if (opposite_consistent) {
                return false;
              }
              std::vector<sat::literal> negate_forced {~forced};
              const bool                seen          {literal_in(implied, forced) || !solver.propagate(negate_forced, opposite_implied)};
              if (!seen) {
                return false;
              }
            }
          }
        }
      }
    }
    return true;
  }

  constexpr bool constexpr_pb_checks()
  {
    sat::pb_constraint one {.terms = {{.coefficient = 1, .lit = sat::literal::positive(0)}},
                            .relation = sat::pb_relation::at_least,
                            .bound    = 1};
    const std::vector<sat::pb_normal> normals {sat::normalise(one)};
    if (normals.size() != 1 || normals[0].degree != 1U) {
      return false;
    }
    return normals[0].terms.size() == 1U;
  }

  constexpr auto frozen_pb_degree = logical::freeze <[] {
    sat::pb_constraint c {.terms    = {{.coefficient = 2, .lit = sat::literal::positive(0)}},
                          .relation = sat::pb_relation::at_least,
                          .bound    = 2};
    const std::vector<sat::pb_normal> n {sat::normalise(c)};
    return std::array<std::uint64_t, 1> {n[0].degree};
  } > ();

  static_assert(constexpr_pb_checks());
  static_assert(frozen_pb_degree[0] == 2U);
} // namespace

TEST(pb_normalise_rewrites_and_sorts)
{
  const sat::pb_constraint c {
    .terms          = {
      {.coefficient = 5, .lit = sat::literal::positive(0)},
      {.coefficient = -1, .lit = sat::literal::positive(0)},
      {.coefficient = 3, .lit = sat::literal::negative(0)},
      {.coefficient = 0, .lit = sat::literal::positive(3)},
      {.coefficient = 2, .lit = sat::literal::positive(1)},
      {.coefficient = 1, .lit = sat::literal::negative(1)},
    },
    .relation = sat::pb_relation::at_least,
    .bound    = 5,
  };
  const std::vector<sat::pb_normal> out {sat::normalise(c)};
  EXPECT_EQ(out.size(), 1U);
  if (out.size() == 1U) {
    EXPECT_EQ(out[0].terms.size(), 2U);
    EXPECT(out[0].terms[0].first >= out[0].terms[1].first);
    EXPECT(out[0].degree >= 1U);
  }
}

TEST(pb_normalise_equal_at_most_false_and_overflow_paths)
{
  const sat::pb_constraint eq {
    .terms          = {
      {.coefficient = 1, .lit = sat::literal::positive(0)},
      {.coefficient = 1, .lit = sat::literal::positive(1)},
    },
    .relation = sat::pb_relation::equal,
    .bound    = 1,
  };
  EXPECT_EQ(sat::normalise(eq).size(), 2U);

  const sat::pb_constraint at_most {
    .terms          = {
      {.coefficient = 3, .lit = sat::literal::positive(0)},
      {.coefficient = 2, .lit = sat::literal::positive(1)},
    },
    .relation = sat::pb_relation::at_most,
    .bound    = 1,
  };
  EXPECT_EQ(sat::normalise(at_most).size(), 1U);

  const sat::pb_constraint impossible {
    .terms    = {{.coefficient = 1, .lit = sat::literal::positive(0)}},
    .relation = sat::pb_relation::at_least,
    .bound    = 2,
  };
  const std::vector<sat::pb_normal> false_normal {sat::normalise(impossible)};
  EXPECT_EQ(false_normal.size(), 1U);
  EXPECT(false_normal[0].terms.empty());
  EXPECT_EQ(false_normal[0].degree, 1U);

  const sat::pb_constraint min_term {
    .terms    = {{.coefficient = std::numeric_limits<std::int64_t>::min(), .lit = sat::literal::positive(0)}},
    .relation = sat::pb_relation::at_least,
    .bound    = 0,
  };
  EXPECT_THROWS((void)sat::normalise(min_term), std::overflow_error);
}

TEST(pb_parse_and_write_opb_with_products_and_errors)
{
  const std::string text =
    "* #variable= 4 #constraint= 2\n"
    " +2 x1 -3 ~x2 +1 x1 x3 >= 1 ;\n"
    " +1 x2 +1 ~x4 <= 1 ;\n"
    "max: +5 x1 -2 x2 +3 x1 x3 ;\n";
  const sat::pb_formula parsed {sat::parse_opb(text)};
  EXPECT_EQ(parsed.constraints.size(), 2U);
  EXPECT_EQ(parsed.products.size(), 1U);
  EXPECT(!parsed.minimise);

  const std::string     written {sat::to_opb(parsed)};
  const sat::pb_formula round   {sat::parse_opb(written)};
  EXPECT_EQ(round.constraints.size(), parsed.constraints.size());
  EXPECT_EQ(round.products.size(), parsed.products.size());

  EXPECT_THROWS((void)sat::parse_opb("+1 x1 >= 1\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("* #variable= 999999999999999999 ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("min: +1 ;\n"), std::invalid_argument);
}

TEST(pb_totalizer_errors_and_exactness)
{
  sat::cnf                        formula;
  const std::vector<sat::literal> lits {
    sat::literal::positive(0),
    sat::literal::positive(1),
    sat::literal::positive(2),
  };
  EXPECT_THROWS((void)sat::encode_totalizer(formula, lits, 0), std::invalid_argument);
  EXPECT_THROWS((void)sat::encode_totalizer(formula, lits, 4), std::invalid_argument);

  sat::solver solver;
  for (std::uint32_t v {0}; v < 3U; ++v) {
    (void)solver.new_var();
  }
  const std::vector<sat::literal> out {sat::encode_totalizer(solver, lits, 3)};
  EXPECT_EQ(out.size(), 3U);
  for (std::uint32_t bits {0}; bits < 8U; ++bits) {
    std::size_t               count {0};
    std::vector<sat::literal> assumptions;
    for (std::size_t i {0}; i < 3U; ++i) {
      const bool value {((bits >> i) & 1U) != 0U};
      assumptions.push_back(value ? lits[i] : ~lits[i]);
      if (value) {
        ++count;
      }
    }
    assumptions.push_back(out[1]);
    const bool sat_answer {solver.solve(assumptions) == sat::status::satisfiable};
    EXPECT(sat_answer == (count >= 2U));
  }
}

TEST(pb_encoding_cardinality_clause_totalizer_and_empty_clause_paths)
{
  const sat::pb_normal degree_one {
    .terms = {
      {1U, sat::literal::positive(0)},
      {1U, sat::literal::positive(1)},
      {1U, sat::literal::negative(2)},
    },
    .degree = 1U,
  };
  EXPECT(exhaustive_equivalence(degree_one, sat::pb_encoding_options {}, sat::pb_encoding_kind::cardinality, 3U));

  const sat::pb_normal impossible {
    .terms = {
      {1U, sat::literal::positive(0)},
      {1U, sat::literal::positive(1)},
    },
    .degree = 3U,
  };
  EXPECT(exhaustive_equivalence(impossible, sat::pb_encoding_options {}, sat::pb_encoding_kind::cardinality, 2U));

  const sat::pb_normal totalizer_case {
    .terms = {
      {1U, sat::literal::positive(0)},
      {1U, sat::literal::positive(1)},
      {1U, sat::literal::positive(2)},
      {1U, sat::literal::positive(3)},
    },
    .degree = 2U,
  };
  sat::pb_encoding_options options {};
  options.totalizer_limit = 8U;
  EXPECT(exhaustive_equivalence(totalizer_case, options, sat::pb_encoding_kind::cardinality, 4U));
}

TEST(pb_encoding_bdd_and_adder_paths_are_exact)
{
  const sat::pb_normal weighted {
    .terms = {
      {4U, sat::literal::positive(0)},
      {3U, sat::literal::positive(1)},
      {2U, sat::literal::negative(2)},
      {1U, sat::literal::positive(3)},
    },
    .degree = 5U,
  };
  sat::pb_encoding_options bdd_options {};
  bdd_options.bdd_node_limit = 100000U;
  EXPECT(exhaustive_equivalence(weighted, bdd_options, sat::pb_encoding_kind::bdd, 4U));

  sat::pb_encoding_options adder_options {};
  adder_options.bdd_node_limit = 0U;
  EXPECT(exhaustive_equivalence(weighted, adder_options, sat::pb_encoding_kind::adder, 4U));
}

TEST(pb_encoding_selects_adder_when_totalizer_or_bdd_exceeds_limits)
{
  const sat::pb_normal unit {
    .terms = {
      {1U, sat::literal::positive(0)},
      {1U, sat::literal::positive(1)},
      {1U, sat::literal::positive(2)},
      {1U, sat::literal::positive(3)},
      {1U, sat::literal::positive(4)},
      {1U, sat::literal::positive(5)},
    },
    .degree = 3U,
  };
  sat::cnf                 formula;
  sat::pb_encoding_options options     {};
  options.totalizer_limit = 1U;
  const sat::pb_encoding_result result {sat::encode_pb(formula, unit, options)};
  EXPECT_EQ(result.kind, sat::pb_encoding_kind::adder);
  EXPECT(result.clauses > 0U);
}

TEST(pb_totalizer_and_bdd_are_gac_under_unit_propagation)
{
  const sat::pb_normal totalizer_normal {
    .terms = {
      {1U, sat::literal::positive(0)},
      {1U, sat::literal::positive(1)},
      {1U, sat::literal::positive(2)},
      {1U, sat::literal::positive(3)},
    },
    .degree = 3U,
  };
  EXPECT(gac_check_via_solver(totalizer_normal, sat::pb_encoding_options {}, 4U));

  const sat::pb_normal bdd_normal {
    .terms = {
      {3U, sat::literal::positive(0)},
      {2U, sat::literal::negative(1)},
      {2U, sat::literal::positive(2)},
      {1U, sat::literal::positive(3)},
    },
    .degree = 4U,
  };
  sat::pb_encoding_options bdd_options {};
  bdd_options.bdd_node_limit = 100000U;
  EXPECT(gac_check_via_solver(bdd_normal, bdd_options, 4U));
}

TEST(pb_encode_sums_normal_sizes_and_solver_checks_models)
{
  sat::pb_constraint equal {
    .terms          = {
      {.coefficient = 1, .lit = sat::literal::positive(0)},
      {.coefficient = 1, .lit = sat::literal::positive(1)},
    },
    .relation = sat::pb_relation::equal,
    .bound    = 1,
  };
  sat::cnf                      formula;
  const sat::pb_encoding_result encoded {sat::encode(formula, equal)};
  EXPECT(encoded.clauses > 0U);

  sat::pb_formula pb;
  pb.add(equal);
  sat::pb_encoding_options encoded_options {};
  encoded_options.native = false;
  sat::pb_solver solver                    {pb, encoded_options};
  EXPECT(solver.solve() == sat::status::satisfiable);
  EXPECT(solver.check(solver.model()));
  EXPECT_EQ(solver.stats().encodings, 1U);
  EXPECT(solver.stats().clauses > 0U);

  sat::pb_formula unsat_formula;
  unsat_formula.add(sat::pb_constraint {
    .terms          = {
      {.coefficient = 1, .lit = sat::literal::positive(0)},
    },
    .relation = sat::pb_relation::at_least,
    .bound    = 2,
  });
  sat::pb_solver unsat_solver {unsat_formula};
  EXPECT(unsat_solver.solve() == sat::status::unsatisfiable);
  EXPECT_THROWS((void)unsat_solver.check(std::vector<bool> {}), std::invalid_argument);
}

TEST(pb_formula_limits_and_add_cover_paths)
{
  sat::pb_formula formula;
  formula.num_vars = sat::max_variables;
  EXPECT_THROWS((void)formula.new_var(), std::length_error);

  sat::pb_formula    with_raw_literal;
  const sat::literal raw_too_large {.code = sat::max_variables * 2U};
  EXPECT_THROWS(with_raw_literal.add(sat::pb_constraint {
    .terms    = {{.coefficient = 1, .lit = raw_too_large}},
    .relation = sat::pb_relation::at_least,
    .bound    = 1,
  }),
                std::length_error);
}

TEST(pb_parse_opb_error_paths_and_integer_edges)
{
  EXPECT_THROWS((void)sat::parse_opb("+ x1 >= 1 ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("+1 y1 >= 1 ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("+1 xa >= 1 ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("+1 x1 > 1 ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("+1 x1 >= ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("+9223372036854775808 x1 >= 1 ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("-9223372036854775808 x1 >= 1 ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("+1 ~x0 >= 1 ;\n"), std::invalid_argument);
}

TEST(pb_to_opb_min_equal_and_sign_paths)
{
  sat::pb_formula formula;
  formula.minimise                                       = true;
  formula.objective.push_back(sat::pb_term {.coefficient = -1, .lit = sat::literal::negative(0)});
  formula.constraints.push_back(sat::pb_constraint {
    .terms          = {
      {.coefficient = 2, .lit = sat::literal::negative(0)},
      {.coefficient = -3, .lit = sat::literal::positive(1)},
    },
    .relation = sat::pb_relation::equal,
    .bound    = 0,
  });
  const std::string text {sat::to_opb(formula)};
  EXPECT(text.find("min:") != std::string::npos);
  EXPECT(text.find(" = 0 ;") != std::string::npos);
  EXPECT(text.find("~x1") != std::string::npos);

  sat::pb_formula first_negative;
  first_negative.constraints.push_back(sat::pb_constraint {
    .terms    = {{.coefficient = -1, .lit = sat::literal::positive(0)}},
    .relation = sat::pb_relation::at_least,
    .bound    = -1,
  });
  const std::string first_negative_text {sat::to_opb(first_negative)};
  EXPECT(first_negative_text.find("-1 x1") != std::string::npos);
}

TEST(pb_totalizer_covers_variables_in_empty_sink)
{
  sat::cnf                        formula;
  const std::vector<sat::literal> lits {
    sat::literal::positive(2),
    sat::literal::positive(4),
    sat::literal::positive(6),
    sat::literal::positive(8),
    sat::literal::positive(10),
  };
  const std::vector<sat::literal> out {sat::encode_totalizer(formula, lits, 3)};
  EXPECT_EQ(out.size(), 3U);
  EXPECT(formula.num_vars() > 10U);
}

TEST(pb_bdd_limit_and_unsat_root_fallback_paths)
{
  const sat::pb_normal weighted {
    .terms = {
      {5U, sat::literal::positive(0)},
      {3U, sat::literal::positive(1)},
      {2U, sat::literal::positive(2)},
    },
    .degree = 6U,
  };
  sat::cnf                 formula;
  sat::pb_encoding_options options     {};
  options.bdd_node_limit = 1U;
  const sat::pb_encoding_result result {sat::encode_pb(formula, weighted, options)};
  EXPECT_EQ(result.kind, sat::pb_encoding_kind::adder);

  const sat::pb_normal impossible_weighted {
    .terms = {
      {4U, sat::literal::positive(0)},
      {2U, sat::literal::positive(1)},
    },
    .degree = 8U,
  };
  sat::cnf                 bdd_unsat;
  sat::pb_encoding_options bdd_options     {};
  bdd_options.bdd_node_limit = 1000U;
  const sat::pb_encoding_result bdd_result {sat::encode_pb(bdd_unsat, impossible_weighted, bdd_options)};
  EXPECT_EQ(bdd_result.kind, sat::pb_encoding_kind::bdd);
  sat::solver solver                       {bdd_unsat};
  EXPECT(solver.solve() == sat::status::unsatisfiable);
}

TEST(pb_solver_product_and_check_overflow_paths)
{
  sat::pb_formula    formula;
  const sat::literal x0 {sat::literal::positive(formula.new_var())};
  const sat::literal x1 {sat::literal::positive(formula.new_var())};
  const sat::literal y  {sat::literal::positive(formula.new_var())};
  formula.products.push_back(sat::pb_product {.literals = {x0, x1}, .output = y});
  formula.add(sat::pb_constraint {
    .terms    = {{.coefficient = 1, .lit = y}},
    .relation = sat::pb_relation::at_least,
    .bound    = 1,
  });
  sat::pb_solver solver {formula};
  EXPECT_EQ(solver.solve(), sat::status::satisfiable);
  EXPECT(solver.stats().clauses >= 3U);

  sat::pb_formula overflow_formula;
  overflow_formula.add(sat::pb_constraint {
    .terms          = {
      {.coefficient = std::numeric_limits<std::int64_t>::max(), .lit = sat::literal::positive(0)},
      {.coefficient = 1, .lit = sat::literal::positive(1)},
    },
    .relation = sat::pb_relation::at_least,
    .bound    = 0,
  });
  sat::pb_solver          overflow_solver {overflow_formula};
  const std::vector<bool> assignment      {true, true};
  EXPECT_THROWS((void)overflow_solver.check(assignment), std::overflow_error);
}

TEST(pb_checked_arithmetic_and_decimal_output)
{
  std::string out;
  sat::detail::pb_append_integer(out, 0);
  out += ' ';
  sat::detail::pb_append_integer(out, std::numeric_limits<std::int64_t>::min());
  out += ' ';
  sat::detail::pb_append_integer(out, 1234567890);
  EXPECT_EQ(out, "0 -9223372036854775808 1234567890");
  constexpr std::int64_t most  {std::numeric_limits<std::int64_t>::max()};
  constexpr std::int64_t least {std::numeric_limits<std::int64_t>::min()};
  EXPECT_EQ(sat::detail::add_i64(most - 1, 1), most);
  EXPECT_EQ(sat::detail::add_i64(least + 1, -1), least);
  EXPECT_THROWS((void)sat::detail::add_i64(most, 1), std::overflow_error);
  EXPECT_THROWS((void)sat::detail::add_i64(least, -1), std::overflow_error);
  EXPECT_EQ(sat::detail::sub_i64(least + 1, 1), least);
  EXPECT_EQ(sat::detail::sub_i64(most - 1, -1), most);
  EXPECT_THROWS((void)sat::detail::sub_i64(least, 1), std::overflow_error);
  EXPECT_THROWS((void)sat::detail::sub_i64(most, -1), std::overflow_error);
  EXPECT_THROWS((void)sat::detail::abs_i64(least), std::overflow_error);
  EXPECT_THROWS((void)sat::detail::neg_i64(least), std::overflow_error);
  EXPECT_EQ(sat::detail::saturating_add(std::numeric_limits<std::uint64_t>::max(), 1U),
            std::numeric_limits<std::uint64_t>::max());
  EXPECT_EQ(sat::detail::saturating_add(2U, 3U), 5U);
}

TEST(pb_parse_to_opb_additional_paths)
{
  const sat::pb_formula no_newline {sat::parse_opb("* #variable= 1 #constraint= 1\n\n  \n+1 x1 = 1 ;")};
  EXPECT_EQ(no_newline.constraints.size(), 1U);
  EXPECT_THROWS((void)sat::parse_opb(";\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("min:x1 ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("+1 x1 >= 1 x2 ;\n"), std::invalid_argument);

  const sat::pb_formula objective_only {sat::parse_opb("min: ;\n")};
  EXPECT(objective_only.objective.empty());

  const std::string products_text =
    "+1 x1 x2 >= 0 ;\n"
    "+1 x1 x3 >= 0 ;\n"
    "min: +1 ~x1 x2 ;\n";
  const sat::pb_formula products_formula {sat::parse_opb(products_text)};
  EXPECT_EQ(products_formula.products.size(), 3U);
  const std::string written              {sat::to_opb(products_formula)};
  EXPECT(written.find("~x1") != std::string::npos);

  sat::pb_formula    to_opb_product;
  const sat::literal p0 {sat::literal::positive(0)};
  const sat::literal p1 {sat::literal::negative(1)};
  const sat::literal y  {sat::literal::positive(2)};
  to_opb_product.num_vars                                      = 3;
  to_opb_product.products.push_back(sat::pb_product {.literals = {p0, p1}, .output = y});
  to_opb_product.constraints.push_back(sat::pb_constraint {
    .terms    = {{.coefficient = 1, .lit = y}},
    .relation = sat::pb_relation::at_least,
    .bound    = 1,
  });
  EXPECT(sat::to_opb(to_opb_product).find("~x2") != std::string::npos);
}

TEST(pb_encode_pb_additional_sink_paths)
{
  const sat::pb_normal          empty        {.terms = {}, .degree = 1U};
  sat::solver                   solver;
  const sat::pb_encoding_result empty_result {sat::encode_pb(solver, empty)};
  EXPECT_EQ(empty_result.kind, sat::pb_encoding_kind::cardinality);
  EXPECT(solver.solve() == sat::status::unsatisfiable);

  const sat::pb_normal totalizer_solver {
    .terms = {
      {1U, sat::literal::positive(4)},
      {1U, sat::literal::positive(5)},
      {1U, sat::literal::positive(6)},
    },
    .degree = 2U,
  };
  sat::pb_encoding_options totalizer_options {};
  totalizer_options.totalizer_limit = 100U;
  EXPECT_EQ(sat::encode_pb(solver, totalizer_solver, totalizer_options).kind,
            sat::pb_encoding_kind::cardinality);
  const std::vector<sat::literal> one_lit {sat::literal::positive(0)};
  EXPECT_THROWS((void)sat::encode_totalizer(solver, one_lit, 0), std::invalid_argument);
  EXPECT_THROWS((void)sat::encode_totalizer(solver, one_lit, 2), std::invalid_argument);

  const sat::pb_normal adder_solver {
    .terms = {
      {2U, sat::literal::positive(0)},
      {2U, sat::literal::positive(1)},
      {2U, sat::literal::positive(2)},
      {2U, sat::literal::positive(3)},
    },
    .degree = 9U,
  };
  sat::pb_encoding_options adder_options {};
  adder_options.bdd_node_limit = 0U;
  EXPECT_EQ(sat::encode_pb(solver, adder_solver, adder_options).kind, sat::pb_encoding_kind::adder);

  sat::cnf cnf;
  EXPECT_EQ(sat::encode_pb(cnf, sat::pb_normal {.terms = {}, .degree = 1U}).kind,
            sat::pb_encoding_kind::cardinality);
  const sat::pb_normal impossible_weighted {
    .terms = {
      {4U, sat::literal::positive(0)},
      {2U, sat::literal::positive(1)},
    },
    .degree = 8U,
  };
  sat::pb_encoding_options bdd_options {};
  bdd_options.bdd_node_limit = 100U;
  EXPECT_EQ(sat::encode_pb(solver, impossible_weighted, bdd_options).kind, sat::pb_encoding_kind::bdd);
}

TEST(pb_normalise_equal_false_side_returns_immediately)
{
  const sat::pb_constraint impossible_equal {
    .terms    = {{.coefficient = 1, .lit = sat::literal::positive(0)}},
    .relation = sat::pb_relation::equal,
    .bound    = 2,
  };
  const std::vector<sat::pb_normal> out {sat::normalise(impossible_equal)};
  EXPECT_EQ(out.size(), 1U);
  EXPECT(out[0].terms.empty());
}

TEST(pb_adder_corner_branches_with_large_coefficients)
{
  sat::cnf             formula;
  const sat::pb_normal extreme {
    .terms = {
      {std::uint64_t {1} << 63U, sat::literal::positive(0)},
      {std::uint64_t {1} << 63U, sat::literal::positive(1)},
    },
    .degree = (std::uint64_t {1} << 63U) + 1U,
  };
  // The sum needs 65 bits.
  const sat::pb_encoding_result result {sat::encode_pb(formula, extreme, sat::pb_encoding_options {.bdd_node_limit = 0})};
  EXPECT(result.kind == sat::pb_encoding_kind::adder);
  sat::solver solver                   {formula};
  EXPECT(solver.solve({sat::literal::positive(0), sat::literal::positive(1)}) == sat::status::satisfiable);
  EXPECT(solver.solve({sat::literal::positive(0), sat::literal::negative(1)}) == sat::status::unsatisfiable);
}

TEST(pb_solver_bdd_and_adder_stats_and_check_paths)
{
  sat::pb_formula bdd_formula;
  bdd_formula.add(sat::pb_constraint {
    .terms          = {
      {.coefficient = 3, .lit = sat::literal::positive(0)},
      {.coefficient = 2, .lit = sat::literal::positive(1)},
    },
    .relation = sat::pb_relation::at_least,
    .bound    = 3,
  });
  sat::pb_encoding_options bdd_options {};
  bdd_options.native = false;
  sat::pb_solver bdd_solver            {bdd_formula, bdd_options};
  (void)bdd_solver.solve();
  EXPECT(bdd_solver.stats().bdd_encodings > 0U);

  sat::pb_formula adder_formula;
  adder_formula.add(sat::pb_constraint {
    .terms          = {
      {.coefficient = 2, .lit = sat::literal::positive(0)},
      {.coefficient = 2, .lit = sat::literal::positive(1)},
      {.coefficient = 2, .lit = sat::literal::positive(2)},
    },
    .relation = sat::pb_relation::at_least,
    .bound    = 4,
  });
  sat::pb_encoding_options adder_options {};
  adder_options.bdd_node_limit = 0U;
  adder_options.native         = false;
  sat::pb_solver adder_solver {adder_formula, adder_options};
  (void)adder_solver.solve();
  EXPECT(adder_solver.stats().adder_encodings > 0U);

  sat::pb_formula check_formula;
  check_formula.add(sat::pb_constraint {
    .terms          = {
      {.coefficient = -2, .lit = sat::literal::positive(0)},
      {.coefficient = 3, .lit = sat::literal::positive(1)},
    },
    .relation = sat::pb_relation::at_most,
    .bound    = 0,
  });
  check_formula.add(sat::pb_constraint {
    .terms    = {{.coefficient = 1, .lit = sat::literal::positive(0)}},
    .relation = sat::pb_relation::equal,
    .bound    = 1,
  });
  sat::pb_solver check_solver        {check_formula};
  EXPECT(!check_solver.check(std::vector<bool> {true, true}));
  const std::array<bool, 2> as_array {false, true};
  EXPECT(!check_solver.check(std::span<const bool> {as_array}));

  sat::pb_formula at_least_false;
  at_least_false.add(sat::pb_constraint {
    .terms    = {{.coefficient = 1, .lit = sat::literal::positive(0)}},
    .relation = sat::pb_relation::at_least,
    .bound    = 1,
  });
  sat::pb_solver at_least_false_solver {at_least_false};
  EXPECT(!at_least_false_solver.check(std::vector<bool> {false}));

  sat::pb_formula equal_false;
  equal_false.add(sat::pb_constraint {
    .terms    = {{.coefficient = 1, .lit = sat::literal::positive(0)}},
    .relation = sat::pb_relation::equal,
    .bound    = 0,
  });
  sat::pb_solver equal_false_solver {equal_false};
  EXPECT(!equal_false_solver.check(std::vector<bool> {true}));

  sat::pb_formula negative_overflow_formula;
  negative_overflow_formula.add(sat::pb_constraint {
    .terms          = {
      {.coefficient = std::numeric_limits<std::int64_t>::min() + 1, .lit = sat::literal::positive(0)},
      {.coefficient = -10, .lit = sat::literal::positive(1)},
    },
    .relation = sat::pb_relation::at_least,
    .bound    = 0,
  });
  EXPECT_THROWS((void)([&] {
                         sat::pb_solver negative_overflow_solver {negative_overflow_formula};
                         (void)negative_overflow_solver.check(std::vector<bool> {true, true});
                       }()),
                std::overflow_error);
}

namespace {

  // The value of `constraint` under the assignment `bits` (bit v is variable v).
  [[nodiscard]] bool pb_holds(const sat::pb_constraint& constraint,
                              std::uint32_t             bits)
  {
    std::int64_t sum {0};
    for (const sat::pb_term& term : constraint.terms) {
      const bool value {(((bits >> term.lit.var()) & 1U) != 0U) != term.lit.sign()};
      sum += value ? term.coefficient : 0;
    }
    switch (constraint.relation) {
      case sat::pb_relation::at_least:
        return sum >= constraint.bound;
      case sat::pb_relation::at_most:
        return sum <= constraint.bound;
      default:
        return sum == constraint.bound;
    }
  }

  // A random constraint over `n` variables: unit, small, medium or 40-bit coefficients, repeated variables, both
  // polarities, every relation, and a bound anywhere in [-sum |c|, sum |c|].
  [[nodiscard]] sat::pb_constraint random_constraint(logical::splitmix64& random,
                                                     std::uint32_t        n)
  {
    sat::pb_constraint constraint;
    constraint.relation = static_cast<sat::pb_relation>(random.below(3));
    const std::uint64_t scale     {random.below(4)};
    const std::uint64_t terms     {n + random.below(3)};
    std::int64_t        magnitude {0};
    for (std::uint64_t k {0}; k < terms; ++k) {
      std::int64_t coefficient {1};
      if (scale == 1) {
        coefficient = static_cast<std::int64_t>(random.below(7)) - 3;
      }
      else if (scale == 2) {
        coefficient = static_cast<std::int64_t>(random.below(2000)) - 1000;
      }
      else if (scale == 3) {
        coefficient = static_cast<std::int64_t>(random.below(std::uint64_t {1} << 40U)) - (std::int64_t {1} << 39U);
      }
      const auto variable {static_cast<std::uint32_t>(random.below(n))};
      constraint.terms.push_back(sat::pb_term {
        .coefficient = coefficient,
        .lit         = random.below(2) == 0 ? sat::literal::positive(variable) : sat::literal::negative(variable),
      });
      magnitude += coefficient < 0 ? -coefficient : coefficient;
    }
    constraint.bound = static_cast<std::int64_t>(random.below(static_cast<std::uint64_t>(2 * magnitude) + 1U)) -
                       magnitude;
    return constraint;
  }
} // namespace

TEST(pb_encodings_agree_with_the_constraint_on_every_assignment)
{
  // Each random constraint under the three encodings forced by the options (BDD, then the adder for non-unit
  // coefficients, then the adder always): the CNF with every input fixed is satisfiable iff the constraint holds.
  // The BDD and the totalizer are also arc consistent: unit propagation from a partial assignment fixes every input
  // the constraint forces, and fails when no completion satisfies it (equalities, two constraints, are not).
  logical::splitmix64 random     {20261212};
  std::size_t         gac_checks {0};
  for (int iteration {0}; iteration < 160; ++iteration) {
    const auto               n          {static_cast<std::uint32_t>(1U + random.below(8))};
    const sat::pb_constraint constraint {random_constraint(random, n)};
    for (int mode {0}; mode < 3; ++mode) {
      sat::pb_encoding_options options;
      if (mode >= 1) {
        options.bdd_node_limit = 0;
      }
      if (mode == 2) {
        options.totalizer_limit = 0;
      }
      sat::cnf                      formula {n};
      const sat::pb_encoding_result result  {sat::encode(formula, constraint, options)};
      for (std::uint32_t bits {0}; bits < (1U << n); ++bits) {
        sat::solver               solver {formula};
        std::vector<sat::literal> assumptions;
        for (std::uint32_t v {0}; v < n; ++v) {
          assumptions.push_back(((bits >> v) & 1U) != 0U ? sat::literal::positive(v) : sat::literal::negative(v));
        }
        EXPECT((solver.solve(assumptions) == sat::status::satisfiable) == pb_holds(constraint, bits));
      }
      if (result.kind == sat::pb_encoding_kind::adder || constraint.relation == sat::pb_relation::equal) {
        continue;
      }
      for (int probe {0}; probe < 4; ++probe) {
        std::uint32_t             fixed {0};
        std::uint32_t             value {0};
        std::vector<sat::literal> partial;
        for (std::uint32_t v {0}; v < n; ++v) {
          if (random.below(3) == 0) {
            fixed |= 1U << v;
            const bool truth {random.below(2) == 0};
            value |= truth ? 1U << v : 0U;
            partial.push_back(truth ? sat::literal::positive(v) : sat::literal::negative(v));
          }
        }
        std::uint32_t can_be_true  {0};
        std::uint32_t can_be_false {0};
        bool          completable  {false};
        for (std::uint32_t bits {0}; bits < (1U << n); ++bits) {
          if ((bits & fixed) == value && pb_holds(constraint, bits)) {
            completable   = true;
            can_be_true  |= bits;
            can_be_false |= ~bits;
          }
        }
        sat::solver               solver     {formula};
        std::vector<sat::literal> implied;
        const bool                consistent {solver.propagate(partial, implied)};
        ++gac_checks;
        EXPECT_EQ(consistent, completable);
        if (!consistent || !completable) {
          continue;
        }
        for (std::uint32_t v {0}; v < n; ++v) {
          const bool forced_true  {((can_be_false >> v) & 1U) == 0U};
          const bool forced_false {((can_be_true >> v) & 1U) == 0U};
          if (((fixed >> v) & 1U) != 0U || (!forced_true && !forced_false)) {
            continue;
          }
          const sat::literal want  {forced_true ? sat::literal::positive(v) : sat::literal::negative(v)};
          bool               found {false};
          for (const sat::literal l : implied) {
            found = found || l == want;
          }
          if (!found) {
            // A literal fixed at the root is not on the trail above it: refuting its negation alone shows it.
            sat::solver                       root     {formula};
            std::vector<sat::literal>         unused;
            const std::array<sat::literal, 1> negation {~want};
            found = !root.propagate(negation, unused);
          }
          EXPECT(found);
        }
      }
    }
  }
  EXPECT(gac_checks > 100U);
}

TEST(pb_parse_opb_reads_statements_products_and_comments)
{
  // Statements span lines and `;` may touch a number; a `*` line is a comment, its `#variable=` a count.
  const sat::pb_formula multi {sat::parse_opb("* a comment\n  * #variable=\t5 #constraint= 1\n+2 x1\n -3 ~x2 >= -1;\r\n")};
  EXPECT_EQ(multi.num_vars, 5U);
  EXPECT_EQ(multi.constraints.size(), 1U);
  EXPECT_EQ(multi.constraints[0].terms[1].coefficient, -3);
  EXPECT(multi.constraints[0].terms[1].lit == sat::literal::negative(1));
  EXPECT_EQ(multi.constraints[0].bound, -1);
  EXPECT_EQ(sat::parse_opb("* no count here\nx1 >= 1 ;").num_vars, 1U);
  const sat::pb_formula spaced {sat::parse_opb("+1\tx1\t>=\t1\r\n;\n")};
  EXPECT_EQ(spaced.constraints[0].bound, 1);

  // Products: sorted, repeats removed, shared, and numbered after every variable even without a header (x3 is a
  // plain variable used after the product x1 x2 appears).
  const sat::pb_formula products {sat::parse_opb("+1 x2 x1 +1 x1 x1 >= 1 ;\n+1 x1 x2 +1 x3 <= 1 ;\nmax: 4 x2 x1 ~x3 ;\n")};
  EXPECT_EQ(products.products.size(), 2U);
  EXPECT_EQ(products.num_vars, 5U);
  EXPECT(products.products[0].output == sat::literal::positive(3));
  EXPECT(products.constraints[0].terms[0].lit == sat::literal::positive(3));
  EXPECT(products.constraints[0].terms[1].lit == sat::literal::positive(0));
  EXPECT(products.constraints[1].terms[0].lit == sat::literal::positive(3));
  EXPECT(products.constraints[1].terms[1].lit == sat::literal::positive(2));
  EXPECT(products.objective[0].lit == sat::literal::positive(4));
  EXPECT_EQ(products.objective[0].coefficient, -4);
  EXPECT(!products.minimise);

  // Writing and reading back gives the same formula.
  const sat::pb_formula round {sat::parse_opb(sat::to_opb(products))};
  EXPECT_EQ(round.num_vars, products.num_vars);
  EXPECT_EQ(round.products.size(), products.products.size());
  EXPECT_EQ(sat::to_opb(round), sat::to_opb(products));
  EXPECT(sat::to_opb(sat::parse_opb("min: x1 ;")).starts_with("* #variable= 1 #constraint= 0\nmin: +1 x1 ;"));
  EXPECT(sat::parse_opb("min: ;").objective.empty());
  EXPECT(sat::parse_opb("").constraints.empty());

  // Enough products to grow the table several times; equal products found again after each growth.
  std::string many;
  for (int k {1}; k <= 40; ++k) {
    many += "+1 x" + std::to_string(k) + " x" + std::to_string(k + 1) + " >= 0 ;\n";
  }
  many += "+1 x2 x1 >= 0 ;\n+1 x41 x40 >= 0 ;\n";
  const sat::pb_formula grown {sat::parse_opb(many)};
  EXPECT_EQ(grown.products.size(), 40U);
  EXPECT(grown.constraints[40].terms[0].lit == grown.constraints[0].terms[0].lit);
  EXPECT(grown.constraints[41].terms[0].lit == grown.constraints[39].terms[0].lit);

  // A product output used negated, or one that is not among the last variables, is written as a plain variable.
  sat::pb_formula manual;
  manual.num_vars                                      = 3;
  manual.products.push_back(sat::pb_product {.literals = {sat::literal::positive(1), sat::literal::positive(2)},
                                             .output   = sat::literal::positive(0)});
  manual.constraints.push_back(sat::pb_constraint {
    .terms          = {{.coefficient = 1, .lit = sat::literal::negative(0)}, {.coefficient = 1, .lit = sat::literal::positive(0)},
      {.coefficient = 1, .lit = sat::literal::positive(7)}},
    .relation       = sat::pb_relation::equal,
    .bound          = 1,
  });
  EXPECT_EQ(sat::to_opb(manual), "* #variable= 3 #constraint= 1\n +1 ~x1 +1 x2 x3 +1 x8 = 1 ;\n");
  // An output beyond `num_vars`, last: left out of the count.
  manual.products.push_back(sat::pb_product {.literals = {sat::literal::positive(1), sat::literal::negative(2)},
                                             .output   = sat::literal::positive(9)});
  EXPECT(sat::to_opb(manual).starts_with("* #variable= 9 "));
}

TEST(pb_parse_opb_rejects_malformed_text_with_its_line)
{
  const auto message {[](std::string_view text) {
                        try {
                          (void)sat::parse_opb(text);
                        }
                        catch (const std::invalid_argument& error) {
                          return std::string {error.what()};
                        }
                        return std::string {};
                      }};
  EXPECT_EQ(message("x1 >= 1 ;\n\n+ x1 >= 1 ;"), "logical::sat::parse_opb: expected a 64-bit integer (line 3)");
  EXPECT_EQ(message("1+ x1 >= 1 ;"), "logical::sat::parse_opb: expected a 64-bit integer (line 1)");
  EXPECT_EQ(message("1a x1 >= 1 ;"), "logical::sat::parse_opb: expected a 64-bit integer (line 1)");
  EXPECT_EQ(message("9223372036854775808 x1 >= 1 ;"), "logical::sat::parse_opb: expected a 64-bit integer (line 1)");
  EXPECT_EQ(sat::parse_opb("-9223372036854775807 x1 >= 1 ;").constraints[0].terms[0].coefficient,
            -std::numeric_limits<std::int64_t>::max());
  EXPECT_EQ(message("+1 ~y1 >= 1 ;"), "logical::sat::parse_opb: expected a literal (line 1)");
  EXPECT_EQ(message("+1 x0 >= 1 ;"), "logical::sat::parse_opb: expected a variable xN, 1 <= N <= max_variables (line 1)");
  EXPECT_EQ(message("+1 x >= 1 ;"), "logical::sat::parse_opb: expected a variable xN, 1 <= N <= max_variables (line 1)");
  EXPECT_EQ(message("+1 x2147483647 >= 1 ;"), "logical::sat::parse_opb: expected a variable xN, 1 <= N <= max_variables (line 1)");
  EXPECT_EQ(message("+1 >= 1 ;"), "logical::sat::parse_opb: expected a literal after the coefficient (line 1)");
  EXPECT_EQ(message("+1 y1 >= 1 ;"), "logical::sat::parse_opb: expected a literal after the coefficient (line 1)");
  EXPECT_EQ(message("y1 >= 1 ;"), "logical::sat::parse_opb: expected a term, >=, <= or = (line 1)");
  EXPECT_EQ(message(";"), "logical::sat::parse_opb: expected a term, >=, <= or = (line 1)");
  EXPECT_EQ(message("+1 x1 >= ;"), "logical::sat::parse_opb: expected a 64-bit integer (line 1)");
  EXPECT_EQ(message("+1 x1 >= 1"), "logical::sat::parse_opb: expected ; after the bound (line 1)");
  EXPECT_EQ(message("+1 x1 * >= 1 ;"), "logical::sat::parse_opb: expected a term, >=, <= or = (line 1)");
  EXPECT_EQ(message("min: +1 x1"), "logical::sat::parse_opb: expected ; after the objective (line 1)");
  EXPECT_EQ(message("+1 x1 >= 1 x2 ;"), "logical::sat::parse_opb: expected ; after the bound (line 1)");
  EXPECT_EQ(message("min: +1 x1 >= 1 ;"), "logical::sat::parse_opb: expected ; after the objective (line 1)");
  EXPECT_EQ(message("min: x1 ;\nmax: x2 ;"), "logical::sat::parse_opb: a second objective (line 2)");
  EXPECT_EQ(message("* #variable=\nx1 >= 1 ;"), "logical::sat::parse_opb: malformed #variable= count (line 1)");
  EXPECT_EQ(message("* #variable= 2147483647\n"), "logical::sat::parse_opb: malformed #variable= count (line 1)");
  EXPECT_THROWS((void)sat::parse_opb("* #variable= 2147483646\n+1 x1 x2 >= 1 ;"), std::length_error);
}

TEST(pb_solver_check_verifies_product_definitions)
{
  const sat::pb_formula formula {sat::parse_opb("+1 x1 x2 >= 0 ;")};
  const sat::pb_solver  solver  {formula};
  EXPECT(solver.check(std::vector<bool> {true, true, true}));
  EXPECT(solver.check(std::vector<bool> {true, false, false}));
  EXPECT(!solver.check(std::vector<bool> {true, false, true}));
  EXPECT(!solver.check(std::vector<bool> {true, true, false}));
  EXPECT(solver.check(std::vector<bool> {false, true, false}));
  EXPECT(!solver.check(std::vector<bool> {false, true, true}));

  const sat::pb_solver relations {sat::parse_opb("+2 x1 +3 x2 <= 3 ;\n+1 x1 +1 ~x2 = 1 ;")};
  EXPECT(relations.check(std::vector<bool> {false, false}));         // 0 <= 3 and 0 + 1 = 1
  EXPECT(relations.check(std::vector<bool> {true, false}) == false); // 2 <= 3, but 1 + 1 != 1
  EXPECT(!relations.check(std::vector<bool> {true, true}));          // 5 > 3
}

TEST(pb_adder_skips_degree_bits_the_sum_cannot_have)
{
  // 4 x + 4 y >= 7 = 0b111: the sum never has bits 0 and 1, so the comparator drops bit 0's clause (bit 1 already
  // differs, and has its own) and still accepts only x = y = true.
  const sat::pb_normal normal  {.terms = {{4U, sat::literal::positive(0)}, {4U, sat::literal::positive(1)}}, .degree = 7U};
  sat::cnf             formula {2};
  EXPECT(sat::encode_pb(formula, normal, sat::pb_encoding_options {.bdd_node_limit = 0}).kind == sat::pb_encoding_kind::adder);
  for (std::uint32_t bits {0}; bits < 4U; ++bits) {
    sat::solver                       solver {formula};
    const std::array<sat::literal, 2> fixed  {
      (bits & 1U) != 0U ? sat::literal::positive(0) : sat::literal::negative(0),
      (bits & 2U) != 0U ? sat::literal::positive(1) : sat::literal::negative(1),
    };
    EXPECT((solver.solve(fixed) == sat::status::satisfiable) == (bits == 3U));
  }
}

TEST(pb_encode_pb_degenerate_normals)
{
  // Degree 0 is true: nothing is added.  A degree above the sum is false for the BDD and the adder alike.
  sat::cnf                      trivial {2};
  const sat::pb_encoding_result none    {sat::encode_pb(trivial, sat::pb_normal {.terms = {{2U, sat::literal::positive(0)}}, .degree = 0U})};
  EXPECT_EQ(none.clauses, 0U);
  EXPECT_EQ(trivial.num_clauses(), 0U);
  const sat::pb_normal too_high {.terms  = {{3U, sat::literal::positive(0)}, {2U, sat::literal::positive(1)}},
                                 .degree = 6U};
  for (const std::size_t limit : {std::size_t {1000}, std::size_t {0}}) {
    sat::cnf                      formula {2};
    const sat::pb_encoding_result result  {sat::encode_pb(formula, too_high, sat::pb_encoding_options {.bdd_node_limit = limit})};
    EXPECT(result.kind == (limit == 0 ? sat::pb_encoding_kind::adder : sat::pb_encoding_kind::bdd));
    sat::solver solver                    {formula};
    EXPECT(solver.solve() == sat::status::unsatisfiable);
  }
}

namespace {

  // min: 3 x1 + 2 x2 + 4 x3 subject to x1 + x2 + x3 >= 2: optimum 5 (x1, x2).
  constexpr std::string_view knapsack_opb {"min: +3 x1 +2 x2 +4 x3 ;\n+1 x1 +1 x2 +1 x3 >= 2 ;\n"};

  [[nodiscard]] constexpr bool constexpr_minimise()
  {
    sat::pb_solver solver {sat::parse_opb(knapsack_opb)};
    return solver.minimise() == sat::status::satisfiable && solver.optimal() && solver.best_cost() == 5;
  }
} // namespace

TEST(pb_minimise_finds_and_proves_the_optimum)
{
  static_assert(constexpr_minimise());
  const sat::pb_formula formula {sat::parse_opb(knapsack_opb)};
  for (const bool native : {true, false}) {
    for (const sat::pb_strategy strategy : {sat::pb_strategy::linear, sat::pb_strategy::core_guided, sat::pb_strategy::hybrid}) {
      for (const std::uint64_t budget : {std::uint64_t {1}, std::uint64_t {1000}}) {
        sat::pb_solver            solver {formula, sat::pb_encoding_options {.native = native}};
        std::vector<std::int64_t> costs;
        EXPECT(solver.minimise(nullptr, [&](std::int64_t cost) { costs.push_back(cost); },
                               sat::pb_minimise_options {.strategy = strategy, .budget = budget}) == sat::status::satisfiable);
        EXPECT(solver.optimal());
        EXPECT_EQ(solver.best_cost(), 5);
        EXPECT_EQ(solver.objective_value(solver.model()), 5);
        EXPECT(solver.check(solver.model()));
        EXPECT(!costs.empty());
        EXPECT_EQ(costs.back(), 5);
        for (std::size_t k {1}; k < costs.size(); ++k) {
          EXPECT(costs[k] < costs[k - 1]);
        }
        EXPECT_EQ(solver.stats().improvements, costs.size());
      }
    }
  }
  // A max: objective is stored negated: max x1 + x2 under x1 + x2 <= 1 has stored optimum -1.
  sat::pb_solver maximise {sat::parse_opb("max: +1 x1 +1 x2 ;\n+1 x1 +1 x2 <= 1 ;\n")};
  EXPECT(maximise.minimise() == sat::status::satisfiable);
  EXPECT(maximise.optimal());
  EXPECT_EQ(maximise.best_cost(), -1);
  // Negative coefficients: min -2 x1 + 1 ~x2 with x1 + x2 <= 1: x1 alone costs -2 + 1 = -1, the optimum.
  sat::pb_solver negative {sat::parse_opb("min: -2 x1 +1 ~x2 ;\n+1 x1 +1 x2 <= 1 ;\n")};
  EXPECT(negative.minimise() == sat::status::satisfiable);
  EXPECT_EQ(negative.best_cost(), -1);
  EXPECT(negative.optimal());
}

// A budget of conflicts bounds the whole minimisation, whatever the strategy: without an answer, with the best so far, proven once it
// suffices; the statistics count both searches'.
TEST(pb_minimise_within_a_conflict_budget)
{
  std::string opb {"min:"}; // a weighted vertex cover of a circulant graph
  for (int v {0}; v < 17; ++v) {
    opb += " +" + std::to_string(3 + ((v * 5) % 7)) + " x" + std::to_string(v + 1);
  }
  opb += " ;\n";
  for (int v {0}; v < 17; ++v) {
    for (const int step : {1, 2, 4, 8}) {
      opb += "+1 x" + std::to_string(v + 1) + " +1 x" + std::to_string(((v + step) % 17) + 1) + " >= 1 ;\n";
    }
  }
  const sat::pb_formula formula {sat::parse_opb(opb)};
  for (const sat::pb_strategy strategy : {sat::pb_strategy::linear, sat::pb_strategy::core_guided, sat::pb_strategy::hybrid}) {
    sat::pb_solver whole {formula};
    EXPECT(whole.minimise(nullptr, sat::pb_minimise_options {.strategy = strategy, .budget = 5}) == sat::status::satisfiable);
    EXPECT(whole.optimal());
    const std::uint64_t needed {whole.stats().sat_conflicts};
    EXPECT(needed > 5U);
    bool unproven              {false};
    for (std::uint64_t budget {0}; budget <= needed + 1; ++budget) {
      sat::pb_solver    solver {formula};
      const sat::status answer {solver.minimise(nullptr, sat::pb_minimise_options {.strategy = strategy, .budget = 5, .max_conflicts = budget})};
      EXPECT(solver.stats().sat_conflicts <= budget);
      EXPECT(answer == sat::status::satisfiable || (answer == sat::status::unknown && !solver.optimal()));
      if (answer == sat::status::satisfiable) {
        EXPECT(solver.check(solver.model()) && solver.best_cost() >= whole.best_cost());
        EXPECT(!solver.optimal() || solver.best_cost() == whole.best_cost());
        unproven = unproven || !solver.optimal();
      }
      if (budget == 0) {
        EXPECT(answer == sat::status::unknown);
      }
    }
    EXPECT(unproven);
    EXPECT(whole.solve(nullptr, logical::unlimited) == sat::status::satisfiable);
  }
}

TEST(pb_minimise_unsat_empty_objective_and_stop_paths)
{
  for (const sat::pb_strategy strategy : {sat::pb_strategy::linear, sat::pb_strategy::core_guided, sat::pb_strategy::hybrid}) {
    sat::pb_solver unsat {sat::parse_opb("min: +1 x1 ;\n+1 x1 >= 1 ;\n+1 ~x1 >= 1 ;\n")};
    EXPECT(unsat.minimise(nullptr, sat::pb_minimise_options {.strategy = strategy}) == sat::status::unsatisfiable);
    EXPECT(!unsat.optimal());
    EXPECT(unsat.model().empty());
    // A product and an always-false constraint reach the core-guided search as hard clauses.
    sat::pb_solver product {sat::parse_opb("min: +2 x1 x2 -1 x3 ;\n+1 x1 +1 x2 >= 2 ;\n")};
    EXPECT(product.minimise(nullptr, sat::pb_minimise_options {.strategy = strategy}) == sat::status::satisfiable);
    EXPECT(product.optimal());
    EXPECT_EQ(product.best_cost(), 1);
    sat::pb_solver never {sat::parse_opb("min: +1 x1 ;\n+1 x1 >= 2 ;\n")};
    EXPECT(never.minimise(nullptr, sat::pb_minimise_options {.strategy = strategy}) == sat::status::unsatisfiable);
  }
  // Without an objective the first model is optimal.
  sat::pb_solver plain {sat::parse_opb("+1 x1 +1 x2 >= 1 ;\n")};
  EXPECT(plain.minimise() == sat::status::satisfiable);
  EXPECT(plain.optimal());
  EXPECT_EQ(plain.best_cost(), 0);
  // Stopped before any model: unknown.
  const sat::pb_formula   formula {sat::parse_opb(knapsack_opb)};
  std::atomic<bool>       stop    {true};
  sat::pb_solver          early   {formula};
  EXPECT(early.minimise(&stop) == sat::status::unknown);
  EXPECT(!early.optimal());
  EXPECT(early.model().empty());
  // Stopped after the first model: that model, not proven optimal (linear search: the core-guided turn would prove
  // this small optimum at once).
  stop.store(false);
  sat::pb_solver          late    {formula};
  std::int64_t            first   {-1};
  EXPECT(late.minimise(&stop, [&](std::int64_t cost) {
                         first = cost;
                         stop.store(true);
                       }, sat::pb_minimise_options {.strategy = sat::pb_strategy::linear}) == sat::status::satisfiable);
  EXPECT(!late.optimal());
  EXPECT_EQ(late.best_cost(), first);
  EXPECT_EQ(late.objective_value(late.model()), first);
  // solve() after a stopped minimise() ignores the objective, whose bound is withdrawn.
  EXPECT(late.solve() == sat::status::satisfiable);
  EXPECT(!late.optimal());
  EXPECT(late.check(late.model()));
  EXPECT_THROWS((void)late.objective_value(std::vector<bool> {}), std::invalid_argument);
}

TEST(pb_minimise_strategies_agree_with_brute_force)
{
  // Small random formulas, every strategy with tiny hybrid budgets (so turns alternate and models cross over).
  std::uint64_t state {12345};
  const auto    draw  = [&](std::uint64_t bound) {
                          state = (state * 6364136223846793005ULL) + 1442695040888963407ULL;
                          return (state >> 33U) % bound;
                        };
  for (int round {0}; round < 120; ++round) {
    const auto  n    {static_cast<std::uint32_t>(3U + draw(6U))};
    std::string text {"min:"};
    for (std::uint32_t v {1}; v <= n; ++v) {
      text += " " + std::to_string(static_cast<std::int64_t>(draw(9U)) - 3) + (draw(2U) == 0U ? " ~x" : " x") + std::to_string(v);
    }
    text += " ;\n";
    for (std::uint64_t c {0}, m {1U + draw(4U)}; c < m; ++c) {
      for (std::uint64_t t {0}, k {2U + draw(n - 1U)}; t < k; ++t) {
        text += std::to_string(static_cast<std::int64_t>(draw(7U)) - 2) + (draw(2U) == 0U ? " ~x" : " x") + std::to_string(1U + draw(n)) + " ";
      }
      text += ">= " + std::to_string(draw(4U)) + " ;\n";
    }
    const sat::pb_formula formula   {sat::parse_opb(text)};
    const sat::pb_solver  reference {formula};
    bool                  any       {false};
    std::int64_t          best      {0};
    for (std::uint32_t bits {0}; bits < (1U << n); ++bits) {
      std::vector<bool> assignment(n);
      for (std::uint32_t v {0}; v < n; ++v) {
        assignment[v] = ((bits >> v) & 1U) != 0U;
      }
      if (reference.check(assignment)) {
        const std::int64_t cost {reference.objective_value(assignment)};
        best = any ? std::min(best, cost) : cost;
        any  = true;
      }
    }
    for (const sat::pb_strategy strategy : {sat::pb_strategy::linear, sat::pb_strategy::core_guided, sat::pb_strategy::hybrid}) {
      sat::pb_solver    solver {formula};
      const sat::status answer {solver.minimise(nullptr, sat::pb_minimise_options {.strategy = strategy, .budget = 1U + draw(3U)})};
      EXPECT_EQ(answer == sat::status::satisfiable, any);
      if (any) {
        EXPECT(solver.optimal());
        EXPECT_EQ(solver.best_cost(), best);
        EXPECT(solver.check(solver.model()));
      }
    }
  }
}

TEST(pb_minimise_hybrid_turns_without_models)
{
  // 7 pigeons in 6 holes: every turn of one conflict ends without a model until a search refutes the formula.
  std::string text {"min:"};
  for (int p {0}; p < 7; ++p) {
    for (int h {0}; h < 6; ++h) {
      text += " +1 x" + std::to_string((p * 6) + h + 1);
    }
  }
  text += " ;\n";
  for (int p {0}; p < 7; ++p) {
    for (int h {0}; h < 6; ++h) {
      text += "+1 x" + std::to_string((p * 6) + h + 1) + " ";
    }
    text += ">= 1 ;\n";
  }
  for (int h {0}; h < 6; ++h) {
    for (int p {0}; p < 7; ++p) {
      text += "-1 x" + std::to_string((p * 6) + h + 1) + " ";
    }
    text += ">= -1 ;\n";
  }
  // The hybrid's linear turns run alone until a model exists; core-guided turns alone end without one.
  for (const sat::pb_strategy strategy : {sat::pb_strategy::hybrid, sat::pb_strategy::core_guided}) {
    sat::pb_solver solver {sat::parse_opb(text)};
    EXPECT(solver.minimise(nullptr, sat::pb_minimise_options {.strategy = strategy, .budget = 1U}) == sat::status::unsatisfiable);
    EXPECT(!solver.optimal());
  }
}

TEST(pb_minimise_hybrid_core_turn_without_improvement)
{
  // Found by search: with one-conflict turns, a core-guided turn ends on a model no better than the linear search's.
  constexpr std::string_view text {
    "min: +13 x1 +8 x2 +17 x3 +19 x4 +6 x5 +20 x6 +19 x7 +2 x8 +9 x9 +6 x10 +3 x11 +7 x12 +20 x13 +20 x14 +19 x15 +1 x16 +17 x17 +11 x18 +5 x19 +15 x20 +9 x21 +10 x22 +4 x23 +9 x24 +6 x25 +1 x26 +7 x27 +8 x28 +17 x29 +4 x30 +5 x31 +14 x32 +4 x33 +8 x34 +20 x35 +2 x36 +18 x37 ;\n"
    "+1 ~x31 +1 x1 >= 1 ;\n"
    "+1 ~x33 +1 x6 +1 ~x23 +1 x25 +1 ~x35 >= 2 ;\n"
    "+1 ~x11 +1 ~x14 +1 x9 >= 2 ;\n"
    "+1 x28 +1 x28 +1 x2 +1 x1 +1 x23 >= 2 ;\n"
    "+1 ~x34 +1 x15 +1 x18 +1 x24 >= 2 ;\n"
    "+1 x14 +1 ~x37 +1 x20 >= 1 ;\n"
    "+1 x9 +1 x16 +1 x17 >= 2 ;\n"
    "+1 ~x9 +1 x20 >= 2 ;\n"
    "+1 x7 +1 x17 +1 x19 +1 x16 >= 1 ;\n"
    "+1 x26 +1 x14 +1 x36 >= 2 ;\n"
    "+1 x1 +1 ~x7 +1 ~x16 +1 x30 >= 2 ;\n"
    "+1 x21 +1 x16 +1 x36 +1 x20 >= 1 ;\n"
    "+1 x33 +1 x21 +1 x26 >= 2 ;\n"
    "+1 x9 +1 x23 +1 x1 +1 ~x7 >= 2 ;\n"
    "+1 x4 +1 x6 +1 x13 +1 x34 >= 1 ;\n"
    "+1 ~x26 +1 x1 >= 1 ;\n"
    "+1 ~x12 +1 x32 >= 2 ;\n"
    "+1 ~x11 +1 x30 +1 ~x19 +1 x23 >= 2 ;\n"};
  sat::pb_solver solver {sat::parse_opb(text)};
  EXPECT(solver.minimise(nullptr, sat::pb_minimise_options {.strategy = sat::pb_strategy::hybrid, .budget = 1U}) == sat::status::satisfiable);
  EXPECT(solver.optimal());
  sat::pb_solver linear {sat::parse_opb(text)};
  EXPECT(linear.minimise(nullptr, sat::pb_minimise_options {.strategy = sat::pb_strategy::linear}) == sat::status::satisfiable);
  EXPECT_EQ(solver.best_cost(), linear.best_cost());
}

TEST(pb_int128_arithmetic_and_decimal_form)
{
  using sat::pb_int128;
  constexpr pb_int128 one       {pb_int128::from(1)};
  constexpr pb_int128 minus_one {pb_int128::from(-1)};
  static_assert(minus_one.negative() && !one.negative() && one + minus_one == pb_int128 {});
  static_assert(-one == minus_one && minus_one < one && one > pb_int128 {} && pb_int128 {.high = 1U, .low = 0U} > one);
  static_assert(one.fits_i64() && minus_one.fits_i64() && !pb_int128 {.high                    = 0U, .low = 1ULL << 63U}.fits_i64());
  static_assert(!pb_int128 {.high                                                              = 1U, .low = 0U}.fits_i64());
  // Run-time comparisons, the high words different (signed) or equal (low words unsigned).
  const std::vector<pb_int128> ordered {pb_int128::from(-2), pb_int128::from(-1), pb_int128::from(1), pb_int128::from(2), pb_int128 {.high = 1U, .low = 0U}};
  for (std::size_t i {0}; i < ordered.size(); ++i) {
    for (std::size_t j {0}; j < ordered.size(); ++j) {
      EXPECT((ordered[i] < ordered[j]) == (i < j));
    }
  }
  EXPECT(pb_int128 {}.to_string() == "0");
  EXPECT(pb_int128::from(-1234567).to_string() == "-1234567");
  // 2^64 carries out of the low word; 2^127 is the most negative value.
  EXPECT((pb_int128::from(-1) + pb_int128 {.high = 0U, .low = 1U} + pb_int128 {.high = 0U, .low = ~0ULL} + one).to_string() == "18446744073709551616");
  EXPECT((pb_int128 {.high = 1ULL << 63U, .low = 0U}).to_string() == "-170141183460469231731687303715884105728");
  EXPECT((pb_int128 {.high = ~0ULL >> 1U, .low = ~0ULL}).to_string() == "170141183460469231731687303715884105727");
}

TEST(pb_objective_coefficients_beyond_64_bits)
{
  // 2^70 x1 + 1.5 * 2^70 x2 - 3 x3 + x4, at least one of x1 and x2: the exact optimum takes x1 and x3.
  constexpr std::string_view text    {"min: +1180591620717411303424 x1 +1770887431076116955136 x2 -3 x3 +1 x4 ;\n+1 x1 +1 x2 >= 1 ;\n"};
  const sat::pb_formula      formula {sat::parse_opb(text)};
  EXPECT(formula.objective_exact.size() == 4U);
  EXPECT(formula.objective_shift == 12U); // 71-bit coefficients, 4 terms (3 bits): 71 + 3 - 62
  EXPECT(formula.objective[0].coefficient == (1LL << 58) && formula.objective[1].coefficient == (3LL << 57));
  EXPECT(formula.objective[2].coefficient == 0 && formula.objective[3].coefficient == 0);
  EXPECT(formula.objective_exact[2] == sat::pb_int128::from(-3) && formula.objective_exact[3] == sat::pb_int128::from(1));
  // Written exactly, and read back alike.
  const std::string written {sat::to_opb(formula)};
  EXPECT(written.find("+1180591620717411303424 x1 +1770887431076116955136 x2 -3 x3 +1 x4") != std::string::npos);
  EXPECT(sat::parse_opb(written).objective_exact == formula.objective_exact);
  for (const sat::pb_strategy strategy : {sat::pb_strategy::linear, sat::pb_strategy::core_guided, sat::pb_strategy::hybrid}) {
    sat::pb_solver solver {formula};
    EXPECT(solver.minimise(nullptr, sat::pb_minimise_options {.strategy = strategy}) == sat::status::satisfiable);
    EXPECT(!solver.optimal()); // the scaled optimum is not proven exact
    EXPECT(solver.model()[0] && !solver.model()[1]);
    EXPECT(solver.exact_objective_value(solver.model()).to_string() == "1180591620717411303424"
           || solver.exact_objective_value(solver.model()).to_string() == "1180591620717411303421"
           || solver.exact_objective_value(solver.model()).to_string() == "1180591620717411303425"
           || solver.exact_objective_value(solver.model()).to_string() == "1180591620717411303422");
  }
  // A max: objective is stored negated, exactly too; INT64_MIN is not a 64-bit coefficient.
  const sat::pb_formula maximised {sat::parse_opb("max: -9223372036854775808 x1 +5 x2 ;\n")};
  EXPECT(!maximised.minimise && maximised.objective_shift > 0U);
  EXPECT(maximised.objective_exact[0].to_string() == "9223372036854775808" && maximised.objective_exact[1] == sat::pb_int128::from(-5));
  EXPECT(sat::to_opb(maximised).find("max: -9223372036854775808 x1 +5 x2") != std::string::npos);
  // Narrow objectives keep no exact copy; exact values then come from the coefficients.
  const sat::pb_formula narrow {sat::parse_opb("min: x1 +2 x2 ;\n")};
  EXPECT(narrow.objective_exact.empty() && narrow.objective_shift == 0U);
  sat::pb_solver narrow_solver {narrow};
  EXPECT(narrow_solver.minimise() == sat::status::satisfiable && narrow_solver.optimal());
  EXPECT(narrow_solver.exact_objective_value({true, true}) == sat::pb_int128::from(3));
  EXPECT_THROWS((void)narrow_solver.exact_objective_value({true}), std::invalid_argument);
  // 2^100 and malformed numbers are rejected; an exact objective must match the objective.
  EXPECT_THROWS((void)sat::parse_opb("min: +1267650600228229401496703205376 x1 ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("min: +12a x1 ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("min: +1-2 x1 ;\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_opb("min: + x1 ;\n"), std::invalid_argument);
  sat::pb_formula mismatched {formula};
  mismatched.objective_exact.pop_back();
  EXPECT_THROWS((void)sat::pb_solver {mismatched}, std::invalid_argument);
}

// Coefficients of 64 bits whose sum, or a bound on it, is not: the objective is scaled, as past 64 bits.
TEST(pb_objective_whose_sum_passes_64_bits)
{
  const sat::pb_formula formula {sat::parse_opb("min: 5000000000000000000 x1 5000000000000000000 x2 -1 x3 ;\n1 x1 1 x2 >= 2 ;\n")};
  EXPECT(formula.objective_shift > 0U);
  EXPECT_EQ(formula.objective_exact.size(), 3U);
  for (const sat::pb_strategy strategy : {sat::pb_strategy::linear, sat::pb_strategy::core_guided, sat::pb_strategy::hybrid}) {
    sat::pb_solver solver {formula};
    EXPECT(solver.minimise(nullptr, {.strategy = strategy, .maxsat = {}}) == sat::status::satisfiable);
    EXPECT(!solver.optimal());
    EXPECT(solver.exact_objective_value({true, true, false}).to_string() == "10000000000000000000");
  }
  // The largest magnitudes' sum kept as it is, INT64_MAX - 1, and one more.
  const sat::pb_formula most {sat::parse_opb("min: 9223372036854775805 x1 -1 x2 ;\n1 x1 >= 1 ;\n")};
  EXPECT(most.objective_shift == 0U && most.objective_exact.empty());
  for (const bool native : {true, false}) {
    sat::pb_encoding_options options {};
    options.native = native;
    sat::pb_solver solver            {most, options};
    EXPECT(solver.minimise() == sat::status::satisfiable);
    EXPECT(solver.optimal() && solver.best_cost() == std::numeric_limits<std::int64_t>::max() - 3);
  }
  EXPECT(sat::parse_opb("min: 9223372036854775805 x1 -2 x2 ;\n1 x1 >= 1 ;\n").objective_shift > 0U);
}

// A minimisation's bounds do not outlive it: solving and minimising again, in any order and by any strategy, answer as
// a new solver does.
TEST(pb_solver_answers_again_after_a_minimisation)
{
  constexpr std::array<sat::pb_strategy, 3> strategies {sat::pb_strategy::linear, sat::pb_strategy::core_guided, sat::pb_strategy::hybrid};
  logical::splitmix64                       random     {20261222};
  std::size_t                               optima     {0};
  for (int round {0}; round < 40; ++round) {
    sat::pb_formula formula;
    formula.num_vars = 4;
    for (std::uint32_t v {0}; v < 4; ++v) {
      formula.objective.push_back({.coefficient = static_cast<std::int64_t>(random.below(9)) - 4, .lit = sat::literal::positive(v)});
    }
    formula.add(random_constraint(random, 4));
    for (const bool native : {true, false}) {
      sat::pb_encoding_options options {};
      options.native = native;
      sat::pb_solver           solver  {formula, options};
      for (const sat::pb_strategy first : strategies) {
        for (const sat::pb_strategy second : strategies) {
          sat::pb_solver    fresh    {formula, options};
          const sat::status expected {fresh.minimise(nullptr, {.strategy = second, .maxsat = {}})};
          EXPECT(solver.minimise(nullptr, {.strategy = first, .maxsat = {}}) == expected);
          EXPECT(solver.minimise(nullptr, {.strategy = second, .maxsat = {}}) == expected);
          EXPECT_EQ(solver.optimal(), fresh.optimal());
          if (expected == sat::status::satisfiable) {
            EXPECT_EQ(solver.best_cost(), fresh.best_cost());
            EXPECT(solver.check(solver.model()));
            ++optima;
          }
          EXPECT(solver.solve() == expected);
          EXPECT_EQ(solver.stats().native_constraints, sat::pb_solver(formula, options).stats().native_constraints);
        }
      }
    }
  }
  EXPECT(optima > 100U);
}
