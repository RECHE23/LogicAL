// Tests of `logical::parse_error`: every layer's syntax error caught through the common base, with its position.
#include <functional>
#include <string>
#include <string_view>

#include <sciforge/test/framework.hpp>
#include <logical/asp/syntax.hpp>
#include <logical/core/error.hpp>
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
} // namespace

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
