// What the layers share from the core: one parse_error whatever the reader, one budget meaning no limit, one Luby sequence.
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

#include <logical/logical.hpp>
#include <sciforge/test/framework.hpp>

namespace {

  using logical::parse_error;

  static_assert(std::is_same_v<logical::asp::parse_error, parse_error>);
  static_assert(std::is_same_v<logical::csp::parse_error, parse_error>);
  static_assert(std::is_same_v<logical::logic::parse_error, parse_error>);
  static_assert(logical::sat::unlimited == ~std::uint64_t {0} && logical::csp::unlimited == ~std::uint64_t {0});
  static_assert(logical::detail::luby(0) == 1 && logical::detail::luby(6) == 4 && logical::detail::luby(62) == 32);

  TEST(core_parse_error_holds_its_place)
  {
    const parse_error error {"expected a term", 12, 3};
    EXPECT_EQ(error.line(), std::size_t {12});
    EXPECT_EQ(error.column(), std::size_t {3});
    EXPECT_EQ(std::string {error.what()}, std::string {"line 12, column 3: expected a term"});
  }
} // namespace
