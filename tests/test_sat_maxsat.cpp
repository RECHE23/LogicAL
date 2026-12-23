// Weighted partial MaxSAT: OLL cores, weight splitting, WCNF formats, model costs, limits and constexpr solving.
#include <atomic>
#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>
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

  constexpr bool small_optimum()
  {
    sat::wcnf formula {2};
    formula.add_hard({neg(0), neg(1)});
    formula.add_soft({pos(0)}, 5);
    formula.add_soft({pos(1)}, 2);
    sat::maxsat_solver solver {formula};
    return solver.solve() == sat::maxsat_status::optimal && solver.cost() == 2 && solver.lower_bound() == 2
           && solver.model()[0] && !solver.model()[1]
           && (solver.stats().cores > 0 || solver.stats().am1_constraints > 0);
  }

  static_assert(small_optimum());

  constexpr std::size_t round_trip_size()
  {
    const sat::wcnf parsed {sat::parse_wcnf("c current\nh 1 -2 0\n3 -1 2 0\n")};
    return sat::parse_wcnf(sat::to_wcnf(parsed)).num_clauses();
  }

  static_assert(round_trip_size() == 2);

  std::uint64_t brute_cost(const sat::wcnf& formula)
  {
    const std::uint32_t      n    {formula.num_vars()};
    std::uint64_t            best {std::numeric_limits<std::uint64_t>::max()};
    const std::uint64_t      last {std::uint64_t {1} << n};
    for (std::uint64_t bits {0}; bits < last; ++bits) {
      std::vector<bool> model(n);
      for (std::uint32_t v {0}; v < n; ++v) {
        model[v] = (bits & (std::uint64_t {1} << v)) != 0;
      }
      bool hard {true};
      for (const sat::clause& c : formula.hard()) {
        bool satisfied {false};
        for (const literal l : c) {
          satisfied = satisfied || model[l.var()] != l.sign();
        }
        hard = hard && satisfied;
      }
      if (hard) {
        best = std::min(best, sat::maxsat_cost(formula, model));
      }
    }
    return best;
  }
} // namespace

TEST(maxsat_solves_every_option_combination)
{
  for (const bool stratification : {false, true}) {
    for (const bool exhaustion : {false, true}) {
      for (const bool minimisation : {false, true}) {
        sat::maxsat_options options;
        options.stratification = stratification;
        options.exhaustion     = exhaustion;
        options.am1            = false;
        options.trim           = minimisation ? 5U : 0U;
        options.minimisation   = minimisation;
        sat::wcnf formula {3};
        formula.add_hard({neg(0), neg(1)});
        formula.add_hard({pos(2), pos(0)});
        formula.add_soft({pos(0)}, 7);
        formula.add_soft({pos(1)}, 3);
        formula.add_soft({pos(2), neg(1)}, 4);
        sat::maxsat_solver solver {formula, options};
        EXPECT(solver.solve() == sat::maxsat_status::optimal);
        EXPECT_EQ(solver.cost(), brute_cost(formula));
        EXPECT_EQ(solver.lower_bound(), solver.cost());
        EXPECT_EQ(sat::maxsat_cost(formula, solver.model()), solver.cost());
        EXPECT(solver.stats().sat_calls > 0);
      }
    }
  }
}

TEST(maxsat_matches_brute_force_on_small_weighted_formulas)
{
  std::uint64_t state {0x7A11CE1234ULL};
  const auto    random = [&]() {
                           state ^= state << 13U;
                           state ^= state >> 7U;
                           state ^= state << 17U;
                           return state;
                         };
  for (std::size_t test {0}; test < 3000; ++test) {
    sat::wcnf formula {4};
    for (std::size_t hard {0}, count {random() % 6U}; hard < count; ++hard) {
      const std::uint64_t shape  {random()};
      sat::clause         clause {literal::make(static_cast<std::uint32_t>(shape % 4U), (shape & 8U) != 0)};
      if ((shape & 16U) != 0) {
        clause.push_back(literal::make(static_cast<std::uint32_t>((shape >> 6U) % 4U), (shape & 32U) != 0));
      }

      formula.add_hard(clause);
    }
    for (std::size_t soft {0}, count {1U + (random() % 7U)}; soft < count; ++soft) {
      const std::uint64_t shape {random()};
      sat::clause         clause;
      if ((shape & 1U) != 0) {
        clause.push_back(literal::make(static_cast<std::uint32_t>(shape % 4U), (shape & 2U) != 0));
      }
      else if ((shape & 4U) != 0) {
        clause.push_back(literal::make(static_cast<std::uint32_t>((shape >> 8U) % 4U), (shape & 8U) != 0));
        clause.push_back(literal::make(static_cast<std::uint32_t>((shape >> 11U) % 4U), (shape & 16U) != 0));
      }
      formula.add_soft(clause, 1U + (random() % 13U));
    }
    const std::uint64_t expected {brute_cost(formula)};
    for (std::uint8_t bits {0}; bits < 4; ++bits) {
      sat::maxsat_options options;
      options.stratification = (bits & 1U) != 0;
      options.exhaustion     = (bits & 2U) != 0;
      options.am1            = false;
      options.minimisation   = test % 2U == 0;
      sat::maxsat_solver solver {formula, options};
      const auto         answer {solver.solve()};
      if (expected == std::numeric_limits<std::uint64_t>::max()) {
        EXPECT(answer == sat::maxsat_status::unsatisfiable);
      }
      else {
        EXPECT(answer == sat::maxsat_status::optimal);
        EXPECT_EQ(solver.cost(), expected);
        EXPECT_EQ(solver.lower_bound(), expected);
        EXPECT_EQ(sat::maxsat_cost(formula, solver.model()), expected);
      }
    }
  }

  for (const bool exhaustion : {false, true}) {
    sat::maxsat_options options;
    options.exhaustion   = exhaustion;
    options.minimisation = false;
    sat::wcnf pairwise {5};
    for (std::uint32_t a {0}; a < 4; ++a) {
      for (std::uint32_t b {a + 1}; b < 4; ++b) {
        pairwise.add_hard({neg(a), neg(b)});
      }
      pairwise.add_soft({pos(a)}, 1);
    }
    pairwise.add_soft({pos(4)}, 1);
    sat::maxsat_solver solver {pairwise, options};
    EXPECT(solver.solve() == sat::maxsat_status::optimal);
    EXPECT_EQ(solver.cost(), 3U);

    sat::wcnf triple {5};
    for (std::uint32_t a {0}; a < 4; ++a) {
      triple.add_soft({pos(a)}, 1);
      for (std::uint32_t b {a + 1}; b < 4; ++b) {
        for (std::uint32_t c {b + 1}; c < 4; ++c) {
          triple.add_hard({neg(a), neg(b), neg(c)});
        }
      }
    }
    triple.add_soft({pos(4)}, 1);
    sat::maxsat_solver triple_solver {triple, options};
    EXPECT(triple_solver.solve() == sat::maxsat_status::optimal);
    EXPECT_EQ(triple_solver.cost(), 2U);
  }
}

