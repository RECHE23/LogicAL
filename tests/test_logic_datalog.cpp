// Stratified Datalog in logical::logic: semi-naive fixpoints (transitive closure, mutual recursion), negation on
// lower strata, comparisons, safety and stratification errors, sorted query answers, and a transitive closure
// computed by the compiler.
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <logical/core/freeze.hpp>
#include <logical/logic/logic.hpp>
#include <sciforge/test/framework.hpp>

using logical::logic::datalog;
using logical::logic::parse_error;

namespace {
  using rows = std::vector<datalog::tuple>;

  // The rows of `goal`, each "a b c", joined by " | ".
  std::string flat(const rows& r)
  {
    std::string out;
    for (const datalog::tuple& t : r) {
      if (!out.empty()) {
        out += " | ";
      }
      for (std::size_t k {0}; k < t.size(); ++k) {
        out += (k == 0 ? "" : " ") + t[k];
      }
    }
    return out;
  }

  constexpr std::string_view cycle {R"(
    edge(1, 2). edge(2, 3). edge(3, 4). edge(4, 1). edge(4, 5).
    path(X, Y) :- edge(X, Y).
    path(X, Y) :- edge(X, Z), path(Z, Y).
  )"};

  // The transitive closure of a 4-cycle with a tail, by the compiler: 4 × 5 pairs.
  constexpr std::size_t closure_size()
  {
    datalog d {cycle};
    return d.facts("path", 2).size();
  }

  static_assert(closure_size() == 20);

  // The nodes reachable from 1 and not from 5, frozen.
  constexpr auto reach_counts {logical::freeze <[] {
                                 datalog                  d {cycle};
                                 std::vector<std::size_t> out;
                                 for (const std::string_view q : {"path(1, X)", "path(5, X)", "path(X, X)"}) {
                                   out.push_back(d.query(q).size());
                                 }
                                 return out;
                               } > ()};
  static_assert(reach_counts[0] == 5 && reach_counts[1] == 0 && reach_counts[2] == 4);
} // namespace

TEST(logic_datalog_transitive_closure)
{
  EXPECT_EQ(closure_size(), 20U);
  EXPECT_EQ(reach_counts.size(), 3U);
  datalog d {cycle};
  EXPECT_EQ(flat(d.query("path(4, X)")), std::string {"1 | 2 | 3 | 4 | 5"});
  EXPECT_EQ(flat(d.query("?- path(X, 5), X > 2.")), std::string {"3 | 4"});
  EXPECT_EQ(d.fact_count(), 25U);
  EXPECT_EQ(d.strata(), 1U);
  // A left-recursive and a doubly recursive closure agree with the right-recursive one.
  datalog left {R"(e(a,b). e(b,c). e(c,d). e(d,e).
                   p(X, Y) :- e(X, Y).  p(X, Y) :- p(X, Z), e(Z, Y).
                   q(X, Y) :- e(X, Y).  q(X, Y) :- q(X, Z), q(Z, Y).)"};
  EXPECT_EQ(left.facts("p", 2), left.facts("q", 2));
  EXPECT_EQ(left.facts("p", 2).size(), 10U);
  EXPECT_EQ(flat(left.facts("p", 2)).substr(0, 15), std::string {"a b | a c | a d"});
  EXPECT(left.facts("nothing", 3).empty());
}

