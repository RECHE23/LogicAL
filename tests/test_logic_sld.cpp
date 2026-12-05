// The SLD engine of logical::logic: Prolog's search order, the control constructs (cut, if-then-else, negation,
// call), unification and identity, integer arithmetic and its errors, the type tests, budgets and statuses, and
// queries solved by the compiler (an ancestor query, the splits of a list by append/3).
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <logical/core/freeze.hpp>
#include <logical/logic/logic.hpp>
#include <sciforge/test/framework.hpp>

using logical::logic::parse_error;
using logical::logic::program;
using logical::logic::sld_answer;
using logical::logic::sld_engine;
using logical::logic::sld_options;
using logical::logic::sld_result;
using logical::logic::sld_status;
using logical::logic::term_id;

namespace {
  constexpr std::string_view family {R"(
    parent(tom, bob).  parent(tom, liz).  parent(bob, ann).
    parent(bob, pat).  parent(pat, jim).  parent(jim, kim).
    ancestor(X, Y) :- parent(X, Y).
    ancestor(X, Y) :- parent(X, Z), ancestor(Z, Y).
  )"};

  constexpr std::string_view lists  {R"(
    append([], L, L).
    append([H|T], L, [H|R]) :- append(T, L, R).
    nrev([], []).
    nrev([H|T], R) :- nrev(T, RT), append(RT, [H], R).
    len([], 0).
    len([_|T], N) :- len(T, M), N is M + 1.
    member(X, [X|_]).
    member(X, [_|T]) :- member(X, T).
  )"};

  // The answers of `goal` against `source`, each printed, joined by " ; ".
  constexpr std::string answers(std::string_view   source,
                                std::string_view   goal,
                                const sld_options& options = {})
  {
    const program    p {source};
    const sld_result r {p.solve(goal, options)};
    std::string      out;
    for (const sld_answer& a : r.answers) {
      if (!out.empty()) {
        out += " ; ";
      }
      out += a.to_string();
    }
    return out;
  }

  constexpr sld_status status_of(std::string_view   source,
                                 std::string_view   goal,
                                 const sld_options& options = {})
  {
    return program {source}.solve(goal, options).status;
  }

  constexpr std::size_t count(std::string_view source,
                              std::string_view goal)
  {
    return program {source}.solve(goal).answers.size();
  }

  // The descendants of tom, proved by the compiler.
  static_assert(count(family, "ancestor(tom, X)") == 6);
  static_assert(answers(family, "ancestor(X, kim), \\+ parent(_, X)") == "X = tom");
  // The 6 ways of splitting a five-element list with append/3.
  static_assert(count(lists, "append(X, Y, [a, b, c, d, e])") == 6);
  static_assert(answers(lists, "nrev([1, 2, 3], R)") == "R = [3,2,1]");

  // The printed lengths of the prefixes of a list ("[]", "[a]", "[a,b]", "[a,b,c]"), frozen into the program.
  constexpr auto prefix_widths {logical::freeze <[] {
                                  const program            p {"app([], L, L). app([H|T], L, [H|R]) :- app(T, L, R)."};
                                  std::vector<std::size_t> out;
                                  sld_engine               e {p, "app(X, _, [a, b, c])"};
                                  while (const std::optional<sld_answer> a {e.next()}) {
                                    out.push_back(a->bindings[0].value.size());
                                  }
                                  return out;
                                } > ()};
  static_assert(prefix_widths.size() == 4 && prefix_widths[3] == 7);
} // namespace

TEST(logic_sld_compile_time_results)
{
  EXPECT_EQ(prefix_widths.size(), 4U);
  for (std::size_t k {1}; k < prefix_widths.size(); ++k) {
    EXPECT_EQ(prefix_widths[k], (2 * k) + 1);
  }
}

