// Tests of logical/version.hpp: the version string and its three parts name the same calendar version.
#include <string>

#include <sciforge/test/framework.hpp>
#include <logical/logical.hpp>

namespace {
  static_assert(logical::version_year >= 2026);
  static_assert(logical::version_month >= 1 && logical::version_month <= 12);
  static_assert(logical::version_patch >= 0);
} // namespace

TEST(core_version_parts)
{
  const std::string parts {std::to_string(logical::version_year) + "." + std::to_string(logical::version_month) + "."
                           + std::to_string(logical::version_patch)};
  EXPECT_EQ(std::string {logical::version}, parts);
}
