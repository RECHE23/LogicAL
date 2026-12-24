// Edge cases of the ASP layer: syntax errors of choice rules, aggregates and objectives, guards on both sides,
// #inf and #sup, and pools where they are not allowed. Expected answer sets are clingo 5.8's.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <logical/asp/asp.hpp>
#include <sciforge/test/framework.hpp>

using logical::asp::answer_set_solver;
using logical::asp::ground;
using logical::asp::optimisation;
using logical::asp::program;
using logical::sat::status;

namespace {

  // Every answer set of `text`: its atoms sorted as text and joined by spaces, the sets joined by " | ", sorted.
  std::string answers(std::string_view text)
  {
    answer_set_solver        s {ground(program {text})};
    std::vector<std::string> sets;
    while (s.next() == status::satisfiable) {
      std::vector<std::string> atoms {s.answer()};
      std::ranges::sort(atoms);
      std::string line;
      for (const std::string& a : atoms) {
        line += (line.empty() ? "" : " ") + a;
      }
      sets.push_back(line);
    }
    std::ranges::sort(sets);
    if (sets.empty()) {
      return "unsatisfiable";
    }
    std::string out;
    for (std::size_t k {0}; k < sets.size(); ++k) {
      out += (k == 0 ? "" : " | ") + sets[k];
    }
    return out;
  }

  // The message of the error that reading, grounding or solving `text` throws, or "" when none.
  std::string failure(std::string_view text)
  {
    try {
      (void)answers(text);
    } catch (const std::exception& error) {
      return error.what();
    }
    return "";
  }

  bool fails_with(std::string_view text,
                  std::string_view message)
  {
    return failure(text).find(message) != std::string::npos;
  }
} // namespace

TEST(asp_choice_and_objective_syntax)
{
  EXPECT_EQ(answers("1 < {a; b}."), "a b");
  EXPECT_EQ(answers("1 <= {a; b}."), "a | a b | b");
  EXPECT_EQ(answers("2 > {a; b}."), " | a | b");
  EXPECT_EQ(answers("2 >= {a; b}."), " | a | a b | b");
  EXPECT_EQ(answers("1 = {a; b}."), "a | b");
  EXPECT_EQ(answers("{a; b} = 1."), "a | b");
  EXPECT_EQ(answers("{a; b} 1."), " | a | b");
  EXPECT_EQ(answers("#minimize{1 : a; 2 : b}. {a; b}."), " | a | a b | b");
  EXPECT_EQ(answers("p(#inf). q(#sup)."), "p(#inf) q(#sup)");
  EXPECT_EQ(answers("a. p :- not 1 < #count{1 : a}."), "a p");

  EXPECT(fails_with("1 = a.", "expected '{' after a choice rule's lower bound"));
  EXPECT(fails_with("{a b}.", "expected ';' or '}'"));
  EXPECT(fails_with("#minimize{1 : a b}.", "expected ';' or '}'"));
  EXPECT(fails_with("p :- {#count{1 : a}}.", "an aggregate is not allowed here"));
  EXPECT(fails_with("p :- {1 #count{1 : a}}.", "an aggregate is not allowed here"));
  EXPECT(fails_with("p :- {1 < #count{1 : a}}.", "an aggregate is not allowed here"));
  EXPECT(fails_with("p :- {1 < 2}.", "expected a literal"));
  EXPECT(fails_with("p(,).", "expected a term"));
  // As gringo, a trailing comma only in a tuple.
  EXPECT(fails_with("p(1,).", "expected a term"));
  EXPECT(fails_with("p(1,2,).", "expected a term"));
  EXPECT(fails_with("p(f(1,)).", "expected a term"));
  EXPECT_EQ(answers("p((1,)). q((1,2,))."), "p((1,)) q((1,2))");
  EXPECT(fails_with("p(X) :- X = 1;2.", "expected an atom"));
  for (const std::string_view text : {"p :- #count{(1;2) : a}.", "#minimize{(1;2) : a}.", "p(f(1;2)).",
                                      "p :- q(f(1;2)).", "p :- X = (1;2), q(X).", "p :- (1;2) < 3.", ":- (1;2).",
                                      "p :- #count{X : q((1;2))}."}) {
    EXPECT(fails_with(text, "a pool is allowed only in the arguments of an atom"));
  }
  EXPECT(fails_with("p :- a : b(1;2).", "a pool is not allowed here"));
}