TEST(maxsat_handles_units_long_clauses_and_hard_unsat)
{
  sat::wcnf units;
  units.add_hard({neg(0)});
  units.add_soft({pos(0)}, 9);
  sat::maxsat_solver unit_solver {units};
  EXPECT(unit_solver.solve() == sat::maxsat_status::optimal);
  EXPECT(unit_solver.solve() == sat::maxsat_status::optimal);
  EXPECT(unit_solver.status() == sat::maxsat_status::optimal);
  EXPECT(unit_solver.formula() == units);
  EXPECT_EQ(unit_solver.cost(), 9U);
  EXPECT_EQ(unit_solver.model().size(), 1U);

  sat::wcnf empty;
  empty.add_soft({}, 4);
  sat::maxsat_solver empty_solver {empty};
  EXPECT(empty_solver.solve() == sat::maxsat_status::optimal);
  EXPECT_EQ(empty_solver.cost(), 4U);
  EXPECT(empty_solver.model().empty());

  sat::wcnf unsat;
  unsat.add_hard({});
  unsat.add_soft({pos(4)}, 1);
  sat::maxsat_solver unsat_solver {unsat};
  EXPECT(unsat_solver.solve() == sat::maxsat_status::unsatisfiable);
  EXPECT(unsat_solver.solve() == sat::maxsat_status::unsatisfiable);
  EXPECT(unsat_solver.model().empty());
}

TEST(maxsat_exhausts_nonminimal_cores)
{
  std::uint64_t state {0xC0DE1234ULL};
  const auto    random = [&]() {
                           state ^= state << 13U;
                           state ^= state >> 7U;
                           state ^= state << 17U;
                           return state;
                         };
  bool found {false};
  for (std::size_t trial {0}; trial < 500 && !found; ++trial) {
    sat::wcnf formula {30};
    for (std::size_t hard {0}; hard < 90; ++hard) {
      const std::uint64_t shape {random()};
      formula.add_hard({
        literal::make(static_cast<std::uint32_t>(shape % 30U), (shape & 32U) != 0),
        literal::make(static_cast<std::uint32_t>((shape >> 8U) % 30U), (shape & 64U) != 0),
        literal::make(static_cast<std::uint32_t>((shape >> 16U) % 30U), (shape & 128U) != 0),
      });
    }
    for (std::uint32_t soft {0}; soft < 30; ++soft) {
      formula.add_soft({literal::make(soft, (random() & 1U) != 0)}, 1U + (random() % 9U));
    }
    sat::maxsat_options options;
    options.stratification = false;
    options.exhaustion     = true;
    options.minimisation   = false;
    sat::maxsat_solver solver {formula, options};
    (void)solver.solve();
    found = solver.stats().exhaustion_steps > 0;
  }
  EXPECT(found);
}

