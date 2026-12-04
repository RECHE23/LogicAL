// Propositional formulas in logical::logic: the reader and printer, evaluation, truth tables, model counts,
// equivalence, negation normal form, simplification, CNF by distribution and Tseitin's encoding, checked against
// truth tables, and a Tseitin CNF decided by the compiler.
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <logical/core/freeze.hpp>
#include <logical/core/random.hpp>
#include <logical/logic/logic.hpp>
#include <sciforge/test/framework.hpp>

using logical::logic::cnf;
using logical::logic::formula;
using logical::logic::parse_error;
using logical::logic::prop_op;

namespace {
  // The pigeonhole principle for 3 pigeons and 2 holes, written as a formula: unsatisfiable.
  constexpr std::string_view pigeons {"(p11 | p12) & (p21 | p22) & (p31 | p32)"
                                      " & !(p11 & p21) & !(p11 & p31) & !(p21 & p31)"
                                      " & !(p12 & p22) & !(p12 & p32) & !(p22 & p32)"};

  // The pigeons decided by their truth table, and a chain of implications refuted through its Tseitin CNF.
  static_assert(!formula::parse(pigeons).satisfiable());
  constexpr bool tseitin_refutes_chain()
  {
    const cnf c {formula::parse("(a -> b) & (b -> c) & a & !c").tseitin()};
    return !c.satisfiable() && c.variable_count > 3;
  }

  static_assert(tseitin_refutes_chain());

  constexpr bool tseitin_counts_models()
  {
    const formula f {formula::parse("(a -> b) <-> (c ^ !a)")};
    return f.tseitin().model_count() == f.model_count() && f.to_cnf().model_count() == f.model_count();
  }

  static_assert(tseitin_counts_models());

  // The models of a majority function over three variables, frozen as assignment indices.
  constexpr auto majority_models {logical::freeze <[] {
                                    const auto                 table {formula::parse("a & b | a & c | b & c").truth_table()};
                                    std::vector<std::uint32_t> out;
                                    for (std::size_t k {table.find_first()}; k != logical::dynamic_bitset::npos; k = table.find_next(k)) {
                                      out.push_back(static_cast<std::uint32_t>(k));
                                    }
                                    return out;
                                  } > ()};
  static_assert(majority_models.size() == 4 && majority_models[0] == 3 && majority_models[3] == 7);

  // A random formula over `n` variables with about `size` connectives, every kind of node represented.
  formula random_formula(logical::splitmix64& rng,
                         std::size_t          n,
                         std::size_t          size)
  {
    if (size == 0 || rng.below(8) == 0) {
      const std::uint64_t pick {rng.below(n + 2)};
      if (pick >= n) {
        return formula::constant(pick == n);
      }
      return formula::variable("v" + std::to_string(pick));
    }
    const std::size_t left {static_cast<std::size_t>(rng.below(size))};
    const formula     a    {random_formula(rng, n, left)};
    switch (rng.below(6)) {
      case 0:
        return !a;
      case 1:
        return a & random_formula(rng, n, size - 1 - left);
      case 2:
        return a | random_formula(rng, n, size - 1 - left);
      case 3:
        return a ^ random_formula(rng, n, size - 1 - left);
      case 4:
        return implies(a, random_formula(rng, n, size - 1 - left));
      default:
        return iff(a, random_formula(rng, n, size - 1 - left));
    }
  }

  // The truth table of a CNF over the formula's first n variables, projected (exists over the others).
  std::vector<bool> projected_models(const cnf&  c,
                                     std::size_t n)
  {
    std::vector<bool> out(std::size_t {1} << n, false);
    for (std::uint64_t k {0}; k < (std::uint64_t {1} << c.variable_count); ++k) {
      std::vector<bool> a(c.variable_count);
      for (std::size_t i {0}; i < c.variable_count; ++i) {
        a[i] = ((k >> i) & 1U) != 0;
      }
      if (c.evaluate(a)) {
        out[static_cast<std::size_t>(k & ((std::uint64_t {1} << n) - 1))] = true;
      }
    }
    return out;
  }
} // namespace

