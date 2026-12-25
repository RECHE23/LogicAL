// The Prolog reader of logical::logic: tokens, operators and their priorities, lists, quoted atoms, comments,
// queries, and syntax errors with their line and column.
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <logical/logic/logic.hpp>
#include <sciforge/test/framework.hpp>

using logical::logic::parse_error;
using logical::logic::parse_program;
using logical::logic::parse_term;
using logical::logic::parsed_clause;
using logical::logic::term_store;

namespace {
  // `text` read as one term and printed canonically.
  constexpr std::string canon(std::string_view text)
  {
    term_store s;
    return s.to_string(parse_term(s, text).term);
  }

  // The line and column of the syntax error `text` raises, as "line:column", or "none".
  std::string error_at(std::string_view text)
  {
    term_store s;
    try {
      (void)parse_program(s, text);
    } catch (const parse_error& e) {
      return std::to_string(e.line()) + ":" + std::to_string(e.column());
    }
    return "none";
  }

  static_assert(canon("a :- b, c ; d -> e") == ":-(a,;(','(b,c),->(d,e)))");
  static_assert(canon("[1, 2 | T]") == "[1,2|T]");
} // namespace

TEST(logic_parser_operators_and_priorities)
{
  EXPECT_EQ(canon("a :- b, c ; d -> e"), std::string {":-(a,;(','(b,c),->(d,e)))"});
  EXPECT_EQ(canon("1 - 2 - 3"), std::string {"-(-(1,2),3)"});           // yfx: left associative
  EXPECT_EQ(canon("a , b , c"), std::string {"','(a,','(b,c))"});       // xfy: right associative
  EXPECT_EQ(canon("2 ^ 3 ^ 4"), std::string {"^(2,^(3,4))"});
  EXPECT_EQ(canon("1 + 2 * 3 mod 4 rem 5 // 6 / 7"), std::string {"+(1,/(//(rem(mod(*(2,3),4),5),6),7))"});
  EXPECT_EQ(canon("X is A /\\ B \\/ \\ C"), std::string {"is(X,\\/(/\\(A,B),\\(C)))"});
  EXPECT_EQ(canon("\\+ a = b"), std::string {"\\+(=(a,b))"});
  EXPECT_EQ(canon("X == Y, X \\== Y, X \\= Y, X =:= Y, X =\\= Y, X < Y, X > Y, X =< Y, X >= Y"),
            std::string {"','(==(X,Y),','(\\==(X,Y),','(\\=(X,Y),','(=:=(X,Y),','(=\\=(X,Y),','(<(X,Y),"
                         "','(>(X,Y),','(=<(X,Y),>=(X,Y)))))))))"});
  EXPECT_EQ(canon("- 1"), std::string {"-(1)"});
  EXPECT_EQ(canon("-1"), std::string {"-1"});
  EXPECT_EQ(canon("- a"), std::string {"-(a)"});
  EXPECT_EQ(canon("-(1)"), std::string {"-(1)"});
  EXPECT_EQ(canon("- (1)"), std::string {"-(1)"});
  EXPECT_EQ(canon("a - -1"), std::string {"-(a,-1)"});
  EXPECT_EQ(canon("a -1"), std::string {"-(a,1)"});
  EXPECT_EQ(canon("+ a"), std::string {"+(a)"});
  EXPECT_EQ(canon("f(-)"), std::string {"f(-)"});                       // a prefix operator as an atom
  EXPECT_EQ(canon("[-, +]"), std::string {"[-,+]"});
  EXPECT_EQ(canon("- = x"), std::string {"=(-,x)"});                    // before an infix operator: an atom
  EXPECT_EQ(canon("- - a"), std::string {"-(-(a))"});                   // before a prefix operator: applied
  EXPECT_EQ(canon("f(a, (b, c))"), std::string {"f(a,','(b,c))"});
  EXPECT_EQ(canon("'-'"), std::string {"-"});
  EXPECT_EQ(canon(":- a"), std::string {":-(a)"});
  EXPECT_EQ(canon("?- a"), std::string {"a"});                          // a query: the goal alone
  EXPECT_EQ(canon("-9223372036854775808"), std::string {"-9223372036854775808"});
  EXPECT_EQ(canon("9223372036854775807"), std::string {"9223372036854775807"});
}

