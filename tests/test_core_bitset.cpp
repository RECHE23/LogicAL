// logical::dynamic_bitset: every member at run time, its errors, and the same operations during compilation.
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <logical/core/bitset.hpp>
#include <sciforge/test/framework.hpp>

namespace {
  using logical::dynamic_bitset;

  // The bits set in `b`, ascending, through find_first and find_next.
  constexpr std::vector<std::size_t> members(const dynamic_bitset& b)
  {
    std::vector<std::size_t> out;
    for (std::size_t i {b.find_first()}; i != dynamic_bitset::npos; i = b.find_next(i)) {
      out.push_back(i);
    }
    return out;
  }

  // A bitset of `size` bits with the bits of `on` set.
  constexpr dynamic_bitset with(std::size_t                     size,
                                const std::vector<std::size_t>& on)
  {
    dynamic_bitset b {size};
    for (const std::size_t i : on) {
      b.set(i);
    }
    return b;
  }

  // The primes below `n`, by the sieve of Eratosthenes.
  constexpr dynamic_bitset sieve(std::size_t n)
  {
    dynamic_bitset s {n, true};
    s.reset(0).reset(1);
    for (std::size_t p {2}; p * p < n; ++p) {
      if (s.test(p)) {
        for (std::size_t m {p * p}; m < n; m += p) {
          s.reset(m);
        }
      }
    }
    return s;
  }

  // The transitive closure of a relation on {0, …, n-1}, one bitset per row (Warshall), and its number of pairs.
  constexpr std::size_t closure_pairs(std::size_t                                             n,
                                      const std::vector<std::pair<std::size_t, std::size_t>>& edges)
  {
    std::vector<dynamic_bitset> row(n, dynamic_bitset {n});
    for (const auto& [a, b] : edges) {
      row[a].set(b);
    }
    for (std::size_t k {0}; k < n; ++k) {
      for (std::size_t i {0}; i < n; ++i) {
        if (row[i].test(k)) {
          row[i] |= row[k];
        }
      }
    }
    std::size_t total {0};
    for (const dynamic_bitset& r : row) {
      total += r.count();
    }
    return total;
  }

  // Whether an operation on two bitsets of different sizes throws (during compilation, the throw is the error).
  bool mismatch_throws(int operation)
  {
    dynamic_bitset       a {3};
    const dynamic_bitset b {4};
    try {
      switch (operation) {
        case 0: a &= b; break;
        case 1: a |= b; break;
        case 2: a ^= b; break;
        case 3: a.subtract(b); break;
        case 4: (void)a.is_subset_of(b); break;
        default: (void)a.intersects(b); break;
      }
    } catch (const std::invalid_argument&) {
      return true;
    }
    return false;
  }

  // During compilation: the primes below 200 and a closure over 70 elements (two words a row).
  static_assert(sieve(200).count() == 46);
  static_assert(members(sieve(30)) == std::vector<std::size_t> {2, 3, 5, 7, 11, 13, 17, 19, 23, 29});
  static_assert(closure_pairs(70, {{0, 1}, {1, 2}, {2, 69}, {69, 0}, {5, 6}}) == (4 * 4) + 1);
  static_assert((~dynamic_bitset {65}).count() == 65);
  static_assert(dynamic_bitset {}.size() == 0 && dynamic_bitset {}.none());
} // namespace

TEST(core_bitset_construction)
{
  // A size within a word of the largest is refused by the allocation, never wrapped into an empty bitset.
  EXPECT_THROWS(logical::dynamic_bitset(~std::size_t {0}), std::length_error);
  const dynamic_bitset empty;
  EXPECT_EQ(empty.size(), 0U);
  EXPECT(empty.none());
  EXPECT(!empty.any());
  EXPECT_EQ(empty.count(), 0U);
  EXPECT(empty.words().empty());
  EXPECT_EQ(empty.find_first(), dynamic_bitset::npos);

  // The bits past size() are zero, whatever the fill: 5, 64 and 130 bits, a partial word, a whole one, three words.
  for (const std::size_t size : {std::size_t {5}, std::size_t {64}, std::size_t {130}}) {
    const dynamic_bitset zeros {size};
    const dynamic_bitset ones  {size, true};
    EXPECT_EQ(zeros.size(), size);
    EXPECT_EQ(zeros.count(), 0U);
    EXPECT_EQ(ones.count(), size);
    EXPECT_EQ(ones.words().size(), (size + 63) / 64);
    EXPECT(ones.any());
    EXPECT(zeros.none());
  }
  EXPECT_EQ(dynamic_bitset(5, true).words().front(), dynamic_bitset::word {0x1F});
  EXPECT_EQ(dynamic_bitset(64, true).words().front(), ~dynamic_bitset::word {0});
}

TEST(core_bitset_single_bits)
{
  dynamic_bitset b {100};
  b.set(0).set(63).set(64).set(99);
  EXPECT(b.test(0));
  EXPECT(b.test(63));
  EXPECT(b.test(64));
  EXPECT(b.test(99));
  EXPECT(!b.test(1));
  EXPECT_EQ(b.count(), 4U);
  b.set(63, false);
  EXPECT(!b.test(63));
  b.reset(99);
  EXPECT(!b.test(99));
  b.set(5, true);
  EXPECT(members(b) == (std::vector<std::size_t> {0, 5, 64}));

  EXPECT_THROWS((void)b.test(100), std::out_of_range);
  EXPECT_THROWS(b.set(100), std::out_of_range);
  EXPECT_THROWS(b.reset(1000), std::out_of_range);
  EXPECT_THROWS((void)dynamic_bitset {}.test(0), std::out_of_range);
}

