// Answer-set enumeration, stopping, holds, completion and loop nogoods for logical::asp.
#include <atomic>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <logical/asp/asp.hpp>
#include <sciforge/test/framework.hpp>

using logical::asp::answer_set_solver;
using logical::asp::ground;
using logical::asp::program;
using logical::sat::status;

namespace {
  constexpr bool compile_time_answer()
  {
    answer_set_solver s {ground(program {"a :- not b. b :- not a. #show."})};
    return s.next() == status::satisfiable && s.answer().empty() && s.next() == status::satisfiable
           && s.next() == status::unsatisfiable;
  }

  static_assert(compile_time_answer());
} // namespace

TEST(asp_solver_models_answers_holds_and_stats)
{
  const auto g {ground(program {"a :- not b. b :- not a. #show a/0."})};
  EXPECT(!g.inconsistent());
  EXPECT_EQ(g.atom_count(), 2U);
  answer_set_solver solver {g};
  EXPECT(solver.tight());
  EXPECT_EQ(solver.next(), status::satisfiable);
  const bool has_a {solver.holds(0) || solver.holds(1)};
  EXPECT_THROWS((void)solver.holds(2), std::out_of_range);
  EXPECT(has_a);
  EXPECT(solver.answer().size() <= 1U);
  EXPECT(solver.answer().empty() || solver.answer().front() == "a");
  EXPECT_EQ(solver.next(), status::satisfiable);
  EXPECT_EQ(solver.stats().answers, 2U);
  EXPECT_EQ(solver.stats().models, 2U);
  EXPECT_EQ(solver.stats().loop_nogoods, 0U);
  EXPECT_EQ(solver.next(), status::unsatisfiable);
  EXPECT_EQ(solver.next(), status::unsatisfiable);
}

TEST(asp_solver_empty_facts_inconsistent_and_stop)
{
  answer_set_solver empty {ground(program {""})};
  EXPECT(empty.tight());
  EXPECT_EQ(empty.next(), status::satisfiable);
  EXPECT(empty.answer().empty());
  EXPECT_EQ(empty.next(), status::unsatisfiable);
  EXPECT_EQ(empty.stats().answers, 1U);

  answer_set_solver fact {ground(program {"fact. shown(1). #show shown/1."})};
  EXPECT_EQ(fact.next(), status::satisfiable);
  EXPECT_EQ(fact.answer(), std::vector<std::string> {"shown(1)"});
  EXPECT_EQ(fact.next(), status::unsatisfiable);

  answer_set_solver inconsistent {ground(program {"a. :- a."})};
  EXPECT_EQ(inconsistent.next(), status::unsatisfiable);
  EXPECT_EQ(inconsistent.stats().answers, 0U);

  std::atomic<bool> stopped   {true};
  answer_set_solver stoppable {ground(program {"a :- not b. b :- not a."})};
  EXPECT_EQ(stoppable.next(&stopped), status::unknown);
  stopped.store(false);
  EXPECT_EQ(stoppable.next(&stopped), status::satisfiable);

  // A conflict budget: none at all, then too small for the pigeonhole's proof, which later calls carry on.
  answer_set_solver holes {ground(program {"p(1..7). h(1..6). 1 {in(P, H) : h(H)} 1 :- p(P). :- in(P, H), in(Q, H), P < Q."})};
  EXPECT_EQ(holes.next(nullptr, 0), status::unknown);
  EXPECT_EQ(holes.next(nullptr, 10), status::unknown);
  EXPECT_EQ(holes.sat_statistics().conflicts, 10U);
  status last {status::unknown};
  for (int k {0}; k < 1000 && last == status::unknown; ++k) {
    last = holes.next(nullptr, 10);
  }
  EXPECT_EQ(last, status::unsatisfiable);
}

TEST(asp_solver_head_cycle_free_disjunction)
{
  const auto        g      {ground(program {"a ; b ; c :- not d. d :- not a, not b, not c. #show."})};
  answer_set_solver solver {g};
  std::size_t       count  {0};
  while (solver.next() == status::satisfiable) {
    ++count;
    EXPECT(solver.answer().empty());
  }
  EXPECT_EQ(count, 4U);
  EXPECT(solver.stats().models >= solver.stats().answers);
}

TEST(asp_solver_loop_nogoods_in_multiple_components)
{
  answer_set_solver solver {ground(program {R"(
    a :- b. b :- a. a :- not x. x :- not a.
    c :- d. d :- c. c :- not y. y :- not c.
    #show a/0. #show b/0. #show c/0. #show d/0. #show x/0. #show y/0.
  )"})};
  EXPECT(!solver.tight());
  std::size_t count        {0};
  while (solver.next() == status::satisfiable) {
    ++count;
  }
  EXPECT_EQ(count, 4U);
  EXPECT(solver.stats().models >= 4U);

  answer_set_solver rejected {ground(program {"a :- b. b :- a. :- not a. #show a/0."})};
  EXPECT_EQ(rejected.next(), status::unsatisfiable);
  EXPECT_EQ(rejected.stats().answers, 0U);

  answer_set_solver two_parts {ground(program {
      "a :- b. b :- a. c :- d. d :- c. :- not a. :- not c. #show."})};
  EXPECT_EQ(two_parts.next(), status::unsatisfiable);
}

TEST(asp_solver_reuses_bodies_and_rejects_non_hcf)
{
  answer_set_solver solver {ground(program {R"(
    x :- a, b. y :- b, a. :- a, b, not z.
    a :- not na. na :- not a. b :- not nb. nb :- not b.
    z :- a.
  )"})};
  std::size_t       count  {0};
  while (solver.next() == status::satisfiable) {
    ++count;
  }
  EXPECT_EQ(count, 4U);

  EXPECT_THROWS((void)answer_set_solver {ground(program {"a ; b. a :- b. b :- a."})}, std::invalid_argument);
}