TEST(logic_parser_terms_lists_atoms)
{
  EXPECT_EQ(canon("f(X, Y, X)"), std::string {"f(X,Y,X)"});
  EXPECT_EQ(canon("[]"), std::string {"[]"});
  EXPECT_EQ(canon("[a]"), std::string {"[a]"});
  EXPECT_EQ(canon("[a, b | []]"), std::string {"[a,b]"});
  EXPECT_EQ(canon("[[a], [b, c] | T]"), std::string {"[[a],[b,c]|T]"});
  EXPECT_EQ(canon("{}"), std::string {"{}"});
  EXPECT_EQ(canon("{a, b}"), std::string {"{}(','(a,b))"});
  EXPECT_EQ(canon("[](a)"), std::string {"[](a)"});
  EXPECT_EQ(canon("{}(a)"), std::string {"{}(a)"});
  EXPECT_EQ(canon("'hello world'(x)"), std::string {"'hello world'(x)"});
  EXPECT_EQ(canon("'it''s'"), std::string {"'it\\'s'"});
  EXPECT_EQ(canon("'a\\nb\\tc\\\\d\\'e\\\"f\\`g'"), std::string {"'a\\nb\\tc\\\\d\\'e\"f`g'"});
  EXPECT_EQ(canon("!"), std::string {"!"});
  EXPECT_EQ(canon("(a ; b)"), std::string {";(a,b)"});
  EXPECT_EQ(canon("=..(a)"), std::string {"=..(a)"});
  EXPECT_EQ(canon("a."), std::string {"a"});
  EXPECT_EQ(canon("f(_, _)"), canon("f(_, _)"));
  term_store s;
  const auto c {parse_term(s, "f(_, _, _X, Y, Y)")};
  EXPECT_EQ(c.variables.size(), 2U);
  EXPECT_EQ(c.variables[0].first, std::string {"_X"});
  EXPECT(s.args(c.term)[0] != s.args(c.term)[1]); // each `_` is a fresh variable
  EXPECT_EQ(s.args(c.term)[3], s.args(c.term)[4]);
}

TEST(logic_parser_programs_comments_and_positions)
{
  term_store                       s;
  const std::vector<parsed_clause> p {parse_program(s, "% a comment\n"
                                                    "p(X) :- q(X). /* a block\n comment */ q(a).\n"
                                                    "?- p(Y).%end\n"
                                                    "r.")};
  EXPECT_EQ(p.size(), 4U);
  EXPECT(!p[0].query && p[2].query);
  EXPECT_EQ(p[0].line, 2U);
  EXPECT_EQ(p[0].column, 1U);
  EXPECT_EQ(p[1].line, 3U);
  EXPECT_EQ(p[1].column, 13U);
  EXPECT_EQ(p[2].line, 4U);
  EXPECT_EQ(p[2].variables.size(), 1U);
  EXPECT_EQ(s.to_string(p[2].term), std::string {"p(Y)"});
  EXPECT(parse_program(s, "").empty());
  EXPECT(parse_program(s, "  % only a comment").empty());
  EXPECT_EQ(parse_program(s, "a.\r\nb.\tc.").size(), 3U);
}

