// logical::freeze: a range computed during compilation, carried into the program as a std::array.
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

#include <logical/core/bitset.hpp>
#include <logical/core/freeze.hpp>
#include <logical/core/random.hpp>
#include <sciforge/test/framework.hpp>

namespace {
  // The primes below `n` as a vector, through a dynamic_bitset sieve.
  constexpr std::vector<std::uint32_t> primes_below(std::size_t n)
  {
    logical::dynamic_bitset    composite {n};
    std::vector<std::uint32_t> out;
    for (std::size_t p {2}; p < n; ++p) {
      if (!composite.test(p)) {
        out.push_back(static_cast<std::uint32_t>(p));
        for (std::size_t m {p * p}; m < n; m += p) {
          composite.set(m);
        }
      }
    }
    return out;
  }

  // Eight rolls of a die from seed 2026.
  constexpr std::vector<std::uint64_t> rolls()
  {
    logical::splitmix64        g {2026};
    std::vector<std::uint64_t> out;
    for (int k {0}; k < 8; ++k) {
      out.push_back(g.below(6));
    }
    return out;
  }

  // The callables freeze evaluates: captureless lambdas, named so that each reads as one expression.
  constexpr auto primes_to_100 = [] { return primes_below(100); };
  constexpr auto no_values     = [] { return std::vector<int> {}; };
  constexpr auto die           = [] { return rolls(); };
  constexpr auto name          = [] { return std::string {"LogicAL"}; };

  constexpr auto primes  {logical::freeze<primes_to_100>()};
  constexpr auto nothing {logical::freeze<no_values>()};
  constexpr auto draws   {logical::freeze<die>()};
  constexpr auto letters {logical::freeze<name>()};

  static_assert(std::is_same_v<decltype(primes), const std::array<std::uint32_t, 25>>);
  static_assert(primes.front() == 2 && primes.back() == 97);
  static_assert(nothing.empty());
  static_assert(draws.size() == 8);
  static_assert(letters.size() == 7 && letters[0] == 'L' && letters[6] == 'L');
} // namespace

TEST(core_freeze_matches_run_time)
{
  const std::vector<std::uint32_t> computed {primes_below(100)};
  EXPECT_EQ(primes.size(), computed.size());
  for (std::size_t k {0}; k < primes.size(); ++k) {
    EXPECT_EQ(primes.at(k), computed.at(k));
  }
}

TEST(core_freeze_draws)
{
  logical::splitmix64 g {2026};
  for (const std::uint64_t d : draws) {
    EXPECT_EQ(d, g.below(6));
    EXPECT(d < 6);
  }
  EXPECT_EQ(std::string(letters.begin(), letters.end()), std::string {"LogicAL"});
  EXPECT_EQ(nothing.size(), 0U);
}