TEST(logic_sld_search_order)
{
  EXPECT_EQ(answers(family, "ancestor(tom, X)"),
            std::string {"X = bob ; X = liz ; X = ann ; X = pat ; X = jim ; X = kim"});
  EXPECT_EQ(answers(lists, "append(X, Y, [a, b])"),
            std::string {"X = [], Y = [a,b] ; X = [a], Y = [b] ; X = [a,b], Y = []"});
  EXPECT_EQ(answers(lists, "member(X, [a, b, a])"), std::string {"X = a ; X = b ; X = a"});
  EXPECT_EQ(answers(lists, "len(L, 2)", sld_options {.max_inferences = 1000, .max_solutions = 1}),
            std::string {"L = [_0,_1]"});
  EXPECT_EQ(answers(lists, "append(X, [c], Y)", sld_options {.max_inferences = 1000, .max_solutions = 3}),
            std::string {"X = [], Y = [c] ; X = [_0], Y = [_0,c] ; X = [_0,_1], Y = [_0,_1,c]"});
  EXPECT_EQ(answers(lists, "X = Y"), std::string {"X = _0, Y = _0"});
  EXPECT_EQ(answers(lists, "member(a, [a, b])"), std::string {"true"});
  EXPECT_EQ(answers(lists, "_Hidden = 1, X = 2"), std::string {"X = 2"});
  EXPECT_EQ(answers(lists, "?- member(X, [a])."), std::string {"X = a"});
  EXPECT_EQ(answers("p(1). p(2). q(X) :- p(X), X > 1.", "q(X)"), std::string {"X = 2"});
  // First-argument filtering skips clauses whose first argument cannot match.
  EXPECT_EQ(answers("k(1, a). k(f(x), b). k(f(x, y), c). k(g, d). k(2, e). k(Y, v).", "k(f(x), W)"),
            std::string {"W = b ; W = v"});
  EXPECT_EQ(answers("k(1, a). k(f(x), b). k(g, d). k(2, e).", "k(2, W)"), std::string {"W = e"});
  EXPECT_EQ(answers("k(1, a). k(f(x), b). k(g, d). k(2, e).", "k(g, W)"), std::string {"W = d"});
  EXPECT_EQ(program {"k(1, a). k(f(x), b). k(g, d). k(2, e)."}.solve("k(Z, W)").answers.size(), 4U);
}

