// Syntax, diagnostics, symbol order and printing for logical::asp.
#include <array>
#include <atomic>
#include <compare>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <logical/asp/asp.hpp>
#include <sciforge/test/framework.hpp>

using logical::asp::no_symbol;
using logical::asp::parse_error;
using logical::asp::program;
using logical::asp::symbol;
using logical::asp::symbol_kind;
using logical::asp::symbol_store;

namespace {
  constexpr bool compile_time_program()
  {
    program p {R"(p(1; 2). #const k = "x". q(X) :- p(X), X != 3. #show q/1.)"};
    p.define("k", "y");
    return p.rules().size() == 3U && p.predicates().size() == 2U && p.constants().size() == 1U
           && p.symbols().to_string(p.constants()[0].second) == "y" && p.show_selected() && p.shown().size() == 1U;
  }

  static_assert(compile_time_program());

  void expect_parse_error(std::string_view source,
                          std::string_view message)
  {
    bool caught {false};
    try {
      (void)program {source};
    } catch (const parse_error& error) {
      caught = true;
      EXPECT(error.line() >= 1U);
      EXPECT(error.column() >= 1U);
      EXPECT(std::string_view {error.what()}.find(message) != std::string_view::npos);
    }
    EXPECT(caught);
  }
} // namespace

TEST(asp_symbols_order_intern_and_print)
{
  symbol_store empty_number_store;
  symbol_store empty_string_store;
  symbol_store empty_function_store;
  EXPECT_EQ(empty_number_store.number(1), 0U);
  EXPECT_EQ(empty_string_store.string("first"), 0U);
  const symbol first_constant {empty_function_store.constant("first")};
  EXPECT_EQ(first_constant, 0U);

  symbol_store                store;
  const symbol                empty_tuple {store.constant("")};
  const std::array<symbol, 5> numbers     {
    store.number(std::numeric_limits<std::int64_t>::min()), store.number(-3), store.number(0), store.number(4),
    store.number(std::numeric_limits<std::int64_t>::max())};
  const std::array<symbol, 4> constants              {store.constant("z"), store.constant("a"), store.constant("a"),
                                                      store.constant("empty")};
  const std::array<symbol, 2>              strings   {store.string("a"), store.string(R"(a"b\c
)")};
  const std::array<std::vector<symbol>, 8> arguments {{{constants[0]},
    {constants[1]},
    {numbers[1]},
    {numbers[0]},
    {numbers[2], numbers[3]},
    {numbers[2]},
    {constants[0]},
    {constants[1], numbers[2]}}};
  const std::array<symbol, 8>              functions {
    store.function("f", arguments[0]), store.function("f", arguments[1]), store.function("g", arguments[2]),
    store.function("", arguments[3]), store.function("", arguments[4]), store.function("h", arguments[5]),
    store.function("f", arguments[6]), store.function("f", arguments[7])};
  EXPECT_EQ(constants[1], constants[2]);
  EXPECT_EQ(functions[0], functions[6]);
  EXPECT_EQ(store.size(), 18U);
  EXPECT_EQ(store.kind(numbers[1]), symbol_kind::number);
  EXPECT_EQ(store.value(constants[0]), 0);
  EXPECT(store.name(numbers[1]).empty());
  EXPECT_EQ(store.name(constants[0]), "z");
  EXPECT_EQ(store.name_id(strings[0]), store.name_id(store.string("a")));
  EXPECT(store.arguments(numbers[1]).empty());
  EXPECT_EQ(store.to_string(numbers[0]), "-9223372036854775808");
  EXPECT_EQ(store.to_string(empty_tuple), "()");
  EXPECT_EQ(store.to_string(strings[1]), R"("a\"b\\c\n")");
  EXPECT_EQ(store.to_string(functions[3]), "(-9223372036854775808,)");
  EXPECT_EQ(store.to_string(functions[4]), "(0,4)");
  EXPECT_EQ(store.to_string(functions[1]), "f(a)");
  EXPECT_EQ(store.to_string(functions[5]), "h(0)");

  const std::array<std::array<symbol, 2>, 7> ordered {{
    {numbers[0], numbers[1]}, {numbers[3], constants[1]}, {constants[1], strings[0]},
    {strings[0], functions[2]}, {functions[0], functions[1]}, {functions[1], functions[0]},
    {functions[2], functions[5]}}};
  const std::array<bool, 7> less {{true, true, true, true, false, true, true}};
  for (std::size_t k {0}; k < ordered.size(); ++k) {
    EXPECT_EQ(store.compare(ordered[k][0], ordered[k][1]) < 0, less[k]);
    EXPECT_EQ(store.compare(ordered[k][1], ordered[k][0]) > 0, less[k]);
  }
  EXPECT(store.compare(functions[3], functions[4]) < 0);
  EXPECT(store.compare(functions[0], functions[7]) < 0);
  EXPECT_EQ(store.compare(functions[0], functions[6]), std::strong_ordering::equal);

  for (std::size_t k {0}; k < 24; ++k) {
    const std::string         name {"n" + std::to_string(k)};
    const std::vector<symbol> args {numbers[k % numbers.size()]};
    const symbol              made {store.function(name, args)};
    EXPECT_EQ(store.function(name, args), made);
    (void)store.string(name + "-s");
  }
  // Same name and arity, other arguments: the content comparison of the table rejects them one by one.
  for (std::int64_t k {0}; k < 40; ++k) {
    const std::vector<symbol> args {store.number(k)};
    EXPECT_EQ(store.function("g", args), store.function("g", args));
  }
  EXPECT_EQ(store.name(strings[0]), "a");
  EXPECT_EQ(store.name(functions[2]), "g");
  EXPECT(store.size() > 64U);
  EXPECT_THROWS((void)store.kind(no_symbol), std::out_of_range);
  EXPECT_THROWS((void)store.value(no_symbol), std::out_of_range);
  EXPECT_THROWS((void)store.name(no_symbol), std::out_of_range);
}

TEST(asp_syntax_structure_directives_and_comments)
{
  program p;
  p.consult("% line\r\n%* block\ncomment *%\np(1..3). q(1,2).");
  p.consult("#show -p/1.\n#show q/2.\n#const c = 3.\n#const c = 4.");
  p.consult(R"(escaped("\n").)");
  EXPECT_EQ(p.rules().size(), 1U); // p(1..3); q(1,2) and escaped("\n") are facts of plain values
  EXPECT_EQ(p.facts().size(), 2U);
  EXPECT_EQ(p.fact_arguments().size(), 3U);
  EXPECT_EQ(p.symbols().to_string(p.fact_arguments()[2]), R"("\n")");
  EXPECT_EQ(p.predicates().size(), 4U);
  EXPECT(p.show_selected());
  EXPECT_EQ(p.shown().size(), 2U);
  EXPECT_EQ(p.constants().size(), 1U);
  EXPECT_EQ(p.symbols().to_string(p.constants()[0].second), "4");
  const auto negated_p {p.predicate_index("p", 1, true)};
  EXPECT_EQ(negated_p, 2U);
  EXPECT_EQ(p.predicate_index("p", 1, false), 0U);
  const auto new_predicate {p.predicate_index("new", 2, false)};
  EXPECT_EQ(new_predicate, 4U);
  auto&        symbols     {p.symbols()};
  const symbol x           {symbols.constant("x")};
  EXPECT_EQ(symbols.to_string(x), "x");
  p.define("c", "5");
  p.define("c", "6");
  p.consult("#const c = 7.");
  EXPECT_EQ(p.symbols().to_string(p.constants()[0].second), "6");

  const program pools     {R"(a :- b(X;Y), c(X). d(1,a;2,b). e(1;2). f(3;4).)"};
  EXPECT_EQ(pools.rules().size(), 8U);
  const program operators {R"(p(-1 + 2 * 3 - 4, 2**3**2, |(-2)|, (3), (4,), ()).)"};
  EXPECT_EQ(operators.rules().size(), 1U);
  EXPECT(operators.terms().size() > 10U);
}

TEST(asp_lexer_and_reader_fail_messages)
{
  struct failure
  {
    std::string_view source;
    std::string_view message;
  };
  const std::array<failure, 19> failures {{
    {.source  = "__.", .message = "'__' is not a name"},
    {.source  = "_1.", .message = "a name starts with a letter"},
    {.source  = "p(\"x\n\").", .message = "unterminated string"},
    {.source  = "p(\"x", .message = "unterminated string"},
    {.source  = R"(p("\q").)", .message = "unknown escape in a string"},
    {.source  = "p($).", .message = "unexpected character '$'"},
    {.source  = "p(a) \xe2\x82\xac q.", .message = "unexpected character '\\xe2'"}, // a byte past ASCII, in hexadecimal
    {.source  = "%* no end", .message = "unterminated comment"},
    {.source  = "p : q.", .message = "conditional literals in disjunctive heads are not supported yet"},
    {.source  = "p :- not 1 = 2.", .message = "'not' applies to atoms and aggregates only"},
    {.source  = "p :- #count{X : q(X) > 1.", .message = "expected"},
    {.source  = "p :- (1;2) = 1.", .message = "a pool is allowed only in the arguments of an atom"},
    {.source  = "p :- 1 = q(1;2).", .message = "a pool is allowed only in the arguments of an atom"},
    {.source  = "p :- 1.", .message = "expected an atom"},
    {.source  = "p :- q(1, a; 2, b, 3).",
     .message = "the alternatives of a pool must have the same number of arguments"},
    {.source  = "p(a; b). q :- (1;2).", .message = "a pool is allowed only in the arguments of an atom"},
    {.source  = "p :- #foo.", .message = "expected a term"},
    {.source  = "#sum+.", .message = "unsupported directive"},
    {.source  = "#wat.", .message = "unsupported directive"},
  }};
  for (const auto& [source, message] : failures) {
    expect_parse_error(source, message);
  }
}

TEST(asp_directive_term_and_pool_fail_messages)
{
  expect_parse_error("#show 1.", "expected a predicate name/arity ('#show t : body.' is not supported yet)");
  expect_parse_error("#show p.", "expected '/' ('#show t : body.' is not supported yet)");
  expect_parse_error("#const 1 = 2.", "expected a constant name");
  expect_parse_error("#show p/x.", "expected an integer");
  expect_parse_error("#show p/9223372036854775808.", "integer too large");
  expect_parse_error("p()", "expected an argument");
  expect_parse_error("p(:).", "expected a term");
  expect_parse_error("p(1 2).", "expected ',', ';' or ')'");
  expect_parse_error("p(1", "expected ',', ';' or ')'");
  expect_parse_error("p :- q", "expected '.'");
  expect_parse_error("p :- q(X) (X).", "expected '.'");
  expect_parse_error("p(q(1;2)).", "a pool is allowed only in the arguments of an atom");
  expect_parse_error("#const c = 1 + 2.", "expected a constant, integer, or string");
  expect_parse_error("#const c = X.", "expected a constant, integer, or string");
  expect_parse_error("#const c = (1;2).", "a pool is allowed only in the arguments of an atom");
  program p;
  bool    caught {false};
  try {
    p.define("c", "1 2");
  } catch (const parse_error& error) {
    caught = true;
    EXPECT(std::string_view {error.what()}.find("expected the end of the value") != std::string_view::npos);
  }
  EXPECT(caught);
}

TEST(asp_parsing_stops)
{
  std::string text;
  for (int k {0}; k < 3000; ++k) {
    text += "p(" + std::to_string(k) + "). ";
  }
  std::atomic<bool> stop {true};
  EXPECT_THROWS(static_cast<void>(logical::asp::program(text, &stop)), std::runtime_error);
  stop.store(false);
  EXPECT_EQ(logical::asp::program(text, &stop).facts().size(), 3000U);
  stop.store(true);
  EXPECT_EQ(logical::asp::program("p(1). p(2).", &stop).facts().size(), 2U); // polled every 1024 statements only
}
