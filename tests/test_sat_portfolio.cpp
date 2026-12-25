// Tests of clause sharing between SAT solvers (`clause_exchange`, `solver::share`), of the seeded diversification
// option, and of the parallel `portfolio` built on them.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <thread>
#include <utility>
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

  // Records what it is sent, and hands out `offered` at the first call to `receive`.
  class scripted final : public sat::clause_exchange
  {
  public:

    constexpr explicit scripted(std::vector<std::vector<literal>> offered = {}) : offered_ {std::move(offered)}
    {}

    constexpr void send(std::span<const literal> clause,
                        std::uint32_t            lbd) override
    {
      sent.emplace_back(clause.begin(), clause.end());
      lbds.push_back(lbd);
    }

    constexpr void receive(std::vector<std::vector<literal>>& clauses) override
    {
      ++receives;
      clauses = std::exchange(offered_, {});
    }

    std::vector<std::vector<literal>> sent;
    std::vector<std::uint32_t>        lbds;
    std::size_t                       receives {0};

  private:

    std::vector<std::vector<literal>> offered_;
  };

  // The pigeonhole formula with extra variables for the import tests: x(base) a unit, x(base+1) and x(base+2) free,
  // x(base+4) and x(base+5) pure in two clauses with x(base+3) (bounded variable elimination removes them).
  [[nodiscard]] sat::cnf pigeons_and_extras(std::uint32_t  pigeons,
                                            std::uint32_t& base)
  {
    sat::cnf formula {sat::pigeonhole(pigeons, pigeons - 1U)};
    base = formula.num_vars();
    formula.add_clause({pos(base)});
    formula.add_clause({pos(base + 3U), pos(base + 4U)});
    formula.add_clause({neg(base + 3U), pos(base + 5U)});
    return formula;
  }

  constexpr bool constexpr_export()
  {
    sat::solver s        {sat::pigeonhole(4, 3)};
    scripted    first;
    scripted    exchange {std::move(first)}; // an exchange moves as a value
    s.share(&exchange);
    return s.solve() == sat::status::unsatisfiable && s.stats().exported_clauses == exchange.sent.size();
  }

  static_assert(constexpr_export());
} // namespace

TEST(sat_share_exports_short_learnt_clauses)
{
  EXPECT(constexpr_export()); // at run time too
  sat::solver s {sat::pigeonhole(7, 6)};
  scripted    exchange;
  s.share(&exchange, 3);
  EXPECT(s.solve() == sat::status::unsatisfiable);
  EXPECT(!exchange.sent.empty());
  EXPECT_EQ(s.stats().exported_clauses, exchange.sent.size());
  for (std::size_t k {0}; k < exchange.sent.size(); ++k) {
    EXPECT(exchange.sent[k].size() == 1U || exchange.lbds[k] <= 3U);
    EXPECT(exchange.sent[k].size() != 1U || exchange.lbds[k] == 1U);
  }
  EXPECT(s.stats().restarts > 0U);
  EXPECT(exchange.receives > 0U); // at restarts
  EXPECT_EQ(s.stats().imported_clauses, 0U);
}

TEST(sat_share_stops_and_refuses_proofs)
{
  sat::solver s {sat::pigeonhole(6, 5)};
  scripted    exchange;
  s.share(&exchange);
  s.share(nullptr);
  EXPECT(s.solve() == sat::status::unsatisfiable);
  EXPECT(exchange.sent.empty());
  EXPECT_EQ(exchange.receives, 0U);

  sat::solver_options options {};
  options.record_proof = true;
  sat::solver proving         {options};
  EXPECT_THROWS(proving.share(&exchange), std::logic_error);
  proving.share(nullptr); // stopping is always allowed
}

TEST(sat_share_imports_at_restarts)
{
  std::uint32_t        base     {0};
  const sat::cnf       formula  {pigeons_and_extras(7, base)};
  const std::uint32_t  unknown  {base + 100U};
  scripted             exchange {{
    {pos(unknown), pos(base + 1U)},              // a variable this solver does not know: skipped
    {pos(base), pos(base + 1U)},                 // satisfied at the root: skipped
    {pos(base + 4U), pos(base + 1U)},            // an eliminated variable: skipped
    {pos(base + 1U), neg(base + 1U)},            // a tautology: skipped
    {},                                          // empty: skipped
    {neg(base), pos(base + 1U), pos(base + 1U)}, // a root-false literal and a duplicate dropped: the unit x(base+1)
    {neg(base + 1U), pos(base + 2U)},            // then x(base+2) by propagation
  }};
  sat::solver s {formula};
  s.share(&exchange);
  EXPECT(s.solve() == sat::status::unsatisfiable);
  EXPECT(s.stats().eliminated_vars > 0U);
  EXPECT_EQ(s.stats().imported_clauses, 2U);
}

TEST(sat_share_import_refuting_at_root)
{
  // Every literal false at the root: the formula is refuted.
  std::uint32_t  base     {0};
  const sat::cnf formula  {pigeons_and_extras(7, base)};
  scripted       exchange {{{neg(base)}}};
  sat::solver    s        {formula};
  s.share(&exchange);
  EXPECT(s.solve() == sat::status::unsatisfiable);
  EXPECT(s.core().empty());
  EXPECT_EQ(s.stats().imported_clauses, 1U);
  EXPECT(s.solve() == sat::status::unsatisfiable);
}

