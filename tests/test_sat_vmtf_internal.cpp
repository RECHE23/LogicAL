// Internal tests of the VMTF queue: corner cases a search reaches only rarely.

#include <cstdint>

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

  sat::solver focused_vmtf_solver()
  {
    sat::solver_options options;
    options.vmtf  = true;
    options.modes = true;
    sat::solver solver {options};
    for (int k {0}; k < 3; ++k) {
      static_cast<void>(solver.new_var());
    }
    return solver;
  }
} // namespace

TEST(vmtf_moving_the_queue_head_under_the_search_index)
{
  // Variables 0, 1, 2 are enqueued in that order: 0 heads the queue. With the search index on the head, moving the
  // head to the back leaves the index on it (it now carries the newest stamp, so it is still a valid start).
  sat::solver solver {focused_vmtf_solver()};
  EXPECT_EQ(solver.vmtf_first_, 0U);
  solver.vmtf_update_search(0);
  solver.vmtf_move_to_front(0);
  EXPECT_EQ(solver.vmtf_last_, 0U);
  EXPECT_EQ(solver.vmtf_first_, 1U);
  EXPECT_EQ(solver.vmtf_search_idx_, 0U);
  EXPECT_EQ(solver.vmtf_last_branchable(), 0U);
}

TEST(vmtf_trail_reuse_keeps_every_level_when_nothing_is_left_to_decide)
{
  sat::solver solver {focused_vmtf_solver()};
  EXPECT(solver.focused_mode_uses_vmtf());
  for (std::uint32_t v {0}; v < 3; ++v) {
    solver.trail_limits_.push_back(static_cast<std::uint32_t>(solver.trail_.size()));
    solver.assign(sat::literal::positive(v), sat::solver::no_clause);
  }
  EXPECT_EQ(solver.vmtf_last_branchable(), sat::solver::no_var);
  EXPECT_EQ(solver.reuse_level(), solver.decision_level());
}