TEST(core_bitset_whole)
{
  dynamic_bitset b {70};
  b.set_all();
  EXPECT_EQ(b.count(), 70U);
  EXPECT_EQ(b.words().back(), dynamic_bitset::word {0x3F});
  b.reset_all();
  EXPECT(b.none());
  b.set(3).flip_all();
  EXPECT_EQ(b.count(), 69U);
  EXPECT(!b.test(3));
  EXPECT_EQ(b.words().back(), dynamic_bitset::word {0x3F});

  dynamic_bitset empty;
  EXPECT_EQ(empty.set_all().count(), 0U);
  EXPECT_EQ(empty.flip_all().count(), 0U);
  EXPECT_EQ(empty.reset_all().count(), 0U);
}

TEST(core_bitset_iteration)
{
  const dynamic_bitset b {with(200, {1, 63, 64, 128, 199})};
  EXPECT(members(b) == (std::vector<std::size_t> {1, 63, 64, 128, 199}));
  EXPECT_EQ(b.find_first(), 1U);
  EXPECT_EQ(b.find_next(1), 63U);
  EXPECT_EQ(b.find_next(64), 128U); // across an empty word
  EXPECT_EQ(b.find_next(199), dynamic_bitset::npos);
  EXPECT_EQ(b.find_next(198), 199U);
  EXPECT_EQ(b.find_next(dynamic_bitset::npos), dynamic_bitset::npos);
  EXPECT_EQ(b.find_next(5000), dynamic_bitset::npos);

  // Nothing set after a bit, the rest of the words empty: the scan runs off the end.
  const dynamic_bitset sparse {with(200, {2})};
  EXPECT_EQ(sparse.find_next(2), dynamic_bitset::npos);
  EXPECT_EQ(dynamic_bitset {200}.find_first(), dynamic_bitset::npos);
  EXPECT_EQ(dynamic_bitset(1, true).find_next(0), dynamic_bitset::npos);
}

TEST(core_bitset_relations)
{
  const dynamic_bitset small {with(70, {1, 65})};
  const dynamic_bitset large {with(70, {1, 2, 65})};
  const dynamic_bitset other {with(70, {3, 66})};
  EXPECT(small.is_subset_of(large));
  EXPECT(!large.is_subset_of(small));
  EXPECT(dynamic_bitset {70}.is_subset_of(small));
  EXPECT(small.intersects(large));
  EXPECT(!small.intersects(other));
  EXPECT(!dynamic_bitset {70}.intersects(large));

  const dynamic_bitset three {3};
  EXPECT_THROWS((void)three.is_subset_of(small), std::invalid_argument);
  EXPECT_THROWS((void)three.intersects(small), std::invalid_argument);
}

TEST(core_bitset_algebra)
{
  const dynamic_bitset a {with(130, {0, 64, 129})};
  const dynamic_bitset b {with(130, {64, 100})};
  EXPECT(members(a & b) == (std::vector<std::size_t> {64}));
  EXPECT(members(a | b) == (std::vector<std::size_t> {0, 64, 100, 129}));
  EXPECT(members(a ^ b) == (std::vector<std::size_t> {0, 100, 129}));
  EXPECT_EQ((~a).count(), 127U);
  EXPECT(!(~a).test(129));

  dynamic_bitset c {a};
  c.subtract(b);
  EXPECT(members(c) == (std::vector<std::size_t> {0, 129}));
  c &= a;
  EXPECT(members(c) == (std::vector<std::size_t> {0, 129}));
  c |= b;
  EXPECT_EQ(c.count(), 4U);
  c ^= b;
  EXPECT(members(c) == (std::vector<std::size_t> {0, 129}));

  dynamic_bitset d {7};
  EXPECT_THROWS(d &= a, std::invalid_argument);
  EXPECT_THROWS(d |= a, std::invalid_argument);
  EXPECT_THROWS(d ^= a, std::invalid_argument);
  EXPECT_THROWS(d.subtract(a), std::invalid_argument);
  EXPECT_THROWS((void)(d & a), std::invalid_argument);
}

TEST(core_bitset_equality)
{
  EXPECT(with(70, {1, 69}) == with(70, {69, 1}));
  EXPECT(!(with(70, {1}) == with(70, {2})));
  EXPECT(!(dynamic_bitset {70} == dynamic_bitset {71})); // equal words, different sizes
  EXPECT(!(dynamic_bitset {3} == dynamic_bitset {64}));
  EXPECT(dynamic_bitset {} == dynamic_bitset {0});
  EXPECT(dynamic_bitset(64, true) == ~dynamic_bitset {64});
}

TEST(core_bitset_compile_time_matches_run_time)
{
  constexpr std::size_t primes {sieve(200).count()};
  EXPECT_EQ(sieve(200).count(), primes);
  EXPECT_EQ(closure_pairs(70, {{0, 1}, {1, 2}, {2, 69}, {69, 0}, {5, 6}}), 17U);
  for (int operation {0}; operation < 6; ++operation) {
    EXPECT(mismatch_throws(operation));
  }
}
