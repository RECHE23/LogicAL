// Answer set programs with choice rules, aggregates (#count, #sum, #sum+, #min, #max, set aggregates, assignments),
// conditional literals, and optimisation (#minimize, #maximize, weak constraints, priorities). Expected answers are
// clingo 5.8's.
#include <algorithm>
#include <cstdint>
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

  // Every answer set of `text`, each as its shown atoms joined by spaces, sorted (the objective is ignored).
  constexpr std::vector<std::string> answers(std::string_view text)
  {
    const program            p {text};
    answer_set_solver        s {ground(p)};
    std::vector<std::string> out;
    while (s.next() == status::satisfiable) {
      std::string line;
      for (const std::string& a : s.answer()) {
        line += (line.empty() ? "" : " ") + a;
      }
      out.push_back(line);
    }
    std::ranges::sort(out);
    return out;
  }

  constexpr std::string joined(const std::vector<std::string>& v)
  {
    std::string out;
    for (const std::string& s : v) {
      out += (out.empty() ? "" : " | ") + s;
    }
    return out;
  }

  // The decimal text of `v` (std::to_string is not constexpr in C++20).
  constexpr std::string decimal(std::int64_t v)
  {
    const bool    negative {v < 0};
    std::uint64_t m        {negative ? 0U - static_cast<std::uint64_t>(v) : static_cast<std::uint64_t>(v)};
    std::string   out;
    for (;;) {
      out.insert(out.begin(), static_cast<char>('0' + (m % 10U)));
      m /= 10U;
      if (m == 0U) {
        break;
      }
    }
    return negative ? "-" + out : out;
  }

  // An optimal answer set of `text` and its costs: "atoms / cost1 cost2 ...", or "unsatisfiable".
  constexpr std::string optimum(std::string_view text)
  {
    answer_set_solver s {ground(program {text})};
    if (s.minimise() != status::satisfiable) {
      return "unsatisfiable";
    }
    std::string out;
    for (const std::string& a : s.answer()) {
      out += (out.empty() ? "" : " ") + a;
    }
    out += " /";
    for (const std::int64_t c : s.costs()) {
      out += " " + decimal(c);
    }
    // The core-guided search reaches the same costs (its answer set may be another optimal one).
    answer_set_solver cored {ground(program {text})};
    if (cored.minimise(nullptr, logical::sat::unlimited, logical::asp::optimisation::core_guided) != status::satisfiable
        || cored.costs() != s.costs() || !cored.optimal()) {
      out += " (core-guided differs)";
    }
    return out;
  }

  // A choice with a cardinality bound and an objective, by the compiler.
  static_assert(optimum("{ a; b; c }. :- not 2 { a; b; c }. #minimize{ 2 : a; 1 : b; 3 : c }.") == "a b / 3");
} // namespace