TEST(logic_parser_errors)
{
  EXPECT_EQ(error_at("a :- b\nc."), std::string {"2:1"});               // operator expected
  EXPECT_EQ(error_at("p(a"), std::string {"1:4"});                      // expected ')'
  EXPECT_EQ(error_at("p(a b)."), std::string {"1:5"});
  EXPECT_EQ(error_at("[a, b"), std::string {"1:6"});                    // expected ']'
  EXPECT_EQ(error_at("{a"), std::string {"1:3"});                       // expected '}'
  EXPECT_EQ(error_at("p :- )."), std::string {"1:6"});                  // unexpected ')'
  EXPECT_EQ(error_at("p :- ."), std::string {"1:6"});                   // unexpected end of clause
  EXPECT_EQ(error_at("p"), std::string {"1:2"});                        // a program's clause needs its '.'
  EXPECT_EQ(error_at("'abc"), std::string {"1:1"});                     // unterminated quoted atom
  EXPECT_EQ(error_at("'abc\\"), std::string {"1:1"});
  EXPECT_EQ(error_at("'a\nb'."), std::string {"1:1"});                  // newline in a quoted atom
  EXPECT_EQ(error_at("'\\q'."), std::string {"1:3"});                   // unknown escape
  EXPECT_EQ(error_at("/* open"), std::string {"1:1"});                  // unterminated block comment
  EXPECT_EQ(error_at("  \"s\"."), std::string {"1:3"});                 // unexpected character
  EXPECT_EQ(error_at("x(99999999999999999999)."), std::string {"1:3"}); // integer out of range
  EXPECT_EQ(error_at("x(9223372036854775808)."), std::string {"1:3"});
  EXPECT_EQ(error_at("f(:- a)."), std::string {"1:3"});                 // priority clash
  EXPECT_EQ(error_at("a :- b :- c."), std::string {"1:8"});             // xfx does not chain
  EXPECT_EQ(error_at("'-' a."), std::string {"1:5"});                   // a quoted atom is no operator
  EXPECT_EQ(error_at("x(- 9223372036854775808)."), std::string {"1:5"});
  EXPECT_EQ(error_at("ok."), std::string {"none"});
  // A byte past ASCII (the first of a multi-byte character) is quoted in hexadecimal: the message stays UTF-8.
  EXPECT_EQ(error_at("p(a) \xc3\xa9 q."), std::string {"1:6"});
  try {
    term_store bytes;
    (void)parse_program(bytes, "p(a) \xc3\xa9 q.");
  } catch (const parse_error& e) {
    EXPECT(std::string_view {e.what()}.find("unexpected character '\\xc3'") != std::string_view::npos);
  }
  term_store s;
  EXPECT_THROWS((void)parse_term(s, "a b"), parse_error);
  EXPECT_THROWS((void)parse_term(s, "a. b."), parse_error);
  EXPECT_THROWS((void)parse_term(s, ""), parse_error);
  EXPECT_THROWS((void)parse_term(s, "a. b"), std::invalid_argument);
  try {
    (void)parse_term(s, "f(\n  ]");
  } catch (const parse_error& e) {
    EXPECT_EQ(std::string {e.what()}, std::string {"line 2, column 3: unexpected ']'"});
  }
}

TEST(logic_parser_token_edges)
{
  EXPECT_EQ(canon("X = .(a)"), std::string {"=(X,.(a))"});              // a '.' not ending a clause
  EXPECT_EQ(canon("X = +"), std::string {"=(X,+)"});                    // symbol characters up to the end
  EXPECT_EQ(canon("f(/)"), std::string {"f(/)"});
  EXPECT_EQ(canon("X = /"), std::string {"=(X,/)"});
  EXPECT_EQ(canon("a /* x * y */"), std::string {"a"});
  EXPECT_EQ(canon("-"), std::string {"-"});
  EXPECT_EQ(canon("[- | T]"), std::string {"[-|T]"});
  EXPECT_EQ(canon("{-}"), std::string {"{}(-)"});
  EXPECT_EQ(canon("{(a)}"), std::string {"{}(a)"});
  EXPECT_EQ(canon("- 'a'"), std::string {"-(a)"});
  EXPECT_EQ(canon("- a(1)"), std::string {"-(a(1))"});
  EXPECT_EQ(canon("- =(1)"), std::string {"-(=(1))"});
  term_store s;
  EXPECT_EQ(parse_program(s, "f :- - .").size(), 1U);
  EXPECT_EQ(error_at("f(a]."), std::string {"1:4"});                   // expected ')'
  EXPECT_EQ(error_at("a '+' b."), std::string {"1:3"});                // a quoted atom is no infix operator
  EXPECT_EQ(error_at("a."), std::string {"none"});
}