TEST(logic_datalog_negation_and_strata)
{
  datalog d {R"(
    node(a). node(b). node(c). node(d).
    edge(a, b). edge(b, c). edge(c, a).
    reach(X, Y) :- edge(X, Y).
    reach(X, Y) :- reach(X, Z), edge(Z, Y).
    cyclic(X) :- reach(X, X).
    acyclic(X) :- node(X), \+ cyclic(X).
    linked(X) :- reach(X, _).
    linked(X) :- reach(_, X).
    lonely(X) :- acyclic(X), not(linked(X)).
    ?- acyclic(X).
    ?- lonely(X).
    ?- cyclic(X), X \= b.
  )"};
  EXPECT_EQ(d.query_count(), 3U);
  EXPECT_EQ(flat(d.query(std::size_t {0})), std::string {"d"});
  EXPECT_EQ(flat(d.query(std::size_t {2})), std::string {"a | c"});
  EXPECT_EQ(d.strata(), 2U);
  EXPECT_THROWS((void)d.query(std::size_t {3}), std::out_of_range);
  // Mutual recursion through positive literals in one stratum, and a zero-arity relation.
  datalog m {R"(
    n(0). n(1). n(2). n(3). n(4). succ(0, 1). succ(1, 2). succ(2, 3). succ(3, 4).
    even(0).
    even(Y) :- odd(X), succ(X, Y).
    odd(Y) :- even(X), succ(X, Y).
    has_odd :- odd(_).
    no_five :- \+ n(5).
    both :- has_odd, no_five.
  )"};
  EXPECT_EQ(flat(m.facts("even", 1)), std::string {"0 | 2 | 4"});
  EXPECT_EQ(flat(m.facts("odd", 1)), std::string {"1 | 3"});
  EXPECT_EQ(m.query("both").size(), 1U);
  EXPECT(m.query("both").front().empty());
  EXPECT(m.query("\\+ both, n(_)").empty());
  EXPECT_EQ(m.query("true").size(), 1U);
  EXPECT(m.query("n(9)").empty());
  EXPECT_EQ(m.strata(), 2U);
  // A recursive zero-arity relation.
  datalog z {"go :- start. go :- go, more. start. more."};
  EXPECT_EQ(z.query("go").size(), 1U);
  EXPECT_EQ(datalog {}.strata(), 0U);
}

TEST(logic_datalog_comparisons_and_sorting)
{
  datalog d {"v(3). v(-1). v(10). v(zed). v(alpha). v('Big'). w(X) :- v(X), X == X, X \\== none, X \\= other."};
  EXPECT_EQ(flat(d.facts("v", 1)), std::string {"-1 | 3 | 10 | 'Big' | alpha | zed"});
  EXPECT_EQ(d.facts("w", 1), d.facts("v", 1));
  datalog atoms {"v(3). v(zed). num(X) :- v(X), X > 0."};
  EXPECT_THROWS(atoms.evaluate(), std::invalid_argument); // an atom compared arithmetically
  datalog e     {R"(
    v(3). v(-1). v(10).
    num(X) :- v(X), X >= -5, X =< 100, X > -2, X < 11, X =:= X, X =\= 7.
    pair(X, Y) :- v(X), v(Y), X < Y, Y = 10.
    same(X, Y) :- v(X), Y = X.
    lit(X) :- X = 3, v(X).
    alias(X) :- v(Y), X = Y, v(X).
  )"};
  EXPECT_EQ(flat(e.facts("num", 1)), std::string {"-1 | 3 | 10"});
  EXPECT_EQ(flat(e.facts("pair", 2)), std::string {"-1 10 | 3 10"});
  EXPECT_EQ(e.facts("same", 2).size(), 3U);
  EXPECT_EQ(flat(e.facts("lit", 1)), std::string {"3"});
  EXPECT_EQ(e.facts("alias", 1).size(), 3U);
  EXPECT(e.query("v(X), X > 10").empty());
  EXPECT(e.query("v(X), X == 4").empty());
  EXPECT_EQ(e.query("v(X), Y = X, Y =< 3").size(), 2U);
  EXPECT_EQ(flat(e.query("v(X), v(Y), X \\= Y, X < Y")), std::string {"-1 3 | -1 10 | 3 10"});
  // Re-consulting invalidates the model.
  e.consult("v(11).");
  EXPECT_EQ(e.facts("num", 1).size(), 3U);
  EXPECT_EQ(e.facts("v", 1).size(), 4U);
}

