// Grounding, safety, arithmetic, intervals, pools and simplification for logical::asp.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <logical/asp/asp.hpp>
#include <sciforge/test/framework.hpp>

using logical::asp::answer_set_solver;
using logical::asp::ground;
using logical::asp::program;

namespace {
  std::vector<std::string> answers(std::string_view text)
  {
    answer_set_solver        solver {ground(program {text})};
    std::vector<std::string> out;
    while (solver.next() == logical::sat::status::satisfiable) {
      std::string answer;
      for (const std::string& atom : solver.answer()) {
        answer += (answer.empty() ? "" : " ") + atom;
      }
      out.push_back(std::move(answer));
    }
    std::ranges::sort(out);
    return out;
  }

  void expect_ground_error(std::string_view source,
                           std::string_view message)
  {
    bool caught {false};
    try {
      (void)ground(program {source});
    } catch (const std::invalid_argument& error) {
      caught = true;
      EXPECT(std::string_view {error.what()}.find(message) != std::string_view::npos);
    }
    EXPECT(caught);
  }
} // namespace

TEST(asp_ground_safety_and_intervals)
{
  expect_ground_error("p(X) :- not q(X).", "line 1: unsafe variable X");
  expect_ground_error("p(X) :- q(X), not r(Y).", "line 1: unsafe variable Y");
  expect_ground_error("p(_) :- q(1).", "line 1: an anonymous variable in a head");
  expect_ground_error("p :- X != _.", "line 1: an anonymous variable in a comparison");
  expect_ground_error("p :- X = 1..2, Y < 3.", "line 1: unsafe variable Y");
  expect_ground_error("p :- 1..2 = 3.", "line 1: an interval in a body outside 'X = a..b'");
  expect_ground_error("p(X) :- q(1..2).", "line 1: an interval in a body atom");

  const program p {R"(
    d(1..4).
    interval(X) :- X = 1..4.
    reverse(X) :- 4 = X.
    head(1..2; 4) :- d(3).
    empty(4..3).
    nested(f(1..2,3..4)).
    #show.
    #show interval/1. #show reverse/1. #show head/1. #show nested/1.
  )"};
  const auto    g {ground(p)};
  EXPECT_EQ(g.symbols().to_string(g.facts()[0]), "d(1)");
  EXPECT(g.rules().empty());
  EXPECT_EQ(g.facts().size(), 16U);
  EXPECT_EQ(g.shown_facts().size(), 12U);
  EXPECT_EQ(answers("d(1..3). p(X) :- X = 1..3, X != 2. #show p/1."),
            std::vector<std::string> {"p(1) p(3)"});
}

TEST(asp_ground_arithmetic_edges)
{
  // Within 32 bits these match clingo 5.8.3. Beyond, clingo wraps its 32-bit integers while LogicAL computes with
  // checked 64-bit integers and drops the atom on overflow, like any other undefined operation.
  EXPECT_EQ(answers(R"(
    p(1 ** -2).
    q(-1 ** -2).
    r(3037000500 * 3037000500).
    s(9223372036854775807 + 1).
  )"),
            std::vector<std::string> {"p(0) q(0)"});

  EXPECT_EQ(answers(R"(
    value(sum, 9223372036854775807 + 0).
    value(overflow_add, 9223372036854775807 + 1).
    value(overflow_add_negative, (-9223372036854775807 - 1) + -1).
    value(underflow_sub, -9223372036854775807 - 2).
    value(overflow_sub, 9223372036854775807 - -1).
    value(overflow_mul, 3037000500 * 3037000500).
    value(overflow_mul_negative, 3037000500 * -3037000500).
    value(overflow_neg_mul, -3037000500 * 3037000500).
    value(overflow_two_negative, -3037000500 * -3037000500).
    value(div_zero, 1 / 0).
    value(rem_zero, 1 \ 0).
    value(min_div, (-9223372036854775807 - 1) / -1).
    value(min_abs, |-9223372036854775807 - 1|).
    value(pow_zero, 0 ** -1).
    value(pow_one, 1 ** -2).
    value(pow_minus_one, -1 ** -3).
    value(pow_minus_one_even, -1 ** -2).
    value(pow_other, 2 ** -3).
    value(pow_overflow, 9223372036854775807 ** 2).
    value(pow_result_overflow, 3037000500 ** 3).
    value(pow_result_overflow_late, 3037000499 ** 3).
    value(power, 2 ** 3 ** 2).
    value(divide, -7 / 3).
    value(remainder, -7 \ 3).
    value(abs, |-7|).
    #show.
    #show value/2.
  )"),
            std::vector<std::string> {R"(value(abs,7) value(divide,-2) value(pow_minus_one,0) value(pow_minus_one_even,0) value(pow_one,0) value(pow_other,0) value(power,512) value(remainder,-1) value(sum,9223372036854775807))"});

  EXPECT_EQ(answers(R"(
    nonnumber(a + 1).
    function(f(1) + 2).
    ok(1..1).
    empty(9..8).
    maximum(9223372036854775807..9223372036854775807).
    nested_empty(f(4..3)).
    bad_absolute(|a|).
    #show.
    #show ok/1. #show maximum/1.
  )"),
            std::vector<std::string> {"maximum(9223372036854775807) ok(1)"});
}