TEST(asp_choice_rules_and_aggregates)
{
  EXPECT_EQ(joined(answers("n(1..3). 1 { p(X) : n(X) } 2.")),
            std::string {"n(1) n(2) n(3) p(1) | n(1) n(2) n(3) p(1) p(2) | n(1) n(2) n(3) p(1) p(3) | n(1) n(2) n(3) p(2) | n(1) n(2) n(3) p(2) p(3) | n(1) n(2) n(3) p(3)"});
  EXPECT_EQ(joined(answers("n(1..2). { p(X) } :- n(X). q :- p(1), not p(2).")),
            std::string {"n(1) n(2) | n(1) n(2) p(1) p(2) | n(1) n(2) p(1) q | n(1) n(2) p(2)"});
  EXPECT_EQ(joined(answers("n(1..4). { p(X) : n(X) }. :- #count{ X : p(X) } != 2. :- p(1), p(2).")),
            std::string {"n(1) n(2) n(3) n(4) p(1) p(3) | n(1) n(2) n(3) n(4) p(1) p(4) | n(1) n(2) n(3) n(4) p(2) p(3) | n(1) n(2) n(3) n(4) p(2) p(4) | n(1) n(2) n(3) n(4) p(3) p(4)"});
  EXPECT_EQ(joined(answers("w(1,3). w(2,-2). w(3,1). { p(X) : w(X,_) }. ok :- #sum{ W,X : p(X), w(X,W) } >= 2.")),
            std::string {"ok p(1) p(2) p(3) w(1,3) w(2,-2) w(3,1) | ok p(1) p(3) w(1,3) w(2,-2) w(3,1) | ok p(1) w(1,3) w(2,-2) w(3,1) | p(1) p(2) w(1,3) w(2,-2) w(3,1) | p(2) p(3) w(1,3) w(2,-2) w(3,1) | p(2) w(1,3) w(2,-2) w(3,1) | p(3) w(1,3) w(2,-2) w(3,1) | w(1,3) w(2,-2) w(3,1)"});
  EXPECT_EQ(joined(answers("w(1,3). w(2,-2). w(3,1). { p(X) : w(X,_) }. ok :- 4 <= #sum+{ W,X : p(X), w(X,W) }.")),
            std::string {"ok p(1) p(2) p(3) w(1,3) w(2,-2) w(3,1) | ok p(1) p(3) w(1,3) w(2,-2) w(3,1) | p(1) p(2) w(1,3) w(2,-2) w(3,1) | p(1) w(1,3) w(2,-2) w(3,1) | p(2) p(3) w(1,3) w(2,-2) w(3,1) | p(2) w(1,3) w(2,-2) w(3,1) | p(3) w(1,3) w(2,-2) w(3,1) | w(1,3) w(2,-2) w(3,1)"});
  EXPECT_EQ(joined(answers("{ p(1); p(5) }. lo(M) :- M = #min{ X : p(X) }. hi(M) :- M = #max{ X : p(X) }.")),
            std::string {"hi(#inf) lo(#sup) | hi(1) lo(1) p(1) | hi(5) lo(1) p(1) p(5) | hi(5) lo(5) p(5)"});
  EXPECT_EQ(joined(answers("{ a; b }. s(S) :- S = #sum{ 2 : a; 2 : b; 3,x : a; 3,y : b }.")),
            std::string {"a b s(8) | a s(5) | b s(5) | s(0)"});
  EXPECT_EQ(joined(answers("n(1..3). { p(X) : n(X) }. all :- p(X) : n(X), X > 1. none :- not p(X) : n(X).")),
            std::string {"all n(1) n(2) n(3) p(1) p(2) p(3) | all n(1) n(2) n(3) p(2) p(3) | n(1) n(2) n(3) none | n(1) n(2) n(3) p(1) | n(1) n(2) n(3) p(1) p(2) | n(1) n(2) n(3) p(1) p(3) | n(1) n(2) n(3) p(2) | n(1) n(2) n(3) p(3)"});
  EXPECT_EQ(joined(answers("n(1..3). p(X) :- n(X), not q(X). q(X) :- n(X), not p(X). three :- #count{ X : p(X) } >= 3. :- not three, #count{ X : q(X) } < 2.")),
            std::string {"n(1) n(2) n(3) p(1) p(2) p(3) three | n(1) n(2) n(3) p(1) q(2) q(3) | n(1) n(2) n(3) p(2) q(1) q(3) | n(1) n(2) n(3) p(3) q(1) q(2) | n(1) n(2) n(3) q(1) q(2) q(3)"});
  EXPECT_EQ(joined(answers("{ a; b; c }. :- not 2 { a; b; c } 2. d :- 1 { a; not c } 1.")),
            std::string {"a b | a c d | b c"});
  EXPECT_EQ(joined(answers("n(1..5). { p(X) : n(X) }. :- not 6 < #sum{ X : p(X) } <= 7. :- p(1), p(2).")),
            std::string {"n(1) n(2) n(3) n(4) n(5) p(2) p(5) | n(1) n(2) n(3) n(4) n(5) p(3) p(4)"});
}