TEST(logic_sld_control_constructs)
{
  const std::string_view src {R"(
    t(1). t(2). t(3).
    first(X) :- t(X), !.
    not_two(X) :- t(X), X \= 2.
    max(X, Y, X) :- X >= Y, !.
    max(_, Y, Y).
    cut_in_branch(X) :- ( t(X), ! ; X = 9 ).
    local_cut(X) :- call((t(X), !)) ; X = 7.
  )"};
  EXPECT_EQ(answers(src, "first(X)"), std::string {"X = 1"});
  EXPECT_EQ(answers(src, "not_two(X)"), std::string {"X = 1 ; X = 3"});
  EXPECT_EQ(answers(src, "max(3, 5, M)"), std::string {"M = 5"});
  EXPECT_EQ(answers(src, "max(5, 3, M)"), std::string {"M = 5"});
  EXPECT_EQ(answers(src, "cut_in_branch(X)"), std::string {"X = 1"});
  EXPECT_EQ(answers(src, "local_cut(X)"), std::string {"X = 1 ; X = 7"});
  EXPECT_EQ(answers(src, "t(X), ( X > 1 -> Y = big ; Y = small )"),
            std::string {"X = 1, Y = small ; X = 2, Y = big ; X = 3, Y = big"});
  EXPECT_EQ(answers(src, "( t(X) -> true ; X = 0 )"), std::string {"X = 1"});
  EXPECT_EQ(answers(src, "( fail -> X = 1 ; X = 0 )"), std::string {"X = 0"});
  EXPECT_EQ(answers(src, "( t(X), X > 5 -> true )"), std::string {""});
  EXPECT_EQ(answers(src, "( t(X), X > 1 -> true )"), std::string {"X = 2"});
  EXPECT_EQ(answers(src, "( (t(X), !, X > 1) -> true ; X = 0 )"), std::string {"X = 0"});
  EXPECT_EQ(answers(src, "\\+ t(4), \\+ \\+ t(1), not(t(5))"), std::string {"true"});
  EXPECT_EQ(answers(src, "\\+ t(1)"), std::string {""});
  EXPECT_EQ(answers(src, "\\+ (t(X), !, X = 2)"), std::string {"X = _0"});
  EXPECT_EQ(answers(src, "( X = 1 ; X = 2 ; X = 3 )"), std::string {"X = 1 ; X = 2 ; X = 3"});
  EXPECT_EQ(answers(src, "t(X), !, t(Y)"), std::string {"X = 1, Y = 1 ; X = 1, Y = 2 ; X = 1, Y = 3"});
  EXPECT_EQ(answers(src, "G = t(X), call(G)"), std::string {"G = t(1), X = 1 ; G = t(2), X = 2 ; G = t(3), X = 3"});
  EXPECT_EQ(answers(src, "G = (t(X), !), G"), std::string {"G = ','(t(1),!), X = 1"});
  // A goal reached through a variable is call(G): its cut is local, so the outer disjunction keeps its alternative.
  EXPECT_EQ(answers(src, "( G = !, G, fail ; true )"), std::string {"G = _0"});
  EXPECT_EQ(answers(src, "( G = !, call(G), fail ; true )"), std::string {"G = _0"});
  EXPECT_EQ(answers(src, "true, fail ; false ; true"), std::string {"true"});
  EXPECT_EQ(answers(src, "!"), std::string {"true"});
}

TEST(logic_sld_builtins)
{
  const std::string_view none {"dummy."};
  EXPECT_EQ(answers(none, "f(X, b) = f(a, Y)"), std::string {"X = a, Y = b"});
  EXPECT_EQ(answers(none, "f(X) \\= f(a)"), std::string {""});
  EXPECT_EQ(answers(none, "f(X) \\= g(a)"), std::string {"X = _0"});
  EXPECT_EQ(answers(none, "X == X, X \\== Y, f(a, 1) == f(a, 1)"), std::string {"X = _0, Y = _1"});
  EXPECT_EQ(answers(none, "X == Y"), std::string {""});
  EXPECT_EQ(answers(none, "a == 1"), std::string {""});
  EXPECT_EQ(answers(none, "1 == 2"), std::string {""});
  EXPECT_EQ(answers(none, "f(a) == g(a)"), std::string {""});
  EXPECT_EQ(answers(none, "f(a) \\== f(a)"), std::string {""});
  EXPECT_EQ(answers(none, "X is 7 + 3 * 2 - 10 // 3"), std::string {"X = 10"});
  EXPECT_EQ(answers(none, "P is +4, N is -4, A is abs(4), B is abs(-4), S is sign(-4), Z is sign(0)"),
            std::string {"P = 4, N = -4, A = 4, B = 4, S = -1, Z = 0"});
  EXPECT_EQ(answers(none, "X is -7 // 2, Y is -7 mod 2, Z is -7 rem 2, W is 7 mod -2"),
            std::string {"X = -3, Y = 1, Z = -1, W = -1"});
  EXPECT_EQ(answers(none, "X is 6 mod 3, Y is 7 mod -1, Z is 7 rem -1, W is 7 // -1"),
            std::string {"X = 0, Y = 0, Z = 0, W = -7"});
  EXPECT_EQ(answers(none, "X is abs(-4) + abs(4), Y is min(3, 2), Z is max(3, 2), W is - (3), V is + 5"),
            std::string {"X = 8, Y = 2, Z = 3, W = -3, V = 5"});
  EXPECT_EQ(answers(none, "A is sign(-5), B is sign(0), C is sign(7)"), std::string {"A = -1, B = 0, C = 1"});
  EXPECT_EQ(answers(none, "1 < 2, 2 > 1, 1 =< 1, 1 >= 1, 2 =:= 1 + 1, 2 =\\= 3"), std::string {"true"});
  EXPECT_EQ(answers(none, "2 < 1"), std::string {""});
  EXPECT_EQ(answers(none, "1 > 2"), std::string {""});
  EXPECT_EQ(answers(none, "2 =< 1"), std::string {""});
  EXPECT_EQ(answers(none, "1 >= 2"), std::string {""});
  EXPECT_EQ(answers(none, "1 =:= 2"), std::string {""});
  EXPECT_EQ(answers(none, "1 =\\= 1"), std::string {""});
  EXPECT_EQ(answers(none, "3 is 1 + 2, \\+ 4 is 1 + 2"), std::string {"true"});
  EXPECT_EQ(answers(none, "X is 9223372036854775807 - 1 + 1"), std::string {"X = 9223372036854775807"});
  EXPECT_EQ(answers(none, "var(X), nonvar(a), atom(a), integer(3), atomic(a), atomic(3), compound(f(x)), "
                    "callable(a), callable(f(x))"),
            std::string {"X = _0"});
  for (const std::string_view failing : {"var(a)", "nonvar(_)", "atom(1)", "integer(a)", "atomic(f(x))",
                                         "compound(a)", "callable(3)"}) {
    EXPECT_EQ(answers(none, failing), std::string {""});
  }
}