TEST(maxsat_minimisation_handles_unsat_and_unknown_probes)
{
  std::uint64_t state {0xC0FFEE1234ULL};
  const auto    random = [&]() {
                           state ^= state << 13U;
                           state ^= state >> 7U;
                           state ^= state << 17U;
                           return state;
                         };
  bool shrunk {false};
  for (std::size_t trial {0}; trial < 500 && !shrunk; ++trial) {
    sat::wcnf formula {24};
    for (std::size_t hard {0}; hard < 72; ++hard) {
      const std::uint64_t shape {random()};
      formula.add_hard({
        literal::make(static_cast<std::uint32_t>(shape % 24U), (shape & 8U) != 0),
        literal::make(static_cast<std::uint32_t>((shape >> 8U) % 24U), (shape & 16U) != 0),
        literal::make(static_cast<std::uint32_t>((shape >> 16U) % 24U), (shape & 32U) != 0),
      });
    }
    for (std::uint32_t soft {0}; soft < 24; ++soft) {
      formula.add_soft({literal::make(soft, (random() & 1U) != 0)}, 1U + (random() % 9U));
    }
    sat::maxsat_options options;
    options.stratification = false;
    options.exhaustion     = false;
    options.trim           = 0;
    options.minimisation   = true;
    sat::maxsat_solver solver {formula, options};
    (void)solver.solve();
    shrunk = solver.stats().minimised_cores > 0;
  }
  EXPECT(shrunk);

  bool trimmed {false};
  for (std::size_t trial {0}; trial < 500 && !trimmed; ++trial) {
    sat::wcnf formula {24};
    for (std::size_t hard {0}; hard < 72; ++hard) {
      const std::uint64_t shape {random()};
      formula.add_hard({
        literal::make(static_cast<std::uint32_t>(shape % 24U), (shape & 8U) != 0),
        literal::make(static_cast<std::uint32_t>((shape >> 8U) % 24U), (shape & 16U) != 0),
        literal::make(static_cast<std::uint32_t>((shape >> 16U) % 24U), (shape & 32U) != 0),
      });
    }
    for (std::uint32_t soft {0}; soft < 24; ++soft) {
      formula.add_soft({literal::make(soft, (random() & 1U) != 0)}, 1U + (random() % 9U));
    }
    sat::maxsat_options untrimmed_options;
    untrimmed_options.stratification = false;
    untrimmed_options.exhaustion     = false;
    untrimmed_options.trim           = 0;
    untrimmed_options.minimisation   = false;
    sat::maxsat_solver  untrimmed        {formula, untrimmed_options};
    const auto          untrimmed_answer {untrimmed.solve()};
    sat::maxsat_options trimmed_options  {untrimmed_options};
    trimmed_options.trim = 1;
    sat::maxsat_solver with_trim         {formula, trimmed_options};
    const auto         trimmed_answer    {with_trim.solve()};
    trimmed = untrimmed_answer == sat::maxsat_status::optimal && trimmed_answer == sat::maxsat_status::optimal
              && untrimmed.cost() == with_trim.cost()
              && with_trim.stats().core_literals < untrimmed.stats().core_literals;
  }
  EXPECT(trimmed);

  sat::wcnf tight;
  tight.add_hard({neg(0), neg(1)});
  tight.add_soft({pos(0)}, 5);
  tight.add_soft({pos(1)}, 4);
  sat::maxsat_options options;
  options.trim         = 0;
  options.minimisation = true;
  sat::maxsat_solver limited {tight, options};
  EXPECT(limited.solve(1) != sat::maxsat_status::unsatisfiable);

  sat::wcnf plateau {7};
  for (std::uint32_t a {0}; a < 6; ++a) {
    for (std::uint32_t b {a + 1}; b < 6; ++b) {
      plateau.add_hard({neg(a), neg(b)});
    }
    plateau.add_soft({pos(a)}, 1);
  }
  sat::maxsat_options plateau_options;
  plateau_options.stratification = false;
  plateau_options.exhaustion     = false;
  plateau_options.trim           = 0;
  plateau_options.minimisation   = true;
  bool saw_limited {false};
  bool saw_optimal {false};
  for (std::uint64_t budget {1}; budget <= 8; ++budget) {
    sat::maxsat_solver probe  {plateau, plateau_options};
    const auto         answer {probe.solve(budget)};
    saw_limited = saw_limited || answer == sat::maxsat_status::satisfiable || answer == sat::maxsat_status::unknown;
    saw_optimal = saw_optimal || answer == sat::maxsat_status::optimal;
  }
  EXPECT(saw_limited || saw_optimal);

  sat::maxsat_solver interrupted {plateau, plateau_options};
  std::atomic<bool>  stop        {false};
  std::thread        trigger([&stop]() {
                               std::this_thread::sleep_for(std::chrono::milliseconds(1));
                               stop.store(true);
                             });
  (void)interrupted.solve(sat::unlimited, &stop);
  trigger.join();
}

TEST(maxsat_minimisation_stops_at_an_undecided_probe)
{
  // Assuming s1 enforces the pigeonhole principle for 6 pigeons and 5 holes; s0 and s1 exclude each other. The first
  // core is {s0, s1}; its probe {s1} needs a pigeonhole refutation, out of reach of a one-conflict budget.
  constexpr std::uint32_t pigeons {6};
  constexpr std::uint32_t holes   {5};
  const auto              at      = [](std::uint32_t pigeon,
                                       std::uint32_t hole) { return 3U + (pigeon * holes) + hole; };
  sat::wcnf               formula;
  formula.add_hard({neg(0), neg(1)});
  for (std::uint32_t p {0}; p < pigeons; ++p) {
    sat::clause some_hole {neg(1)};
    for (std::uint32_t h {0}; h < holes; ++h) {
      some_hole.push_back(pos(at(p, h)));
    }
    formula.add_hard(some_hole);
  }
  for (std::uint32_t h {0}; h < holes; ++h) {
    for (std::uint32_t p {0}; p < pigeons; ++p) {
      for (std::uint32_t q {p + 1}; q < pigeons; ++q) {
        formula.add_hard({neg(1), neg(at(p, h)), neg(at(q, h))});
      }
    }
  }
  formula.add_soft({pos(0)}, 3);
  formula.add_soft({pos(1)}, 3);
  formula.add_soft({pos(2)}, 1);
  sat::maxsat_options options;
  options.stratification  = false;
  options.exhaustion      = false;
  options.trim            = 0;
  options.minimisation    = true;
  options.minimise_budget = 1;
  options.am1             = false; // s0 and s1 exclude each other: AM1 would absorb them before any core
  sat::maxsat_solver solver {formula, options};
  EXPECT(solver.solve() == sat::maxsat_status::optimal);
  EXPECT(solver.cost() == 3);
  EXPECT(solver.stats().minimised_cores == 0);
}

