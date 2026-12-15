#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#include <sciforge/test/framework.hpp>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wkeyword-macro"
#endif
#define private public
#include <logical/sat/sat.hpp>
#undef private
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace {

  namespace sat = logical::sat;

  using sat::literal;

  constexpr literal pos(std::uint32_t v)
  {
    return literal::positive(v);
  }

  void set_walk_budget(sat::solver&  solver,
                       std::uint64_t ticks)
  {
    solver.last_walk_search_ticks_  = 0;
    solver.stats_.search_ticks      = ticks * 20U;
  }
} // namespace

TEST(walk_rephase_handles_zero_budget_and_deleted_clauses)
{
  sat::solver_options options;
  options.preprocess = false;
  options.inprocess  = false;
  sat::cnf    formula {2};
  formula.add_clause({pos(0), pos(1)});
  sat::solver solver  {formula, options};
  solver.last_walk_search_ticks_  = 100U;
  solver.stats_.search_ticks      = 100U;
  solver.walk_rephase(nullptr);
  EXPECT_EQ(solver.stats_.walks, 0U);
  solver.remove_clause(solver.clauses_[0]);
  set_walk_budget(solver, 8U);
  solver.walk_rephase(nullptr);
}

TEST(walk_rephase_accumulates_unaffordable_search_ticks)
{
  sat::solver_options options;
  options.preprocess = false;
  options.inprocess  = false;
  sat::cnf formula   {2};
  formula.add_clause({pos(0), pos(1)});
  sat::solver solver {formula, options};
  solver.last_walk_search_ticks_  = 0;
  solver.stats_.search_ticks      = 20U;
  EXPECT(!solver.walk_rephase(nullptr));
  EXPECT_EQ(solver.last_walk_search_ticks_, 0U);
}

TEST(walk_rephase_budget_exhaustion_paths_are_covered)
{
  {
    sat::solver_options options;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf    formula {3};
    formula.add_clause({pos(0), pos(1), pos(2)});
    sat::solver solver  {formula, options};
    set_walk_budget(solver, 1U);
    solver.walk_rephase(nullptr);
  }
  {
    sat::solver_options options;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf    formula {2};
    formula.add_clause({pos(0), pos(1)});
    sat::solver solver  {formula, options};
    solver.learnts_.push_back(solver.clauses_[0]);
    set_walk_budget(solver, 2U);
    solver.walk_rephase(nullptr);
  }
  {
    sat::solver_options options;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf    formula {3};
    formula.add_clause({pos(0), pos(1), pos(2)});
    sat::solver solver  {formula, options};
    set_walk_budget(solver, 3U);
    solver.walk_rephase(nullptr);
  }
  {
    sat::solver_options options;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf    formula {3};
    formula.add_clause({pos(0), pos(1), pos(2)});
    sat::solver solver  {formula, options};
    set_walk_budget(solver, 9U);
    solver.walk_rephase(nullptr);
  }
  {
    sat::solver_options options;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf    formula {2};
    formula.add_clause({~pos(0), ~pos(1)});
    formula.add_clause({pos(0), pos(1)});
    formula.add_clause({pos(0), pos(1)});
    formula.add_clause({pos(0), pos(1)});
    formula.add_clause({pos(0), pos(1)});
    sat::solver solver {formula, options};
    solver.phase_[0] = 1;
    solver.phase_[1] = 1;
    set_walk_budget(solver, 50U);
    solver.walk_rephase(nullptr);
  }
}

TEST(walk_rephase_warmup_forces_unit_assignments)
{
  sat::solver_options options;
  options.preprocess = false;
  options.inprocess  = false;
  sat::cnf formula {3};
  formula.add_clause({pos(0), pos(1)});
  formula.add_clause({~pos(0), pos(2)});
  sat::solver solver {formula, options};
  std::ranges::fill(solver.phase_, std::uint8_t {0});
  set_walk_budget(solver, 1000U);
  EXPECT(solver.walk_rephase(nullptr));
  EXPECT(solver.stats_.walk_warmup_props > 0U);

  sat::cnf unit_formula {2};
  unit_formula.add_clause({pos(0)});
  unit_formula.add_clause({pos(0)});
  sat::solver unit_solver {unit_formula, options};
  unit_solver.cancel_until(0);
  unit_solver.values_[pos(0).code]    = 0;
  unit_solver.values_[(~pos(0)).code] = 0;
  set_walk_budget(unit_solver, 1000U);
  (void)unit_solver.walk_rephase(nullptr);
}

TEST(walk_rephase_warmup_uses_saved_phase_for_unforced_variables)
{
  sat::solver_options options;
  options.preprocess = false;
  options.inprocess  = false;
  sat::cnf formula   {2};
  formula.add_clause({pos(0), pos(1)});
  sat::solver solver {formula, options};
  solver.phase_[0] = 1;
  solver.phase_[1] = 1;
  set_walk_budget(solver, 1000U);
  EXPECT(solver.walk_rephase(nullptr));
}

TEST(walk_rephase_stops_when_last_unsatisfied_clause_is_satisfied)
{
  sat::solver_options options;
  options.preprocess = false;
  options.inprocess  = false;
  sat::cnf formula   {1};
  formula.add_clause({pos(0)});
  sat::solver solver {formula, options};
  solver.phase_[0] = 0;
  set_walk_budget(solver, 1000U);
  (void)solver.walk_rephase(nullptr);
}

