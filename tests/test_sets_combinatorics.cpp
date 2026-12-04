// Tests of the counting functions and the enumerators of logical::sets.
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <logical/sets/combinatorics.hpp>
#include <sciforge/test/framework.hpp>

using logical::sets::bell;
using logical::sets::binomial;
using logical::sets::combination_enumerator;
using logical::sets::element;
using logical::sets::factorial;
using logical::sets::finite_set;
using logical::sets::max_universe;
using logical::sets::partition_enumerator;
using logical::sets::permutation_enumerator;
using logical::sets::power_set_enumerator;
using logical::sets::product_enumerator;
using logical::sets::stirling2;
using logical::sets::subset_order;

namespace {
  using sequence = std::vector<std::vector<element>>;

  template <typename Enumerator>
  sequence collect(Enumerator e)
  {
    sequence out;
    for (; !e.done(); e.next()) {
      out.push_back(e.current());
    }
    return out;
  }

  sequence collect_subsets(power_set_enumerator e)
  {
    sequence out;
    for (; !e.done(); e.next()) {
      out.push_back(e.current().elements());
    }
    return out;
  }

  // S(n, k) by the full triangle; exact for n <= 25, where every entry fits.
  std::uint64_t naive_stirling2(std::uint64_t n,
                                std::uint64_t k)
  {
    std::vector<std::vector<std::uint64_t>> s(n + 1, std::vector<std::uint64_t>(n + 1, 0));
    s[0][0] = 1;
    for (std::size_t m {1}; m <= n; ++m) {
      for (std::size_t j {1}; j <= m; ++j) {
        s[m][j] = (j * s[m - 1][j]) + s[m - 1][j - 1];
      }
    }
    return k > n ? 0 : s[n][k];
  }
} // namespace