TEST(maxsat_limit_resumes_and_reports_models)
{
  sat::wcnf formula;
  formula.add_hard({neg(0), neg(1)});
  formula.add_soft({pos(0)}, 3);
  formula.add_soft({pos(1)}, 2);
  sat::maxsat_solver solver  {formula};
  const auto         limited {solver.solve(0)};
  EXPECT(limited == sat::maxsat_status::unknown || limited == sat::maxsat_status::satisfiable);
  EXPECT(solver.solve() == sat::maxsat_status::optimal);
  EXPECT_EQ(solver.cost(), 2U);

  sat::maxsat_solver      stopped {formula};
  const std::atomic<bool> stop    {true};
  EXPECT(stopped.solve(sat::unlimited, &stop) == sat::maxsat_status::unknown);

  sat::wcnf          declared {5};
  sat::maxsat_solver unused   {declared};
  EXPECT(unused.solve() == sat::maxsat_status::optimal);
  EXPECT_EQ(unused.model().size(), 5U);

  sat::wcnf difficult {7};
  for (std::uint32_t a {0}; a < 6; ++a) {
    for (std::uint32_t b {a + 1}; b < 6; ++b) {
      difficult.add_hard({neg(a), neg(b)});
    }
    difficult.add_soft({pos(a)}, 1);
  }
  bool saw_model_limit   {false};
  bool saw_unknown_limit {false};
  bool saw_optimal       {false};
  for (std::uint64_t budget {1}; budget < 80; ++budget) {
    sat::maxsat_solver limited_solver {difficult};
    const auto         answer         {limited_solver.solve(budget)};
    saw_model_limit   = saw_model_limit || answer == sat::maxsat_status::satisfiable;
    saw_unknown_limit = saw_unknown_limit || answer == sat::maxsat_status::unknown;
    saw_optimal       = saw_optimal || answer == sat::maxsat_status::optimal;
  }
  EXPECT(saw_model_limit || saw_unknown_limit || saw_optimal);
}

TEST(maxsat_rejects_incremental_additions_after_solve)
{
  sat::maxsat_solver building;
  building.add_hard({pos(0)});
  building.add_soft({neg(0)}, 2);
  EXPECT(building.solve() == sat::maxsat_status::optimal);

  sat::maxsat_solver solver;
  EXPECT(solver.solve() == sat::maxsat_status::optimal);
  EXPECT_THROWS(solver.add_hard({pos(0)}), std::logic_error);
  EXPECT_THROWS(solver.add_soft({pos(0)}, 1), std::logic_error);
  sat::maxsat_options options;
  options.minimise_budget = 0;
  EXPECT_THROWS(sat::maxsat_solver {options}, std::invalid_argument);

  sat::wcnf formula;
  formula.add_soft({pos(0)}, 1);
  sat::maxsat_options trimmed_options;
  trimmed_options.trim = 0;
  sat::maxsat_solver trimmed {formula, trimmed_options};
  EXPECT(trimmed.solve() == sat::maxsat_status::optimal);
}

TEST(maxsat_detects_am1_cliques_and_respects_budget)
{
  sat::wcnf formula {4};
  for (std::uint32_t a {0}; a < 4; ++a) {
    for (std::uint32_t b {a + 1}; b < 4; ++b) {
      formula.add_hard({neg(a), neg(b)});
    }
    formula.add_soft({pos(a)}, 1);
  }

  sat::maxsat_options am1_off;
  am1_off.am1 = false;
  sat::maxsat_solver without_am1 {formula, am1_off};
  EXPECT(without_am1.solve() == sat::maxsat_status::optimal);
  EXPECT_EQ(without_am1.cost(), 3U);
  EXPECT_EQ(without_am1.stats().am1_constraints, 0U);
  EXPECT_EQ(without_am1.stats().am1_literals, 0U);

  sat::maxsat_options am1_on;
  am1_on.am1 = true;
  sat::maxsat_solver with_am1 {formula, am1_on};
  EXPECT(with_am1.solve() == sat::maxsat_status::optimal);
  EXPECT_EQ(with_am1.cost(), without_am1.cost());
  EXPECT(with_am1.stats().am1_constraints > 0U);
  EXPECT(with_am1.stats().am1_literals > 0U);

  sat::maxsat_options budgeted {am1_on};
  budgeted.am1_budget = 1;
  sat::maxsat_solver capped    {formula, budgeted};
  EXPECT(capped.solve() == sat::maxsat_status::optimal);
  EXPECT_EQ(capped.cost(), without_am1.cost());
}