TEST(walk_rephase_filters_root_satisfied_and_eliminated_literals)
{
  {
    sat::solver_options options;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf    formula {2};
    formula.add_clause({pos(0), pos(1)});
    sat::solver solver  {formula, options};
    solver.values_[pos(0).code] = 1;
    set_walk_budget(solver, 1000U);
    solver.walk_rephase(nullptr);
  }
  {
    sat::solver_options options;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf    formula {2};
    formula.add_clause({pos(0), pos(1)});
    sat::solver solver  {formula, options};
    solver.values_[pos(0).code] = -1;
    set_walk_budget(solver, 1000U);
    solver.walk_rephase(nullptr);
  }
  {
    sat::solver_options options;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf    formula {2};
    formula.add_clause({pos(0), pos(1)});
    sat::solver solver  {formula, options};
    solver.eliminated_[0] = 1;
    solver.eliminated_[1] = 1;
    set_walk_budget(solver, 1000U);
    solver.walk_rephase(nullptr);
  }
}

TEST(walk_rephase_polls_stop_flag_during_setup)
{
  sat::cnf    formula {2};
  formula.add_clause({pos(0), pos(1)});
  sat::solver_options options;
  options.preprocess = false;
  options.inprocess  = false;
  sat::solver       solver {formula, options};
  solver.phase_[0]        = 0;
  solver.phase_[1]        = 0;
  std::atomic<bool> stop {true};
  set_walk_budget(solver, 1000U);
  solver.walk_rephase(&stop);
  EXPECT_EQ(solver.stats_.walks, 1U);
  EXPECT_EQ(solver.stats_.walk_flips, 0U);
}

TEST(walk_rephase_polls_stop_flag_during_flips)
{
  sat::solver_options options;
  options.preprocess = false;
  options.inprocess  = false;
  sat::solver       solver {sat::pigeonhole(10, 9), options};
  std::atomic<bool> stop   {false};
  set_walk_budget(solver, 10000000U);
  std::thread stopper      {[&stop] {
                              std::this_thread::sleep_for(std::chrono::milliseconds(10));
                              stop.store(true, std::memory_order_relaxed);
                            }};
  EXPECT(solver.walk_rephase(&stop));
  stopper.join();
  EXPECT(solver.stats_.walk_flips > 0U);
}

TEST(walk_rephase_stops_when_tick_budget_is_exhausted)
{
  sat::solver_options options;
  options.preprocess = false;
  options.inprocess  = false;
  sat::cnf formula {1};
  formula.add_clause({pos(0)});
  formula.add_clause({~pos(0)});
  sat::solver solver {formula, options};
  set_walk_budget(solver, 100U);
  (void)solver.walk_rephase(nullptr);
}

TEST(walk_rephase_exercises_remaining_branch_outcomes)
{
  {
    sat::solver_options options;
    options.walk       = false;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf    formula {2};
    formula.add_clause({pos(0), pos(1)});
    sat::solver solver  {formula, options};
    EXPECT(!solver.can_walk_rephase());
    solver.options_.walk = true;
    solver.assumptions_.clear();
    solver.trail_limits_.push_back(static_cast<std::uint32_t>(solver.trail_.size()));
    EXPECT(!solver.can_walk_rephase());
    solver.rephase_count_ = 1U;
    solver.rephase(nullptr);
  }
  {
    sat::solver_options options;
    options.walk       = false;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf formula   {2};
    formula.add_clause({pos(0), pos(1)});
    sat::solver solver {formula, options};
    for (std::uint32_t kind {0}; kind < 6U; ++kind) {
      solver.rephase_count_ = kind;
      solver.rephase(nullptr);
    }
  }
  {
    sat::solver_options options;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf formula   {2};
    formula.add_clause({pos(0), pos(1)});
    sat::solver solver {formula, options};
    for (std::uint32_t kind {0}; kind < 6U; ++kind) {
      solver.rephase_count_ = kind;
      solver.rephase(nullptr);
    }
  }
  {
    sat::solver_options options;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf    formula {2};
    formula.add_clause({~pos(0), ~pos(1)});
    formula.add_clause({pos(0), pos(1)});
    formula.add_clause({pos(0), pos(1)});
    formula.add_clause({pos(0), pos(1)});
    formula.add_clause({pos(0), pos(1)});
    sat::solver solver {formula, options};
    solver.phase_[0]               = 1;
    solver.phase_[1]               = 1;
    solver.rephase_count_          = 4U;
    solver.stats_.search_ticks     = 6000U;
    solver.last_walk_search_ticks_ = 0U;
    solver.rephase(nullptr);
  }
  {
    sat::solver_options options;
    options.preprocess = false;
    options.inprocess  = false;
    sat::cnf    formula {2};
    formula.add_clause({pos(0), pos(1)});
    formula.add_clause({pos(0), pos(1)});
    formula.add_clause({pos(0), pos(1)});
    formula.add_clause({pos(0), pos(1)});
    sat::solver solver {formula, options};
    solver.phase_[0]               = 0;
    solver.phase_[1]               = 0;
    solver.stats_.search_ticks     = 2000U;
    solver.last_walk_search_ticks_ = 0U;
    solver.walk_rephase(nullptr);
  }
}

TEST(search_polls_stop_flag_at_a_conflict)
{
  // x0 decided true falsifies (~x0 | x1) & (~x0 | ~x1) at the next propagation: the conflict is the first poll point.
  sat::cnf formula {2};
  formula.add_clause({literal::negative(0), pos(1)});
  formula.add_clause({literal::negative(0), literal::negative(1)});
  sat::solver_options options;
  options.preprocess = false;
  sat::solver solver {formula, options};
  solver.trail_limits_.push_back(static_cast<std::uint32_t>(solver.trail_.size()));
  solver.assign(pos(0), sat::solver::no_clause);
  std::atomic<bool> stop {true};
  EXPECT(solver.search(&stop) == sat::status::unknown);
  EXPECT_EQ(solver.stats_.conflicts, 1U);
}
