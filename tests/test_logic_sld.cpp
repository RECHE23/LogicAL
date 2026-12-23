// The SLD engine of logical::logic: Prolog's search order, the control constructs (cut, if-then-else, negation,
// call), unification and identity, integer arithmetic and its errors, the type tests, budgets and statuses, and
// queries solved by the compiler (an ancestor query, the splits of a list by append/3).
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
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

// Each key's clauses in the index are those that may match it, in the program's order, for keys of every kind, repeated or not,
// among clauses any key of a category matches.
TEST(sld_the_clause_index_lists_what_matches)
{
  namespace detail = logical::logic::detail;
  std::uint64_t seed {7};
  const auto    below_drawn = [&seed](std::uint64_t below) {
                                seed = (seed * 6364136223846793005ULL) + 1442695040888963407ULL;
                                return (seed >> 33U) % below;
                              };
  for (std::size_t round {0}; round < 400; ++round) {
    const std::size_t                    n {below_drawn(40)};
    std::vector<detail::compiled_clause> clauses(n);
    detail::predicate                    p;
    p.arity = 1;
    for (std::uint32_t cid {0}; cid < n; ++cid) {
      const std::uint64_t key {below_drawn(1U + (round % 12))};
      clauses[cid].head_keys = {{.kind = static_cast<std::uint8_t>(below_drawn(round % 3 == 0 ? 10 : 4)), .key = key == 5 ? detail::word_nil : key}};
      p.clauses.push_back(cid);
    }
    detail::arg_index index;
    detail::build_arg_index(p, index, 0, clauses);
    const auto agrees_with = [&](std::uint32_t offset, std::uint32_t count, std::uint8_t kind, detail::word key) {
                               std::vector<std::uint32_t> want;
                               for (std::uint32_t cid {0}; cid < n; ++cid) {
                                 if (detail::key_matches_concrete(clauses[cid].head_keys[0], kind, key)) {
                                   want.push_back(cid);
                                 }
                               }
                               return want == std::vector<std::uint32_t>(p.index_clauses.begin() + offset, p.index_clauses.begin() + offset + count);
                             };
    EXPECT(agrees_with(index.nil_offset, index.nil_count, 1, detail::word_nil));
    EXPECT(agrees_with(index.list_offset, index.list_count, 4, 0));
    std::size_t filed {0};
    for (const detail::index_slot& slot : index.table) {
      if (slot.kind != 0) {
        ++filed;
        EXPECT(agrees_with(slot.offset, slot.count, slot.kind, slot.key));
      }
    }
    std::vector<std::pair<std::uint8_t, detail::word>> keys;
    for (const detail::compiled_clause& c : clauses) {
      const detail::arg_key k {c.head_keys[0]};
      if (k.kind >= 1U && k.kind <= 3U && !(k.kind == 1U && k.key == detail::word_nil)) {
        keys.emplace_back(k.kind, k.key);
      }
    }
    std::ranges::sort(keys);
    keys.erase(std::ranges::unique(keys).begin(), keys.end());
    EXPECT_EQ(filed, keys.size());
  }
}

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