TEST(asp_lexer_and_term_edges)
{
  EXPECT_EQ(answers("a'. b'c(1)."), "a' b'c(1)");
  EXPECT_EQ(answers("a.\tb.\r\nc."), "a b c");
  EXPECT_EQ(answers("a. %"), "a");
  EXPECT_EQ(answers("a. % comment"), "a");
  EXPECT_EQ(answers("a. %* x*y *% b."), "a b");
  EXPECT_EQ(answers("a. p :- 1 <> 2."), "a p");
  EXPECT_EQ(answers(R"(p("a\\b"). q("a\"b").)"), R"(p("a\\b") q("a\"b"))");
  EXPECT_EQ(answers("a. q. p :- #count{1 : a} 1, q."), "a p q");
  EXPECT_EQ(answers("a. q. p :- #count{1 : a} 1; q."), "a p q");
  EXPECT_EQ(answers("#minimise{1 : a}. #maximise{1 : b}. {a; b}."), " | a | a b | b");
  // Symbolic negation, ordered after every positive term of its kind as in clingo.
  EXPECT_EQ(answers(R"(p(-a). q(-f(1)). r(-(1,2)). s(-"x"). t(-(-a)). u(X) :- p(Y), X = -Y.)"),
            "p(-a) q(-f(1)) r(-(1,2)) t(a) u(a)");
  EXPECT_EQ(answers(R"(a1 :- -a < "s". a2 :- -a < f(1). a3 :- -a < z. a4 :- -a < -b. a5 :- -b < -a.
                       a6 :- -f(1) < g(1). a7 :- -f(1) < f(1,2). a8 :- -f(9) < -g(1). a9 :- -(1,2) < f(1,2).
                       b1 :- -(1,2) < (1,2). b2 :- -f(1) < -f(2). b3 :- -a < 1. b4 :- "s" < -f(1).
                       b5 :- z < -a. b6 :- "a" < "b".)"),
            "a1 a2 a4 a8 b2 b4 b5 b6");

  EXPECT(fails_with("p(_", "expected ',', ';' or ')'"));
  EXPECT(fails_with("#show", "expected a predicate name/arity"));
  EXPECT(fails_with("p :- #sum", "expected '{'"));
  EXPECT(fails_with("(1,2).", "expected an atom"));
  EXPECT(fails_with("().", "expected an atom"));
  EXPECT(fails_with("#const k = X.", "expected a constant, integer, or string"));
  EXPECT(fails_with("#const k = 1..2.", "expected a constant, integer, or string"));
  EXPECT(fails_with("p(#true).", "expected a term"));
  EXPECT(fails_with("p(}).", "expected a term"));
  EXPECT(fails_with("p(", "expected a term"));
  EXPECT(fails_with("q(_').", "a name starts with a letter"));
  EXPECT(fails_with("p :- 1 #count{1 : a} : q.", "expected a term"));
  EXPECT_EQ(answers("a. p :- #count{ : a} = 1."), "a p");
  EXPECT_EQ(answers("a. p :- 1 #count{1 : a}."), "a p");
  EXPECT_EQ(answers("a. q. p :- 1 #count{1 : a}, q."), "a p q");
  EXPECT_EQ(answers("a. q. p :- 1 #count{1 : a}; q."), "a p q");
  EXPECT(fails_with("a. b :- #count{1 : a} 1 : c.", "expected '.'"));
  for (const std::string_view text : {"p :- #count{f(1;2) : a}.", "#minimize{1, f(1;2) : a}.",
                                      "q. a. p :- f(1;2) < #count{1 : a}, q.", "f(1;2) < {a}.", "{a} < f(1;2).",
                                      "a. p :- #count{1 : a} < f(1;2)."}) {
    EXPECT(fails_with(text, "a pool is allowed only in the arguments of an atom"));
  }
}

TEST(asp_defined_constants)
{
  program p;
  p.define("x", "1");
  p.define("k", "2");
  p.define("x", "3");
  p.consult("#const k = 5. #const y = 7. q(x, k, y).");
  EXPECT_EQ(ground(p).shown_facts().size(), 1U);
  answer_set_solver s {ground(p)};
  EXPECT(s.next() == status::satisfiable);
  EXPECT_EQ(s.answer(), std::vector<std::string> {"q(3,2,7)"});
}