TEST(sets_binomial)
{
  EXPECT_EQ(binomial(0, 0), 1U);
  EXPECT_EQ(binomial(5, 0), 1U);
  EXPECT_EQ(binomial(5, 2), 10U);
  EXPECT_EQ(binomial(5, 5), 1U);
  EXPECT_EQ(binomial(5, 6), 0U);
  EXPECT_EQ(binomial(52, 5), 2598960U);
  EXPECT_EQ(binomial(67, 33), 14226520737620288370ULL);
  EXPECT_EQ(binomial(1'000'000'000ULL, 2), 499999999500000000ULL);
  EXPECT_EQ(binomial(1ULL << 62U, 1), 1ULL << 62U);
  EXPECT_THROWS(binomial(68, 34), std::overflow_error);
  EXPECT_THROWS(binomial(1ULL << 40U, 3), std::overflow_error);
  // Pascal's rule over a few rows.
  for (std::uint64_t n {1}; n < 60; ++n) {
    for (std::uint64_t k {1}; k < n; ++k) {
      EXPECT_EQ(binomial(n, k), binomial(n - 1, k - 1) + binomial(n - 1, k));
    }
  }
}

TEST(sets_factorial)
{
  EXPECT_EQ(factorial(0), 1U);
  EXPECT_EQ(factorial(1), 1U);
  EXPECT_EQ(factorial(10), 3628800U);
  EXPECT_EQ(factorial(20), 2432902008176640000ULL);
  EXPECT_THROWS(factorial(21), std::overflow_error);
}

TEST(sets_stirling2)
{
  EXPECT_EQ(stirling2(0, 0), 1U);
  EXPECT_EQ(stirling2(4, 0), 0U);
  EXPECT_EQ(stirling2(3, 4), 0U);
  EXPECT_EQ(stirling2(7, 7), 1U);
  EXPECT_EQ(stirling2(10, 3), 9330U);
  EXPECT_EQ(stirling2(10, 5), 42525U);
  EXPECT_EQ(stirling2(10, 8), 750U);
  EXPECT_EQ(stirling2(1000, 1), 1U);
  EXPECT_EQ(stirling2(~std::uint64_t {0}, 1), 1U);                                           // no walk over the rows for one block
  EXPECT_EQ(stirling2(64, 2), (std::uint64_t {1} << 63U) - 1U);                              // 2^(n-1) - 1, at the 64-bit edge of n - k
  EXPECT_THROWS(stirling2(~std::uint64_t {0}, ~std::uint64_t {0} / 2), std::overflow_error); // said before sizing
  EXPECT_THROWS(stirling2(std::uint64_t {1} << 40U, (std::uint64_t {1} << 40U) - 1U), std::overflow_error);
  EXPECT_THROWS(stirling2(70, 3), std::overflow_error);
  EXPECT_EQ(stirling2(100'000, 99'999), binomial(100'000, 2));
  for (std::uint64_t n {0}; n <= 25; ++n) {
    std::uint64_t total {0};
    for (std::uint64_t k {0}; k <= n + 1; ++k) {
      EXPECT_EQ(stirling2(n, k), naive_stirling2(n, k));
      total += stirling2(n, k);
    }
    EXPECT_EQ(total, bell(n));
  }
  EXPECT_THROWS(stirling2(100, 2), std::overflow_error);
  EXPECT_THROWS(stirling2(60, 31), std::overflow_error);
  EXPECT_THROWS(stirling2(30, 15), std::overflow_error);
}

TEST(sets_bell)
{
  const std::vector<std::uint64_t> first {1, 1, 2, 5, 15, 52, 203, 877, 4140, 21147, 115975};
  for (std::size_t n {0}; n < first.size(); ++n) {
    EXPECT_EQ(bell(n), first[n]);
  }
  EXPECT_EQ(bell(25), 4638590332229999353ULL);
  EXPECT_THROWS(bell(26), std::overflow_error);
}

TEST(sets_power_set_binary)
{
  EXPECT_EQ(collect_subsets(power_set_enumerator {3}),
            (sequence {{}, {0}, {1}, {0, 1}, {2}, {0, 2}, {1, 2}, {0, 1, 2}}));
  EXPECT_EQ(collect_subsets(power_set_enumerator {0}), (sequence {{}}));
  power_set_enumerator e       {10};
  std::uint64_t        visited {0};
  for (; !e.done(); e.next()) {
    EXPECT_EQ(e.rank(), visited);
    EXPECT_EQ(e.current().universe_size(), 10);
    ++visited;
  }
  EXPECT_EQ(visited, 1024U);
  EXPECT(!e.next());
  EXPECT_THROWS((void)e.current(), std::out_of_range);
  EXPECT_THROWS(power_set_enumerator {64}, std::length_error);
}

TEST(sets_power_set_gray)
{
  EXPECT_EQ(collect_subsets(power_set_enumerator {3, subset_order::gray}),
            (sequence {{}, {0}, {0, 1}, {1}, {1, 2}, {0, 1, 2}, {0, 2}, {2}}));
  power_set_enumerator e        {9, subset_order::gray};
  finite_set           previous {e.current()};
  std::size_t          count    {1};
  while (e.next()) {
    EXPECT_EQ((e.current() ^ previous).size(), 1);
    previous = e.current();
    ++count;
  }
  EXPECT_EQ(count, 512);
}

TEST(sets_combinations)
{
  EXPECT_EQ(collect(combination_enumerator {4, 2}), (sequence {{0, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3}, {2, 3}}));
  EXPECT_EQ(collect(combination_enumerator {3, 0}), (sequence {{}}));
  EXPECT_EQ(collect(combination_enumerator {3, 3}), (sequence {{0, 1, 2}}));
  EXPECT_EQ(collect(combination_enumerator {0, 0}), (sequence {{}}));
  EXPECT(collect(combination_enumerator {2, 3}).empty());
  for (std::size_t n {0}; n <= 9; ++n) {
    for (std::size_t k {0}; k <= n; ++k) {
      EXPECT_EQ(collect(combination_enumerator {n, k}).size(), binomial(n, k));
    }
  }
  combination_enumerator e {2, 3};
  EXPECT(!e.next());
  EXPECT_THROWS((void)e.current(), std::out_of_range);
  EXPECT_THROWS((combination_enumerator {max_universe + 1, 1}), std::length_error);
}

TEST(sets_permutations)
{
  EXPECT_EQ(collect(permutation_enumerator {3}),
            (sequence {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}}));
  EXPECT_EQ(collect(permutation_enumerator {0}), (sequence {{}}));
  EXPECT_EQ(collect(permutation_enumerator {6}).size(), factorial(6));
  permutation_enumerator e {1};
  EXPECT(!e.next());
  EXPECT(!e.next());
  EXPECT_THROWS((void)e.current(), std::out_of_range);
  EXPECT_THROWS(permutation_enumerator {max_universe + 1}, std::length_error);
}

TEST(sets_partitions)
{
  EXPECT_EQ(collect(partition_enumerator {3}), (sequence {{0, 0, 0}, {0, 0, 1}, {0, 1, 0}, {0, 1, 1}, {0, 1, 2}}));
  partition_enumerator empty {0};
  EXPECT_EQ(empty.block_count(), 0);
  EXPECT(empty.blocks().empty());
  EXPECT(!empty.next());

  partition_enumerator e {4};
  e.next();
  e.next(); // 0010
  EXPECT_EQ(e.current(), (std::vector<element> {0, 0, 1, 0}));
  EXPECT_EQ(e.block_count(), 2);
  EXPECT_EQ(e.blocks(), (sequence {{0, 1, 3}, {2}}));

  for (std::size_t n {1}; n <= 8; ++n) {
    std::vector<std::uint64_t> by_blocks(n + 1, 0);
    std::uint64_t              total {0};
    for (partition_enumerator p {n}; !p.done(); p.next()) {
      ++by_blocks[p.block_count()];
      ++total;
    }
    EXPECT_EQ(total, bell(n));
    for (std::size_t k {0}; k <= n; ++k) {
      EXPECT_EQ(by_blocks[k], stirling2(n, k));
    }
  }
  partition_enumerator one {1};
  EXPECT(!one.next());
  EXPECT(!one.next());
  EXPECT_THROWS((void)one.current(), std::out_of_range);
  EXPECT_THROWS((void)one.block_count(), std::out_of_range);
  EXPECT_THROWS((void)one.blocks(), std::out_of_range);
  EXPECT_THROWS(partition_enumerator {max_universe + 1}, std::length_error);
}

TEST(sets_products)
{
  EXPECT_EQ(collect(product_enumerator {{2, 3}}), (sequence {{0, 0}, {0, 1}, {0, 2}, {1, 0}, {1, 1}, {1, 2}}));
  EXPECT_EQ(collect(product_enumerator {{}}), (sequence {{}}));
  EXPECT(collect(product_enumerator {{2, 0, 3}}).empty());
  EXPECT_EQ(collect(product_enumerator {{3, 1, 4, 2}}).size(), 24);
  product_enumerator e {{1}};
  EXPECT(!e.next());
  EXPECT(!e.next());
  EXPECT_THROWS((void)e.current(), std::out_of_range);
  EXPECT_THROWS((product_enumerator {{2, max_universe + 1}}), std::length_error);
}

namespace {
  constexpr std::size_t count_partitions_with_blocks(std::size_t n,
                                                     std::size_t k)
  {
    std::size_t count {0};
    for (partition_enumerator p {n}; !p.done(); p.next()) {
      count += p.block_count() == k ? 1U : 0U;
    }
    return count;
  }

  constexpr std::size_t count_gray_subsets_with_two(std::size_t n)
  {
    std::size_t count {0};
    for (power_set_enumerator e {n, subset_order::gray}; !e.done(); e.next()) {
      count += e.current().contains(2) ? 1U : 0U;
    }
    return count;
  }
} // namespace

static_assert(bell(10) == 115975);
static_assert(bell(25) == 4638590332229999353ULL);
static_assert(stirling2(10, 3) == 9330 && stirling2(10, 7) == 5880 && stirling2(20, 10) == 5917584964655ULL);
static_assert(binomial(40, 20) == 137846528820ULL);
static_assert(factorial(12) == 479001600);
static_assert(count_partitions_with_blocks(7, 3) == stirling2(7, 3));
static_assert(count_gray_subsets_with_two(8) == 128);

TEST(sets_combinatorics_compile_time)
{
  EXPECT_EQ(count_partitions_with_blocks(7, 3), 301);
  EXPECT_EQ(count_gray_subsets_with_two(8), 128);
}