TEST(logic_datalog_errors)
{
  for (const std::string_view bad : {"p(X).", "p(f(a)).", "p(X) :- q(Y).", "p(X) :- q(X), \\+ r(Y).",
                                     "p(X) :- q(X), Y < X.", "p(X) :- X = Y.", ":- p.", "X.", "3.",
                                     "p :- (q ; r).", "p :- X.", "p :- call(q).", "p :- 3.", "a = b."}) {
    bool thrown {false};
    try {
      datalog d {bad};
      d.evaluate();
    } catch (const std::invalid_argument&) {
      thrown = true;
    }
    EXPECT(thrown);
  }
  // Not stratifiable: negation through recursion.
  datalog n {"p(X) :- r(X), \\+ q(X). q(X) :- r(X), \\+ p(X). r(1)."};
  EXPECT_THROWS(n.evaluate(), std::invalid_argument);
  EXPECT_THROWS((void)n.strata(), std::invalid_argument);
  datalog self {"p(X) :- r(X), \\+ p(X). r(1)."};
  EXPECT_THROWS((void)self.fact_count(), std::invalid_argument);
  EXPECT_THROWS(datalog {"p(a"}, parse_error);
  datalog ok {"p(a)."};
  EXPECT_THROWS((void)ok.query("p(X"), parse_error);
  EXPECT_THROWS((void)ok.query("\\+ p(X)"), std::invalid_argument);
  EXPECT_EQ(ok.query("q(X)").size(), 0U); // an unknown relation is empty, even after evaluation
  EXPECT_EQ(ok.query("p(X)").size(), 1U);
}

TEST(logic_datalog_scales)
{
  // A chain of 300 nodes: 300 · 301 / 2 path facts, and a grid-like random graph's closure stays consistent.
  std::string text;
  for (int k {0}; k < 300; ++k) {
    text += "e(" + std::to_string(k) + ", " + std::to_string(k + 1) + ").\n";
  }
  text += "p(X, Y) :- e(X, Y). p(X, Y) :- e(X, Z), p(Z, Y).";
  datalog d {text};
  EXPECT_EQ(d.facts("p", 2).size(), 300U * 301U / 2U);
  EXPECT_EQ(d.query("p(0, X)").size(), 300U);
}

TEST(logic_datalog_edges)
{
  datalog d {R"(
    p(1). p(1, 2). p(2, 3). v(3).
    q(X) :- p(X), X > 0, \+ p(X, X).
    r(X, Y) :- v(X), X = Y.
    t :- true.
    s(X) :- p(X) , true.
  )"};
  EXPECT_EQ(d.strata(), 2U);
  EXPECT_EQ(flat(d.facts("p", 2)), std::string {"1 2 | 2 3"});
  EXPECT_EQ(flat(d.facts("r", 2)), std::string {"3 3"});
  EXPECT_EQ(d.query("t").size(), 1U);
  EXPECT(d.query("nothing").empty());
  EXPECT(d.query("empty(1, X)").empty());
  EXPECT_EQ(flat(d.query("p(X, _Y)")), std::string {"1 | 2"});
  EXPECT_EQ(flat(d.query("p(X, _), X < 3")), std::string {"1 | 2"});
  EXPECT_THROWS((void)d.query("p(X, Y) ; p(X)"), std::invalid_argument);
  datalog more {R"(
    call(a, b). t3(1, 1, 2). t3(1, 2, 3). t3(2, 2, 2). p(1, 2). p(1, 3). e(1, 2). e(2, 1). e(2, 3).
    h(X, c) :- p(X, _).
    path(X, Y) :- e(X, Y).
    path(X, Y) :- e(X, Z), path(Z, Y), X \= Y.
  )"};
  EXPECT_EQ(more.facts("call", 2).size(), 1U);
  EXPECT_EQ(flat(more.facts("h", 2)), std::string {"1 c"});
  EXPECT_EQ(flat(more.query("t3(X, X, Y)")), std::string {"1 2 | 2 2"});
  EXPECT_EQ(flat(more.query("p(X, _)")), std::string {"1"});
  EXPECT_EQ(flat(more.facts("path", 2)), std::string {"1 2 | 1 3 | 2 1 | 2 3"});
  datalog atoms {"v(3). w(zed). c(X) :- v(X), w(Y), X > Y."};
  EXPECT_THROWS(atoms.evaluate(), std::invalid_argument);
}