TEST(asp_solver_edges)
{
  // Two unfounded loops in one model of the completion: both get their loop nogoods.
  EXPECT_EQ(answers("a :- b. b :- a. c :- d. d :- c. :- not a. :- not c."), "unsatisfiable");
  EXPECT_EQ(answers("{x}. a :- b. b :- a. c :- d. d :- c. a :- x. c :- x. :- not a. :- not c."), "a b c d x");
  // Unfounded sets during the search: a loop rule with a body atom outside the loop, a loop resting on another
  // one, and sources lost and found again over the backtracks of an enumeration.
  EXPECT_EQ(answers("{f; r}. p :- f, q. q :- p. q :- r. :- not p."), "f p q r");
  EXPECT_EQ(answers("{x}. a :- b. b :- a. a :- x. c :- d. d :- c. c :- a. :- not c."), "a b c d x");
  EXPECT_EQ(answers("{x; y}. a :- b. b :- a. a :- x. b :- y. c :- a, d. d :- c. d :- y."),
            " | a b c d x y | a b c d y | a b x");
  // A weight of 0 in a sum adds nothing.
  EXPECT_EQ(answers("{a; b}. p :- #sum{0,1 : a; 1,2 : b} >= 1."), " | a | a b p | b p");

  // Weights too large for the 64-bit costs and bounds.
  EXPECT_THROWS((void)answers("{a}. #minimize{4611686018427387904 : a}."), std::overflow_error);
  EXPECT_THROWS((void)answers("{a}. #minimize{-9223372036854775807 - 1 : a}."), std::overflow_error);
  EXPECT_THROWS((void)answers("{a}. p :- #sum{4611686018427387904 : a} >= 1."), std::overflow_error);
  EXPECT_THROWS((void)answers("{a; b}. #minimize{3000000000000000000,1 : a; 3000000000000000000,2 : b}."), std::overflow_error);
  // Positive cycles through an aggregate: on itself, and through another atom.
  EXPECT(fails_with("p :- #count{1 : p} >= 1.", "positive cycle is not supported yet"));
  EXPECT(fails_with("p :- #count{1 : q} >= 1. q :- p.", "positive cycle is not supported yet"));
  EXPECT(fails_with("p :- #count{1 : p, not q} >= 1. q :- not p.", "positive cycle is not supported yet"));
  // An atom under `not` in an aggregate is no positive dependency: an even cycle, an odd one, one through two rules.
  EXPECT_EQ(answers("a :- #count{1 : not b} >= 1. b :- #count{1 : not a} >= 1."), "a | b");
  EXPECT_EQ(answers("a :- #count{1 : not a} >= 1."), "unsatisfiable");
  EXPECT_EQ(answers("p :- #sum{1 : not q} >= 1. q :- p, r. {r}."), "p");
  EXPECT_EQ(answers("a :- #count{1 : not not a} >= 1."), " | a");
  // In `L : C`, counted where L is false, it is: L supports the rule.
  EXPECT(fails_with("p :- p : r. {r}. r :- not p.", "positive cycle is not supported yet"));
  EXPECT(fails_with("b :- b : not a. b :- not b. a :- b.", "positive cycle is not supported yet"));
  EXPECT_EQ(answers("{d}. a :- not not d : not e."), " | a d");
  EXPECT_EQ(answers("{d}. a :- not d : not e."), "a | d");
  EXPECT(fails_with("a ; b. a :- b. b :- a.", "not head-cycle-free"));
  EXPECT_EQ(answers("{t}. p :- q. q :- p. p :- #count{1 : r} >= 1. r :- s. s :- r. r :- t."), " | p q r s t");
  EXPECT_EQ(answers("{}."), "");
  EXPECT_EQ(answers("q. {p(X) : n(X)} :- q."), "q");
  // Many objective tuples: the table of tuples probes past others.
  EXPECT_EQ(answers("n(1..40). {p(X) : n(X)} 0. #minimize{X,X : p(X); X,X : p(X), X < 3}. #show."), "");

  // A conflict budget: none at all, then enough for the first answer set but not for the proof of optimality.
  const std::string_view queens {R"(n(1..6). 1 {q(R, C) : n(C)} 1 :- n(R). :- q(R, C), q(R2, C), R < R2.
                                    :- q(R, C), q(R2, C2), R < R2, R2 - R = |C2 - C|. #minimize{C, R : q(R, C), R < 3}.)"};
  {
    answer_set_solver s {ground(program {queens})};
    EXPECT(s.minimise(nullptr, 0) == status::unknown);
    EXPECT(s.costs().empty());
  }
  bool stopped {false};
  for (std::uint64_t budget {1}; budget < 200 && !stopped; ++budget) {
    answer_set_solver s {ground(program {queens})};
    const status      r {s.minimise(nullptr, budget)};
    stopped = r == status::unknown && !s.costs().empty();
  }
  EXPECT(stopped);
  {
    answer_set_solver s {ground(program {queens})};
    EXPECT(s.minimise(nullptr, logical::sat::unlimited - 1) == status::satisfiable);
    EXPECT_EQ(s.costs(), std::vector<std::int64_t> {5});
    EXPECT(s.sat_statistics().conflicts > 0U);
  }
  // The core-guided search: the same optimum through cores, and a budget that stops it after the first answer set.
  {
    answer_set_solver s {ground(program {queens})};
    EXPECT(s.minimise(nullptr, logical::sat::unlimited, optimisation::core_guided) == status::satisfiable);
    EXPECT_EQ(s.costs(), std::vector<std::int64_t> {5});
    EXPECT(s.optimal());
    EXPECT(s.stats().cores > 0U);
  }
  bool cut {false};
  for (std::uint64_t budget {1}; budget < 200 && !cut; ++budget) {
    answer_set_solver s {ground(program {queens})};
    const status      r {s.minimise(nullptr, budget, optimisation::core_guided)};
    cut = r == status::unknown && !s.costs().empty() && !s.optimal();
  }
  EXPECT(cut);
}

TEST(asp_grounding_edges)
{
  // An index of more than a few keys grows.
  EXPECT_EQ(answers("n(1..20). m(5..25). p(X) :- n(X), m(X). #show p/1."),
            "p(10) p(11) p(12) p(13) p(14) p(15) p(16) p(17) p(18) p(19) p(20) p(5) p(6) p(7) p(8) p(9)");
  // Choice bounds with variables, guards with variables, bounds that never hold.
  EXPECT_EQ(answers("n(1..2). X {a; b} :- n(X)."), "a b n(1) n(2)");
  EXPECT_EQ(answers("n(1..3). p(Y) :- n(Y), #count{1 : a} < Y. {a}."),
            "a n(1) n(2) n(3) p(2) p(3) | n(1) n(2) n(3) p(1) p(2) p(3)");
  EXPECT_EQ(answers("{a}. x {a} y."), "unsatisfiable");
  EXPECT_EQ(answers("{a}. 2 {a} 1."), "unsatisfiable");
  // Guards whose bound is not an integer: a constant lies above every integer, #inf and #sup at the ends.
  EXPECT_EQ(answers("{a}. p :- #count{1 : a} < x."), "a p | p");
  EXPECT_EQ(answers("{a}. p :- #count{1 : a} <= x."), "a p | p");
  EXPECT_EQ(answers("{a}. p :- #count{1 : a} > x."), " | a");
  EXPECT_EQ(answers("{a}. p :- #count{1 : a} >= x."), " | a");
  EXPECT_EQ(answers("{a}. p :- #count{1 : a} = x."), " | a");
  EXPECT_EQ(answers("{a}. p :- #count{1 : a} != x."), "a p | p");
  EXPECT_EQ(answers("{a}. p :- not #count{1 : a} = x."), "a p | p");
  EXPECT_EQ(answers("{a}. p :- #count{1 : a} < #inf."), " | a");
  EXPECT_EQ(answers("{a}. p :- #count{1 : a} > #sup."), " | a");
  EXPECT_EQ(answers("{a}. p :- #count{1 : a} >= #inf."), "a p | p");
  EXPECT_EQ(answers("{a}. p :- #min{1 : a} <= #sup."), "a p | p");
  // An undefined bound: the rule instance vanishes, under `not` too.
  EXPECT_EQ(answers("{a}. p :- #count{1 : a} < 1/0."), " | a");
  EXPECT_EQ(answers("{a}. p :- not #count{1 : a} < 1/0."), " | a");
  // Weights that are not integers: a #sum ignores them, #sum+ ignores negative ones.
  EXPECT_EQ(answers("{a}. p :- #sum{x : a} >= 0."), "a p | p");
  EXPECT_EQ(answers("{a}. p :- #sum{1,x : a; x,y : a; f(1),z : a} >= 1."), " | a p");
  EXPECT_EQ(answers("{a}. p :- #sum+{-1,1 : a; 2,2 : a} = 2."), " | a p");
  EXPECT_EQ(answers("{a}. #minimize{x : a}."), " | a");
  EXPECT_EQ(answers("{a}. #minimize{1@x : a}."), " | a");
  // Assignments from #min and #max, empty included.
  EXPECT_EQ(answers("{a}. p(X) :- X = #min{3 : a; 5 : b}. {b}."), "a b p(3) | a p(3) | b p(5) | p(#sup)");
  EXPECT_EQ(answers("{a}. p(X) :- X = #max{3 : a; 5 : b}. {b}."), "a b p(5) | a p(3) | b p(5) | p(#inf)");
  // The extremes of an int64 are integers, not #inf and #sup (clingo's integers are 32-bit: no comparison).
  EXPECT_EQ(answers("p(9223372036854775807). m(X) :- X = #min{Y : p(Y)}."), "m(9223372036854775807) p(9223372036854775807)");
  EXPECT_EQ(answers("p(-9223372036854775807-1). m(X) :- X = #max{Y : p(Y)}."),
            "m(-9223372036854775808) p(-9223372036854775808)");
  EXPECT_EQ(answers("p(9223372036854775807). q :- #min{Y : p(Y)} < a."), "p(9223372036854775807) q");
  EXPECT_EQ(answers("{a}. p :- #max{9223372036854775807 : a} >= 9223372036854775807."), " | a p");
  // So are guards: #sup lies above the largest int64, #inf below the least.
  EXPECT_EQ(answers("{a}. q :- #min{1 : a} <= 9223372036854775807."), " | a q");
  EXPECT_EQ(answers("{a}. q :- #min{1 : a} = 9223372036854775807."), " | a");
  EXPECT_EQ(answers("{a}. q :- #min{1 : a} != 9223372036854775807."), "a q | q");
  EXPECT_EQ(answers("{a}. q :- 9223372036854775807 < #min{1 : a}."), "a | q");
  EXPECT_EQ(answers("{a}. q :- #max{1 : a} = -9223372036854775807-1."), " | a");
  EXPECT_EQ(answers("{a}. q :- #max{1 : a} > -9223372036854775807-1."), " | a q");
  EXPECT_EQ(answers("n(1..3). p(X) :- n(X), X = #count{Y : n(Y), Y < X}."), "n(1) n(2) n(3)");

  EXPECT(fails_with("p(_).", "an anonymous variable in a head"));
  EXPECT(fails_with("X {a}.", "unsafe variable X"));
  EXPECT(fails_with("{p(X) : q}. q.", "unsafe variable X"));
  EXPECT(fails_with("#minimize{X : a}. {a}.", "unsafe variable X"));
  EXPECT(fails_with(":~ a. [X]", "unsafe variable X"));
  EXPECT(fails_with("{a}. #minimize{1,X : a}.", "unsafe variable X"));
  // Accepted by clingo, refused here for now.
  EXPECT(fails_with("p :- 1 < 1..3.", "an interval in a body outside 'X = a..b'"));
  EXPECT(fails_with("p :- #count{1..2 : a}.", "an interval in an aggregate element"));
  EXPECT(fails_with("{a; b}. p(X) :- X = #sum{1000000,1 : a; 1000000,2 : b; -1000000,3 : a}.",
                    "an assignment aggregate with too many possible values"));
}

TEST(asp_undefined_terms_and_assignments)
{
  // Undefined terms: a conditional literal over one fails, an aggregate element or objective term over one is left
  // out, a choice bound over one drops the rule.
  EXPECT_EQ(answers("n(1). p :- not q(1/0) : n(X)."), "n(1)");
  EXPECT_EQ(answers("n(1). p :- q(X/0) : n(X)."), "n(1)");
  EXPECT_EQ(answers("n(1). q(1). p :- q(X) : n(X)."), "n(1) p q(1)");
  EXPECT_EQ(answers("n(1). p :- {q(X/0) : n(X)} = 0."), "n(1) p");
  EXPECT_EQ(answers("n(1). p :- #count{X/0 : n(X)} = 0."), "n(1) p");
  EXPECT_EQ(answers("1/0 {a}."), "");
  EXPECT_EQ(answers("{a} = x."), "unsatisfiable");
  EXPECT_EQ(answers("{a}. #minimize{1/0 : a}."), " | a");
  EXPECT_EQ(answers("{a}. #minimize{1@(1/0) : a}."), " | a");
  EXPECT_EQ(answers("{a}. #minimize{1@f(1) : a}."), " | a");
  EXPECT_EQ(answers("{a}. #minimize{1,1/0 : a}."), " | a");
  EXPECT_EQ(answers("{a}. #maximize{-9223372036854775807-1 : a}."), " | a");
  EXPECT_EQ(answers("n(1..2). {a}. #minimize{1@P : n(P), a}."), "a n(1) n(2) | n(1) n(2)");
  // Sets of literals, `not not` included, and #sum over an empty tuple.
  EXPECT_EQ(answers("{a}. p :- {not not a} = 1."), " | a p");
  EXPECT_EQ(answers("{a}. p :- #sum{ : a} = 0."), "a p | p");
  // An assignment with one more guard.
  EXPECT_EQ(answers("{a; b}. p(X) :- 0 < #count{1 : a; 2 : b} = X."), " | a b p(2) | a p(1) | b p(1)");
  EXPECT_EQ(answers("{a; b}. p(X) :- 1 = #count{1 : a; 2 : b} = X."), " | a b | a p(1) | b p(1)");
  // Aggregates over the rule's own component that never hold or are undefined.
  EXPECT_EQ(answers("{q}. p :- q, #count{1 : p} = x."), " | q");
  EXPECT_EQ(answers("{q}. p :- q, #count{1 : p} < 1/0."), " | q");
  // Arithmetic and matching corners.
  EXPECT_EQ(answers("e(1,2,3). e(2,2,3). p(X) :- e(X, X, Z)."), "e(1,2,3) e(2,2,3) p(2)");
  EXPECT_EQ(answers("n(1). p(X) :- n(Y), X = -Y."), "n(1) p(-1)");
  // clingo prints t(-()), the negation of the empty tuple, which is undefined here.
  EXPECT_EQ(answers("p(1 + a). q(5 - -3). r(0 * 5). s((-9223372036854775807-1) / 2). t(-())."),
            "q(8) r(0) s(-4611686018427387904)");
  EXPECT_EQ(answers("n(1). p :- n(X), X + a < 3."), "n(1)");
  EXPECT_EQ(answers("n(1..5). p(X) :- n(X), X = 2..3."), "n(1) n(2) n(3) n(4) n(5) p(2) p(3)");
  EXPECT_EQ(answers("e(1..20, 1). n(1..20). p(X,Y) :- n(X), e(X,Y). #show."), "");

  EXPECT(fails_with("p :- _ < 1.", "an anonymous variable in a comparison"));
  EXPECT(fails_with("{a}. p :- not #count{1 : a} = X.", "unsafe variable X"));
  EXPECT(fails_with("n(1..2). p :- n(X), 1..2 = X.", "an interval in a body outside 'X = a..b'"));
  EXPECT_THROWS((void)answers("{a}. p :- #sum{4611686018427387903,1 : a; 4611686018427387903,2 : a; 4611686018427387903,3 : a} > 1."),
                std::overflow_error);
  EXPECT_EQ(answers("{a}. p :- #sum{-4611686018427387903,1 : a; -4611686018427387903,2 : a; -4611686018427387903,3 : a} < 1."),
            "a p | p");
}

TEST(asp_late_decisions)
{
  // Atoms certain only once the deferred aggregates are decided: what they make false drops out.
  EXPECT_EQ(answers("q(1). q(2) :- q(1), #count{X : q(X)} >= 1. r :- not q(2). #minimize{1 : not q(2); 0 : t}."
                    " s :- #count{1 : not q(2); 1 : t} >= 1. {t}. w :- #count{1 : not q(2)} >= 1."),
            "q(1) q(2) | q(1) q(2) s t");
  EXPECT_EQ(answers("q(1). q(2) :- q(1), #count{X : q(X)} >= 1. q(3) :- q(1), #count{X : q(X)} >= 1."
                    " u :- q(2), not q(3). v :- q(3), not q(2)."),
            "q(1) q(2) q(3)");
  // Guards over the assigned variable, settled for each value.
  EXPECT_EQ(answers("{a}. p(X) :- X <= #count{1 : a} = X."), "a p(1) | p(0)");
  EXPECT_EQ(answers("{a}. p(X) :- X + 1 > #count{1 : a} = X."), "a p(1) | p(0)");
  EXPECT_EQ(answers("{a; b}. p(X) :- X < #count{1 : a; 2 : b} = X."), " | a | a b | b");
  EXPECT_EQ(answers("{a; b}. p(X) :- X = #count{1 : a; 2 : b} = X."), "a b p(2) | a p(1) | b p(1) | p(0)");
  EXPECT_EQ(answers("{a; b}. p(X) :- X/0 < #count{1 : a; 2 : b} = X."), " | a | a b | b");
  EXPECT_EQ(answers("n(1..2). {a}. p(X) :- n(Y), Y < #count{1 : a} = X."), "a n(1) n(2) | n(1) n(2)");
  // A bound variable compared to an interval, and matching inside function terms.
  EXPECT_EQ(answers("n(1..3). p(X) :- n(X), X = 2..3, X = 1..3."), "n(1) n(2) n(3) p(2) p(3)");
  EXPECT_EQ(answers("q(f(2,3)). q(f(1,4)). p(X) :- q(f(1,X))."), "p(4) q(f(1,4)) q(f(2,3))");
  EXPECT_EQ(answers("n(1). p :- n(X), X/0 < 3."), "n(1)");
  EXPECT_EQ(answers("p :- {q(X) : r}. r."), "p r");
  EXPECT_EQ(answers("n(1). p :- not q(X) : n(X)."), "n(1) p");
  EXPECT_EQ(answers("n(1). p :- #count{1 : n(X), X/0 < 3} = 0."), "n(1) p");
  EXPECT_EQ(answers("n(1). p :- n(X), 3 > X/0."), "n(1)");
  EXPECT_EQ(answers("{a}. p(X) :- f(X) = #count{1 : a} = X."), " | a");

  EXPECT(fails_with("n(1..3). p(X) :- n(X), Y + X = 1..3.", "unsafe variable Y"));
  EXPECT(fails_with("n(1..3). p :- n(X), X < Y.", "unsafe variable Y"));
  EXPECT(fails_with("#minimize{_ : a}. {a}.", "unsafe variable _ (anonymous)"));
  // clingo accepts these unsafe local variables.
  EXPECT(fails_with("p :- q(X) : r. r.", "unsafe variable X"));
  EXPECT(fails_with("p :- #count{X : r}. r.", "unsafe variable X"));
}

TEST(asp_intervals_under_operators)
{
  // Over intervals, an undefined combination drops out alone (0/0 here), as in clingo.
  EXPECT_EQ(answers(R"(p((0..2)/(0..1)). r(|(-2..1)|). s((1..3)\(0..2)).)"), "p(0) p(1) p(2) r(0) r(1) r(2) s(0) s(1)");
  EXPECT_EQ(answers("p(-(1..2)). q(|(-2..-1)|). r((1..2)+1). s((1..2)+a). n(1). w(X..2) :- n(X). t(-(a..b))."),
            "n(1) p(-1) p(-2) q(1) q(2) r(2) r(3) w(1) w(2)");
  EXPECT_EQ(answers("p((1..2)*9223372036854775807). q(-((-9223372036854775807-1)..(-9223372036854775807)))."),
            "p(9223372036854775807) q(9223372036854775807)");
  // A repeated variable inside a function term.
  EXPECT_EQ(answers("q(f(1,2)). q(f(3,3)). p(X) :- q(f(X,X))."), "p(3) q(f(1,2)) q(f(3,3))");
  // Objective tuples interleaved with other terms, so that the table of tuples probes past others.
  EXPECT_EQ(answers("n(1..200). {p(X) : n(X)}. :- p(X). #minimize{X,f(X),g(X) : p(X)}. #show."), "");
  EXPECT_EQ(answers("p(-(f(1..2)))."), "p(-f(1)) p(-f(2))");
  // Two loops, one resting on the other: the upper loop's support crosses into the lower one's component.
  EXPECT_EQ(answers("{c}. p :- c. p :- q. q :- p. {d}. a :- d. a :- b, p. b :- a. :- not a. :- c. :- d."), "unsatisfiable");
  // Subtours of a Hamiltonian cycle, refuted one by one.
  EXPECT_EQ(answers("v(0..5). e(0,1). e(1,2). e(2,0). e(3,4). e(4,5). e(5,3). e(2,3). e(5,0)."
                    "{ in(X,Y) } :- e(X,Y). :- v(X), #count{Y : in(X,Y)} != 1. :- v(Y), #count{X : in(X,Y)} != 1."
                    "reach(0). reach(Y) :- reach(X), in(X,Y). :- v(X), not reach(X). #show in/2."),
            "in(0,1) in(1,2) in(2,3) in(3,4) in(4,5) in(5,0)");
  // At most one of few literals is written as pairwise clauses, of more natively: both sides of the limit (16).
  EXPECT_EQ(answers("n(1..16). {p(X) : n(X)}. :- #count{X : p(X)} > 1. :- not p(16)."), "n(1) n(10) n(11) n(12) n(13) n(14) n(15) n(16) n(2) n(3) n(4) n(5) n(6) n(7) n(8) n(9) p(16)");
  EXPECT_EQ(answers("n(1..17). {p(X) : n(X)}. :- #count{X : p(X)} > 1. :- not p(17). #show p/1."), "p(17)");
  EXPECT_EQ(answers("p(1..3). h(1..2). 1 { in(P,H) : h(H) } 1 :- p(P). :- h(H), #count{P : in(P,H)} > 1."), "unsatisfiable");
  // An unfounded atom resting on a loop, alone in its piece of the support: its nogood has no auxiliary literal.
  EXPECT_EQ(answers("{c}. {d}. p :- c. p :- q. q :- p. a :- p. p :- a, d. :- not a. :- c."), "unsatisfiable");
}

TEST(asp_linear_terms_bind_their_variable)
{
  // As in clingo, a term linear in one variable (unary minus, + and - with a ground operand, * by a nonzero
  // integer) binds it by solving for it; integers only, and the solution must be an integer.
  EXPECT_EQ(answers("q(2). p(X) :- q(X+1). r(X) :- q(X*2). s(X) :- q(-X). t(X) :- q(1-X). #show p/1. #show r/1. "
                    "#show s/1. #show t/1."),
            "p(1) r(1) s(-2) t(-1)");
  EXPECT_EQ(answers("q(f(3)). q(3). q(a). p(X) :- q(f(X-1)). r(X) :- q((X+1)*2+1). s(X) :- q(2-(-X)). #show p/1. "
                    "#show r/1. #show s/1."),
            "p(4) r(0) s(1)");
  EXPECT_EQ(answers("q(5). q(a). p(X) :- q(X*2). r(X) :- q(X*-1). s(X) :- q(X+a). #show p/1. #show r/1. #show s/1."),
            "r(-5)");
  EXPECT_EQ(answers("r(4). r(0). p(X) :- r(X*(1+1)). q(X) :- r(X*a). s(X) :- r(X*(1-1)). #show p/1. #show q/1. #show s/1."),
            "p(0) p(2)");
  EXPECT_EQ(answers("r(-9223372036854775807-1). r(-6). p(X) :- r(X*-1). q(X) :- r(X*4). #show p/1. #show q/1."), "p(6) q(-2305843009213693952)");
  EXPECT_EQ(answers("p(X) :- X+1 = 3. q(X) :- 3 = 2*X. r(X) :- -9223372036854775807-1 = -X."), "p(2)");
  EXPECT_EQ(answers("q(9223372036854775807). q(-9223372036854775807). p(X) :- q(X+(-1)). r(X) :- q(X-1). "
                    "s(X) :- q(-2-X). #show p/1. #show r/1. #show s/1."),
            "p(-9223372036854775806) r(-9223372036854775806) s(9223372036854775805)");
  // A recursive literal whose delta cannot go first (T unbound under T-1 before step(T)), and one that can.
  EXPECT_EQ(answers("step(1..3). c(a,0). c(L,T) :- c(L,T-1), not d(L,T), step(T). d(a,2). #show c/2."),
            "c(a,0) c(a,1)");
  EXPECT_EQ(answers("n(0). n(X) :- n(X-1), X < 3, m(X). m(0..5). #show n/1."), "n(0) n(1) n(2)");
  EXPECT_EQ(answers("m(-1..3). n(1). n(X) :- n(X*X), m(X). #show n/1."), "n(-1) n(1)");
  // A term that is not linear is evaluated once its variables are bound by the rest of the atom.
  EXPECT_EQ(answers("q(2,4). q(3,5). p(X) :- q(X, X*X). #show p/1."), "p(2)");
  // Not linear, or not solvable: X twice, a bound operand, a zero factor, a power.
  for (const char* const text : {"q(2). p(X) :- q(X+X).", "r(3). q(1). p(X) :- q(Y), r(X+Y).", "r(3). p(X) :- r(X*0).",
                                 "r(3). p(X) :- r(2**X).", "r(3). p(X) :- r(|X|).", "r(3). p(X) :- r(X/2).",
                                 "r(3). p(X) :- r(X*-0)."}) {
    EXPECT(fails_with(text, "unsafe variable X"));
  }
}

TEST(asp_assignment_ranges)
{
  constexpr std::string_view refusal {"an assignment aggregate with too many possible values"};
  // The distance between the least and the greatest sum passes the signed range.
  EXPECT(fails_with("{a; b}. y(N) :- N = #sum{9223372036854775807,p : a; -9223372036854775807,q : b}.", refusal));
  EXPECT(fails_with("{a; b}. y(N) :- N = #sum{5000000000000000000,p : a; -5000000000000000000,q : b}.", refusal));
  EXPECT(fails_with("{a}. y(N) :- N = #sum{1000001 : a}.", refusal));
  // The greatest one ends it.
  const logical::asp::ground_program last {ground(program {"c. {a}. y(N) :- N = #sum{9223372036854775806,p : c; 1,q : a}."})};
  EXPECT_EQ(last.atom_count(), 3U);
}

TEST(asp_grounding_limits)
{
  using logical::asp::grounding_options;
  constexpr std::string_view endless {"n(0). n(X+1) :- n(X)."};
  EXPECT_THROWS((void)ground(program {endless}, {.max_size                   = 1000}), std::length_error);
  EXPECT_THROWS((void)ground(program {"n(0). n(f(X)) :- n(X)."}, {.max_size  = 1000}), std::length_error);
  EXPECT_THROWS((void)ground(program {"{n(0)}. n(X+1) :- n(X)."}, {.max_size = 1000}), std::length_error);
  // An interval, a combination of intervals in a term, a sum of two, and one in several arguments of a head.
  for (const std::string_view text : {"p :- X = 1..1000000000000, X < 0.", "p :- X = f(1..100, 1..100).", "p :- X = (1..100) * (1..100).",
                                      "d(1..100, 1..100)."}) {
    EXPECT_THROWS((void)ground(program {text}, {.max_size = 1000}), std::length_error);
  }
  // Ten atoms fit a limit of ten, not of nine.
  EXPECT_EQ(ground(program {"d(1..10)."}, {.max_size           = 10}).facts().size(), 10U);
  EXPECT_THROWS((void)ground(program {"d(1..10)."}, {.max_size = 9}), std::length_error);
  const std::atomic<bool> raised  {true};
  const std::atomic<bool> lowered {false};
  EXPECT_THROWS((void)ground(program {endless}, {.stop     = &raised}), std::runtime_error);
  EXPECT_EQ(ground(program {"d(1). e(X) :- d(X)."}, {.stop = &lowered}).facts().size(), 2U);
}

TEST(asp_deep_terms_cost_no_call_stack)
{
  // Twenty thousand nested parentheses, function arguments, `|...|` and minuses: the reader keeps them on its own
  // stacks, as every later pass does (this test also runs under test-small-stack's 1 MiB call stack).
  constexpr std::size_t n {20000};
  std::string           function;
  std::string           bars;
  std::string           minus;
  for (std::size_t k {0}; k < n; ++k) {
    function += "f(";
    bars     += k % 2 == 0 ? "|" : "(";
    minus    += "-(";
  }
  function.append("1").append(n, ')');
  bars.append("-3");
  for (std::size_t k {n}; k > 0; --k) {
    bars += (k - 1) % 2 == 0 ? "|" : ")";
  }
  minus.append("4").append(n, ')');
  std::string text {"a("};
  text.append(n, '(').append("-3").append(n, ')');
  text.append("). b(").append(bars).append("). c(").append(minus).append("). p(").append(function);
  text.append("). r :- p(").append(function).append("). #show a/1. #show b/1. #show c/1. #show r/0.");
  EXPECT_EQ(answers(text), "a(-3) b(3) c(4) r");
  std::string open {"a("};
  open.append(n, '(').append("1).");
  EXPECT(fails_with(open, "expected ',', ';' or ')'"));
  std::string bar {"a("};
  bar.append(n, '|').append("1).");
  EXPECT(fails_with(bar, "expected '|'"));
}

TEST(asp_min_and_max_over_symbols)
{
  // #min and #max compare weights of every kind in the order of symbols (integers, then functions, then strings),
  // weighed by rank; guards and assigned values go through the same order. Every answer checked against clingo 5.8.
  EXPECT_EQ(answers("{a}. p :- #min{x : a} = x."), " | a p");
  EXPECT_EQ(answers("{a}. p :- #max{x : a} > 1."), " | a p");
  EXPECT_EQ(answers("{p(a); p(c); p(f(1))}. e :- #min{Y : p(Y)} = b. lt :- #min{Y : p(Y)} < b. ge :- #max{Y : p(Y)} >= g(0)."
                    " ne :- #max{Y : p(Y)} != c. m(X) :- X = #min{Y : p(Y)}, X != c. #show e/0. #show lt/0. #show ge/0."
                    " #show ne/0. #show m/1."),
            " | lt m(a) | lt m(a) ne | lt m(a) ne | lt m(a) ne | m(#sup) ne | m(f(1)) ne | ne");
  // #inf and #sup as weights stay the extremes, alone or among symbols.
  EXPECT_EQ(answers("p(#inf). p(#sup). m(X) :- X = #min{Y : p(Y)}. n(X) :- X = #max{Y : p(Y)}."),
            "m(#inf) n(#sup) p(#inf) p(#sup)");
  EXPECT_EQ(answers("{p(#inf); p(#sup)}. m(X) :- X = #min{Y : p(Y)}. n(X) :- X = #max{Y : p(Y)}. lo :- #min{Y : p(Y)} < a."
                    " hi :- #max{Y : p(Y)} > 3. #show m/1. #show n/1. #show lo/0. #show hi/0. #show top/0. top :- #max{Y : p(Y)} < #sup."),
            "hi lo m(#inf) n(#sup) | hi m(#sup) n(#sup) | lo m(#inf) n(#inf) top | m(#sup) n(#inf) top");
  EXPECT_EQ(answers("{p(a); p(b)}. q :- #min{Y : p(Y); #inf : p(b)} = #inf. r(X) :- X = #max{Y : p(Y); #sup : p(a)}."),
            "p(a) p(b) q r(#sup) | p(a) r(#sup) | p(b) q r(b) | r(#inf)");
  // An element without a tuple: ignored by #sum, #min and #max, counted by #count, as in gringo.
  EXPECT_EQ(answers("p. q :- #min{ : p} = #sup. r :- #min{ : p} = 1. s :- #sum{ : p} = 0. t :- #count{ : p} = 0."
                    " u :- #count{ : p} = 1. v :- #max{ : p} = #inf."),
            "p q s u v");
}