TEST(asp_ground_matching_comparisons_and_projection)
{
  const std::string_view source {R"(
    d(0..39).
    seed(a; "s"; f(1); -3; 2).
    chain(X,Y) :- d(X), d(Y), X + 1 = Y, X < 37.
    indexed(X,Z) :- chain(X,Y), d(Z), X = Z, Y >= Z.
    lookup(X) :- d(X), indexed(X,X).
    projected(X) :- d(X), not q(X,_).
    projected_twice(X) :- d(X), not not q(X,_).
    q(3,4).
    q(7,8).
    ordered(X,Y) :- seed(X), seed(Y), X < Y.
    less_equal(X) :- seed(X), X <= X.
    equal(X) :- seed(X), X == X.
    greater(X) :- seed(X), X > -4.
    assignments(X) :- d(X), 2 = X.
    failure(X) :- d(X), 1 / (X-1) = 1.
    self(X) :- self(X), d(X).
    q(f(2)). q(g(1,2)).
    pair(1,1). pair(1,2). pair(1,3). pair(2,4). calc(2,3). calc(2,4).
    fixed_match :- q(3).
    constant_match(X) :- pair(1,X).
    function_match(X) :- q(f(X)).
    function_inner(X) :- q(g(X,2)).
    function_mismatch(X) :- q(f(X,1)).
    repeated_match(X) :- pair(X,X).
    arithmetic_match(X) :- d(X), q(X+1).
    deferred_match(X) :- calc(X,X+1).
    undefined_assignment(X,Y) :- d(X), Y = 1 / (X-X).
    failing_assignment(X) :- d(1), f(X) = 1..2.
    undefined_indexed(X,Y) :- d(X), q(1 / (X-X),Y).
    empty_index(X) :- d(X), never(X,1).
    absent_index(X) :- d(X), never(X,1).
    undefined_probe(X) :- d(X), q(1 / (X-X)).
    r(1). s(X) :- r(X).
    #show.
    #show lookup/1. #show projected/1. #show projected_twice/1. #show ordered/2.
    #show assignments/1. #show failure/1. #show s/1. #show less_equal/1. #show equal/1.
    #show greater/1. #show function_match/1. #show function_inner/1.
  )"};
  const auto             out    {answers(source)};
  EXPECT_EQ(out.size(), 1U);
  EXPECT(out.front().find("assignments(2)") != std::string::npos);
  EXPECT(out.front().find("failure(2)") != std::string::npos);
  EXPECT(out.front().find("lookup(0)") != std::string::npos);
  EXPECT(out.front().find("lookup(36)") != std::string::npos);
  EXPECT(out.front().find("s(1)") != std::string::npos);
  EXPECT(out.front().find("projected(0)") != std::string::npos);
  EXPECT(out.front().find("projected(3)") == std::string::npos);
  EXPECT(out.front().find("projected_twice(3)") != std::string::npos);
  EXPECT(out.front().find("ordered(-3,2)") != std::string::npos);
  EXPECT(out.front().find("ordered(2,a)") != std::string::npos);
  EXPECT(out.front().find(R"(ordered(a,"s"))") != std::string::npos);
  EXPECT(out.front().find(R"(ordered("s",f(1)))") != std::string::npos);
}

