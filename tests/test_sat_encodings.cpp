// logical::sat's cardinality encodings, checked exhaustively: for every assignment of the constrained literals (passed
// as assumptions), the encoding is satisfiable exactly when the count meets the bound. And the formula generators.
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/sat/sat.hpp>

namespace {

  namespace sat = logical::sat;

  using sat::literal;

  enum class constraint : std::uint8_t { at_most_one, exactly_one, at_most_k, at_least_k, exactly_k };

  //! \brief Writes the constraint into `sink`.
  template <typename Sink>
  void encode(Sink&                    sink,
              constraint               which,
              std::span<const literal> lits,
              std::size_t              k,
              sat::amo_encoding        encoding)
  {
    switch (which) {
      case constraint::at_most_one: sat::at_most_one(sink, lits, encoding); break;
      case constraint::exactly_one: sat::exactly_one(sink, lits, encoding); break;
      case constraint::at_most_k: sat::at_most_k(sink, lits, k); break;
      case constraint::at_least_k: sat::at_least_k(sink, lits, k); break;
      case constraint::exactly_k: sat::exactly_k(sink, lits, k); break;
    }
  }

  bool holds(constraint  which,
             std::size_t count,
             std::size_t k)
  {
    switch (which) {
      case constraint::at_most_one: return count <= 1;
      case constraint::exactly_one: return count == 1;
      case constraint::at_most_k: return count <= k;
      case constraint::at_least_k: return count >= k;
      case constraint::exactly_k: return count == k;
    }
    return false;
  }

  //! \brief Checks the encoding of `which` over `n` literals (alternately negated) against every assignment.
  bool exhaustive(constraint        which,
                  std::size_t       n,
                  std::size_t       k,
                  sat::amo_encoding encoding)
  {
    std::vector<literal> lits;
    for (std::size_t i {0}; i < n; ++i) {
      lits.push_back(literal::make(static_cast<std::uint32_t>(i), i % 2 == 1));
    }
    sat::solver solver;
    for (std::size_t i {0}; i < n; ++i) {
      (void)solver.new_var();
    }
    encode(solver, which, lits, k, encoding);
    for (std::uint32_t bits {0}; bits < (1U << n); ++bits) {
      std::vector<literal> assumptions;
      std::size_t          count {0};
      for (std::size_t i {0}; i < n; ++i) {
        const bool truth {((bits >> i) & 1U) != 0};
        count += truth ? std::size_t {1} : std::size_t {0};
        assumptions.push_back(truth ? lits[i] : ~lits[i]);
      }
      const bool satisfiable {solver.solve(assumptions) == sat::status::satisfiable};
      if (satisfiable != holds(which, count, k)) {
        return false;
      }
    }
    return true;
  }
} // namespace

TEST(at_most_one_and_exactly_one_are_exact_under_every_encoding)
{
  for (const sat::amo_encoding encoding : {sat::amo_encoding::automatic, sat::amo_encoding::pairwise, sat::amo_encoding::sequential}) {
    for (std::size_t n {0}; n <= 9; ++n) {
      EXPECT(exhaustive(constraint::at_most_one, n, 1, encoding));
      EXPECT(exhaustive(constraint::exactly_one, n, 1, encoding));
    }
  }
}

TEST(cardinality_encodings_are_exact)
{
  for (std::size_t n {0}; n <= 7; ++n) {
    for (std::size_t k {0}; k <= n + 1; ++k) {
      EXPECT(exhaustive(constraint::at_most_k, n, k, sat::amo_encoding::automatic));
      EXPECT(exhaustive(constraint::at_least_k, n, k, sat::amo_encoding::automatic));
      EXPECT(exhaustive(constraint::exactly_k, n, k, sat::amo_encoding::automatic));
    }
  }
}

TEST(encodings_into_an_empty_sink_keep_their_auxiliaries_off_the_given_literals)
{
  // A sink that does not yet know the constrained variables: the auxiliaries must come after them, in a solver as in
  // a formula, for every encoding that creates some.
  const std::vector<literal> lits     {literal::positive(0), literal::positive(1), literal::positive(2)};
  const std::vector<literal> one_true {literal::positive(0), literal::negative(1), literal::negative(2)};
  const std::vector<literal> two_true {literal::positive(0), literal::positive(1), literal::negative(2)};
  for (int which {0}; which < 5; ++which) {
    sat::solver direct;
    sat::cnf    formula;
    const auto  add {[which, &lits](auto& sink) {
                       switch (which) {
                         case 0: sat::at_most_one(sink, lits, sat::amo_encoding::sequential); break;
                         case 1: sat::exactly_one(sink, lits, sat::amo_encoding::sequential); break;
                         case 2: sat::at_most_k(sink, lits, 1); break;
                         case 3: sat::exactly_k(sink, lits, 1); break;
                         default: sat::at_least_k(sink, std::vector<literal> {~lits[0], ~lits[1], ~lits[2]}, 2); break;
                       }
                     }};
    add(direct);
    add(formula);
    sat::solver from_formula {formula};
    EXPECT(direct.solve(one_true) == sat::status::satisfiable);
    EXPECT(direct.solve(two_true) == sat::status::unsatisfiable);
    EXPECT(from_formula.solve(one_true) == sat::status::satisfiable);
    EXPECT(from_formula.solve(two_true) == sat::status::unsatisfiable);
  }
}

