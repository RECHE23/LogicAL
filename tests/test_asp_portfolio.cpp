// Tests of `minimise_race`: the linear and the core-guided optimisation raced on two threads.
#include <cstdint>
#include <string_view>
#include <vector>

#include <sciforge/test/framework.hpp>
#include <logical/asp/asp.hpp>

namespace {
  namespace asp = logical::asp;
  namespace sat = logical::sat;

  [[nodiscard]] asp::answer_set_solver ground(std::string_view text)
  {
    return asp::answer_set_solver {asp::ground(asp::program {text})};
  }

  // Seven pigeons, six holes: one pigeon unplaced at best, the linear search's first answer set already optimal.
  constexpr std::string_view pigeons {
    "p(1..7). h(1..6). { at(P,H) : h(H) } 1 :- p(P). :- h(H), 2 { at(P,H) : p(P) }. placed(P) :- at(P,_). "
    ":~ p(P), not placed(P). [1,P]"};

  // Nine pigeons, eight holes, an unplaced pigeon costing its number and each placement 1: the optimum, 9, is one
  // placement short of all and pigeon 1 unplaced; the core-guided search's first bound is already it, while the
  // linear search's first answer sets cost far more.
  constexpr std::string_view weighted_pigeons {
    "p(1..9). h(1..8). { at(P,H) : h(H) } 1 :- p(P). :- h(H), 2 { at(P,H) : p(P) }. placed(P) :- at(P,_). "
    ":~ p(P), not placed(P). [P,P] :~ at(P,H). [1@0,P,H]"};
} // namespace

TEST(asp_race_finds_the_optimum)
{
  const asp::raced_optimum best {asp::minimise_race(ground(weighted_pigeons))};
  EXPECT(best.status == sat::status::satisfiable);
  EXPECT(best.solver.optimal());
  EXPECT(best.solver.costs() == std::vector<std::int64_t> {9});

  const asp::raced_optimum none {asp::minimise_race(ground("a. :- a. #minimize { 1 : a }."))};
  EXPECT(none.status == sat::status::unsatisfiable);

  // Without an objective: an answer set, at once.
  const asp::raced_optimum any {asp::minimise_race(ground("{ a; b }. :- not a, not b."))};
  EXPECT(any.status == sat::status::satisfiable);
  EXPECT(any.solver.costs().empty());
}

TEST(asp_race_reports_the_cheaper_unfinished_search)
{
  // Budgets too small for either: the cheaper answer set is reported, the linear one on a tie or when cheaper.
  const asp::raced_optimum linear {asp::minimise_race(ground(pigeons), nullptr, 1)};
  EXPECT(linear.status == sat::status::unknown);
  EXPECT(linear.strategy == asp::optimisation::linear);
  EXPECT(linear.solver.costs() == std::vector<std::int64_t> {1});

  const asp::raced_optimum cored {asp::minimise_race(ground(weighted_pigeons), nullptr, 1)};
  EXPECT(cored.status == sat::status::unknown);
  EXPECT(cored.strategy == asp::optimisation::core_guided);
  EXPECT(cored.solver.costs() == std::vector<std::int64_t> {9});
}

TEST(asp_race_reports_the_search_holding_an_answer_set)
{
  // After `stop`, one search may hold an answer set and the other none: the one holding it is reported, whichever.
  using logical::asp::detail::unanswered_report;
  const std::vector<std::int64_t> none  {};
  const std::vector<std::int64_t> five  {5};
  const std::vector<std::int64_t> three {3};
  EXPECT_EQ(unanswered_report(true, false, five, none), 0U);
  EXPECT_EQ(unanswered_report(false, true, none, five), 1U);
  EXPECT_EQ(unanswered_report(false, false, none, none), 0U);
  EXPECT_EQ(unanswered_report(true, true, five, three), 1U);
  EXPECT_EQ(unanswered_report(true, true, three, five), 0U);
  EXPECT_EQ(unanswered_report(true, true, five, five), 0U);
}
