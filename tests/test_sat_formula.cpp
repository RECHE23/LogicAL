// logical::sat's formula layer: literals and their DIMACS numbering, CNF formulas, the DIMACS reader and writer, and
// the DRAT text and RUP checker of proofs.
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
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

  constexpr literal neg(std::uint32_t v)
  {
    return literal::negative(v);
  }

  // Literals encode 2v + sign; negation flips the low bit; DIMACS numbers from 1.
  static_assert(pos(3).code == 6 && neg(3).code == 7);
  static_assert(~pos(3) == neg(3) && ~~pos(3) == pos(3));
  static_assert(neg(3).var() == 3 && neg(3).sign() && !pos(3).sign());
  static_assert(literal::from_dimacs(-4) == neg(3) && literal::from_dimacs(1) == pos(0));
  static_assert(neg(3).to_dimacs() == -4 && pos(0).to_dimacs() == 1);
  static_assert(literal::make(5, true) == neg(5) && literal::make(5, false) == pos(5));
  static_assert(pos(1) < neg(1) && neg(1) < pos(2));

  // A formula read at compile time, and written back to the same text.
  constexpr std::string_view small_dimacs {"c a comment\np cnf 3 2\n1 -2 0\n2 3\n-1 0\n"};
  static_assert(sat::parse_dimacs(small_dimacs).num_vars() == 3);
  static_assert(sat::parse_dimacs(small_dimacs).num_clauses() == 2);
  static_assert(sat::parse_dimacs(small_dimacs).clauses()[1].size() == 3);
  static_assert(sat::to_dimacs(sat::parse_dimacs(small_dimacs)) == "p cnf 3 2\n1 -2 0\n2 3 -1 0\n");
} // namespace

TEST(literal_constructors_reject_variables_out_of_range)
{
  EXPECT_EQ(literal::positive(sat::max_variables - 1).var(), sat::max_variables - 1);
  EXPECT_THROWS(literal::positive(sat::max_variables), std::length_error);
  EXPECT_THROWS(literal::negative(sat::max_variables), std::length_error);
  EXPECT_THROWS(literal::from_dimacs(0), std::invalid_argument);
  EXPECT_THROWS(literal::from_dimacs(static_cast<std::int64_t>(sat::max_variables) + 1), std::length_error);
  EXPECT_THROWS(literal::from_dimacs(-static_cast<std::int64_t>(sat::max_variables) - 1), std::length_error);
  EXPECT_EQ(literal::from_dimacs(static_cast<std::int64_t>(sat::max_variables)).var(), sat::max_variables - 1);
  EXPECT(literal {} == pos(0));
  // Ordering at run time: by code.
  const std::vector<literal> run_time {literal::from_dimacs(2), literal::from_dimacs(-2)};
  const literal              a        {run_time[0]};
  const literal              b        {run_time[1]};
  EXPECT((a <=> b) < 0);
  EXPECT((b <=> a) > 0);
  EXPECT((a <=> a) == 0);
  EXPECT(a != b);
}

TEST(cnf_grows_its_variables_with_its_clauses)
{
  sat::cnf formula;
  EXPECT_EQ(formula.num_vars(), 0U);
  formula.add_clause({pos(4), neg(1)});
  EXPECT_EQ(formula.num_vars(), 5U);
  EXPECT_EQ(formula.new_var(), 5U);
  EXPECT_EQ(formula.num_vars(), 6U);
  formula.add_clause({});
  EXPECT_EQ(formula.num_clauses(), 2U);
  EXPECT(formula.clauses()[1].empty());
  EXPECT_THROWS(formula.add_clause({literal {0xFFFFFFFFU}}), std::length_error);
  EXPECT_EQ(formula.num_clauses(), 2U);
  EXPECT_THROWS(sat::cnf {sat::max_variables + 1}, std::length_error);
  sat::cnf full {sat::max_variables};
  EXPECT_THROWS(full.new_var(), std::length_error);
  EXPECT(sat::cnf {2} == sat::cnf {2});
  EXPECT(!(sat::cnf {2} == sat::cnf {3}));
}