TEST(logic_sld_dynamic_control_and_meta)
{
  const program p {R"(
    a(1). a(2). b(2). b(3).
    ok.
    '.'(x, y).
    call_var(G) :- G.
    call_var_cont(G, Y) :- G, Y = ok.
    call_disj_var(G, X) :- G ; X = 9.
    call_disj_var_cont(G, X, Y) :- (G ; X = 9), Y = done.
    call_undef :- no_such_pred(1).
    dyn_neg(G) :- call(\+ G).
    dyn_neg_cont(G, X) :- call(\+ G), X = 1.
    dyn_ite_pop(G) :- call((G -> ok ; b(2))).
    dyn_ite_keep(G) :- (true ; fail), call((G -> ok ; b(2))).
  )"};
  // Dynamic disjunction, if-then-else, if-then, negation, call, true, fail, builtins, cut, lists, errors.
  EXPECT_EQ(answers(p.solve("call((a(X) ; b(X)))").answers.size() == 4 ? "ok." : "", "ok"), std::string {"true"});
  EXPECT_EQ(p.solve("call((a(X) ; b(X)))").answers.size(), 4U);
  EXPECT_EQ(p.solve("call((a(X) -> b(X) ; X = 9))").answers.size(), 0U);
  EXPECT_EQ(p.solve("call((a(2) -> X = 1 ; X = 2))").answers.front().to_string(), std::string {"X = 1"});
  EXPECT_EQ(p.solve("call((fail -> X = 1 ; X = 2))").answers.front().to_string(), std::string {"X = 2"});
  EXPECT_EQ(p.solve("call((a(2) -> X = 1))").answers.front().to_string(), std::string {"X = 1"});
  EXPECT_EQ(p.solve("call((fail -> X = 1))").answers.size(), 0U);
  EXPECT_EQ(p.solve("call(call(ok))").answers.size(), 1U);
  EXPECT_EQ(p.solve("call(true)").answers.size(), 1U);
  EXPECT_EQ(p.solve("call(fail)").answers.size(), 0U);
  EXPECT_EQ(p.solve("call((a(X), !))").answers.size(), 1U);
  EXPECT_EQ(p.solve("call([x|y])").answers.size(), 1U);
  EXPECT_EQ(p.solve("call([x|z])").answers.size(), 0U);
  EXPECT_EQ(p.solve("call(1 = 1)").answers.size(), 1U);
  EXPECT_EQ(p.solve("call(1 = 2)").answers.size(), 0U);
  EXPECT_EQ(p.solve("call(X is Y + 1)").status, sld_status::error);
  EXPECT_EQ(p.solve("call(X)").status, sld_status::error);
  EXPECT_EQ(p.solve("call(1)").status, sld_status::error);
  EXPECT_EQ(p.solve("call(2000000000000000000)").status, sld_status::error);
  EXPECT_EQ(p.solve("call(no_such(1))").status, sld_status::error);
  EXPECT_EQ(p.solve("call(no_such_pred(1))").status, sld_status::error);
  EXPECT_EQ(p.solve("no_such(1), ok").status, sld_status::error);
  EXPECT_EQ(p.solve("call((ok ; true))").answers.size(), 2U);
  EXPECT_EQ(p.solve("call_undef").status, sld_status::error);
  EXPECT_EQ(p.solve("1").status, sld_status::error);
  // Meta-variable goals (tail, non-tail, inside disjunction, non-callable small/big int, unbound).
  EXPECT_EQ(p.solve("call_var(ok)").answers.size(), 1U);
  EXPECT_EQ(p.solve("call_var_cont(ok, Y)").answers.front().to_string(), std::string {"Y = ok"});
  EXPECT_EQ(p.solve("call_var(1)").status, sld_status::error);
  EXPECT_EQ(p.solve("call_var(2000000000000000000)").status, sld_status::error);
  EXPECT_EQ(p.solve("call_var(U)").status, sld_status::error);
  EXPECT_EQ(p.solve("call_disj_var(a(X), X)").answers.size(), 3U);
  EXPECT_EQ(p.solve("call_disj_var_cont(a(X), X, Y)").answers.size(), 3U);
  // Dynamic negation with empty continuation (`proceed_now_`) and non-empty continuation, plus pop/keep.
  EXPECT_EQ(p.solve("dyn_neg(fail)").answers.size(), 1U);
  EXPECT_EQ(p.solve("dyn_neg(ok)").answers.size(), 0U);
  EXPECT_EQ(p.solve("dyn_neg_cont(fail, X)").answers.front().to_string(), std::string {"X = 1"});
  EXPECT_EQ(p.solve("dyn_ite_pop(ok)").answers.size(), 1U);
  EXPECT_EQ(p.solve("dyn_ite_keep(ok)").answers.size(), 1U);
  // Dynamic negation followed by another answer on resume (hits `proceed_now_` at top of `run`).
  sld_engine dneg {p, "call(\\+ fail) ; true"};
  EXPECT(dneg.next().has_value());
  EXPECT(dneg.next().has_value());
  EXPECT(!dneg.next().has_value());
  // Dynamic arithmetic comparisons and `is` inside `exec_builtin`.
  EXPECT_EQ(p.solve("call(1 < 2), call(2 =< 2), call(2 >= 1), call(3 =:= 3), call(3 =\\= 4)").answers.size(), 1U);
  EXPECT_EQ(p.solve("call(2 < 1)").answers.size(), 0U);
  EXPECT_EQ(p.solve("call(X is 1 + 2), call(3 is 1 + 2)").answers.front().to_string(), std::string {"X = 3"});
  EXPECT_EQ(p.solve("call(4 is 1 + 2)").answers.size(), 0U);
  EXPECT_EQ(p.solve("call(a is 1 + 2)").answers.size(), 0U);
  EXPECT_EQ(p.solve("call(2000000000000000000 is 2000000000000000000 + 0)").answers.size(), 1U);
  EXPECT_EQ(p.solve("call(1 < Y)").status, sld_status::error);
  // Step-by-step pausing inside `run_dynamic` (including resuming with `dyn_goal_` active).
  sld_engine  dstep {p, "call((a(X), b(X) ; X = 9))"};
  std::size_t dcnt  {0};
  while (dstep.status() == sld_status::running || dstep.status() == sld_status::paused) {
    if (dstep.next(1).has_value()) {
      ++dcnt;
    }
  }
  EXPECT_EQ(dcnt, 2U);
}