TEST(asp_optimisation)
{
  // Two priorities: as many atoms as allowed first (#maximize at 2), then the least weight.
  answer_set_solver s {ground(program {R"(
    n(1..4). w(1,3). w(2,1). w(3,2). w(4,5).
    2 { p(X) : n(X) } 3.
    #minimize{ W@1,X : p(X), w(X,W) }.
    #maximize{ 1@2,X : p(X) }.
    #show p/1.
  )"})};
  EXPECT(s.minimise() == status::satisfiable);
  EXPECT(s.optimal());
  EXPECT_EQ(s.answer(), (std::vector<std::string> {"p(1)", "p(2)", "p(3)"}));
  EXPECT_EQ(s.costs(), (std::vector<std::int64_t> {-3, 6}));
  EXPECT_EQ(s.priorities(), (std::vector<std::int64_t> {2, 1}));
  // Weak constraints: six optimal colourings of a triangle, each of cost 1 + 2 + 3.
  EXPECT_EQ(optimum(R"(
    e(1,2). e(2,3). e(3,1). n(1..3).
    1 { c(X,1..3) } 1 :- n(X).
    :- e(X,Y), c(X,C), c(Y,C).
    :~ c(X,C). [C@0,X]
    #show.
  )"),
            std::string {" / 6"});
  EXPECT_EQ(optimum(R"(
    item(1,5,3). item(2,4,4). item(3,7,5). item(4,2,1). item(5,6,4). item(6,3,2).
    { take(I) : item(I,_,_) }.
    :- #sum{ W,I : take(I), item(I,_,W) } > 10.
    #maximize{ V,I : take(I), item(I,V,_) }.
    #show take/1.
  )"),
            std::string {"take(1) take(4) take(5) take(6) / -16"});
  // For the core-guided search: a literal and its complement both cost (only the difference is at stake), negative
  // weights, and a core over a cardinality bound raised twice (at least three of four atoms, each costing 1).
  EXPECT_EQ(optimum("{a}. :~ a. [3] :~ not a. [5]"), std::string {"a / 3"});
  EXPECT_EQ(optimum("{a}. :~ a. [5] :~ not a. [3]"), std::string {" / 3"});
  EXPECT_EQ(optimum("{a}. :~ a. [4,x] :~ not a. [4,y]"), std::string {" / 4"});
  EXPECT_EQ(optimum("{a; b}. :- a, b. #maximize{ 2 : a; 3 : b }."), std::string {"b / -3"});
  EXPECT_EQ(optimum("n(1..4). { p(X) : n(X) }. :- not 3 { p(X) : n(X) }. #minimize{ 1,X : p(X) }. #show."),
            std::string {" / 3"});
  EXPECT_EQ(optimum(R"(
    n(1..5). { p(X) : n(X) }. :- not 3 { p(X) : n(X) }. :- p(1), p(2).
    #minimize{ X,X : p(X) }. #minimize{ 1@2,X : p(X), X > 3 }. #show.
  )"),
            std::string {" / 1 8"});
  // Without an objective: any answer set, optimal; without answer sets: unsatisfiable.
  EXPECT_EQ(optimum("a :- not b. b :- not a. :- b."), std::string {"a /"});
  EXPECT_EQ(optimum("a. :- a. #minimize{ 1 : a }."), std::string {"unsatisfiable"});
}

TEST(asp_aggregate_errors)
{
  // A positive cycle through an aggregate needs loop formulas over aggregates (not yet).
  EXPECT_THROWS((void)answer_set_solver {ground(program {"p :- #count{ 1 : p } >= 1."})}, std::invalid_argument);
  // An assignment aggregate over the predicate it defines.
  EXPECT_THROWS((void)ground(program {"p(1). p(S) :- S = #count{ X : p(X) }."}), std::invalid_argument);
  // A choice element's condition over the rule's own predicates.
  EXPECT_THROWS((void)ground(program {"q(1). { q(X) : q(X) }."}), std::invalid_argument);
}