TEST(satisfies_checks_every_clause)
{
  sat::cnf formula {3};
  formula.add_clause({pos(0), neg(1)});
  formula.add_clause({pos(2)});
  EXPECT(sat::satisfies(formula, {true, true, true}));
  EXPECT(sat::satisfies(formula, {false, false, true}));
  EXPECT(!sat::satisfies(formula, {false, true, true}));
  EXPECT(!sat::satisfies(formula, {true, true, false}));
  EXPECT_THROWS((void)sat::satisfies(formula, {true, true}), std::invalid_argument);
  formula.add_clause({});
  EXPECT(!sat::satisfies(formula, {true, true, true}));
}

TEST(parse_dimacs_accepts_the_format_as_found_in_practice)
{
  // Clauses spanning and sharing lines, comments between them, blank lines, a '+' sign, tabs and CRLF endings, and
  // SATLIB's trailing '%' line.
  const sat::cnf formula {sat::parse_dimacs("c header\r\n\np cnf 4 3\r\n1\t-2 0 +3\nc inside\n -4\v0\f\n\n0\n%\n0\n")};
  EXPECT_EQ(formula.num_vars(), 4U);
  EXPECT_EQ(formula.num_clauses(), 3U);
  EXPECT(formula.clauses()[0] == (sat::clause {pos(0), neg(1)}));
  EXPECT(formula.clauses()[1] == (sat::clause {pos(2), neg(3)}));
  EXPECT(formula.clauses()[2].empty());
  // A header with no clause, and the last line without a newline.
  EXPECT_EQ(sat::parse_dimacs("p cnf 7 0").num_vars(), 7U);
  EXPECT_EQ(sat::parse_dimacs("p cnf 2 1\n-1 2 0").num_clauses(), 1U);
}

TEST(parse_dimacs_rejects_malformed_input_naming_the_line)
{
  const auto message {[](std::string_view text) {
                        try {
                          (void)sat::parse_dimacs(text);
                        } catch (const std::invalid_argument& error) {
                          return std::string {error.what()};
                        }
                        return std::string {"no error"};
                      }};
  EXPECT_EQ(message(""), "logical::sat::parse_dimacs: no 'p cnf' header (line 0)");
  EXPECT_EQ(message("c only\n"), "logical::sat::parse_dimacs: no 'p cnf' header (line 1)");
  EXPECT_EQ(message("1 2 0\n"), "logical::sat::parse_dimacs: clause before the 'p cnf' header (line 1)");
  EXPECT_EQ(message("p cnf 2 0\np cnf 2 0\n"), "logical::sat::parse_dimacs: second header (line 2)");
  EXPECT_EQ(message("p cnf 2\n"),
            "logical::sat::parse_dimacs: malformed header, expected 'p cnf <variables> <clauses>' (line 1)");
  EXPECT_EQ(message("p dnf 2 1\n"),
            "logical::sat::parse_dimacs: malformed header, expected 'p cnf <variables> <clauses>' (line 1)");
  EXPECT_EQ(message("p cnf -2 0\n"), "logical::sat::parse_dimacs: negative count in header (line 1)");
  EXPECT_EQ(message("p cnf 2 -1\n"), "logical::sat::parse_dimacs: negative count in header (line 1)");
  EXPECT_EQ(message("p cnf x 0\n"), "logical::sat::parse_dimacs: expected an integer (line 1)");
  EXPECT_EQ(message("p cnf 2 1\n1 - 0\n"), "logical::sat::parse_dimacs: expected an integer (line 2)");
  EXPECT_EQ(message("p cnf 2 1\n1 2a 0\n"), "logical::sat::parse_dimacs: expected an integer (line 2)");
  EXPECT_EQ(message("p cnf 2 1\n1-2 0\n"), "logical::sat::parse_dimacs: expected an integer (line 2)");
  EXPECT_EQ(message("p cnf 99999999999 0\n"), "logical::sat::parse_dimacs: integer out of range (line 1)");
  EXPECT_EQ(message("p cnf 2 1\n1 3 0\n"),
            "logical::sat::parse_dimacs: literal names a variable above the header's count (line 2)");
  EXPECT_EQ(message("p cnf 2 1\n1 -3 0\n"),
            "logical::sat::parse_dimacs: literal names a variable above the header's count (line 2)");
  EXPECT_EQ(message("p cnf 2 1\n1 2\n"), "logical::sat::parse_dimacs: last clause not terminated by 0 (line 2)");
  EXPECT_EQ(message("p cnf 2 2\n1 2 0\n"), "logical::sat::parse_dimacs: clause count differs from the header's (line 2)");
  EXPECT_EQ(message("p cnf 2 0\n1 2 0\n"), "logical::sat::parse_dimacs: clause count differs from the header's (line 2)");
}