TEST(logic_sld_errors)
{
  const std::string_view none {"p(1). p(2)."};
  struct error_case
  {
    std::string_view goal;
    std::string_view message;
  };
  const error_case cases[] {
    {.goal = "X", .message = "instantiation error: unbound goal"},
    {.goal = "call(3)", .message = "type error: callable expected, found 3"},
    {.goal = "q(1)", .message = "existence error: unknown procedure q/1"},
    {.goal = "p(1, 2)", .message = "existence error: unknown procedure p/2"},
    {.goal = "X is Y + 1", .message = "instantiation error: unbound variable in arithmetic"},
    {.goal = "X is foo", .message = "type error: evaluable expected, found foo/0"},
    {.goal = "X is f(1)", .message = "type error: evaluable expected, found f/1"},
    {.goal = "X is sign(1, 2)", .message = "type error: evaluable expected, found sign/2"},
    {.goal = "X is abs(1, 2)", .message = "type error: evaluable expected, found abs/2"},
    {.goal = "X is 1 // 0", .message = "evaluation error: zero divisor"},
    {.goal = "X is 1 mod 0", .message = "evaluation error: zero divisor"},
    {.goal = "X is 9223372036854775807 + 1", .message = "evaluation error: integer overflow"},
    {.goal = "X is -9223372036854775807 - 2", .message = "evaluation error: integer overflow"},
    {.goal = "X is 4611686018427387904 * 2", .message = "evaluation error: integer overflow"},
    {.goal = "X is -1 * -9223372036854775808", .message = "evaluation error: integer overflow"},
    {.goal = "X is -9223372036854775808 * -1", .message = "evaluation error: integer overflow"},
    {.goal = "X is -(-9223372036854775808)", .message = "evaluation error: integer overflow"},
    {.goal = "X is abs(-9223372036854775808)", .message = "evaluation error: integer overflow"},
    {.goal = "X is -9223372036854775808 // -1", .message = "evaluation error: integer overflow"},
    {.goal = "1 < a", .message = "type error: evaluable expected, found a/0"},
    {.goal = "a < 1", .message = "type error: evaluable expected, found a/0"},
    {.goal = "p(X), X > Y", .message = "instantiation error: unbound variable in arithmetic"},
  };
  for (const error_case& c : cases) {
    const sld_result r {program {none}.solve(c.goal)};
    EXPECT(r.status == sld_status::error);
    EXPECT_EQ(r.message, std::string {c.message});
  }
  // Answers found before the error are kept, as a Prolog top level prints them before the exception.
  const sld_result r {program {none}.solve("p(X), (X > 1 -> q ; true)")};
  EXPECT_EQ(r.answers.size(), 1U);
  EXPECT(r.status == sld_status::error);
  EXPECT_EQ(answers(none, "X is 3 * 0, Y is 0 * 3, Z is -2 * 3"), std::string {"X = 0, Y = 0, Z = -6"});
  EXPECT_EQ(answers(none, "X is -9223372036854775807 - 1"), std::string {"X = -9223372036854775808"});
}