namespace {
  // `open` repeated `n` times, then `middle`, then `close` repeated `n` times.
  std::string nested(std::string_view open,
                     std::string_view middle,
                     std::string_view close,
                     std::size_t      n)
  {
    std::string out;
    out.reserve((n * (open.size() + close.size())) + middle.size());
    for (std::size_t k {0}; k < n; ++k) {
      out += open;
    }
    out += middle;
    for (std::size_t k {0}; k < n; ++k) {
      out += close;
    }
    return out;
  }

  // The depth of the chain of first arguments from `t` down to a term that is not a compound.
  std::size_t first_argument_depth(const term_store&       s,
                                   logical::logic::term_id t)
  {
    std::size_t depth {0};
    while (s.is_compound(t)) {
      t = s.arg(t, 0);
      ++depth;
    }
    return depth;
  }
} // namespace

TEST(logic_parser_reads_a_million_levels)
{
  constexpr std::size_t million {1'000'000};
  {
    term_store s;
    const auto c {parse_term(s, nested("s(", "a", ")", million))};
    EXPECT_EQ(first_argument_depth(s, c.term), million);
  }
  {
    term_store s;
    const auto c {parse_term(s, nested("[", "a", "]", million))};
    EXPECT_EQ(first_argument_depth(s, c.term), million); // each level a one-element list '.'([…], [])
  }
  {
    term_store s;
    const auto c {parse_term(s, nested("(", "X", ")", million))};
    EXPECT(s.is_variable(c.term));
  }
  {
    term_store s;
    const auto c {parse_term(s, nested("{", "a", "}", million))};
    EXPECT_EQ(first_argument_depth(s, c.term), million);
  }
  {
    term_store s;
    const auto c {parse_term(s, nested("- ", "a", "", million))};
    EXPECT_EQ(first_argument_depth(s, c.term), million);
    const auto d {parse_term(s, nested("\\+ ", "a", "", million))};
    EXPECT_EQ(first_argument_depth(s, d.term), million);
  }
  {
    // A right-associated conjunction of a million goals, and a left-associated sum.
    std::string conjunction {"g"};
    std::string sum         {"1"};
    for (std::size_t k {1}; k < million; ++k) {
      conjunction += ", g";
      sum         += " + 1";
    }
    term_store  s;
    const auto  c     {parse_term(s, conjunction)};
    std::size_t goals {1};
    for (logical::logic::term_id t {c.term}; s.is_compound(t); t = s.arg(t, 1)) {
      ++goals;
    }
    EXPECT_EQ(goals, million);
    const auto d {parse_term(s, sum)};
    EXPECT_EQ(first_argument_depth(s, d.term), million - 1);
  }
  {
    // A clause holding a term 100 000 deep, run by the engine.
    logical::logic::program p {"deep(X) :- X = " + nested("s(", "z", ")", 100'000) + "."};
    const auto              r {p.solve("deep(X), X = s(Y)")};
    EXPECT_EQ(r.answers.size(), 1U);
  }
}

TEST(logic_parser_max_depth)
{
  term_store                          s;
  const logical::logic::parse_options limited {.max_depth = 3};
  EXPECT_EQ(s.to_string(parse_term(s, "f(g(h(a)))", limited).term), std::string {"f(g(h(a)))"});
  EXPECT_THROWS((void)parse_term(s, "f(g(h(i(a))))", limited), parse_error);
  EXPECT_THROWS((void)parse_term(s, "[[[[a]]]]", limited), parse_error);
  EXPECT_THROWS((void)parse_program(s, "p :- a, b, c, d, e.", limited), parse_error);
  EXPECT_EQ(parse_program(s, "p :- a, b.", limited).size(), 1U);
  try {
    (void)parse_term(s, "((((a))))", limited);
  } catch (const parse_error& e) {
    EXPECT_EQ(e.column(), 4U);
    EXPECT_EQ(std::string {e.what()}, std::string {"line 1, column 4: nesting deeper than the limit"});
  }
  // Unlimited by default.
  EXPECT_EQ(first_argument_depth(s, parse_term(s, nested("f(", "a", ")", 5000)).term), 5000U);
}
