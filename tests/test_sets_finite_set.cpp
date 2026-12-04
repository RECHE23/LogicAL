// Tests of logical::sets::finite_set: membership, the algebra of subsets, inclusion, order and iteration.
#include <compare>
#include <cstddef>
#include <iterator>
#include <stdexcept>
#include <vector>

#include <logical/sets/finite_set.hpp>
#include <sciforge/test/framework.hpp>

using logical::dynamic_bitset;
using logical::sets::element;
using logical::sets::finite_set;
using logical::sets::max_universe;

static_assert(std::forward_iterator<finite_set::const_iterator>);

TEST(sets_finite_set_construction)
{
  const finite_set none;
  EXPECT_EQ(none.universe_size(), 0);
  EXPECT(none.empty());
  EXPECT_EQ(none.size(), 0);
  EXPECT(none.begin() == none.end());

  const finite_set empty {10};
  EXPECT_EQ(empty.universe_size(), 10);
  EXPECT(empty.empty());

  const finite_set s {10, {7, 2, 2, 9, 0}};
  EXPECT_EQ(s.size(), 4);
  EXPECT_EQ(s.elements(), (std::vector<element> {0, 2, 7, 9}));
  EXPECT(!s.empty());

  const finite_set all {finite_set::full(70)};
  EXPECT_EQ(all.size(), 70);
  EXPECT(all.contains(69));
  EXPECT(!all.contains(70));

  dynamic_bitset bits(5);
  bits.set(1).set(4);
  const finite_set from_bits {bits};
  EXPECT_EQ(from_bits, (finite_set {5, {1, 4}}));
  EXPECT(from_bits.bits() == bits);

  EXPECT_THROWS(finite_set(max_universe + 1), std::length_error);
  EXPECT_THROWS(finite_set::full(max_universe + 1), std::length_error);
  EXPECT_THROWS((finite_set {3, {0, 3}}), std::out_of_range);
}

TEST(sets_finite_set_membership)
{
  finite_set s {8};
  EXPECT(s.insert(3));
  EXPECT(!s.insert(3));
  EXPECT(s.contains(3));
  EXPECT(!s.contains(4));
  EXPECT(!s.contains(100));
  EXPECT(s.insert(7));
  EXPECT(s.erase(3));
  EXPECT(!s.erase(3));
  EXPECT_EQ(s.elements(), (std::vector<element> {7}));
  EXPECT_THROWS(s.insert(8), std::out_of_range);
  EXPECT_THROWS(s.erase(8), std::out_of_range);
  s.clear();
  EXPECT(s.empty());
  EXPECT_EQ(s.universe_size(), 8);
}

TEST(sets_finite_set_iteration)
{
  const finite_set     s {130, {0, 63, 64, 65, 127, 129}};
  std::vector<element> seen;
  for (const element x : s) {
    seen.push_back(x);
  }
  EXPECT_EQ(seen, (std::vector<element> {0, 63, 64, 65, 127, 129}));
  auto       it     {s.begin()};
  const auto before {it++};
  EXPECT_EQ(*before, 0);
  EXPECT_EQ(*it, 63);
  EXPECT(finite_set::const_iterator {} == s.end());
  EXPECT_EQ(std::distance(s.begin(), s.end()), 6);
}

TEST(sets_finite_set_algebra)
{
  const finite_set a {10, {1, 2, 3, 4}};
  const finite_set b {10, {3, 4, 5, 6}};
  EXPECT_EQ(a | b, (finite_set {10, {1, 2, 3, 4, 5, 6}}));
  EXPECT_EQ(a & b, (finite_set {10, {3, 4}}));
  EXPECT_EQ(a - b, (finite_set {10, {1, 2}}));
  EXPECT_EQ(a ^ b, (finite_set {10, {1, 2, 5, 6}}));
  EXPECT_EQ(~a, (finite_set {10, {0, 5, 6, 7, 8, 9}}));
  EXPECT_EQ(a.complement().complement(), a);

  const finite_set other {11};
  EXPECT_THROWS(a | other, std::invalid_argument);
  EXPECT_THROWS(a & other, std::invalid_argument);
  EXPECT_THROWS(a - other, std::invalid_argument);
  EXPECT_THROWS(a ^ other, std::invalid_argument);
}

TEST(sets_finite_set_inclusion)
{
  const finite_set a {6, {1, 2}};
  const finite_set b {6, {1, 2, 4}};
  const finite_set c {6, {0, 5}};
  EXPECT(a.is_subset_of(b));
  EXPECT(a.is_subset_of(a));
  EXPECT(!b.is_subset_of(a));
  EXPECT(a.is_proper_subset_of(b));
  EXPECT(!a.is_proper_subset_of(a));
  EXPECT(!b.is_proper_subset_of(a));
  EXPECT(a.is_disjoint_from(c));
  EXPECT(!a.is_disjoint_from(b));
  const finite_set other {7};
  EXPECT_THROWS((void)a.is_subset_of(other), std::invalid_argument);
  EXPECT_THROWS((void)a.is_proper_subset_of(other), std::invalid_argument);
  EXPECT_THROWS((void)a.is_disjoint_from(other), std::invalid_argument);
}

TEST(sets_finite_set_order)
{
  const finite_set empty {5};
  const finite_set a     {5, {0, 2}};
  const finite_set b     {5, {0, 2, 3}};
  const finite_set c     {5, {0, 3}};
  const finite_set d     {5, {1}};
  EXPECT(empty < a);  // a proper prefix comes first
  EXPECT(a < b);
  EXPECT(b < c);      // 2 < 3 at the first difference
  EXPECT(c < d);
  EXPECT(!(d < c));
  EXPECT(a > empty);
  EXPECT((a <=> finite_set {5, {0, 2}}) == std::strong_ordering::equal);
  // Equal elements over different universes: ordered by universe, and not equal.
  const finite_set wide {6, {0, 2}};
  EXPECT(a < wide);
  EXPECT(!(a == wide));
  EXPECT(a != wide);
}

namespace {
  constexpr bool algebra_at_compile_time()
  {
    finite_set evens  {12};
    finite_set threes {12};
    for (element x {0}; x < 12; ++x) {
      if (x % 2 == 0) {
        evens.insert(x);
      }
      if (x % 3 == 0) {
        threes.insert(x);
      }
    }
    return (evens & threes) == finite_set {12, {0, 6}} && (evens | threes).size() == 8
           && (evens - threes).elements() == std::vector<element> {2, 4, 8, 10} && (finite_set {12, {0}} < evens);
  }
} // namespace

static_assert(algebra_at_compile_time());

TEST(sets_finite_set_compile_time)
{
  EXPECT(algebra_at_compile_time());
}
