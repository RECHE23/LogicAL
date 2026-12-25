// Tests of the text helpers of parse error messages.
#include <string>

#include <sciforge/test/framework.hpp>
#include <logical/core/core.hpp>

namespace {
  static_assert(logical::quoted_character('$') == "'$'");
  static_assert(logical::quoted_character('\x7f') == "'\x7f'");
  static_assert(logical::quoted_character('\xe2') == "'\\xe2'");
  static_assert(logical::quoted_character('\x80') == "'\\x80'");
} // namespace

TEST(core_quoted_character)
{
  EXPECT_EQ(logical::quoted_character('a'), std::string {"'a'"});
  EXPECT_EQ(logical::quoted_character('\xc3'), std::string {"'\\xc3'"});
  EXPECT_EQ(logical::quoted_character('\xff'), std::string {"'\\xff'"});
}