TEST(every_encoding_creates_the_variables_of_its_literals)
{
  // Even one adding no clause (a single literal, a bound already met) or only the empty clause: an auxiliary created
  // afterwards must not land on those variables.
  sat::cnf formula;
  sat::at_most_one(formula, std::vector<literal> {literal::negative(7)}, sat::amo_encoding::pairwise);
  EXPECT_EQ(formula.num_vars(), 8U);
  sat::at_most_k(formula, std::vector<literal> {literal::positive(9)}, 3);
  EXPECT_EQ(formula.num_vars(), 10U);
  sat::at_least_k(formula, std::vector<literal> {literal::positive(11)}, 2);
  EXPECT_EQ(formula.num_vars(), 12U);
  EXPECT_EQ(formula.num_clauses(), 1U); // the empty clause
  sat::solver solver;
  sat::exactly_one(solver, std::vector<literal> {literal::negative(4)});
  EXPECT_EQ(solver.num_vars(), 5U);
  // The shrunk fuzz case: a pairwise encoding over x8 alone, then a sequential one whose auxiliary would be x8.
  sat::solver mixed;
  sat::at_most_one(mixed, std::vector<literal> {literal::negative(7)}, sat::amo_encoding::pairwise);
  sat::at_most_one(mixed, std::vector<literal> {literal::positive(0), literal::negative(6), literal::positive(3), literal::positive(0)},
                   sat::amo_encoding::sequential);
  EXPECT(mixed.solve({literal::negative(1), literal::positive(3), literal::positive(6), literal::positive(7)})
         == sat::status::satisfiable);
}

TEST(encodings_write_into_a_cnf_with_the_documented_sizes)
{
  std::vector<literal> lits;
  for (std::uint32_t v {0}; v < 10; ++v) {
    lits.push_back(literal::positive(v));
  }
  sat::cnf pairwise {10};
  sat::at_most_one(pairwise, lits, sat::amo_encoding::pairwise);
  EXPECT_EQ(pairwise.num_vars(), 10U);
  EXPECT_EQ(pairwise.num_clauses(), 45U);
  sat::cnf sequential {10};
  sat::at_most_one(sequential, lits);  // automatic: sequential above 6 literals
  EXPECT_EQ(sequential.num_vars(), 19U);
  EXPECT_EQ(sequential.num_clauses(), 26U);
  sat::cnf counter {10};
  sat::at_most_k(counter, lits, 3);
  EXPECT_EQ(counter.num_vars(), 10U + (9U * 3U));
  sat::cnf at_least {10};
  sat::at_least_one(at_least, lits);
  EXPECT_EQ(at_least.num_clauses(), 1U);
  // More than the literals: the empty clause.
  sat::cnf impossible {10};
  sat::at_least_k(impossible, lits, 11);
  EXPECT_EQ(impossible.num_clauses(), 1U);
  EXPECT(impossible.clauses()[0].empty());
  // A literal given twice counts twice.
  sat::solver                twice;
  const std::vector<literal> doubled {literal::positive(0), literal::positive(0)};
  sat::at_most_one(twice, doubled, sat::amo_encoding::sequential);
  EXPECT(twice.solve({literal::positive(0)}) == sat::status::unsatisfiable);
  EXPECT(twice.solve({literal::negative(0)}) == sat::status::satisfiable);
}

TEST(pigeonhole_has_the_expected_shape_and_answer)
{
  const sat::cnf php {sat::pigeonhole(4, 3)};
  EXPECT_EQ(php.num_vars(), 12U);
  EXPECT_EQ(php.num_clauses(), 4U + (3U * 6U));
  EXPECT_EQ(php.clauses()[0].size(), 3U);
  EXPECT_EQ(sat::pigeonhole(0, 0).num_clauses(), 0U);
  EXPECT_EQ(sat::pigeonhole(3, 0).num_clauses(), 3U); // three pigeons, no hole: three empty clauses
  EXPECT(sat::pigeonhole(3, 0).clauses()[0].empty());
  EXPECT_THROWS((void)sat::pigeonhole(0x10000U, 0x10000U), std::length_error);
}

TEST(random_k_cnf_is_deterministic_and_well_formed)
{
  const sat::cnf a {sat::random_k_cnf(20, 50, 4, 99)};
  EXPECT(a == sat::random_k_cnf(20, 50, 4, 99));
  EXPECT(!(a == sat::random_k_cnf(20, 50, 4, 100)));
  EXPECT_EQ(a.num_clauses(), 50U);
  for (const sat::clause& c : a.clauses()) {
    EXPECT_EQ(c.size(), 4U);
    for (std::size_t i {0}; i < c.size(); ++i) {
      for (std::size_t j {i + 1}; j < c.size(); ++j) {
        EXPECT(c[i].var() != c[j].var());
      }
    }
  }
  EXPECT_EQ(sat::random_k_cnf(3, 5, 3, 1).num_vars(), 3U);
  EXPECT_THROWS((void)sat::random_k_cnf(3, 5, 4, 1), std::invalid_argument);
  EXPECT_THROWS((void)sat::random_k_cnf(3, 5, 0, 1), std::invalid_argument);
  EXPECT_THROWS((void)sat::random_k_cnf(sat::max_variables + 1, 0, 3, 1), std::length_error);
}