TEST(maxsat_stratified_sat_then_unknown_paths)
{
  sat::wcnf formula;
  formula.add_soft({pos(0)}, 100);
  for (std::uint32_t v {1}; v <= 20; ++v) {
    formula.add_hard({neg(v)});
    formula.add_soft({pos(v)}, 1);
  }
  sat::maxsat_options options;
  options.am1            = false;
  options.stratification = true;
  options.exhaustion     = false;
  options.minimisation   = false;
  sat::maxsat_solver solver {formula, options};
  EXPECT(solver.solve(0) == sat::maxsat_status::unknown);
  const auto second         {solver.solve(2)};
  EXPECT(second == sat::maxsat_status::satisfiable || second == sat::maxsat_status::optimal
         || second == sat::maxsat_status::unknown);
  const auto third {solver.solve(0)};
  EXPECT(third == sat::maxsat_status::satisfiable || third == sat::maxsat_status::optimal
         || third == sat::maxsat_status::unknown);
  EXPECT(solver.solve() == sat::maxsat_status::optimal);
  EXPECT_EQ(solver.cost(), 20U);
}

TEST(maxsat_interrupts_after_core_processing)
{
  sat::wcnf formula;
  for (std::uint32_t a {0}; a < 3; ++a) {
    for (std::uint32_t b {a + 1}; b < 3; ++b) {
      formula.add_hard({neg(a), neg(b)});
    }
    formula.add_soft({pos(a)}, 1);
  }
  sat::maxsat_options options;
  options.am1            = false;
  options.stratification = false;
  options.exhaustion     = false;
  options.minimisation   = false;
  sat::maxsat_solver solver {formula, options};
  const auto         answer {solver.solve(1)};
  EXPECT(answer == sat::maxsat_status::unknown || answer == sat::maxsat_status::satisfiable
         || answer == sat::maxsat_status::optimal);
}

TEST(maxsat_am1_covers_conflict_budget_and_conflict_paths)
{
  sat::wcnf path;
  path.add_hard({neg(0), neg(1)});
  path.add_hard({neg(1), neg(2)});
  path.add_soft({pos(0)}, 3);
  path.add_soft({pos(1)}, 2);
  path.add_soft({pos(2)}, 1);
  sat::maxsat_options path_options;
  path_options.am1        = true;
  path_options.am1_budget = 0;
  sat::maxsat_solver path_solver {path, path_options};
  EXPECT(path_solver.solve() == sat::maxsat_status::optimal);

  sat::wcnf conflicting;
  conflicting.add_hard({neg(3)});
  conflicting.add_soft({pos(3)}, 7);
  conflicting.add_soft({pos(4)}, 1);
  sat::maxsat_options conflict_options;
  conflict_options.am1 = true;
  sat::maxsat_solver conflict_solver {conflicting, conflict_options};
  EXPECT(conflict_solver.solve() == sat::maxsat_status::optimal);
}

// No call goes past the budget, a core proved by its last conflict neither trimmed nor minimised.
TEST(maxsat_never_spends_more_than_its_budget)
{
  for (std::uint64_t budget {0}; budget < 60; ++budget) {
    sat::maxsat_solver solver {sat::wcnf {17}}; // a weighted vertex cover of a circulant graph
    for (std::uint32_t v {0}; v < 17; ++v) {
      solver.add_soft({neg(v)}, 3 + ((v * 5) % 7));
      for (const std::uint32_t step : {1U, 2U, 4U, 8U}) {
        solver.add_hard({pos(v), pos((v + step) % 17)});
      }
    }
    (void)solver.solve(budget);
    EXPECT(solver.stats().sat_conflicts <= budget);
  }
}

TEST(maxsat_budgeted_search_reaches_satisfiable_and_unknown_states)
{
  bool saw_unknown     {false};
  for (std::uint64_t seed {1}; seed <= 64 && !saw_unknown; ++seed) {
    const sat::cnf hard    {sat::random_k_cnf(16, 60, 3, seed)};
    sat::wcnf      formula {16};
    for (const sat::clause& c : hard.clauses()) {
      formula.add_hard(c);
    }
    for (std::uint32_t v {0}; v < 16; ++v) {
      formula.add_soft({pos(v)}, 1U + ((v + seed) % 7U));
    }
    sat::maxsat_options options;
    options.am1            = false;
    options.stratification = true;
    options.exhaustion     = false;
    options.minimisation   = false;
    sat::maxsat_solver solver {formula, options};
    const auto         first  {solver.solve(1)};
    saw_unknown     = saw_unknown || first == sat::maxsat_status::unknown;
    if (first != sat::maxsat_status::unsatisfiable) {
      const auto resumed {solver.solve()};
      EXPECT(resumed == sat::maxsat_status::optimal || resumed == sat::maxsat_status::unsatisfiable);
    }
  }
  EXPECT(saw_unknown);
}

TEST(maxsat_am1_cycle_triggers_heap_updates)
{
  sat::wcnf                                                    formula {6};
  const std::array<std::pair<std::uint32_t, std::uint32_t>, 6> edges   {
    std::pair {0U, 1U},
    std::pair {1U, 2U},
    std::pair {2U, 3U},
    std::pair {3U, 4U},
    std::pair {4U, 5U},
    std::pair {5U, 0U},
  };
  for (const auto& [a, b] : edges) {
    formula.add_hard({neg(a), neg(b)});
  }
  for (std::uint32_t v {0}; v < 6; ++v) {
    formula.add_soft({pos(v)}, 1);
  }
  sat::maxsat_options options;
  options.am1            = true;
  options.am1_budget     = 0;
  options.stratification = false;
  options.exhaustion     = false;
  options.minimisation   = false;
  sat::maxsat_solver solver {formula, options};
  EXPECT(solver.solve() == sat::maxsat_status::optimal);
  EXPECT_EQ(solver.cost(), 3U);
}