TEST(logic_prop_parse_print_roundtrip)
{
  const std::pair<std::string_view, std::string_view> cases[] {
    {"a & b | !c", "a & b | !c"},
    {"a -> b -> c", "a -> b -> c"},
    {"(a -> b) -> c", "(a -> b) -> c"},
    {"a <-> b <-> c", "a <-> b <-> c"},
    {"a <-> (b <-> c)", "a <-> (b <-> c)"},
    {"a ^ (b ^ c)", "a ^ (b ^ c)"},
    {"a ^ b ^ c", "a ^ b ^ c"},
    {"a | (b | c)", "a | (b | c)"},
    {"(a | b) & c", "(a | b) & c"},
    {"!(a & b)", "!(a & b)"},
    {"!!a", "!!a"},
    {"~x1 && x2 || x3 => x4 <=> x5", "!x1 & x2 | x3 -> x4 <-> x5"},
    {"a /\\ b \\/ c", "a & b | c"},
    {"true & 1 | false ^ 0", "true & true | false ^ false"},
    {"_v", "_v"},
    {" ( ( a ) ) ", "a"},
    {"a ^ b & c | d", "a ^ b & c | d"},
    {"(a -> b) <-> c", "a -> b <-> c"},
    {"a -> (b <-> c)", "a -> (b <-> c)"},
  };
  for (const auto& [in, out] : cases) {
    const formula f {formula::parse(in)};
    EXPECT_EQ(f.to_string(), std::string {out});
    EXPECT(formula::parse(f.to_string()) == f);
  }
  const formula f {formula::parse("b & a\n& b")};
  EXPECT_EQ(f.variable_count(), 2U);
  EXPECT_EQ(f.variable_name(0), std::string {"b"});
  EXPECT_THROWS((void)f.variable_name(2), std::out_of_range);
  EXPECT(!(formula::parse("a & b") == formula::parse("b & a")));
  EXPECT(!(formula::parse("a & b") == formula::parse("a & b & c")));
  EXPECT(!(formula::parse("a | !a") == formula::parse("b | !b")));
  EXPECT(formula {} == formula::constant(false));
}