TEST(asp_ground_simplifies_certain_possible_and_absent)
{
  const auto g {ground(program {R"(
    base.
    certain :- base.
    follows :- certain.
    blocked :- not base.
    absent_ok :- not absent.
    double_ok :- not not base.
    double_bad :- not not absent.
    possible :- not choice.
    choice :- not possible.
    positive :- choice, certain.
    :- broken, not absent.
    p(X) :- q(X), not absent.
    q(1).
    -c. c :- c, base. -c :- -c.
  )"})};
  EXPECT(!g.inconsistent());
  EXPECT(g.facts().size() >= 8U);
  EXPECT(g.atom_count() > 0U);
  for (std::uint32_t a {0}; a < g.atom_count(); ++a) {
    EXPECT(!g.to_string(g.atom(a)).empty());
  }
  EXPECT_EQ(answers("a. :- a."), std::vector<std::string> {});
  EXPECT_EQ(answers("-p. p. #show -p/0. #show p/0."), std::vector<std::string> {});
  EXPECT_EQ(answers("bad(1/0) ; good. #show."), std::vector<std::string> {""});
  EXPECT_EQ(answers("bad(1/0) ; worse(2/0). #show."), std::vector<std::string> {""});
  EXPECT_EQ(answers("a. a ; b. #show a/0."), std::vector<std::string> {"a"});
  EXPECT_EQ(answers("p :- not q(1/0). #show."), std::vector<std::string> {""});

  const auto deferred {ground(program {R"(
    d(1..3). q(2). q(5).
    matched(X) :- d(X), q(X+1).
    direct(X) :- q(X), q(X).
    repeated(X) :- d(X), q(X), q(X).
  )"})};
  EXPECT(deferred.facts().size() >= 2U);

  const auto indexes {ground(program {R"(
    domain(1..256). indexed(1..256).
    result(X) :- domain(X), indexed(X).
  )"})};
  EXPECT_EQ(indexes.facts().size(), 768U);
}

TEST(asp_ground_facts_of_plain_values)
{
  // Facts of plain values skip the rules: constants resolved (in chain), negated and nullary facts, duplicates.
  EXPECT(answers("#const n = m. #const m = 3. p(n). p(n). q(X) :- p(X). #show q/1.") == std::vector<std::string> {"q(3)"});
  EXPECT(answers("a. -b(1). c :- a, -b(1). #show c/0.") == std::vector<std::string> {"c"});
  EXPECT(answers("-p(1). p(1).").empty()); // a fact and its classical negation: no answer set
  EXPECT(answers(R"(s("x y"). t(X) :- s(X).)") == std::vector<std::string> {R"(s("x y") t("x y"))"});
}

TEST(asp_ground_rules_are_views_into_one_array)
{
  // The choice grounds to one choice rule per atom, then c :- a, not b. Every list of a rule is a view.
  const auto g     {ground(program {"{a; b}. c :- a, not b."})};
  const auto rules {g.rules()};
  EXPECT_EQ(rules.size(), 3U);
  EXPECT(!rules.empty());
  std::size_t heads   {0};
  std::size_t choices {0};
  for (const auto r : rules) {
    heads   += r.head.size();
    choices += r.choice ? 1U : 0U;
  }
  EXPECT_EQ(heads, 3U);
  EXPECT_EQ(choices, 2U);
  auto       it    {rules.begin()};
  const auto first {it++};
  EXPECT((*first).choice);
  ++it;
  EXPECT_EQ((*it).positive.size(), 1U);
  EXPECT_EQ((*it).negative.size(), 1U);
  EXPECT(++it == rules.end());
  EXPECT(decltype(it) {} == rules.begin());
  EXPECT_EQ(rules[2].head.size(), 1U);
}

TEST(asp_ground_constants_resolve_in_any_order)
{
  // A `#const` naming another resolves whatever their order (as clingo), in facts and in rules.
  EXPECT(answers("#const m = 3. #const n = m. p(n).") == std::vector<std::string> {"p(3)"});
  EXPECT(answers("#const n = m. #const m = 3. p(n).") == std::vector<std::string> {"p(3)"});
  EXPECT(answers("#const a = 1. #const b = a. #const c = b. p(c). q(X) :- X = c.")
         == std::vector<std::string> {"p(1) q(1)"});
  EXPECT(answers("#const c = b. #const a = 1. #const b = a. q(X) :- X = c.") == std::vector<std::string> {"q(1)"});
  EXPECT(answers("#const n = m. #const m = foo. p(n).") == std::vector<std::string> {"p(foo)"}); // ends on a plain name
  // A definition from outside (as `clingo -c`) overrides the program's, and the chains through it follow.
  program p;
  p.define("m", "7");
  p.consult("#const m = 3. #const n = m. p(n). q(X) :- X = n.");
  answer_set_solver s {ground(p)};
  EXPECT(s.next() == logical::sat::status::satisfiable);
  EXPECT((s.answer() == std::vector<std::string> {"p(7)", "q(7)"}));
  // A cycle is refused, a definition naming itself too.
  expect_ground_error("#const a = b. #const b = a. p(a).", "cyclic constant definition");
  expect_ground_error("#const a = a. p.", "cyclic constant definition");
}

TEST(asp_ground_and_translation_stop)
{
  std::string facts;
  for (int k {0}; k < 3000; ++k) {
    facts += "e(" + std::to_string(k) + "). ";
  }
  std::atomic<bool>                  raised {true};
  logical::asp::grounding_options    options;
  options.stop = &raised;
  EXPECT_THROWS(static_cast<void>(ground(program {facts}, options)), std::runtime_error);
  // The translation to SAT polls the flag over the rules.
  const auto g {ground(program {facts + "{p(X)} :- e(X)."})};
  EXPECT_THROWS(static_cast<void>(answer_set_solver(g, logical::asp::answer_set_options(), &raised)), std::runtime_error);
  raised = false;
  answer_set_solver s {g, logical::asp::answer_set_options(), &raised};
  EXPECT(s.next() == logical::sat::status::satisfiable);
}

TEST(asp_offsets_fit_32_bits)
{
  EXPECT_EQ(logical::asp::detail::offset(std::size_t {0xFFFFFFFFU}, "x"), 0xFFFFFFFFU);
  EXPECT_THROWS(static_cast<void>(logical::asp::detail::offset(std::size_t {0xFFFFFFFFU} + 1U, "x")), std::length_error);
}
