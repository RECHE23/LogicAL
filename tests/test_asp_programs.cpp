// Answer set programs in logical::asp: grounding (components, semi-naive recursion, simplification to facts,
// arithmetic, intervals, pools, projection of anonymous variables, classical negation), the solver (completion, loop
// nogoods, shifted disjunctions, enumeration), and the errors. Expected answers are clingo 5.8's.
#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <logical/asp/asp.hpp>
#include <sciforge/test/framework.hpp>

using logical::asp::answer_set_solver;
using logical::asp::ground;
using logical::asp::parse_error;
using logical::asp::program;

namespace {

  // Every answer set of `text`, each as its shown atoms joined by spaces, sorted.
  constexpr std::vector<std::string> answers(std::string_view text)
  {
    const program            p {text};
    answer_set_solver        s {ground(p)};
    std::vector<std::string> out;
    while (s.next() == logical::sat::status::satisfiable) {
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

  // An even loop through negation, by the compiler: two answer sets.
  static_assert(joined(answers("a :- not b. b :- not a. c :- a. c :- b.")) == "a c | b c");

  // A positive loop that only a negated atom can found, by the compiler: {p, q} or {r}.
  static_assert(joined(answers("p :- q. q :- p. p :- not r. r :- not p.")) == "p q | r");
} // namespace

TEST(asp_stratified_programs_ground_to_facts)
{
  const program   p {R"(
    edge(1, 2). edge(2, 3). edge(3, 1). edge(3, 4).
    path(X, Y) :- edge(X, Y).
    path(X, Y) :- edge(X, Z), path(Z, Y).
    unreached(X) :- edge(X, _), not path(4, X).
    #show path/2. #show unreached/1.
  )"};
  const auto      g {ground(p)};
  EXPECT_EQ(g.atom_count(), 0U);
  EXPECT(g.rules().empty());
  EXPECT_EQ(g.shown_facts().size(), 15U); // 12 paths, 3 unreached
  EXPECT_EQ(joined(answers(R"(
    edge(1, 2). edge(2, 3). edge(3, 1).
    path(X, Y) :- edge(X, Y).
    path(X, Y) :- edge(X, Z), path(Z, Y).
    #show path/2.
  )")),
            std::string {"path(1,1) path(1,2) path(1,3) path(2,1) path(2,2) path(2,3) path(3,1) path(3,2) path(3,3)"});
}

TEST(asp_graph_colouring_and_reachability)
{
  EXPECT_EQ(joined(answers(R"(
    node(1..4). edge(1,2). edge(2,3). edge(3,4). edge(4,1). edge(1,3).
    col(r;g;b).
    c(N,C) :- node(N), col(C), not o(N,C).
    o(N,C) :- node(N), col(C), col(D), C != D, c(N,D).
    :- edge(X,Y), c(X,C), c(Y,C).
    #show c/2.
  )")),
            std::string {"c(1,b) c(2,g) c(3,r) c(4,g) | c(1,b) c(2,r) c(3,g) c(4,r) | c(1,g) c(2,b) c(3,r) c(4,b) | "
                         "c(1,g) c(2,r) c(3,b) c(4,r) | c(1,r) c(2,b) c(3,g) c(4,b) | c(1,r) c(2,g) c(3,b) c(4,g)"});
  // Reachability is not tight: the loop nogoods reject the models where r(2), r(3), r(4) found each other.
  const std::string_view cycle {R"(
    node(1..4). e(1,2). e(2,3). e(3,4). e(4,1). e(2,4). e(4,2). e(1,3). e(3,1).
    in(X,Y) :- e(X,Y), not out(X,Y).
    out(X,Y) :- e(X,Y), not in(X,Y).
    :- in(X,Y), in(X,Z), Y != Z.
    :- in(X,Y), in(Z,Y), X != Z.
    r(1).
    r(Y) :- r(X), in(X,Y).
    :- node(N), not r(N).
    #show in/2.
  )"};
  EXPECT_EQ(joined(answers(cycle)), std::string {"in(1,2) in(2,3) in(3,4) | in(1,2) in(2,3) in(3,4) in(4,1) | in(1,3) in(3,4) in(4,2)"});
  answer_set_solver s          {ground(program {cycle})};
  EXPECT(!s.tight());
  while (s.next() == logical::sat::status::satisfiable) {}
  EXPECT_EQ(s.stats().answers, 3U);
  EXPECT(s.stats().models >= s.stats().answers);
}

TEST(asp_terms_disjunction_and_negations)
{
  EXPECT_EQ(joined(answers(R"(
    a ; b. c | d :- a.
    -p(1). p(X) :- q(X). q(1) :- c.
    x(f(1,"s"), (1,2), -3, 7/2, 7\3, 2**3, |-4|).
    y(X) :- X = 1..3, not z(X).
    z(2).
    w(X) :- y(X), X > 1, X != 3.
    v(X) :- y(X), not y(X+1).
    #show.
    #show a/0. #show b/0. #show c/0. #show d/0. #show -p/1. #show p/1. #show x/7. #show w/1. #show v/1.
  )")),
            std::string {R"(-p(1) a d v(1) v(3) x(f(1,"s"),(1,2),-3,3,1,8,4) | -p(1) b v(1) v(3) x(f(1,"s"),(1,2),-3,3,1,8,4))"});
  EXPECT_EQ(joined(answers(R"(
    p(1;2;3). q(X,Y) :- p(X), p(Y), X < Y.
    r(X) :- p(X), not q(X,_).
    s :- not not t. t :- not u. u :- not t.
    #const k = 2.
    big(X) :- p(X), X >= k.
  )")),
            std::string {"big(2) big(3) p(1) p(2) p(3) q(1,2) q(1,3) q(2,3) r(3) s t | big(2) big(3) p(1) p(2) p(3) q(1,2) q(1,3) q(2,3) r(3) u"});
  // An overriding constant, and an integrity constraint violated by facts.
  program o {"#const k = 2. big(X) :- X = 1..4, X >= k."};
  o.define("k", "4");
  EXPECT_EQ(joined(answers("")), std::string {""});
  answer_set_solver s {ground(o)};
  EXPECT(s.next() == logical::sat::status::satisfiable);
  EXPECT_EQ(s.answer(), std::vector<std::string> {"big(4)"});
  EXPECT(s.next() == logical::sat::status::unsatisfiable);
  EXPECT(answers("a. :- a.").empty());
  EXPECT(answers("a :- not a.").empty());
}

TEST(asp_errors)
{
  EXPECT_THROWS((void)ground(program {"p(X) :- not q(X)."}), std::invalid_argument);
  EXPECT_THROWS((void)ground(program {"p(X) :- q(Y)."}), std::invalid_argument);
  EXPECT_THROWS((void)program {"p(1"}, parse_error);
  EXPECT_THROWS((void)program {"p :- #count{X : q(X)} > 1."}, parse_error);
  EXPECT_THROWS((void)answer_set_solver {ground(program {"a ; b. a :- b. b :- a."})}, std::invalid_argument);
}