TEST(logic_prop_parse_errors)
{
  for (const std::string_view bad : {"", "a &", "(a", "a b", "1a", "a & )", "!", "a $ b", "a ->"}) {
    EXPECT_THROWS((void)formula::parse(bad), parse_error);
  }
  try {
    (void)formula::parse("a &\n  & b");
  } catch (const parse_error& e) {
    EXPECT_EQ(e.line(), 2U);
    EXPECT_EQ(e.column(), 3U);
  }
  // Nesting is bounded by memory alone.
  EXPECT_EQ(formula::parse(std::string(200'000, '!') + "a").simplify().to_string(), std::string {"a"});
  EXPECT_EQ(formula::parse(std::string(200'000, '(') + "a" + std::string(200'000, ')')).to_string(), std::string {"a"});
  EXPECT_THROWS((void)formula::parse(std::string(3, '(') + "a" + std::string(2, ')')), parse_error);
  EXPECT_THROWS((void)formula::parse("a)"), parse_error);
  EXPECT_THROWS((void)formula::parse("(a))"), parse_error);
  EXPECT_EQ(formula::parse(std::string(900, '!') + "a").simplify().to_string(), std::string {"a"});
  EXPECT_THROWS((void)formula::variable("1x"), std::invalid_argument);
  EXPECT_THROWS((void)formula::variable(""), std::invalid_argument);
  EXPECT_THROWS((void)formula::variable("true"), std::invalid_argument);
  EXPECT_THROWS((void)formula::variable("a-b"), std::invalid_argument);
}

TEST(logic_prop_evaluation_and_tables)
{
  EXPECT(!formula::parse(pigeons).satisfiable());
  EXPECT(!formula::parse(pigeons).tseitin().satisfiable());
  EXPECT(tseitin_refutes_chain());
  const formula f {formula::parse("(a -> b) & (b <-> !c) & (a ^ c) | false")};
  EXPECT(f.evaluate({true, true, false}));
  EXPECT(!f.evaluate({true, false, false}));
  EXPECT_THROWS((void)f.evaluate({true}), std::invalid_argument);
  const auto table {f.truth_table()};
  EXPECT_EQ(table.size(), 8U);
  for (std::size_t k {0}; k < 8; ++k) {
    EXPECT_EQ(table.test(k), f.evaluate({(k & 1U) != 0, (k & 2U) != 0, (k & 4U) != 0}));
  }
  EXPECT_EQ(f.model_count(), table.count());
  EXPECT(f.satisfiable());
  EXPECT(!f.tautology());
  EXPECT(formula::parse("a | !a").tautology());
  EXPECT(!formula::parse("a & !a").satisfiable());
  EXPECT(formula::constant(true).tautology());
  EXPECT_EQ(formula::constant(true).model_count(), 1U);
  EXPECT(formula::constant(true).evaluate({}));
  EXPECT(!formula {}.evaluate({}));
  EXPECT(equivalent(formula::parse("a -> b"), formula::parse("!b -> !a")));
  EXPECT(equivalent(formula::parse("a ^ b"), formula::parse("!(a <-> b)")));
  EXPECT(!equivalent(formula::parse("a -> b"), formula::parse("b -> a")));
  EXPECT(equivalent(formula::parse("x | !x"), formula::parse("y -> y")));
  EXPECT_EQ(majority_models.size(), 4U);
  // Many variables: blocks of 64 assignments past the first word.
  std::string text {"v0"};
  for (int k {1}; k < 20; ++k) {
    text += " ^ v" + std::to_string(k);
  }
  const formula parity {formula::parse(text)};
  EXPECT_EQ(parity.model_count(), std::uint64_t {1} << 19U);
  EXPECT_EQ(parity.truth_table().count(), std::size_t {1} << 19U);
  EXPECT_EQ(parity.size(), 39U);
  std::string wide {"w0"};
  for (int k {1}; k < 31; ++k) {
    wide += " | w" + std::to_string(k);
  }
  EXPECT_THROWS((void)formula::parse(wide).model_count(), std::length_error);
  std::string mid {"m0"};
  for (int k {1}; k < 25; ++k) {
    mid += " | m" + std::to_string(k);
  }
  EXPECT_THROWS((void)formula::parse(mid).truth_table(), std::length_error);
  EXPECT(formula::parse(mid).satisfiable());
}

TEST(logic_prop_nodes_and_sharing)
{
  const formula f  {formula::parse("(a & b) | (a & b)")};
  EXPECT_EQ(f.size(), 4U); // a, b, a & b, and the disjunction: the conjunction is shared
  const auto nodes {f.nodes()};
  EXPECT(nodes[f.root()].op == prop_op::disjunction);
  EXPECT_EQ(nodes[f.root()].left, nodes[f.root()].right);
}

TEST(logic_prop_nnf_and_simplify)
{
  EXPECT_EQ(formula::parse("!(a & (b | c))").nnf().to_string(), std::string {"!a | !b & !c"});
  EXPECT_EQ(formula::parse("!(a -> b)").nnf().to_string(), std::string {"a & !b"});
  EXPECT_EQ(formula::parse("a <-> b").nnf().to_string(), std::string {"a & b | !a & !b"});
  EXPECT_EQ(formula::parse("!(a ^ b)").nnf().to_string(), std::string {"a & b | !a & !b"});
  EXPECT_EQ(formula::parse("!true | !!false").nnf().to_string(), std::string {"false | false"});
  const std::pair<std::string_view, std::string_view> rules[] {
    {"!true", "false"},       {"!false", "true"},       {"!!a", "a"},             {"a & true", "a"},
    {"true & a", "a"},        {"a & false", "false"},   {"false & a", "false"},   {"a & a", "a"},
    {"a & !a", "false"},      {"!a & a", "false"},      {"a | false", "a"},       {"false | a", "a"},
    {"a | true", "true"},     {"true | a", "true"},     {"a | a", "a"},           {"a | !a", "true"},
    {"false -> a", "true"},   {"a -> true", "true"},    {"a -> a", "true"},       {"true -> a", "a"},
    {"a -> false", "!a"},     {"!a -> a", "a"},         {"a -> !a", "!a"},        {"a <-> a", "true"},
    {"a <-> !a", "false"},    {"true <-> a", "a"},      {"a <-> true", "a"},      {"false <-> a", "!a"},
    {"a <-> false", "!a"},    {"a ^ a", "false"},       {"a ^ !a", "true"},       {"false ^ a", "a"},
    {"a ^ false", "a"},       {"true ^ a", "!a"},       {"a ^ true", "!a"},       {"!(a & b) & (a & b)", "false"},
    {"a & b", "a & b"},       {"a | b", "a | b"},       {"a -> b", "a -> b"},     {"a <-> b", "a <-> b"},
    {"a ^ b", "a ^ b"},       {"!(a ^ true)", "a"},
  };
  for (const auto& [in, out] : rules) {
    const formula f {formula::parse(in)};
    EXPECT_EQ(f.simplify().to_string(), std::string {out});
    EXPECT(equivalent(f, f.simplify()));
    EXPECT(equivalent(f, f.nnf()));
  }
  EXPECT_EQ(formula::parse("a & !a").simplify().variable_count(), 1U); // the variables are kept
}

TEST(logic_prop_cnf_conversions)
{
  const cnf c {formula::parse("(a | b) & (!a | c) & !(b & c)").to_cnf()};
  EXPECT_EQ(c.variable_count, 3U);
  EXPECT_EQ(c.clauses.size(), 3U);
  EXPECT_EQ(c.to_dimacs(), std::string {"p cnf 3 3\n-3 -2 0\n-1 3 0\n1 2 0\n"});
  EXPECT(formula::parse("a | !a").to_cnf().clauses.empty());
  EXPECT_EQ(formula::parse("a & !a").to_cnf().clauses.size(), 2U);
  EXPECT_EQ(formula::parse("false").to_cnf().clauses.size(), 1U);
  EXPECT(formula::parse("false").to_cnf().clauses.front().empty());
  EXPECT(formula::parse("true").to_cnf().clauses.empty());
  EXPECT_EQ(formula::parse("a | a | b").to_cnf().clauses.front().size(), 2U);
  EXPECT(formula::parse("true").tseitin().clauses.empty());
  EXPECT_EQ(formula::parse("a & !a").tseitin().clauses.size(), 1U);
  EXPECT_EQ(formula::parse("!a").tseitin().to_dimacs(), std::string {"p cnf 1 1\n-1 0\n"});
  // The distribution blows up on a disjunction of conjunctions: the limit holds.
  std::string blow {"(x0 & y0)"};
  for (int k {1}; k < 12; ++k) {
    blow += " | (x" + std::to_string(k) + " & y" + std::to_string(k) + ")";
  }
  EXPECT_THROWS((void)formula::parse(blow).to_cnf(1000), std::length_error);
  EXPECT_THROWS((void)formula::parse("(a & b) | (c & d)").to_cnf(3), std::length_error);
  const formula small {formula::parse("(x0 & y0) | (x1 & y1) | (x2 & y2) | (x3 & y3)")};
  EXPECT_EQ(small.tseitin().model_count(), small.model_count());
  EXPECT_EQ(formula::parse(blow).tseitin().clauses.size(), (3U * 23U) + 1U);
  // cnf's own checks.
  cnf bad {.variable_count = 2, .clauses = {{1, 3}}};
  EXPECT_THROWS((void)bad.model_count(), std::invalid_argument);
  EXPECT_THROWS((void)bad.evaluate({true, true}), std::invalid_argument);
  cnf zero {.variable_count = 2, .clauses = {{0}}};
  EXPECT_THROWS((void)zero.satisfiable(), std::invalid_argument);
  EXPECT_THROWS((void)cnf {}.evaluate({true}), std::invalid_argument);
  cnf big {.variable_count = 31, .clauses = {}};
  EXPECT_THROWS((void)big.model_count(), std::length_error);
  EXPECT_EQ((cnf {.variable_count = 3, .clauses = {{-1}, {2, 3}}}.model_count()), 3U);
  EXPECT(!(cnf {.variable_count = 1, .clauses = {{1}, {-1}}}.satisfiable()));
  EXPECT((cnf {.variable_count = 8, .clauses = {{8}, {-1, -8}}}.satisfiable()));
  EXPECT_EQ((cnf {.variable_count = 8, .clauses = {{8}, {-1, -8}}}.model_count()), 64U);
}

TEST(logic_prop_random_transformations_agree)
{
  logical::splitmix64 rng {20261203};
  for (int round {0}; round < 300; ++round) {
    const std::size_t n     {1 + static_cast<std::size_t>(rng.below(5))};
    const formula     f     {random_formula(rng, n, static_cast<std::size_t>(rng.below(14)))};
    const std::size_t m     {f.variable_count()};
    const auto        table {f.truth_table()};
    EXPECT(equivalent(f, f.nnf()));
    EXPECT(equivalent(f, f.simplify()));
    EXPECT(formula::parse(f.to_string()).to_string() == f.to_string());
    const cnf plain {f.to_cnf()};
    const cnf ts    {f.tseitin()};
    EXPECT_EQ(plain.model_count(), f.model_count());
    EXPECT_EQ(ts.model_count(), f.model_count());
    const std::vector<bool> projected {projected_models(ts, m)};
    for (std::size_t k {0}; k < table.size(); ++k) {
      EXPECT_EQ(projected[k], table.test(k));
    }
  }
}

TEST(logic_prop_edges)
{
  // Same printed form and variable count, different variables: not equal.
  EXPECT(!(formula::parse("a & !a").simplify() == formula::parse("b & !b").simplify()));
  EXPECT(formula::parse("a | b").evaluate({false, true}));
  EXPECT(formula::parse("a | b").evaluate({true, false}));
  EXPECT_THROWS((void)formula::variable("false"), std::invalid_argument);
  EXPECT_EQ(formula::parse("a\t&\r\nb").to_string(), std::string {"a & b"});
  EXPECT_THROWS((void)formula::parse("(a | b) & (c | d)").to_cnf(1), std::length_error);
}

namespace {
  // The best of three times, in seconds, of reading `text` and building its negation normal form and Tseitin CNF.
  double read_nnf_tseitin_seconds(const std::string& text)
  {
    double best {1e300};
    for (int run {0}; run < 3; ++run) {
      const auto                          start {std::chrono::steady_clock::now()};
      const formula                       f     {formula::parse(text)};
      const formula                       g     {f.nnf()};
      const cnf                           c     {f.tseitin()};
      const std::chrono::duration<double> spent {std::chrono::steady_clock::now() - start};
      best = std::min(best, spent.count());
      EXPECT(g.size() > 0 && !c.clauses.empty());
    }
    return best;
  }

  // `v0 & v1 & … ` of `n` terms over `vars` variables, the operators drawn in turn.
  std::string long_formula(std::size_t n,
                           std::size_t vars)
  {
    constexpr std::string_view ops[] {" & ", " | ", " ^ ", " -> ", " <-> "};
    std::string                out   {"v0"};
    for (std::size_t k {1}; k < n; ++k) {
      out += ops[k % 5];
      out += "v" + std::to_string(k % vars);
    }
    return out;
  }
} // namespace

TEST(logic_prop_reading_scales_linearly)
{
  // 2^13 and 2^16 terms over one variable and over many; reading, the negation normal form and Tseitin's encoding
  // together must not grow quadratically: an 8-fold size may cost far less than 64-fold time.
  for (const std::size_t vars : {std::size_t {1}, std::size_t {4096}}) {
    const double small {read_nnf_tseitin_seconds(long_formula(std::size_t {1} << 13U, vars))};
    const double large {read_nnf_tseitin_seconds(long_formula(std::size_t {1} << 16U, vars))};
    EXPECT(large < (24 * small) + 0.05);
  }
  // A 200 000-term conjunction, the case that was quadratic.
  std::string big {"a"};
  for (int k {1}; k < 200'000; ++k) {
    big += " & a";
  }
  const formula f {formula::parse(big)};
  EXPECT_EQ(f.size(), 200'000U);
  EXPECT_EQ(f.tseitin().clauses.size(), 1U); // a & a & … simplifies to a
  const formula distinct {formula::parse(long_formula(200'000, 200'000))};
  EXPECT_EQ(distinct.variable_count(), 200'000U);
  EXPECT_EQ(distinct.tseitin().variable_count, 200'000U + 199'999U);
  // Building operand by operand, in place.
  formula g {formula::variable("x0")};
  for (int k {1}; k < 20'000; ++k) {
    g = std::move(g) & formula::variable("x" + std::to_string(k % 64));
  }
  EXPECT_EQ(g.variable_count(), 64U);
}