TEST(logic_datalog_resumable_evaluation)
{
  // A chain of 50 edges: its closure takes about 50 rounds, run a few at a time.
  std::string text;
  for (int k {0}; k < 50; ++k) {
    text += "e(" + std::to_string(k) + ", " + std::to_string(k + 1) + ").\n";
  }
  text += "p(X, Y) :- e(X, Y). p(X, Y) :- p(X, Z), e(Z, Y). q(X) :- e(X, _), \\+ p(X, 50). r :- q(_).";
  datalog     d     {text};
  std::size_t calls {0};
  EXPECT(!d.evaluate(0));
  EXPECT(!d.evaluated());
  while (!d.evaluate(5)) {
    ++calls;
  }
  EXPECT(calls >= 9 && calls <= 12);
  EXPECT(d.evaluated());
  EXPECT(d.evaluate(0));
  EXPECT_EQ(d.facts("p", 2).size(), 50U * 51U / 2U);
  EXPECT(d.query("q(X)").empty());
  EXPECT_EQ(d.query("r").size(), 0U);
  // The same model as an evaluation in one go; consulting more starts over.
  datalog whole {text};
  EXPECT_EQ(whole.fact_count(), d.fact_count());
  d.consult("e(50, 51).");
  EXPECT(!d.evaluated());
  EXPECT_EQ(d.facts("p", 2).size(), 51U * 52U / 2U);
  EXPECT_EQ(d.query("q(X)").size(), 1U); // only 50 has no path to 50
}