TEST(wcnf_read_write_and_errors)
{
  const sat::wcnf current {sat::parse_wcnf("c note\nh 1 -2 0\n18446744073709551615 -1 0\n")};
  EXPECT_EQ(current.num_vars(), 2U);
  EXPECT_EQ(current.hard().size(), 1U);
  EXPECT_EQ(current.soft().size(), 1U);
  EXPECT_EQ(current.soft()[0].weight, std::numeric_limits<std::uint64_t>::max());
  EXPECT(sat::parse_wcnf(sat::to_wcnf(current)) == current);
  const sat::wcnf declared {5};
  EXPECT_EQ(sat::parse_wcnf(sat::to_wcnf(declared)).num_vars(), 5U);

  const sat::wcnf old {sat::parse_wcnf("p wcnf 3 3 20\n20 1 0\n4 -2 0\n25 3 0\n")};
  EXPECT_EQ(old.hard().size(), 2U);
  EXPECT_EQ(old.soft().size(), 1U);
  EXPECT_THROWS((void)sat::parse_wcnf("1 1\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("0 1 0\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("-1 1 0\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("x 1 0\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("18446744073709551616 1 0\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("p wcnf 1 2 2\n2 1 0\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("p wcnf 1 1 0\n2 1 0\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("p wcnf -1 1 2\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("p wcnf 1 -1 2\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("p wcnf 1 1 2\n2 2 0\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("p wcnf 1 1 2\n2 0 1 0\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("h 1 0\np wcnf 1 1 2\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("p cnf 1 1\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("p cnf 1 1 2\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("p wcnf 1 0 2\np wcnf 1 0 2\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("1\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("h 2147483647 0\n"), std::invalid_argument);
  EXPECT_THROWS((void)sat::parse_wcnf("c variables -1\n"), std::invalid_argument);
  EXPECT_EQ(sat::parse_wcnf("p wcnf 1 0 2\nc variables 2\n").num_vars(), 1U);
  EXPECT_EQ(sat::parse_wcnf("h 1 0\nc variables 2\n").num_vars(), 1U);
  EXPECT_EQ(sat::parse_wcnf("c other 2\nh 1 0\n").num_vars(), 1U);
  EXPECT_EQ(sat::parse_wcnf("%\n").num_vars(), 0U);
  EXPECT_EQ(sat::parse_wcnf("h 1 0").num_vars(), 1U);
  EXPECT_THROWS((void)sat::parse_wcnf("p wcnf 1 1 2\n2 -2 0\n"), std::invalid_argument);
  EXPECT_EQ(sat::parse_wcnf("\n").num_vars(), 0U);
}

TEST(wcnf_value_validates_weights_variables_and_models)
{
  sat::wcnf formula;
  EXPECT_THROWS(formula.add_soft({pos(0)}, 0), std::invalid_argument);
  EXPECT_THROWS(formula.add_hard({literal {0xFFFFFFFFU}}), std::length_error);
  EXPECT_THROWS((void)sat::wcnf {sat::max_variables + 1}, std::length_error);
  formula.add_soft({pos(0)}, std::numeric_limits<std::uint64_t>::max());
  EXPECT_THROWS((void)sat::maxsat_cost(formula, {}), std::out_of_range);
  formula.add_soft({pos(1)}, std::numeric_limits<std::uint64_t>::max());
  sat::maxsat_solver overflow {formula};
  EXPECT_THROWS((void)overflow.solve(), std::overflow_error);
  EXPECT_THROWS((void)sat::maxsat_cost(formula, {false, false}), std::overflow_error);

  sat::wcnf duplicate;
  duplicate.add_soft({pos(0)}, std::numeric_limits<std::uint64_t>::max());
  duplicate.add_soft({pos(0)}, 1);
  EXPECT_THROWS((void)sat::maxsat_solver {duplicate}.solve(), std::overflow_error);
}

TEST(compile_time_checks_hold_at_run_time)
{
  EXPECT(small_optimum());
  EXPECT_EQ(round_trip_size(), 2U);
}

TEST(maxsat_am1_seeds_a_vertex_that_lost_a_neighbour)
{
  // Units 0..4 of weight 1 with the conflict graph of a triangle {0, 1, 2} and a path 2 - 3 - 4. Vertex 4 (degree 1)
  // seeds the clique {4, 3}; 2 loses its neighbour 3, so its heap entry of degree 3 is stale, and 0 then seeds the
  // triangle {0, 1, 2}.
  sat::wcnf formula;
  formula.add_hard({neg(0), neg(1)});
  formula.add_hard({neg(0), neg(2)});
  formula.add_hard({neg(1), neg(2)});
  formula.add_hard({neg(2), neg(3)});
  formula.add_hard({neg(3), neg(4)});
  for (std::uint32_t v {0}; v < 5; ++v) {
    formula.add_soft({pos(v)}, 1);
  }
  sat::maxsat_solver solver {formula};
  EXPECT(solver.solve() == sat::maxsat_status::optimal);
  EXPECT(solver.cost() == 3);
  EXPECT(solver.stats().am1_constraints == 2);
  EXPECT(solver.stats().am1_literals == 5);
}

TEST(maxsat_am1_grows_a_clique_by_increasing_degree)
{
  // Units 0..4 of weight 1, conflict edges 0-1, 0-2, 1-2, 1-3, 1-4, 2-3, 3-4 (degrees 2, 4, 3, 3, 2). Vertex 0 seeds a
  // clique and takes its neighbour 2 (degree 3) before 1 (degree 4): {0, 2, 1}, then {3, 4}. The largest independent
  // set has two vertices, so the optimum is 3, the bound the two cliques give.
  sat::wcnf formula;
  for (const auto& [a, b] : std::array<std::pair<std::uint32_t, std::uint32_t>, 7> {
    {{0, 1}, {0, 2}, {1, 2}, {1, 3}, {1, 4}, {2, 3}, {3, 4}}
  }) {
    formula.add_hard({neg(a), neg(b)});
  }
  for (std::uint32_t v {0}; v < 5; ++v) {
    formula.add_soft({pos(v)}, 1);
  }
  sat::maxsat_solver solver {formula};
  EXPECT(solver.solve() == sat::maxsat_status::optimal);
  EXPECT(solver.cost() == 3);
  EXPECT(solver.lower_bound() == 3);
  EXPECT(solver.stats().am1_constraints == 2);
  EXPECT(solver.stats().am1_literals == 5);
  EXPECT(solver.stats().cores == 0);
}

TEST(maxsat_minimisation_stops_at_the_tick_limit)
{
  // Softs s0 = 0 and s1 = 1 exclude each other: the first call finds the core {s0, s1} by one propagation. Variables 2
  // to 401 alternate (x_i != x_{i+1}), so every satisfiable probe propagates the whole chain, which costs more search
  // ticks than the call that found the core. With `minimise_ticks` 0 the limit is that call's ticks, and minimisation
  // stops after its first probe; with the default it tries both literals.
  sat::wcnf formula;
  formula.add_hard({neg(0), neg(1)});
  for (std::uint32_t v {2}; v < 401; ++v) {
    formula.add_hard({pos(v), pos(v + 1)});
    formula.add_hard({neg(v), neg(v + 1)});
  }
  formula.add_soft({pos(0)}, 1);
  formula.add_soft({pos(1)}, 1);
  sat::maxsat_options options;
  options.am1        = false;
  options.trim       = 0;
  options.exhaustion = false;
  sat::maxsat_solver full {formula, options};
  EXPECT(full.solve() == sat::maxsat_status::optimal);
  EXPECT(full.cost() == 1);
  options.minimise_ticks = 0;
  sat::maxsat_solver capped {formula, options};
  EXPECT(capped.solve() == sat::maxsat_status::optimal);
  EXPECT(capped.cost() == 1);
  EXPECT(capped.stats().cores == 1);
  EXPECT(capped.stats().sat_calls + 1 == full.stats().sat_calls);
}

TEST(maxsat_am1_runs_again_at_each_stratum)
{
  // Heavy units x = 0 and y = 1 (weight 4) above light units a = 2, b = 3, c = 4 (weight 1, 3 in all), with hard
  // clauses -x | -c and -a | -b. The heavy stratum's detection sees x imply -c, an entry outside the stratum. Its
  // model hardens x and y; the light stratum's detection then finds the clique {a, b}, and c (false at the root) gives
  // one core: optimum 2.
  sat::wcnf formula;
  formula.add_hard({neg(0), neg(4)});
  formula.add_hard({neg(2), neg(3)});
  formula.add_soft({pos(0)}, 4);
  formula.add_soft({pos(1)}, 4);
  for (std::uint32_t v {2}; v < 5; ++v) {
    formula.add_soft({pos(v)}, 1);
  }
  sat::maxsat_solver solver {formula};
  EXPECT(solver.solve() == sat::maxsat_status::optimal);
  EXPECT(solver.cost() == 2);
  EXPECT(solver.stats().am1_constraints == 1);
  EXPECT(solver.stats().am1_literals == 2);
  EXPECT(solver.stats().hardened >= 2);
  EXPECT(solver.stats().strata >= 2);
}

TEST(maxsat_budget_sweep_stops_in_every_phase)
{
  // Pigeon p needs a hole only when the soft unit s_p holds: 6 pigeons, 4 holes, optimum 2. The first core holds every
  // s_p and needs a pigeonhole refutation; its exhaustion ("at most one s_p false") is a pigeonhole refutation again.
  // A heavy free unit gives a model at the top stratum first. Sweeping the conflict budget up to what the complete
  // solve spends interrupts every phase, with a model known.
  constexpr std::uint32_t pigeons {6};
  constexpr std::uint32_t holes   {4};
  const auto              at      = [](std::uint32_t pigeon,
                                       std::uint32_t hole) { return 1U + pigeons + (pigeon * holes) + hole; };
  sat::wcnf               formula;
  for (std::uint32_t p {0}; p < pigeons; ++p) {
    sat::clause some_hole {neg(1U + p)};
    for (std::uint32_t h {0}; h < holes; ++h) {
      some_hole.push_back(pos(at(p, h)));
    }
    formula.add_hard(some_hole);
    formula.add_soft({pos(1U + p)}, 1);
  }
  for (std::uint32_t h {0}; h < holes; ++h) {
    for (std::uint32_t p {0}; p < pigeons; ++p) {
      for (std::uint32_t q {p + 1}; q < pigeons; ++q) {
        formula.add_hard({neg(at(p, h)), neg(at(q, h))});
      }
    }
  }
  formula.add_soft({pos(0)}, 100);
  sat::maxsat_options options;
  options.am1  = false;
  options.trim = 0;
  sat::maxsat_solver complete {formula, options};
  EXPECT(complete.solve() == sat::maxsat_status::optimal);
  EXPECT(complete.cost() == 2);
  const std::uint64_t spent           {complete.stats().sat_conflicts};
  bool                saw_satisfiable {false};
  for (std::uint64_t budget {1}; budget <= spent; ++budget) {
    sat::maxsat_solver solver {formula, options};
    const auto         answer {solver.solve(budget)};
    EXPECT(answer != sat::maxsat_status::unsatisfiable);
    if (answer == sat::maxsat_status::satisfiable) {
      saw_satisfiable = true;
      EXPECT(solver.cost() >= 2 && solver.lower_bound() <= 2);
    }
  }
  EXPECT(saw_satisfiable);

  // Without minimisation the first core keeps all six s_p, and exhaustion has a pigeonhole refutation to make.
  options.minimisation = false;
  sat::maxsat_solver unminimised {formula, options};
  EXPECT(unminimised.solve() == sat::maxsat_status::optimal);
  EXPECT(unminimised.cost() == 2);
  EXPECT(unminimised.stats().exhaustion_steps >= 1);
  const std::uint64_t unminimised_spent {unminimised.stats().sat_conflicts};
  for (std::uint64_t budget {1}; budget <= unminimised_spent; ++budget) {
    sat::maxsat_solver solver {formula, options};
    EXPECT(solver.solve(budget) != sat::maxsat_status::unsatisfiable);
  }
}

TEST(maxsat_probe_refuting_the_hard_clauses_proves_unsatisfiability)
{
  // The hard clauses hold a pigeonhole formula (4 pigeons, 3 holes) that only search refutes, and exclude the soft
  // units a, b together: the first core {a, b} comes from the assumptions alone, and the minimisation probe {b}
  // (or the trimming call) is the first search, which ends in a root-level conflict and an empty core.
  constexpr std::uint32_t pigeons {4};
  constexpr std::uint32_t holes   {3};
  const auto              at      = [](std::uint32_t pigeon,
                                       std::uint32_t hole) { return 2U + (pigeon * holes) + hole; };
  sat::wcnf               formula;
  formula.add_hard({neg(0), neg(1)});
  for (std::uint32_t p {0}; p < pigeons; ++p) {
    sat::clause some_hole;
    for (std::uint32_t h {0}; h < holes; ++h) {
      some_hole.push_back(pos(at(p, h)));
    }
    formula.add_hard(some_hole);
  }
  for (std::uint32_t h {0}; h < holes; ++h) {
    for (std::uint32_t p {0}; p < pigeons; ++p) {
      for (std::uint32_t q {p + 1}; q < pigeons; ++q) {
        formula.add_hard({neg(at(p, h)), neg(at(q, h))});
      }
    }
  }
  formula.add_soft({pos(0)}, 1);
  formula.add_soft({pos(1)}, 1);
  for (const bool minimise : {true, false}) {
    for (const std::size_t trim : {std::size_t {0}, std::size_t {5}}) {
      sat::maxsat_options options;
      options.am1          = false;
      options.minimisation = minimise;
      options.trim         = trim;
      sat::maxsat_solver solver {formula, options};
      EXPECT(solver.solve() == sat::maxsat_status::unsatisfiable);
      EXPECT(solver.model().empty());
    }
  }
}

TEST(maxsat_hard_pb_and_offered_models)
{
  using term = std::pair<std::uint64_t, sat::literal>;
  const std::array<term, 3> terms {term {2U, sat::literal::positive(0)}, term {1U, sat::literal::positive(1)},
                                   term {1U, sat::literal::positive(2)}};
  // 2 x0 + x1 + x2 >= 2, each variable costing 1 when true: the optimum is x0 alone, cost 1.
  sat::maxsat_solver solver {sat::wcnf {3}};
  solver.add_hard_pb(terms, 2U);
  for (std::uint32_t v {0}; v < 3U; ++v) {
    solver.add_soft({sat::literal::negative(v)}, 1U);
  }
  EXPECT_THROWS(solver.offer_model(std::vector<bool> {true}), std::out_of_range);
  // Offered before solving: the solver starts, keeps the model as its upper bound, then refuses additions.
  solver.offer_model(std::vector<bool> {false, true, true});
  EXPECT_EQ(solver.cost(), 2U);
  EXPECT_THROWS(solver.add_hard_pb(terms, 1U), std::logic_error);
  solver.offer_model(std::vector<bool> {true, true, true}); // worse: ignored
  EXPECT_EQ(solver.cost(), 2U);
  EXPECT(solver.solve() == sat::maxsat_status::optimal);
  EXPECT_EQ(solver.cost(), 1U);
  solver.offer_model(std::vector<bool> {false, true, true}); // after the proof: ignored
  EXPECT_EQ(solver.cost(), 1U);
  // A hard constraint false at once makes the formula unsatisfiable.
  sat::maxsat_solver never {sat::wcnf {3}};
  never.add_hard_pb(terms, 5U);
  never.add_soft({sat::literal::negative(0)}, 1U);
  EXPECT(never.solve() == sat::maxsat_status::unsatisfiable);
  never.offer_model(std::vector<bool> {true, true, true}); // after the refutation: ignored
  EXPECT(never.model().empty());
}