TEST(logic_sld_budgets_and_statuses)
{
  const std::string_view loop {"nat(0). nat(N) :- nat(M), N is M + 1. forever :- forever."};
  const sld_result       r    {program {loop}.solve("forever", sld_options {.max_inferences = 1000})};
  EXPECT(r.status == sld_status::inference_limit);
  EXPECT_EQ(r.inferences, 1000U);
  const sld_result s {program {loop}.solve("nat(X)", sld_options {.max_inferences = 100000, .max_solutions = 5})};
  EXPECT(s.status == sld_status::solution_limit);
  EXPECT_EQ(s.answers.size(), 5U);
  EXPECT_EQ(s.answers[4].to_string(), std::string {"X = 4"});
  EXPECT(status_of(loop, "nat(3)", sld_options {.max_inferences = 1000, .max_solutions = 1})
         == sld_status::solution_limit);
  EXPECT(status_of(family, "ancestor(tom, kim)") == sld_status::exhausted);

  // The engine, one answer at a time.
  const program p {family};
  sld_engine    e {p, "parent(tom, X)"};
  EXPECT(e.status() == sld_status::running);
  EXPECT_EQ(e.next()->to_string(), std::string {"X = bob"});
  EXPECT_EQ(e.next()->to_string(), std::string {"X = liz"});
  EXPECT(!e.next().has_value());
  EXPECT(e.status() == sld_status::exhausted);
  EXPECT(!e.next().has_value());
  EXPECT(e.message().empty());
  EXPECT(e.inferences() > 0);
  sld_engine failing {p, "parent(kim, _)"};
  EXPECT(!failing.next().has_value());
  EXPECT(failing.status() == sld_status::exhausted);
  // An error met while backtracking for the next answer.
  const program q {"q(1). q(a). r(X) :- q(X), X > 0."};
  sld_engine    g {q, "r(X)"};
  EXPECT(g.next().has_value());
  EXPECT(!g.next().has_value());
  EXPECT(g.status() == sld_status::error);
}

TEST(logic_sld_occurs_check_and_term_work)
{
  const std::string_view none {"p(X, X). w(f(X), X). w2(_, _). w2(X, X)."};
  EXPECT_EQ(answers(none, "X = f(X)"), std::string {""});
  EXPECT_EQ(answers(none, "p(X, f(X))"), std::string {""});
  EXPECT_EQ(answers(none, "X = f(X)", sld_options {.occurs_check = false}), std::string {"X = f(...)"});
  // Cyclic terms without the occurs check: every walk is capped and ends the query with an error.
  const sld_options open {.max_inferences = 1000, .occurs_check = false, .max_term_work = 1000};
  const program     p    {none};
  for (const std::string_view goal : {"X = f(X), Y = f(Y), X = Y", "X = f(X), Y = f(Y), X == Y",
                                      "X = f(X), Y = f(Y), p(X, Y)", "X = X + 1, Y is X",
                                      "X = f(X), Y = f(Y), w(f(X), Y)"}) {
    const sld_result r {p.solve(goal, open)};
    EXPECT(r.status == sld_status::error);
    EXPECT_EQ(r.message, std::string {"resource error: term too large or cyclic"});
  }
  // The cap met when backtracking into a clause, for the next answer or after a failure.
  const sld_result next {p.solve("X = f(X), Y = f(Y), w2(X, Y)", open)};
  EXPECT_EQ(next.answers.size(), 1U);
  EXPECT(next.status == sld_status::error);
  EXPECT(p.solve("X = f(X), Y = f(Y), w2(X, Y), fail", open).status == sld_status::error);
  // The same cap with the occurs check: a unification whose occurs check exceeds it.
  const sld_options small {.max_term_work = 3};
  EXPECT(p.solve("X = [a, b, c, d], Y = f(X)", small).status == sld_status::error);
  EXPECT(p.solve("X = f(Y), Y = a", small).status == sld_status::exhausted);
  EXPECT(p.solve("Y = g(a, b, c, d), X = Y", small).status == sld_status::error);
  EXPECT(p.solve("Z = f(a,b,c,d), W = Z, Z \\= W", small).status == sld_status::error);
}

