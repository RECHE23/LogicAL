// logical::splitmix64: the published SplitMix64 stream, its determinism, and `below`'s two paths, at run time and
// during compilation.
#include <array>
#include <cstddef>
#include <cstdint>

#include <logical/core/random.hpp>
#include <sciforge/test/framework.hpp>

namespace {
  using logical::splitmix64;

  // The first words of the stream from seed 0, as the reference implementation (Vigna) gives them.
  constexpr std::array<std::uint64_t, 3> reference_zero {0xE220A8397B1DCDAFULL, 0x6E789E6AA1B965F4ULL,
                                                         0x06C45D188009454FULL};

  constexpr std::array<std::uint64_t, 3> first_three(std::uint64_t seed)
  {
    splitmix64                     g   {seed};
    std::array<std::uint64_t, 3>   out {};
    for (std::uint64_t& w : out) {
      w = g.next();
    }
    return out;
  }

  // How many of `draws` values below `bound` land in each of `bound` cells (bound at most 16), from `seed`.
  constexpr std::array<std::size_t, 16> histogram(std::uint64_t seed,
                                                  std::uint64_t bound,
                                                  std::size_t   draws)
  {
    splitmix64                    g     {seed};
    std::array<std::size_t, 16>   cells {};
    for (std::size_t k {0}; k < draws; ++k) {
      ++cells.at(static_cast<std::size_t>(g.below(bound)));
    }
    return cells;
  }

  // A Fisher-Yates shuffle of 0..n-1 is a permutation, during compilation.
  constexpr bool shuffle_is_permutation(std::uint64_t seed)
  {
    std::array<std::size_t, 32> p {};
    for (std::size_t i {0}; i < p.size(); ++i) {
      p.at(i) = i;
    }
    splitmix64 g {seed};
    for (std::size_t i {p.size() - 1}; i > 0; --i) {
      const auto        j {static_cast<std::size_t>(g.below(i + 1))};
      const std::size_t t {p.at(i)};
      p.at(i) = p.at(j);
      p.at(j) = t;
    }
    std::array<bool, 32> seen {};
    for (const std::size_t v : p) {
      if (seen.at(v)) {
        return false;
      }
      seen.at(v) = true;
    }
    return true;
  }

  static_assert(first_three(0) == reference_zero);
  static_assert(first_three(42) == first_three(42));
  static_assert(first_three(1) != first_three(2));
  static_assert(splitmix64 {}.next() == reference_zero[0]);
  static_assert(shuffle_is_permutation(7) && shuffle_is_permutation(8));
  static_assert(histogram(3, 1, 50)[0] == 50);
} // namespace

TEST(core_random_reference_stream)
{
  EXPECT(first_three(0) == reference_zero);
  splitmix64 g;
  EXPECT_EQ(g.next(), reference_zero[0]);
  EXPECT_EQ(g.next(), reference_zero[1]);
  EXPECT_EQ(g.next(), reference_zero[2]);
}

TEST(core_random_determinism)
{
  splitmix64 a       {12345};
  splitmix64 b       {12345};
  splitmix64 c       {12346};
  bool       differs {false};
  for (int k {0}; k < 100; ++k) {
    const std::uint64_t x {a.next()};
    EXPECT_EQ(x, b.next());
    differs = differs || x != c.next();
  }
  EXPECT(differs);
  constexpr auto at_compile_time {first_three(99)};
  EXPECT(first_three(99) == at_compile_time);
}

TEST(core_random_below_small_bounds)
{
  // Bounds that fit in 32 bits take the multiply-shift: every value in range, every cell reached.
  splitmix64 g {5};
  for (const std::uint64_t bound : {std::uint64_t {1}, std::uint64_t {2}, std::uint64_t {7}, std::uint64_t {1000},
                                    std::uint64_t {0xFFFFFFFFULL}}) {
    for (int k {0}; k < 1000; ++k) {
      EXPECT(g.below(bound) < bound);
    }
  }
  const std::array<std::size_t, 16> cells {histogram(11, 16, 16000)};
  for (const std::size_t count : cells) {
    EXPECT(count > 800 && count < 1200);
  }
}

TEST(core_random_below_large_bounds)
{
  // Bounds past 32 bits take the remainder of the whole word.
  splitmix64              g             {6};
  constexpr std::uint64_t large         {0x100000000ULL};
  bool                    above_32_bits {false};
  for (int k {0}; k < 1000; ++k) {
    const std::uint64_t v {g.below(large * 3)};
    EXPECT(v < large * 3);
    above_32_bits = above_32_bits || v >= large;
  }
  EXPECT(above_32_bits);
  splitmix64 h         {6};
  splitmix64 reference {6};
  EXPECT_EQ(h.below(~std::uint64_t {0}), reference.next() % ~std::uint64_t {0});
}