TEST(logic_sld_indexing_guards_and_patterns)
{
  const program p {R"(
    % Leading type-test guards on every category plus non-var / other-var head args.
    classify(X, is_var)      :- var(X), !.
    classify(X, is_int)      :- integer(X), !.
    classify(X, is_atom)     :- atom(X), !.
    classify(X, is_compound) :- compound(X), !.
    classify_atomic(X, yes)  :- atomic(X), !.
    classify_atomic(_, no).
    guard_extra(a, X) :- integer(X).
    guard_extra(Y, X) :- integer(X), Y = b.
    all_int(X) :- integer(X), X > 0.
    all_int(Y) :- integer(Y), Y < 0.
    % Secondary indexing: both args split clauses.
    rel(a, 1).
    rel(b, 2).
    rel(c, 2000000000000000000).
    rel(d, f(1)).
    rel(e, [1]).
    % Empty hash table index (only list/nil).
    list_only([], empty).
    list_only([_|_], cons).
    % Arity-1 dot functor (not a cons list).
    dot1('.'(a)).
    dot1_put(X, '.'(X)).
    dot1_body(X, R) :- R = '.'(X).
    % Unseen direct slot in builtin + clause-body preinit_branch_vars cases + 0-arity disj var.
    unseen_builtin(X) :- Y = 1, X = Y.
    br_shared(R) :- (A = 1 ; A = 2), R = A.
    br_live_after(R) :- (A = 1 ; true), R = A.
    br_local_only(R) :- (A = 1, A = 1 ; true), R = 2.
    br_unused_in_br(R) :- (true ; true), A = 1, R = A.
    disj_var0 :- (_ ; true).
    % Non-indexed 2nd/3rd arg head tests for run_head / match_const / match_subargs_write.
    mc_test(1, [1, 2]).
    rh_test(1, [X, Y], s(X, Y)).
    rh_occ(1, X, [X, a]).
    sh_head([1], a).
    sh_head([2], a).
    sh_head([3], a).
    sh_proc2(X) :- X >= 0.
    sh_proc2(0).
    nc_tail0 :- !, ok_step.
    nc_tail_fail :- !, fail.
    coal_pb_const(f(X), Y) :- pair_ok(a, Y).
    coal_pb_reject(f(X, Y), Z) :- pair_ok(Z, Y).
    % Nested head patterns, sub_const (read/write), sub_void, get_list/get_str failures.
    nest(f(g(X), [1, X], _, [a, b]), X).
    head_list([1 | T], T).
    head_list_dup([H, H], H).
    head_list_void([H | _], H).
    head_str(s(a, X), X).
    head_str_const(s(1, [2, 3]), ok).
    head_big(2000000000000000000, big).
    head_ground_list([1, 2], ok).
    head_ground_str(k(1, 2), ok).
    % Build subargs with sub_var, sub_void, sub_const, sub_val, and allow_direct_slot.
    mk_pair(R) :- R = pair(X, X, _, a, f(X)).
    mk_direct(X) :- pair_ok(Y, Y), X = Y.
    pair_ok(Z, Z).
    % Register coalescing edge cases (k > r, k == r compound, k < r, dynamic tail, non-var tail, head-only var).
    coal_swap(X, Y) :- pair_ok(Y, X).
    coal_wrap(X, Y) :- pair_ok(f(X), Y).
    coal_drop(X, Y) :- pair_ok(Y, Y).
    coal_dyn_var(X) :- X.
    coal_dyn_call(X) :- call(X).
    coal_passb_const(f(X), Y) :- pair_ok(a, Y), X = 1.
    coal_passb_reject(f(X, Y), Z) :- pair_ok(Y, Z), X = Y.
    coal_head_only(X, X) :- ok_step, ok_step.
    ok_step.
    % Neck cuts: cut-fact, neck-cut body, neck-cut direct tail call.
    nc_fact(1) :- !.
    nc_fact(2).
    nc_body(1, Y) :- !, Y = a.
    nc_body(_, b).
    nc_tail(1, Y) :- !, nc_target(Y).
    nc_tail(_, fallback).
    nc_target(hit).
    % Shallow backtracking across 3 clauses and committing before every body control op.
    sh_cont(X, R) :- X > 0, ok_step, R = X.
    sh_cont(_, zero).
    sh_exec(X, R) :- X > 0, nc_target(R).
    sh_exec(_, zero).
    sh_proc(X) :- X > 0.
    sh_proc(0).
    sh_ite(X, R) :- (X > 0 -> R = pos ; R = neg).
    sh_ite(_, other).
    sh_alt(X, R) :- (R = X ; R = alt).
    sh_alt(_, other).
    sh_dyn(X) :- call(X).
    sh_dyn(ok_step).
    sh_three(1) :- fail.
    sh_three(2) :- fail.
    sh_three(3).
  )"};
  EXPECT_EQ(p.solve("classify(_, K)").answers.front().to_string(), std::string {"K = is_var"});
  EXPECT_EQ(p.solve("classify(7, K)").answers.front().to_string(), std::string {"K = is_int"});
  EXPECT_EQ(p.solve("classify(2000000000000000000, K)").answers.front().to_string(), std::string {"K = is_int"});
  EXPECT_EQ(p.solve("classify(foo, K)").answers.front().to_string(), std::string {"K = is_atom"});
  EXPECT_EQ(p.solve("classify(f(1), K)").answers.front().to_string(), std::string {"K = is_compound"});
  EXPECT_EQ(p.solve("classify([1], K)").answers.front().to_string(), std::string {"K = is_compound"});
  EXPECT_EQ(p.solve("classify_atomic(foo, K)").answers.front().to_string(), std::string {"K = yes"});
  EXPECT_EQ(p.solve("classify_atomic(5, K)").answers.front().to_string(), std::string {"K = yes"});
  EXPECT_EQ(p.solve("classify_atomic(f(1), K)").answers.front().to_string(), std::string {"K = no"});
  EXPECT_EQ(p.solve("guard_extra(b, 3)").answers.size(), 1U);
  EXPECT_EQ(p.solve("all_int(-2)").answers.size(), 1U);
  EXPECT_EQ(p.solve("rel(X, 2000000000000000000)").answers.front().to_string(), std::string {"X = c"});
  EXPECT_EQ(p.solve("rel(X, f(1))").answers.front().to_string(), std::string {"X = d"});
  EXPECT_EQ(p.solve("rel(X, [1])").answers.front().to_string(), std::string {"X = e"});
  EXPECT_EQ(p.solve("list_only(foo, K)").answers.size(), 0U);
  EXPECT_EQ(p.solve("dot1('.'(a)), dot1_put(a, D)").answers.front().to_string(), std::string {"D = .(a)"});
  EXPECT_EQ(p.solve("dot1_body(a, D)").answers.front().to_string(), std::string {"D = .(a)"});
  EXPECT_EQ(p.solve("unseen_builtin(X)").answers.front().to_string(), std::string {"X = 1"});
  EXPECT_EQ(p.solve("br_shared(R)").answers.size(), 2U);
  EXPECT_EQ(p.solve("br_live_after(R)").answers.size(), 2U);
  EXPECT_EQ(p.solve("br_local_only(R)").answers.size(), 2U);
  EXPECT_EQ(p.solve("br_unused_in_br(R)").answers.size(), 2U);
  EXPECT_EQ(p.solve("disj_var0").status, sld_status::error);
  EXPECT_EQ(p.solve("mc_test(1, foo)").answers.size(), 0U);
  EXPECT_EQ(p.solve("rh_test(1, atom_not_list, _)").answers.size(), 0U);
  EXPECT_EQ(p.solve("rh_test(1, [a, b], other(a, b))").answers.size(), 0U);
  EXPECT_EQ(p.solve("rh_test(1, [a, b], atom_not_str)").answers.size(), 0U);
  EXPECT_EQ(p.solve("rh_occ(1, [1], Y)").answers.size(), 1U);
  EXPECT_EQ(p.solve("rh_occ(1, [1], Y)", sld_options {.occurs_check = false}).answers.size(), 1U);
  EXPECT_EQ(p.solve("rh_occ(1, f(1), Y)").answers.size(), 1U);
  EXPECT_EQ(p.solve("rh_occ(1, f(Y), Y)").answers.size(), 0U);
  EXPECT_EQ(p.solve("sh_head([3], a)").answers.size(), 1U);
  EXPECT_EQ(p.solve("sh_proc2(0)").answers.size(), 2U);
  EXPECT_EQ(p.solve("nc_tail0").answers.size(), 1U);
  EXPECT_EQ(p.solve("nc_tail_fail").answers.size(), 0U);
  EXPECT_EQ(p.solve("coal_pb_const(f(1), a), coal_pb_reject(f(1, 2), 2)").answers.size(), 1U);
  for (const std::string_view g : {"nc_tail0", "nc_tail_fail"}) {
    sld_engine se {p, g};
    while (se.status() == sld_status::running || se.status() == sld_status::paused) {
      (void)se.next(1);
    }
  }
  // Nested head patterns (read, write, mismatches, occurs check in write mode).
  EXPECT_EQ(p.solve("nest(f(g(z), [1, z], 9, [a, b]), R)").answers.front().to_string(), std::string {"R = z"});
  EXPECT_EQ(p.solve("nest(f(g(z), [2, z], 9, [a, b]), R)").answers.size(), 0U);
  EXPECT_EQ(p.solve("nest(T, q)").answers.front().to_string(), std::string {"T = f(g(q),[1,q],_0,[a,b])"});
  EXPECT_EQ(p.solve("head_list([1, 2], T)").answers.front().to_string(), std::string {"T = [2]"});
  EXPECT_EQ(p.solve("head_list(atom_not_list, T)").answers.size(), 0U);
  EXPECT_EQ(p.solve("head_list_dup([a, a], H)").answers.front().to_string(), std::string {"H = a"});
  EXPECT_EQ(p.solve("head_list_dup([a, b], H)").answers.size(), 0U);
  EXPECT_EQ(p.solve("head_list_void([a, b], H)").answers.front().to_string(), std::string {"H = a"});
  EXPECT_EQ(p.solve("head_str(s(a, 5), R)").answers.front().to_string(), std::string {"R = 5"});
  EXPECT_EQ(p.solve("head_str(other(a, 5), R)").answers.size(), 0U);
  EXPECT_EQ(p.solve("head_str(s(b, 5), R)").answers.size(), 0U);
  EXPECT_EQ(p.solve("head_str(not_str, R)").answers.size(), 0U);
  EXPECT_EQ(p.solve("head_str_const(T, ok)").answers.front().to_string(), std::string {"T = s(1,[2,3])"});
  EXPECT_EQ(p.solve("head_big(2000000000000000000, R)").answers.front().to_string(), std::string {"R = big"});
  EXPECT_EQ(p.solve("head_big(2000000000000000001, R)").answers.size(), 0U);
  EXPECT_EQ(p.solve("head_ground_list([1, 2], ok)").answers.size(), 1U);
  EXPECT_EQ(p.solve("head_ground_str(k(1, 2), ok)").answers.size(), 1U);
  EXPECT_EQ(p.solve("head_ground_list(X, ok)", sld_options {.occurs_check  = false}).answers.size(), 1U);
  EXPECT_EQ(p.solve("head_ground_list(X, ok)", sld_options {.max_term_work = 1}).status, sld_status::error);
  // Occurs check in match_subargs_write (on list & str, with occurs_check true and false).
  EXPECT_EQ(p.solve("head_list_dup([X, f(X)], R)").answers.size(), 0U);
  EXPECT_EQ(p.solve("head_str(s(a, X), Y), head_list(X, Y)", sld_options {.occurs_check = false}).answers.size(), 1U);
  EXPECT_EQ(p.solve("X = f(Y), head_list(Y, X)").answers.size(), 0U);
  EXPECT_EQ(p.solve("X = f(a), head_list(Y, X)", sld_options {.occurs_check = false}).answers.size(), 1U);
  EXPECT_EQ(p.solve("mk_pair(R)").answers.size(), 1U);
  EXPECT_EQ(p.solve("mk_direct(X)").answers.size(), 1U);
  EXPECT_EQ(p.solve("coal_swap(1, 1), coal_wrap(a, f(a)), coal_drop(1, 2)").answers.size(), 1U);
  EXPECT_EQ(p.solve("coal_dyn_var(ok_step), coal_dyn_call(ok_step)").answers.size(), 1U);
  EXPECT_EQ(p.solve("coal_passb_const(f(1), a), coal_passb_reject(f(1, 1), 1)").answers.size(), 1U);
  EXPECT_EQ(p.solve("coal_head_only(a, a)").answers.size(), 1U);
  // Neck cuts normal + step=1 pausing (covers both fast path and budget-fallback path).
  EXPECT_EQ(p.solve("nc_fact(1)").answers.size(), 1U);
  EXPECT_EQ(p.solve("nc_body(1, Y)").answers.front().to_string(), std::string {"Y = a"});
  EXPECT_EQ(p.solve("nc_tail(1, Y)").answers.front().to_string(), std::string {"Y = hit"});
  for (const std::string_view g : {"nc_fact(1)", "nc_body(1, Y)", "nc_tail(1, Y)"}) {
    sld_engine  se   {p, g};
    std::size_t hits {0};
    while (se.status() == sld_status::running || se.status() == sld_status::paused) {
      if (se.next(1).has_value()) {
        ++hits;
      }
    }
    EXPECT_EQ(hits, 1U);
  }
  // Shallow commits before every body op + 3-clause shallow backtrack (empty and non-empty choicepoint stack).
  EXPECT_EQ(p.solve("sh_cont(1, R)").answers.size(), 2U);
  EXPECT_EQ(p.solve("sh_exec(1, R)").answers.size(), 2U);
  EXPECT_EQ(p.solve("sh_proc(1)").answers.size(), 1U);
  EXPECT_EQ(p.solve("sh_ite(1, R)").answers.size(), 2U);
  EXPECT_EQ(p.solve("sh_alt(1, R)").answers.size(), 3U);
  EXPECT_EQ(p.solve("sh_dyn(ok_step)").answers.size(), 2U);
  EXPECT_EQ(p.solve("sh_three(X)").answers.front().to_string(), std::string {"X = 3"});
  EXPECT_EQ(p.solve("(true ; fail), sh_three(X)").answers.size(), 1U);
  // Pausing while shallow choicepoint is uncommitted (hits commit_shallow in check_budget_slow).
  sld_engine sh_pause {p, "sh_proc(1)"};
  EXPECT(!sh_pause.next(1).has_value());
  EXPECT(sh_pause.status() == sld_status::paused);
  EXPECT(sh_pause.next(100).has_value());
  // Non-tail disjunction / if-then-else / preinit_branch_vars with shared & single-occ vars.
  EXPECT_EQ(p.solve("(X = 1 ; X = 2), Y = X").answers.size(), 2U);
  EXPECT_EQ(p.solve("(true -> X = 1 ; X = 2), Y = X").answers.front().to_string(), std::string {"X = 1, Y = 1"});
  EXPECT_EQ(p.solve("((_ = 1, A = 2) ; A = 3), B = A").answers.size(), 2U);
  EXPECT_EQ(p.solve("((A = 1, B = 2) ; B = 3), C = A").answers.size(), 2U);
  EXPECT_EQ(p.solve("((A = 1, B = 2) ; B = 3), C = 9").answers.size(), 2U);
}