TEST(logic_sld_program_building)
{
  program p;
  EXPECT_EQ(p.clause_count(), 0U);
  p.consult("a(1). a(2). b(X) :- a(X). ?- b(X). ?- a(3).");
  EXPECT_EQ(p.clause_count(), 3U);
  EXPECT_EQ(p.predicate_count(), 2U);
  EXPECT_EQ(p.queries().size(), 2U);
  EXPECT_EQ(p.solve(std::size_t {0}).answers.size(), 2U);
  EXPECT(p.solve(std::size_t {1}).answers.empty());
  EXPECT_THROWS((void)p.solve(std::size_t {2}), std::out_of_range);
  // Clauses built as terms.
  auto&         s {p.store()};
  const term_id c {logical::logic::parse_term(s, "a(3)").term};
  p.add_clause(c);
  EXPECT_EQ(p.solve(std::size_t {1}).answers.size(), 1U);
  EXPECT_EQ(static_cast<const program&>(p).store().size(), s.size());
  EXPECT_THROWS(p.add_clause(99999), std::out_of_range);
  EXPECT_THROWS(p.consult(":- a(1)."), std::invalid_argument);
  EXPECT_THROWS(p.consult("X :- a(1)."), std::invalid_argument);
  EXPECT_THROWS(p.consult("3."), std::invalid_argument);
  EXPECT_THROWS(p.consult("X = Y :- true."), std::invalid_argument);
  EXPECT_THROWS(p.consult("! ."), std::invalid_argument);
  EXPECT_THROWS(p.consult("c :- a(1), 3."), std::invalid_argument);
  EXPECT_THROWS(p.consult("c :- (a(1) ; (b(1) -> 3))."), std::invalid_argument);
  EXPECT_THROWS(p.consult("c :- "), parse_error);
  EXPECT_THROWS((void)p.solve("a("), parse_error);
  // Built-in names with another arity are ordinary predicates.
  p.consult("call(X, Y) :- Y = X. true(1).");
  EXPECT_EQ(p.solve("call(a, Y), true(Z)").answers.front().to_string(), std::string {"Y = a, Z = 1"});
  EXPECT_EQ(p.solve("c :- d").status, sld_status::error); // ':-'/2 is no predicate here
}