TEST(sat_share_import_on_satisfiable_formula)
{
  // Clauses implied by the formula keep its models: the answer and the model stay correct.
  const sat::cnf    formula   {sat::random_k_cnf(150, 600, 3, 11)};
  sat::solver       reference {formula};
  const sat::status expected  {reference.solve()};
  scripted          exchange;
  sat::solver       s         {formula};
  s.share(&exchange);
  EXPECT(s.solve() == expected);
  if (expected == sat::status::satisfiable) {
    EXPECT(sat::satisfies(formula, s.model()));
  }
}

TEST(sat_seed_diversifies)
{
  for (const std::uint64_t seed : {1U, 2U, 99U}) {
    sat::solver_options options {};
    options.seed = seed;
    sat::solver unsat           {sat::pigeonhole(7, 6), options};
    EXPECT(unsat.solve() == sat::status::unsatisfiable);
    const sat::cnf formula      {sat::random_k_cnf(120, 450, 3, seed)};
    sat::solver    s            {formula, options};
    if (s.solve() == sat::status::satisfiable) {
      EXPECT(sat::satisfies(formula, s.model()));
    }
  }
}

TEST(sat_portfolio_answers)
{
  for (const std::size_t threads : {1U, 2U, 5U}) {
    sat::portfolio_options options {};
    options.threads = threads;
    sat::portfolio unsat           {sat::pigeonhole(8, 7), options};
    EXPECT_EQ(unsat.size(), threads);
    EXPECT(unsat.solve() == sat::status::unsatisfiable);
    EXPECT(unsat.winner() < threads);
    EXPECT(unsat.core().empty());

    const sat::cnf formula  {sat::random_k_cnf(200, 800, 3, 5)};
    sat::portfolio solvable {formula, options};
    EXPECT(solvable.solve() == sat::status::satisfiable);
    EXPECT(sat::satisfies(formula, solvable.model()));
  }
}

TEST(sat_portfolio_shares)
{
  sat::portfolio_options options {};
  options.threads = 4;
  sat::portfolio p               {sat::pigeonhole(9, 8), options};
  EXPECT(p.solve() == sat::status::unsatisfiable);
  std::uint64_t exported         {0};
  for (std::size_t k {0}; k < p.size(); ++k) {
    exported += p.member(k).stats().exported_clauses;
  }
  EXPECT(exported > 0U);
  EXPECT_THROWS(static_cast<void>(p.member(p.size())), std::out_of_range);

  // A full inbox drops what it is sent.
  options.inbox_limit = 0;
  sat::portfolio dropping {sat::pigeonhole(8, 7), options};
  EXPECT(dropping.solve() == sat::status::unsatisfiable);
  for (std::size_t k {0}; k < dropping.size(); ++k) {
    EXPECT_EQ(dropping.member(k).stats().imported_clauses, 0U);
  }
}

TEST(sat_portfolio_incremental)
{
  sat::portfolio_options options {};
  options.threads = 3;
  sat::portfolio p               {options};
  EXPECT(p.add_clause({pos(0), pos(1)}));
  EXPECT(p.add_clause({neg(0), pos(2)}));
  const std::vector<literal> assumptions {neg(1), neg(2)};
  EXPECT(p.solve(assumptions) == sat::status::unsatisfiable);
  EXPECT(!p.core().empty());
  EXPECT(p.solve() == sat::status::satisfiable);
  EXPECT(p.model()[1] || p.model()[2]);
  EXPECT(p.add_clause(std::vector<literal> {neg(1)}));
  static_cast<void>(p.add_clause({neg(2)})); // refuted at the root or by the search
  EXPECT(p.solve() == sat::status::unsatisfiable);

  // Several members answering at once (no variable, no decision): one of them wins.
  sat::portfolio empty {options};
  EXPECT(empty.solve() == sat::status::satisfiable);
  EXPECT(empty.winner() < empty.size());

  // Contradictory units.
  sat::portfolio contradiction {options};
  EXPECT(contradiction.add_clause({pos(0)}));
  EXPECT(!contradiction.add_clause({neg(0)}));
  EXPECT(contradiction.solve() == sat::status::unsatisfiable);
}

TEST(sat_portfolio_budget_stop_errors)
{
  sat::portfolio_options options {};
  options.threads = 3;
  {
    sat::portfolio p {sat::pigeonhole(11, 10), options};
    EXPECT(p.solve({}, 3000) == sat::status::unknown); // every member spends its budget
  }
  {
    sat::portfolio    p    {sat::pigeonhole(12, 11), options};
    std::atomic<bool> stop {true};
    EXPECT(p.solve({}, sat::unlimited, &stop) == sat::status::unknown);
  }
  {
    options.base.record_proof = true;
    EXPECT_THROWS(sat::portfolio {options}.size(), std::logic_error);
  }
  {
    sat::portfolio_options automatic {};
    sat::portfolio         p         {automatic};
    EXPECT(p.size() >= 1U);
    EXPECT(p.size() == std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1U, sat::automatic_portfolio_threads));
  }
}
