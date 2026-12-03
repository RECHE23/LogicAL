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
  void encode(Sink& sink, constraint which, std::span<const literal> lits, std::size_t k, sat::amo_encoding encoding)
  {
    switch (which) {
      case constraint::at_most_one: sat::at_most_one(sink, lits, encoding); break;
      case constraint::exactly_one: sat::exactly_one(sink, lits, encoding); break;
      case constraint::at_most_k: sat::at_most_k(sink, lits, k); break;
      case constraint::at_least_k: sat::at_least_k(sink, lits, k); break;
      case constraint::exactly_k: sat::exactly_k(sink, lits, k); break;
    }
  }

  bool holds(constraint which, std::size_t count, std::size_t k)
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
  bool exhaustive(constraint which, std::size_t n, std::size_t k, sat::amo_encoding encoding)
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
  sat::solver twice;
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