TEST(logic_sld_arithmetic_edges)
{
  const std::string_view none {"dummy."};
  EXPECT_EQ(answers(none, "X is 7 mod 2, Y is min(1, 2), Z is max(1, 2), W is -1 * 5, V is 5 * -1"),
            std::string {"X = 1, Y = 1, Z = 2, W = -5, V = -5"});
  EXPECT_EQ(answers(none, "X is 5 - 3, Y is -5 - 3, Z is 3 + -5, W is 5 - -3, V is 5 - 0"),
            std::string {"X = 2, Y = -8, Z = -2, W = 8, V = 5"});
  for (const std::string_view goal : {"X is -9223372036854775807 + -5", "X is 9223372036854775807 - -1",
                                      "X is mod(1)", "X is [1]", "X is atom(1)", "\\+ X is [] + 1"}) {
    EXPECT(program {none}.solve(goal).status == sld_status::error);
  }
  // A compound operand keeps evaluation on the iterative path after the flat-expression fast path.
  EXPECT_EQ(answers(none, "A is +(1 + 0), B is -(1 + 0), C is abs(abs(-2)), D is sign(sign(-2)), "
                    "E is (1 + 0) // 2, F is (-7 + 0) mod 2, G is (-7 + 0) rem 2, "
                    "H is min(1 + 0, 2), I is max(1 + 0, 2), J is (5 + 0) // -1, "
                    "K is (5 + 0) mod -1, L is (5 + 0) rem -1, M is 1 + (2 + 0), "
                    "N is min(3 + 0, 2), O is max(3 + 0, 2), P is (-7 + 0) mod -2, "
                    "Q is (6 + 0) mod 3"),
            std::string {"A = 1, B = -1, C = 2, D = -1, E = 0, F = 1, G = -1, H = 1, I = 2, "
                         "J = -5, K = 0, L = 0, M = 3, N = 2, O = 3, P = -1, Q = 0"});
  for (const std::string_view goal : {
    "X is (9223372036854775807 + 0) + 1",
    "X is -(abs(-9223372036854775808))",
    "X is (1 + 0) // 0",
    "X is (-9223372036854775807 - 1) // -1"}) {
    EXPECT(program {none}.solve(goal).status == sld_status::error);
  }
  EXPECT(program {none}.solve("[]").status == sld_status::error);
  EXPECT(program {none}.solve("[a]").status == sld_status::error);
  EXPECT_EQ(answers(none, "f(a) == f(a, b)"), std::string {""});
  EXPECT_EQ(answers("t3(X, X, X). t2(X, f(X)).", "t3(a, Y, Z), t2(W, W)"), std::string {""});
  EXPECT_EQ(answers("t3(X, X, X). t2(X, f(X)).", "t3(a, Y, Z), t2(V, f(Y))"), std::string {"Y = a, Z = a, V = a"});
  EXPECT_EQ(answers("p(f(X), X).", "p(Y, Y)"), std::string {""});
  EXPECT_EQ(answers("q(g(X), X).", "q(Y, f(Y))"), std::string {""});
  EXPECT_EQ(answers("r(a, X, X).", "r(Y, Y, Z)"), std::string {"Y = a, Z = a"});
  // \= whose unification exceeds the work cap.
  EXPECT(program {none}.solve("X = f(X), Y = f(Y), X \\= Y", sld_options {.occurs_check = false, .max_term_work = 100})
         .status
         == sld_status::error);
}