TEST(to_dimacs_round_trips_through_parse_dimacs)
{
  const sat::cnf formula {sat::random_k_cnf(40, 170, 3, 9)};
  EXPECT(sat::parse_dimacs(sat::to_dimacs(formula)) == formula);
  sat::cnf odd           {3};
  odd.add_clause({});
  odd.add_clause({neg(2), neg(2)});
  EXPECT_EQ(sat::to_dimacs(odd), std::string {"p cnf 3 2\n0\n-3 -3 0\n"});
  EXPECT(sat::parse_dimacs(sat::to_dimacs(odd)) == odd);
}

TEST(to_drat_writes_additions_and_deletions)
{
  const std::vector<sat::proof_step> steps {{false, {pos(0), neg(1)}}, {true, {pos(2)}}, {false, {}}};
  EXPECT_EQ(sat::to_drat(steps), std::string {"1 -2 0\nd 3 0\n0\n"});
  EXPECT(sat::to_drat({}).empty());
}

TEST(check_rup_proof_accepts_valid_refutations_and_rejects_the_rest)
{
  // (a ∨ b)(a ∨ ¬b)(¬a ∨ b)(¬a ∨ ¬b): learning a, then the empty clause.
  sat::cnf formula {2};
  formula.add_clause({pos(0), pos(1)});
  formula.add_clause({pos(0), neg(1)});
  formula.add_clause({neg(0), pos(1)});
  formula.add_clause({neg(0), neg(1)});
  const std::vector<sat::proof_step> good {{false, {pos(0)}}, {true, {pos(0), neg(1)}}, {false, {}}, {false, {neg(0)}}};
  EXPECT(sat::check_rup_proof(formula, good));
  // The empty clause directly is not RUP (propagation from nothing reaches no conflict).
  EXPECT(!sat::check_rup_proof(formula, std::vector<sat::proof_step> {{false, {}}}));
  // A RUP lemma over a fresh variable, after which the empty clause is still not RUP.
  EXPECT(!sat::check_rup_proof(formula, std::vector<sat::proof_step> {{false, {pos(0), pos(5)}}, {false, {}}}));
  // Deleting a clause the formula does not hold.
  EXPECT(!sat::check_rup_proof(formula, std::vector<sat::proof_step> {{true, {pos(1)}}}));
  // No empty clause at the end.
  EXPECT(!sat::check_rup_proof(formula, std::vector<sat::proof_step> {{false, {pos(0)}}}));
  // A tautology is accepted as a lemma; duplicate literals are merged.
  EXPECT(sat::check_rup_proof(formula, std::vector<sat::proof_step> {{false, {pos(1), neg(1)}}, {false, {pos(0), pos(0)}}, {false, {}}}));
  // A lemma that is not RUP fails the proof.
  sat::cnf satisfiable {2};
  satisfiable.add_clause({pos(0), pos(1)});
  EXPECT(!sat::check_rup_proof(satisfiable, std::vector<sat::proof_step> {{false, {pos(0)}}, {false, {}}}));
  // A formula already holding the empty clause, and a deletion that leaves a lemma underived.
  sat::cnf empty_clause {1};
  empty_clause.add_clause({});
  EXPECT(sat::check_rup_proof(empty_clause, std::vector<sat::proof_step> {{false, {}}}));
  EXPECT(!sat::check_rup_proof(formula, std::vector<sat::proof_step> {{true, {pos(0), neg(1)}}, {false, {pos(0)}}, {false, {}}}));
}
