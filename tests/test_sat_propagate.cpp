// logical::sat::solver::propagate: root implications, conflicts, and solver state preservation.
#include <cstdint>
#include <stdexcept>
#include <array>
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
} // namespace

TEST(propagate_collects_root_implications_in_trail_order)
{
  sat::solver solver;
  EXPECT(solver.add_clause({neg(0), pos(1)}));
  EXPECT(solver.add_clause({neg(1), pos(2)}));
  EXPECT(solver.add_clause({neg(2), pos(3)}));

  std::vector<literal>         implied;
  const std::array<literal, 1> assumptions {pos(0)};
  EXPECT(solver.propagate(assumptions, implied));
  EXPECT_EQ(implied.size(), 4U);
  EXPECT(implied[0] == pos(0));
  EXPECT(implied[1] == pos(1));
  EXPECT(implied[2] == pos(2));
  EXPECT(implied[3] == pos(3));
}

TEST(propagate_reports_conflicts_for_root_false_assumptions)
{
  sat::solver solver;
  EXPECT(solver.add_clause({pos(0)}));
  std::vector<literal>         implied;
  const std::array<literal, 1> false_assumption {neg(0)};
  EXPECT(!solver.propagate(false_assumption, implied));
  const std::array<literal, 1> true_assumption  {pos(0)};
  EXPECT(solver.propagate(true_assumption, implied));
  EXPECT(implied.empty());
}

TEST(propagate_leaves_solver_state_usable_and_unchanged)
{
  sat::solver solver;
  EXPECT(solver.add_clause({pos(0), pos(1)}));
  EXPECT(solver.add_clause({neg(0), pos(2)}));
  EXPECT(solver.add_clause({neg(1), pos(2)}));

  sat::solver baseline;
  EXPECT(baseline.add_clause({pos(0), pos(1)}));
  EXPECT(baseline.add_clause({neg(0), pos(2)}));
  EXPECT(baseline.add_clause({neg(1), pos(2)}));

  std::vector<literal>         implied;
  const std::array<literal, 1> a0 {pos(0)};
  EXPECT(solver.propagate(a0, implied));
  const std::array<literal, 1> a1 {pos(1)};
  EXPECT(solver.propagate(a1, implied));

  EXPECT(solver.solve() == baseline.solve());
  EXPECT_EQ(solver.model(), baseline.model());

  EXPECT_EQ(solver.add_clause({neg(2)}), baseline.add_clause({neg(2)}));
  EXPECT(solver.solve() == baseline.solve());
  EXPECT_EQ(solver.model(), baseline.model());
}

TEST(propagate_validates_assumption_literals)
{
  sat::solver                  solver;
  std::vector<literal>         implied;
  const std::array<literal, 1> new_var_assumption {pos(2)};
  EXPECT(solver.propagate(new_var_assumption, implied)); // an unknown variable is declared, as by solve
  EXPECT(implied == std::vector<literal> {pos(2)});
  EXPECT(solver.num_vars() == 3U);
  const std::array<literal, 1> invalid_assumption {literal {0xFFFFFFFEU}};
  EXPECT_THROWS((void)solver.propagate(invalid_assumption, implied), std::length_error);

  EXPECT(solver.add_clause({pos(0), pos(1)}));
  const std::array<literal, 2> contradictory {pos(0), neg(0)};
  EXPECT(!solver.propagate(contradictory, implied));

  sat::solver propagated_conflict;
  EXPECT(propagated_conflict.add_clause({neg(0), pos(1)}));
  EXPECT(propagated_conflict.add_clause({neg(0), neg(1)}));
  const std::array<literal, 1> conflict_assumption {pos(0)};
  EXPECT(!propagated_conflict.propagate(conflict_assumption, implied));
}

TEST(propagate_fails_on_unsatisfiable_clauses)
{
  sat::solver solver;
  EXPECT(solver.add_clause({pos(0)}));
  EXPECT(!solver.add_clause({neg(0)}));
  std::vector<literal>         implied;
  const std::array<literal, 1> assumption {pos(1)};
  EXPECT(!solver.propagate(assumption, implied));
}

TEST(propagate_maps_assumptions_through_preprocessing)
{
  // 0 <=> 1 is found by preprocessing on the first solve; afterwards both literals are assumed through their
  // representative, and a later unit on 2 makes either of them fail.
  sat::solver solver;
  EXPECT(solver.add_clause({neg(0), pos(1)}));
  EXPECT(solver.add_clause({neg(1), pos(0)}));
  EXPECT(solver.add_clause({neg(1), pos(2)}));
  EXPECT(solver.add_clause({pos(2), pos(3), pos(4)}));
  EXPECT(solver.add_clause({neg(3), neg(4), pos(0)}));
  EXPECT(solver.solve() == sat::status::satisfiable);
  std::vector<literal>         implied;
  const std::array<literal, 1> zero {pos(0)};
  const std::array<literal, 1> one  {pos(1)};
  EXPECT(solver.propagate(zero, implied));
  EXPECT(!implied.empty());
  EXPECT(solver.propagate(one, implied));
  EXPECT(!implied.empty());
  EXPECT(solver.add_clause({neg(2)}));
  EXPECT(!solver.propagate(zero, implied));
  EXPECT(!solver.propagate(one, implied));
  EXPECT(solver.solve() == sat::status::satisfiable);
  EXPECT(!solver.model()[0] && !solver.model()[1] && !solver.model()[2]);
}