TEST(logic_sld_structured_answers)
{
  const program     p          {lists};
  const sld_options with_terms {.structured = true};
  const sld_result  r          {p.solve("append(X, Y, [a, 1]), Z = f(X, W, W)", with_terms)};
  EXPECT_EQ(r.answers.size(), 3U);
  for (const sld_answer& a : r.answers) {
    EXPECT(a.structured.has_value());
    EXPECT_EQ(a.structured->values.size(), a.bindings.size());
    // The terms print as the text does.
    for (std::size_t k {0}; k < a.bindings.size(); ++k) {
      EXPECT_EQ(a.structured->store.to_string(a.structured->values[k]), a.bindings[k].value);
    }
  }
  // The free variable W is one variable of the answer's store, shared by its two occurrences.
  const auto&                    last {r.answers.back().structured};
  const logical::logic::term_id  z    {last->values[2]};
  EXPECT(last->store.is_compound(z));
  EXPECT_EQ(last->store.arg(z, 1), last->store.arg(z, 2));
  EXPECT(last->store.is_variable(last->store.arg(z, 1)));
  EXPECT_EQ(last->store.name(last->store.arg(z, 1)), std::string_view {"_0"});
  // A free variable shared by two answer values is one variable of the store.
  const sld_result shared {p.solve("X = f(W), Y = g(W)", with_terms)};
  const auto&      both   {shared.answers.front().structured};
  EXPECT_EQ(both->values.size(), 3U); // X, W, Y
  EXPECT_EQ(both->store.arg(both->values[0], 0), both->store.arg(both->values[2], 0));
  // Two distinct free variables stay two variables.
  const sld_result two {p.solve("X = f(A, B)", with_terms)};
  const auto&      ab  {two.answers.front().structured};
  EXPECT(ab->store.arg(ab->values[0], 0) != ab->store.arg(ab->values[0], 1));
  EXPECT_EQ(last->store.to_string(last->values[0]), std::string {"[a,1]"});
  // Without the option, no terms; answers compare by their text.
  const sld_result plain {p.solve("append(X, Y, [a, 1]), Z = f(X, W, W)")};
  EXPECT(!plain.answers.front().structured.has_value());
  EXPECT(plain.answers == r.answers);
  // A cyclic value, possible without the occurs check, closes on '...'.
  const sld_result cyclic {p.solve("X = f(X, a)", sld_options {.occurs_check = false, .structured = true})};
  const auto&      c      {cyclic.answers.front().structured};
  EXPECT_EQ(c->store.to_string(c->values[0]), std::string {"f(...,a)"});
  EXPECT_EQ(cyclic.answers.front().bindings[0].value, std::string {"f(...,a)"});
  // Integers, atoms and lists.
  const sld_result mixed {p.solve("X = [1, -2, 'A b' | T]", with_terms)};
  const auto&      m     {mixed.answers.front().structured};
  EXPECT_EQ(m->store.to_string(m->values[0]), std::string {"[1,-2,'A b'|_0]"});
  EXPECT_EQ(m->store.to_string(m->values[1]), std::string {"_0"});
}

TEST(logic_sld_pausable_search)
{
  const program p                  {lists};
  // nrev of 30 elements takes 496 inferences: in steps of 50, it pauses and resumes without redoing anything.
  sld_engine                e      {p, "nrev([1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30], R)"};
  std::size_t               pauses {0};
  std::optional<sld_answer> a;
  while (!(a = e.next(50))) {
    EXPECT(e.status() == sld_status::paused);
    EXPECT_EQ(e.inferences(), 50 * (pauses + 1));
    ++pauses;
  }
  EXPECT_EQ(pauses, 10U);
  EXPECT(e.status() == sld_status::running);
  const sld_result whole {p.solve("nrev([1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30], R)")};
  EXPECT(*a == whole.answers.front());
  EXPECT_EQ(e.inferences(), whole.inferences);
  EXPECT(!e.next(1000).has_value());
  EXPECT(e.status() == sld_status::exhausted);
  // Enumeration resumes between answers too, and the overall budget still ends the search.
  sld_engine  splits {p, "append(X, Y, [a, b, c])"};
  std::size_t found  {0};
  for (int call {0}; call < 100 && splits.status() != sld_status::exhausted; ++call) {
    found += splits.next(1).has_value() ? 1U : 0U;
  }
  EXPECT_EQ(found, 4U);
  const program loop    {"loop :- loop."};
  sld_engine    looping {loop, "loop", sld_options {.max_inferences = 120}};
  EXPECT(!looping.next(100).has_value());
  EXPECT(looping.status() == sld_status::paused);
  EXPECT(!looping.next(100).has_value());
  EXPECT(looping.status() == sld_status::inference_limit);
  EXPECT_EQ(looping.inferences(), 120U);
  EXPECT(!looping.next(100).has_value());
  // A budget past the counter's range is no limit.
  sld_engine huge {p, "append(X, [], [a])"};
  EXPECT(huge.next(std::numeric_limits<std::size_t>::max()).has_value());
}
