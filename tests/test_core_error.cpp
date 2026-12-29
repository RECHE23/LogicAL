// Tests of `logical::error` and `logical::parse_error`: every exception of the library caught as `logical::error` and as
// its standard type, and every layer's syntax error through the common base, with its position.
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>

#include <sciforge/test/framework.hpp>
#include <logical/asp/syntax.hpp>
#include <logical/core/bitset.hpp>
#include <logical/core/error.hpp>
#include <logical/core/parse_error.hpp>
#include <logical/csp/flatzinc.hpp>
#include <logical/logic/parser.hpp>

namespace {
  // The "line:column" of the error `read` raises, caught as the common base, or "none".
  std::string caught_at(const std::function<void()>& read)
  {
    try {
      read();
    } catch (const logical::parse_error& e) {
      return std::to_string(e.line()) + ":" + std::to_string(e.column());
    }
    return "none";
  }

  // The message of the exception `E` (an alias of core/error.hpp), caught as logical::error, then as `Std`.
  template <typename E, typename Std>
  bool caught_twice()
  {
    std::string first;
    try {
      throw E {"logical::example: refused"};
    } catch (const logical::error& e) {
      first = e.what();
    }
    try {
      throw E {"logical::example: refused"};
    } catch (const Std& e) {
      return first == e.what() && first == "logical::example: refused";
    }
  }
} // namespace

TEST(core_errors_are_logical_errors_and_standard_ones)
{
  EXPECT((caught_twice<logical::argument_error, std::invalid_argument>()));
  EXPECT((caught_twice<logical::index_error, std::out_of_range>()));
  EXPECT((caught_twice<logical::size_error, std::length_error>()));
  EXPECT((caught_twice<logical::value_error, std::domain_error>()));
  EXPECT((caught_twice<logical::large_error, std::overflow_error>()));
  EXPECT((caught_twice<logical::exponent_error, std::range_error>()));
  EXPECT((caught_twice<logical::state_error, std::logic_error>()));
  EXPECT((caught_twice<logical::run_error, std::runtime_error>()));
  // What the library throws, through both handlers.
  const logical::dynamic_bitset bits(3);
  EXPECT_THROWS(static_cast<void>(bits.test(3)), std::out_of_range);
  EXPECT_THROWS(static_cast<void>(bits.test(3)), logical::error);
  EXPECT_THROWS(static_cast<void>(logical::asp::program {"p(1"}), std::invalid_argument);
  EXPECT_THROWS(static_cast<void>(logical::asp::program {"p(1"}), logical::error);
}

TEST(core_parse_errors_share_one_base)
{
  EXPECT_EQ(caught_at([] { static_cast<void>(logical::asp::program {"a.\np(1"}); }), std::string {"2:4"});
  EXPECT_EQ(caught_at([] { static_cast<void>(logical::csp::parse_flatzinc("var 1..3: x;\nconstraint ;")); }).substr(0, 2),
            std::string {"2:"});
  EXPECT_EQ(caught_at([] {
                        logical::logic::term_store store;
                        static_cast<void>(logical::logic::parse_program(store, "a.\nb :- ."));
                      }).substr(0, 2),
            std::string {"2:"});
  EXPECT_EQ(caught_at([] {}), std::string {"none"});
}