TEST(logic_sld_arith_bigints_unify_and_stacks)
{
  const program     p    {R"(
    % Arithmetic fast ops: a_is_add_imm (+, -, out-of-range, first/void/bound, non-tail, bigints, overflow).
    inc_void(X) :- _ is X + 1.
    inc_first(X, Y) :- Z is X + 1, Y = Z.
    dec_first(X, Y) :- Z is X - 1, Y = Z.
    big_imm(X, Y) :- Y is X + 40000, Y > 0.
    neg_big_imm(X, Y) :- Y is X - 40000.
    neg_small_imm(X, Y) :- Y is X + (-40000).
    add_vars(X, Y, Z) :- Z is X + Y.
    add_expr(X, Y) :- Y is X + 1.
    general_void :- _ is 1 + 2.
    general_first(Y) :- Z is 1 + 2, Y = Z.
    general_var(X, Y) :- Y is X * 2.
    arith_unseen_var :- _ is _ + 0.
    arith_unseen_slot(Y) :- Y is Z + 0, Z = 1.
    cmp_vars(X, Y) :- X < Y.
    cmp_vimm(X) :- X < 10.
    cmp_unseen_v :- _ < _.
    cmp_unseen_i :- _ < 5.
    cmp_unseen_l(Y) :- U < Y, U = 1.
    cmp_void_r(X) :- X < _.
    cmp_unseen_r(X) :- X < V, V = 1.
    cmp_unseen_i2 :- U < 5, U = 1.
    spin :- spin.
    dyn_spin(0) :- !.
    dyn_spin(N) :- N > 0, true, N1 is N - 1, call(dyn_spin(N1)).
    % Deep recursive predicate with choicepoints, continuations, trailing, and cp_args (> 256 depth).
    deep_grow(0, _, ok) :- !.
    deep_grow(N, X, R) :- N > 0, N1 is N - 1, X = s(Y), deep_grow(N1, Y, R1), R = R1.
    deep_grow(_, _, alt).
  )"};
  // a_is_add_imm, a_is, a_push_var, eval_arith_word, bind_arith_result, bigints, overflow.
  EXPECT_EQ(p.solve("inc_void(5), inc_first(5, 6), dec_first(5, 4)").answers.size(), 1U);
  EXPECT_EQ(p.solve("big_imm(1, 40001), neg_big_imm(40001, 1)").answers.size(), 1U);
  EXPECT_EQ(p.solve("neg_small_imm(40001, 1), add_vars(2, 3, 5)").answers.size(), 1U);
  EXPECT_EQ(p.solve("cmp_unseen_l(5)").status, sld_status::error);
  EXPECT_EQ(p.solve("cmp_void_r(5)").status, sld_status::error);
  EXPECT_EQ(p.solve("cmp_unseen_r(5)").status, sld_status::error);
  EXPECT_EQ(p.solve("cmp_unseen_i2").status, sld_status::error);
  EXPECT_EQ(p.solve("1 == 2").answers.size(), 0U);
  EXPECT_EQ(p.solve("a == b").answers.size(), 0U);
  EXPECT_EQ(p.solve("add_expr(1 + 2, 4)").answers.size(), 1U);
  EXPECT_EQ(p.solve("add_expr(2000000000000000000, 2000000000000000001)").answers.size(), 1U);
  EXPECT_EQ(p.solve("add_expr(9223372036854775807, Y)").status, sld_status::error);
  EXPECT_EQ(p.solve("add_expr(5, a)").answers.size(), 0U);
  EXPECT_EQ(p.solve("add_expr(2000000000000000000, 2000000000000000000)").answers.size(), 0U);
  EXPECT_EQ(p.solve("general_void, general_first(3), general_var(4, 8)").answers.size(), 1U);
  EXPECT_EQ(p.solve("general_var(1 + 2, 6)").answers.size(), 1U);
  EXPECT_EQ(p.solve("general_var(2000000000000000000, Y)").answers.size(), 1U);
  EXPECT_EQ(p.solve("general_var(9223372036854775807 + 1, Y)").status, sld_status::error);
  EXPECT_EQ(p.solve("X = (2000000000000000000 + 1), Y is X").answers.size(), 1U);
  EXPECT_EQ(p.solve("X = (9223372036854775807 + 1), Y is X").status, sld_status::error);
  EXPECT_EQ(p.solve("arith_unseen_var").status, sld_status::error);
  EXPECT_EQ(p.solve("arith_unseen_slot(Y)").status, sld_status::error);
  // a_cmp_vars & a_cmp_vimm slow fallback paths (ok, fail, error) + unseen operands.
  EXPECT_EQ(p.solve("cmp_vars(2000000000000000000, 2000000000000000001)").answers.size(), 1U);
  EXPECT_EQ(p.solve("cmp_vars(2000000000000000001, 2000000000000000000)").answers.size(), 0U);
  EXPECT_EQ(p.solve("cmp_vimm(1 + 2)").answers.size(), 1U);
  EXPECT_EQ(p.solve("cmp_vimm(2000000000000000000)").answers.size(), 0U);
  EXPECT_EQ(p.solve("cmp_unseen_v").status, sld_status::error);
  EXPECT_EQ(p.solve("cmp_unseen_i").status, sld_status::error);
  // unify_words (bigints, nested lists, nested occurs-check, nested tag/atom/bigint mismatch, ref ordering).
  EXPECT_EQ(p.solve("X = 2000000000000000000, Y = 2000000000000000000, X = Y").answers.size(), 1U);
  EXPECT_EQ(p.solve("X = 2000000000000000000, Y = 2000000000000000001, X = Y").answers.size(), 0U);
  EXPECT_EQ(p.solve("X = f(2000000000000000000), Y = f(2000000000000000000), X = Y").answers.size(), 1U);
  EXPECT_EQ(p.solve("X = f(2000000000000000000), Y = f(2000000000000000001), X = Y").answers.size(), 0U);
  EXPECT_EQ(p.solve("[1, 2, A] = [1, 2, 3], A == 3").answers.size(), 1U);
  EXPECT_EQ(p.solve("[1, 2, A] = [1, 3, B]").answers.size(), 0U);
  EXPECT_EQ(p.solve("f(X) = f(g(X))").answers.size(), 0U);
  EXPECT_EQ(p.solve("f(a) = f(1)").answers.size(), 0U);
  EXPECT_EQ(p.solve("f(a) = f(b)").answers.size(), 0U);
  EXPECT_EQ(p.solve("A = B, B = C, C = A").answers.size(), 1U);
  // identical_words (bigints, lists, compound).
  EXPECT_EQ(p.solve("2000000000000000000 == 2000000000000000000, 2000000000000000000 \\== 2000000000000000001").answers.size(), 1U);
  EXPECT_EQ(p.solve("[1, 2] == [1, 2], [1, 2] \\== [1, 3]").answers.size(), 1U);
  // eval_type_test on bigint and list.
  EXPECT_EQ(p.solve("integer(2000000000000000000), atomic(2000000000000000000), compound([1]), callable([1])").answers.size(), 1U);
  // Bigint and cyclic list structured copy_out & write_word.
  const sld_options cyc_opts {.occurs_check = false, .structured = true};
  const sld_result  big_res  {p.solve("X = 2000000000000000000", cyc_opts)};
  EXPECT_EQ(big_res.answers.front().structured->store.to_string(big_res.answers.front().structured->values[0]),
            std::string {"2000000000000000000"});
  const sld_result clist     {p.solve("X = [1 | X]", cyc_opts)};
  EXPECT_EQ(clist.answers.front().bindings[0].value, std::string {"[1|...]"});
  EXPECT_EQ(clist.answers.front().structured->store.to_string(clist.answers.front().structured->values[0]),
            std::string {"[1|...]"});
  const sld_result clist2 {p.solve("X = [X]", cyc_opts)};
  EXPECT_EQ(clist2.answers.front().bindings[0].value, std::string {"[...]"});
  // Deep stack growth forcing doubling on all 6 fast_stacks (heap, trail, env, cont, cp_args, choicepoints).
  EXPECT_EQ(p.solve("deep_grow(300, _, R)", sld_options {.max_solutions = 1}).answers.front().to_string(),
            std::string {"R = ok"});
  // Stop flag: pre-set, small budget (< 256), and mid-search polling (> 256).
  std::atomic<bool> flag        {true};
  sld_engine        pre_stopped {p, "deep_grow(10, _, R)"};
  EXPECT(!pre_stopped.next(1000, &flag).has_value());
  EXPECT(pre_stopped.status() == sld_status::paused);
  flag.store(false);
  sld_engine small_lim {p, "deep_grow(300, _, R)", sld_options {.max_inferences = 50}};
  EXPECT(!small_lim.next(1000, &flag).has_value());
  EXPECT(small_lim.status() == sld_status::inference_limit);
  sld_engine mid_poll {p, "deep_grow(300, _, R)"};
  EXPECT(mid_poll.next(100000, &flag).has_value());
  // Hit poll_stride inside direct tail-call loop and inside run_dynamic (check_budget_slow returns true).
  sld_engine spin_poll {p, "spin", sld_options {.max_inferences = 300}};
  EXPECT(!spin_poll.next(1000, &flag).has_value());
  EXPECT(spin_poll.status() == sld_status::inference_limit);
  std::string dyn_goal {"call((true"};
  for (int k {0}; k < 300; ++k) {
    dyn_goal += ", true";
  }
  dyn_goal += "))";
  sld_engine dyn_poll {p, dyn_goal};
  EXPECT(dyn_poll.next(10000, &flag).has_value());
  // Flip stop flag mid-search so check_budget_slow observes stop_requested(stop) == true.
  std::atomic<bool> mid_flag {false};
  std::thread       stopper  {[&mid_flag] {
                                std::this_thread::sleep_for(std::chrono::milliseconds {5});
                                mid_flag.store(true, std::memory_order_relaxed);
                              }};
  sld_engine mid_stop {p, "spin", sld_options {.max_inferences = std::numeric_limits<std::size_t>::max()}};
  EXPECT(!mid_stop.next(std::numeric_limits<std::size_t>::max(), &mid_flag).has_value());
  EXPECT(mid_stop.status() == sld_status::paused);
  stopper.join();
}

// Compile-time verification of the compiled bytecode engine: guard indexing, secondary indexing,
// neck cuts, arithmetic fast paths, and dynamic call/1 all execute inside constant expressions.
static_assert([] {
                const program p {R"(
    kind(X, int) :- integer(X), !.
    kind(X, atom) :- atom(X), !.
    kind(_, other).
    pair(a, 1).
    pair(b, 2).
    fact(0, 1) :- !.
    fact(N, F) :- N > 0, N1 is N - 1, fact(N1, F1), F is N * F1.
  )"};
                const sld_result r1 {p.solve("kind(42, K)")};
                const sld_result r2 {p.solve("pair(X, 2)")};
                const sld_result r3 {p.solve("fact(6, F)")};
                const sld_result r4 {p.solve("call((pair(a, V) ; pair(b, V)))")};
                return r1.answers.size() == 1 && r1.answers[0].bindings[0].value == "int"
                       && r2.answers.size() == 1 && r2.answers[0].bindings[0].value == "b"
                       && r3.answers.size() == 1 && r3.answers[0].bindings[0].value == "720"
                       && r4.answers.size() == 2 && r4.answers[1].bindings[0].value == "2";
              }());
