// Weighted partial MaxSAT: OLL cores, weight splitting, WCNF formats, model costs, limits and constexpr solving.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <thread>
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
           && solver.model().at(0) && !solver.model().at(1) && solver.stats().cores > 0;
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
  for (std::uint64_t budget {1}; budget <= 8; ++budget) {
    sat::maxsat_solver probe  {plateau, plateau_options};
    const auto         answer {probe.solve(budget)};
    saw_limited = saw_limited || answer == sat::maxsat_status::satisfiable || answer == sat::maxsat_status::unknown;
  }
  EXPECT(saw_limited);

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
  for (std::uint64_t budget {1}; budget < 80; ++budget) {
    sat::maxsat_solver limited_solver {difficult};
    const auto         answer         {limited_solver.solve(budget)};
    saw_model_limit   = saw_model_limit || answer == sat::maxsat_status::satisfiable;
    saw_unknown_limit = saw_unknown_limit || answer == sat::maxsat_status::unknown;
  }
  EXPECT(saw_model_limit || saw_unknown_limit);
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