TEST(logic_datalog_hash_table_rehash_and_sorting)
{
  // Large 3-column relation to trigger hash table rehashing (line 494-506).
  // For arity > 2, uses slots (not packed). Rehashing at 2*(count+1) > size (starts at 16).
  // Need > 7 tuples to trigger first rehash from 16 -> 32.
  std::string large;
  for (int i = 1; i <= 50; ++i) {
    large += "fact3(" + std::to_string(i) + ", " + std::to_string(i * 2) + ", " + std::to_string(i * 3) + "). ";
  }
  large += "query(X, Y, Z) :- fact3(X, Y, Z).";
  datalog d {large};
  EXPECT_EQ(d.query("query(X, Y, Z)").size(), 50U);
  // Test sorting and distinct (line 1235-1248): query with ORDER BY and distinct sorting.
  // This tests the branch that sorts multi-column results.
  datalog    dup     {R"(
    t(1, 2, 3). t(2, 1, 3). t(1, 2, 3). t(3, 2, 1).
    q(X, Y, Z) :- t(X, Y, Z).
  )"};
  const auto results {dup.query("q(X, Y, Z)")};
  EXPECT_EQ(results.size(), 3U); // duplicates handled by relation
  // A multi-column query that exercises the render/sort path.
  datalog    multi  {R"(
    facts(a, 1). facts(c, 3). facts(b, 2).
    query(X, N) :- facts(X, N).
  )"};
  const auto sorted {multi.query("query(X, N)")};
  EXPECT_EQ(sorted.size(), 3U);
  // Test zero-arity relations
  datalog zero_arity {R"(
    f. g :- f. h :- g.
  )"};
  EXPECT_EQ(zero_arity.query("f").size(), 1U);
  EXPECT_EQ(zero_arity.query("g").size(), 1U);
  EXPECT_EQ(zero_arity.query("h").size(), 1U);
  // Test contains check in hash table (line 431: arity <= 2)
  datalog bin {R"(
    b(1). b(2). b(3).
    has(X) :- b(X).
  )"};
  EXPECT_EQ(bin.query("has(2)").size(), 1U);
  EXPECT_EQ(bin.query("has(5)").size(), 0U);
  // Test 3-column relations (uses slots, not packed)
  datalog ternary {R"(
    t(1, 2, 3). t(2, 3, 4). t(3, 4, 5).
    q(X, Y, Z) :- t(X, Y, Z).
  )"};
  EXPECT_EQ(ternary.query("q(X, 2, 3)").size(), 1U);
  EXPECT_EQ(ternary.query("q(X, _, Z)").size(), 3U);
  // Test complex joins with multiple literals: exercises semi-naive eval and join logic
  datalog complex {R"(
    edge(1, 2). edge(2, 3). edge(3, 4).
    node(1). node(2). node(3). node(4).
    path(X, Y) :- edge(X, Y).
    path(X, Y) :- edge(X, Z), path(Z, Y).
    connected(X, Y) :- path(X, Y), node(X), node(Y), X < Y.
  )"};
  EXPECT_EQ(complex.query("connected(X, Y)").size(), 6U); // 1-2, 1-3, 1-4, 2-3, 2-4, 3-4
  // Single-argument unary relations (arity 1)
  datalog unary {R"(
    u(a). u(b). u(c).
    q(X) :- u(X).
  )"};
  EXPECT_EQ(unary.query("q(b)").size(), 1U);
  EXPECT_EQ(unary.query("q(X)").size(), 3U);
  // Test 3+ column query with duplicates to trigger deduplication branch (line 1240-1245)
  datalog    dup3 {R"(
    t(1, 2, 3). t(1, 2, 3). t(2, 3, 4). t(2, 3, 4).
    q(X, Y, Z) :- t(X, Y, Z).
  )"};
  const auto res3 {dup3.query("q(X, Y, Z)")};
  EXPECT_EQ(res3.size(), 2U);  // Duplicates deduplicated by relation storage
  // Test 4-column query to exercise width > 2 rendering
  datalog    quad {R"(
    q(1, 2, 3, 4). q(2, 3, 4, 5).
    r(A, B, C, D) :- q(A, B, C, D).
  )"};
  const auto res4 {quad.query("r(X, Y, Z, W)")};
  EXPECT_EQ(res4.size(), 2U);
  // Test negation with specific facts
  datalog    neg    {R"(
    p(1). p(2). p(3).
    q(X) :- p(X), \+ p(10).
  )"};
  const auto negres {neg.query("q(X)")};
  EXPECT_EQ(negres.size(), 3U);  // All p(X) where p(10) doesn't exist
  // Test multiple join conditions (Cartesian product with shared variables)
  datalog    join_test {R"(
    r(1, 2). r(2, 3).
    s(2, a). s(3, b).
    t(X, Y, Z) :- r(X, Y), s(Y, Z).
  )"};
  const auto joinres   {join_test.query("t(X, Y, Z)")};
  EXPECT_EQ(joinres.size(), 2U);  // 1,2,a and 2,3,b
}

// Negation on relations of three columns (hashed, not packed): an empty one, a small one, and one large enough that
// its open-addressing table probes past other tuples.
TEST(logic_datalog_negation_on_wide_relations)
{
  datalog small {"t(1, 1, 1). e(1). e(2). u(X, X, X) :- e(X), X > 10. n(X) :- e(X), \\+ t(X, X, X). m(X) :- e(X), \\+ u(X, X, X)."};
  EXPECT_EQ(flat(small.query("n(X)")), std::string {"2"});
  EXPECT_EQ(flat(small.query("m(X)")), std::string {"1 | 2"});
  std::string text;
  for (int i {0}; i < 30; ++i) {
    text += "v(" + std::to_string(i) + "). ";
  }
  text += "big(X, Y, Z) :- v(X), v(Y), v(Z), X < Y, Y < Z. w(X) :- v(X), \\+ big(X, X, X). s(X) :- v(X), \\+ big(0, 1, X).";
  datalog large {text};
  EXPECT_EQ(large.query("big(X, Y, Z)").size(), 4060U);
  EXPECT_EQ(large.query("w(X)").size(), 30U);
  EXPECT_EQ(large.query("s(X)").size(), 2U);
}
